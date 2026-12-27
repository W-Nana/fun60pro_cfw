/*
 * Artery AT32F405 OTGHS（USB 2.0 High-Speed 480 Mbps）Wooting 60HE+ 5 介面複合裝置驅動
 */

#include "bsp.h"
#include "cfw/usb_desc.h"
#include "usb_conf.h"
#include "usb_core.h"
#include "usbd_core.h"
#include "usbd_int.h"

#include <string.h>

#define USB_DESC_TYPE_HID 0x21U
#define USB_DESC_TYPE_HID_REPORT 0x22U

static otg_core_type g_otg_core;
static cfw_woot_ctx_t *g_woot_ctx = NULL;

static volatile bool g_gp_tx_busy = false;
static volatile bool g_kb_tx_busy = false;
static volatile bool g_ch_tx_busy = false;
static volatile bool g_ctrl_tx_busy = false;
static volatile bool g_analog_tx_busy = false;
static volatile bool g_usb_suspended = false;

/* 各 IN 端點獨立靜態 TX 緩衝（OTGHS PIO+TXFEMP 非同步讀出，杜絕主迴圈 Buffer Aliasing） */
static uint8_t g_gp_tx_buf[CFW_USB_GAMEPAD_REPORT_SIZE];
static uint8_t g_kb_tx_buf[CFW_HID_NKRO_REPORT_SIZE];
static uint8_t g_ctrl_report_buf[4];
static uint8_t g_analog_tx_buf[CFW_WOOT_ANALOG_REPORT_SIZE];
static uint8_t g_ch_tx_buf[2048];
static uint8_t g_ch_get_rep_snap[64];
static uint8_t g_ep0_get_rep_buf[64];

/* ISR Producer -> 主迴圈 Consumer 解耦通道：ISR 僅搬運原始封包，絕不操作 g_config / g_woot_ctx */
#define CFW_USB_FEA_QUEUE_CAP 4U
static uint8_t g_ep0_rx_buf[64];
static volatile uint16_t g_ep0_rx_len = 0U;
static uint8_t g_ch_fea_q[CFW_USB_FEA_QUEUE_CAP][64];
static uint16_t g_ch_fea_q_len[CFW_USB_FEA_QUEUE_CAP];
static volatile uint8_t g_ch_fea_head = 0U;
static volatile uint8_t g_ch_fea_tail = 0U;

static uint8_t g_ch_out_pkt[64];
static uint8_t g_ch_out_accum[2048];
static uint8_t g_ch_out_work[2048];
static volatile size_t g_ch_out_accum_len = 0U;
static size_t g_ch_out_expected_len = 0U;
static volatile bool g_ch_out_ready = false;

static uint8_t g_hid_protocol[CFW_USB_INTERFACE_COUNT] = {1U, 1U, 1U, 1U, 1U};
static uint8_t g_hid_idle[CFW_USB_INTERFACE_COUNT] = {0U, 0U, 0U, 0U, 0U};
static uint8_t g_hid_zero = 0U;
static uint8_t g_hid_one = 1U;
static volatile uint8_t g_kb_leds = 0U;

/* USB 字串描述子緩衝區（UTF-16LE） */
static uint8_t g_str_buf[128];
static uint8_t g_lang_id_desc[4] = {4U, 0x03U, 0x09U, 0x04U};
static uint8_t g_dev_qualifier_desc[10] = {10U,   0x06U, 0x00U, 0x02U, 0x00U,
                                           0x00U, 0x00U, 64U,   1U,    0U};

static usbd_desc_t g_desc_dev;
static usbd_desc_t g_desc_cfg;
static usbd_desc_t g_desc_qual;
static usbd_desc_t g_desc_lang;
static usbd_desc_t g_desc_str;

static usbd_desc_t *make_utf16_desc(const char *ascii) {
    size_t len = strlen(ascii);
    if (len > 60U) {
        len = 60U;
    }
    g_str_buf[0] = (uint8_t)(2U + len * 2U);
    g_str_buf[1] = 0x03U;
    for (size_t i = 0U; i < len; ++i) {
        g_str_buf[2U + i * 2U] = (uint8_t)ascii[i];
        g_str_buf[3U + i * 2U] = 0x00U;
    }
    g_desc_str.length = (uint16_t)g_str_buf[0];
    g_desc_str.descriptor = g_str_buf;
    return &g_desc_str;
}

static uint8_t current_gamepad_mode(void) {
    return (g_woot_ctx != NULL && g_woot_ctx->config != NULL) ? g_woot_ctx->config->gamepad_mode
                                                              : 2U;
}

static usbd_desc_t *desc_get_device(void) {
    size_t len = 0U;
    const uint8_t *ptr = cfw_usb_get_device_desc_for_mode(current_gamepad_mode(), &len);
    g_desc_dev.length = (uint16_t)len;
    g_desc_dev.descriptor = (uint8_t *)(uintptr_t)ptr;
    return &g_desc_dev;
}

static usbd_desc_t *desc_get_qualifier(void) {
    g_desc_qual.length = sizeof(g_dev_qualifier_desc);
    g_desc_qual.descriptor = g_dev_qualifier_desc;
    return &g_desc_qual;
}

static usbd_desc_t *desc_get_config(void) {
    size_t len = 0U;
#if defined(CFW_USB_FORCE_8K) && CFW_USB_FORCE_8K
    uint16_t rate = 8000U;
#else
    uint16_t rate = (g_woot_ctx != NULL && g_woot_ctx->config != NULL)
                        ? g_woot_ctx->config->polling_rate_hz
                        : CFW_USB_POLLING_RATE_HZ;
#endif
    const uint8_t *ptr = cfw_usb_get_config_desc_ex(rate, current_gamepad_mode(), &len);
    g_desc_cfg.length = (uint16_t)len;
    g_desc_cfg.descriptor = (uint8_t *)(uintptr_t)ptr;
    return &g_desc_cfg;
}

static usbd_desc_t *desc_get_lang_id(void) {
    g_desc_lang.length = sizeof(g_lang_id_desc);
    g_desc_lang.descriptor = g_lang_id_desc;
    return &g_desc_lang;
}

static usbd_desc_t *desc_get_manufacturer(void) {
    return make_utf16_desc(CFW_USB_MANUFACTURER);
}

static usbd_desc_t *desc_get_product(void) {
    return make_utf16_desc(CFW_USB_PRODUCT);
}

static usbd_desc_t *desc_get_serial(void) {
    return make_utf16_desc(CFW_USB_SERIAL_DEFAULT);
}

static usbd_desc_t *desc_get_interface(void) {
    return make_utf16_desc("Wootility Interface");
}

static usbd_desc_t *desc_get_config_str(void) {
    return make_utf16_desc(CFW_USB_PRODUCT);
}

static usbd_desc_handler g_woot_desc_handler = {
    .get_device_descriptor = desc_get_device,
    .get_device_qualifier = desc_get_qualifier,
    .get_device_configuration = desc_get_config,
    .get_device_other_speed = desc_get_config,
    .get_device_lang_id = desc_get_lang_id,
    .get_device_manufacturer_string = desc_get_manufacturer,
    .get_device_product_string = desc_get_product,
    .get_device_serial_string = desc_get_serial,
    .get_device_interface_string = desc_get_interface,
    .get_device_config_string = desc_get_config_str,
    .get_hs_device_configuration = desc_get_config,
};

static void reset_channel_and_tx_state(void) {
    g_gp_tx_busy = false;
    g_kb_tx_busy = false;
    g_ch_tx_busy = false;
    g_ctrl_tx_busy = false;
    g_analog_tx_busy = false;
    g_ch_fea_head = 0U;
    g_ch_fea_tail = 0U;
    g_ch_out_ready = false;
    g_ch_out_accum_len = 0U;
    g_ch_out_expected_len = 0U;
    g_ep0_rx_len = 0U;
    memset(g_ch_get_rep_snap, 0, sizeof(g_ch_get_rep_snap));
}

static usb_sts_type class_init(void *udev) {
    usbd_core_type *pudev = (usbd_core_type *)udev;
    usbd_ept_open(pudev, CFW_USB_EP_GAMEPAD_IN, EPT_INT_TYPE, 16U);
    usbd_ept_open(pudev, CFW_USB_EP_KEYBOARD_IN, EPT_INT_TYPE, 28U);
    usbd_ept_open(pudev, CFW_USB_EP_CHANNEL_OUT, EPT_INT_TYPE, 64U);
    usbd_ept_open(pudev, CFW_USB_EP_CHANNEL_IN, EPT_INT_TYPE, 64U);
    usbd_ept_open(pudev, CFW_USB_EP_CONTROLS_IN, EPT_INT_TYPE, 8U);
    usbd_ept_open(pudev, CFW_USB_EP_ANALOG_IN, EPT_INT_TYPE, 64U);

    reset_channel_and_tx_state();
    g_usb_suspended = false;
    usbd_ept_recv(pudev, CFW_USB_EP_CHANNEL_OUT, g_ch_out_pkt, sizeof(g_ch_out_pkt));
    return USB_OK;
}

static usb_sts_type class_clear(void *udev) {
    usbd_core_type *pudev = (usbd_core_type *)udev;
    usbd_ept_close(pudev, CFW_USB_EP_GAMEPAD_IN);
    usbd_ept_close(pudev, CFW_USB_EP_KEYBOARD_IN);
    usbd_ept_close(pudev, CFW_USB_EP_CHANNEL_OUT);
    usbd_ept_close(pudev, CFW_USB_EP_CHANNEL_IN);
    usbd_ept_close(pudev, CFW_USB_EP_CONTROLS_IN);
    usbd_ept_close(pudev, CFW_USB_EP_ANALOG_IN);
    reset_channel_and_tx_state();
    return USB_OK;
}

static usb_sts_type class_setup(void *udev, usb_setup_type *setup) {
    usbd_core_type *pudev = (usbd_core_type *)udev;
    uint8_t iface = (uint8_t)(setup->wIndex & 0xFFU);

    if ((setup->bmRequestType & USB_REQ_TYPE_RESERVED) == USB_REQ_TYPE_STANDARD) {
        if (setup->bRequest == USB_STD_REQ_GET_DESCRIPTOR) {
            uint8_t desc_type = (uint8_t)(setup->wValue >> 8);
            size_t len = 0U;
            const uint8_t *ptr = NULL;
            if (desc_type == USB_DESC_TYPE_HID_REPORT) {
                ptr = cfw_usb_get_hid_report_desc_for_mode(iface, current_gamepad_mode(), &len);
            } else if (desc_type == USB_DESC_TYPE_HID) {
                ptr = cfw_usb_get_hid_class_desc(iface, &len);
            }
            if (ptr != NULL && len > 0U) {
                uint16_t send_len = (setup->wLength < len) ? setup->wLength : (uint16_t)len;
                usbd_ctrl_send(pudev, (uint8_t *)(uintptr_t)ptr, send_len);
                return USB_OK;
            }
            usbd_ctrl_unsupport(pudev);
            return USB_OK;
        }
        return USB_OK;
    }

    if ((setup->bmRequestType & USB_REQ_TYPE_RESERVED) == USB_REQ_TYPE_CLASS) {
        switch (setup->bRequest) {
        case HID_REQ_SET_IDLE:
            if (iface < CFW_USB_INTERFACE_COUNT) {
                g_hid_idle[iface] = (uint8_t)(setup->wValue >> 8);
            }
            usbd_ctrl_send_status(pudev);
            return USB_OK;

        case HID_REQ_GET_IDLE: {
            uint8_t *ptr = (iface < CFW_USB_INTERFACE_COUNT) ? &g_hid_idle[iface] : &g_hid_zero;
            usbd_ctrl_send(pudev, ptr, 1U);
            return USB_OK;
        }

        case HID_REQ_SET_PROTOCOL:
            if (iface < CFW_USB_INTERFACE_COUNT) {
                g_hid_protocol[iface] = (uint8_t)(setup->wValue & 0xFFU);
            }
            usbd_ctrl_send_status(pudev);
            return USB_OK;

        case HID_REQ_GET_PROTOCOL: {
            uint8_t *ptr = (iface < CFW_USB_INTERFACE_COUNT) ? &g_hid_protocol[iface] : &g_hid_one;
            usbd_ctrl_send(pudev, ptr, 1U);
            return USB_OK;
        }

        case HID_REQ_SET_REPORT: {
            uint16_t rx_len = setup->wLength;
            if (rx_len > sizeof(g_ep0_rx_buf)) {
                rx_len = (uint16_t)sizeof(g_ep0_rx_buf);
            }
            g_ep0_rx_len = rx_len;
            if (rx_len > 0U) {
                usbd_ctrl_recv(pudev, g_ep0_rx_buf, rx_len);
            } else {
                usbd_ctrl_send_status(pudev);
            }
            return USB_OK;
        }

        case HID_REQ_GET_REPORT: {
            uint16_t tx_len = setup->wLength;
            if (tx_len > sizeof(g_ep0_get_rep_buf)) {
                tx_len = (uint16_t)sizeof(g_ep0_get_rep_buf);
            }
            if (iface == CFW_USB_IF_CHANNEL) {
                memcpy(g_ep0_get_rep_buf, g_ch_get_rep_snap, tx_len);
                usbd_ctrl_send(pudev, g_ep0_get_rep_buf, tx_len);
            } else if (iface == CFW_USB_IF_KEYBOARD) {
                if (tx_len > sizeof(g_kb_tx_buf)) {
                    tx_len = (uint16_t)sizeof(g_kb_tx_buf);
                }
                memcpy(g_ep0_get_rep_buf, g_kb_tx_buf, tx_len);
                usbd_ctrl_send(pudev, g_ep0_get_rep_buf, tx_len);
            } else if (iface == CFW_USB_IF_GAMEPAD) {
                if (tx_len > sizeof(g_gp_tx_buf)) {
                    tx_len = (uint16_t)sizeof(g_gp_tx_buf);
                }
                memcpy(g_ep0_get_rep_buf, g_gp_tx_buf, tx_len);
                usbd_ctrl_send(pudev, g_ep0_get_rep_buf, tx_len);
            } else {
                usbd_ctrl_unsupport(pudev);
            }
            return USB_OK;
        }

        default:
            usbd_ctrl_unsupport(pudev);
            return USB_OK;
        }
    }

    return USB_OK;
}

static usb_sts_type class_ept0_rx(void *udev) {
    usbd_core_type *pudev = (usbd_core_type *)udev;
    uint8_t iface = (uint8_t)(pudev->setup.wIndex & 0xFFU);
    uint16_t rx_len = g_ep0_rx_len;
    if (rx_len > sizeof(g_ep0_rx_buf)) {
        rx_len = (uint16_t)sizeof(g_ep0_rx_buf);
    }
    if (iface == CFW_USB_IF_CHANNEL && rx_len > 0U) {
        /* 寫入 4-slot SPSC 環形佇列供主迴圈序列化處理，避免背靠背請求靜默覆蓋 */
        uint8_t head = g_ch_fea_head;
        uint8_t next = (uint8_t)((head + 1U) % CFW_USB_FEA_QUEUE_CAP);
        if (next != g_ch_fea_tail) {
            memcpy(g_ch_fea_q[head], g_ep0_rx_buf, rx_len);
            g_ch_fea_q_len[head] = rx_len;
            g_ch_fea_head = next;
        }
    } else if (iface == CFW_USB_IF_KEYBOARD && rx_len >= 1U) {
        /* 接收作業系統送來的 HID LED Output Report（bit0=Num, bit1=Caps, bit2=Scroll） */
        g_kb_leds = g_ep0_rx_buf[0];
    }
    /* 注意：Artery usbd_core_out_handler 於 ept0_rx_handler 返回後會自動呼叫 usbd_ctrl_send_status */
    return USB_OK;
}

static usb_sts_type class_in(void *udev, uint8_t ept_num) {
    (void)udev;
    uint8_t num = ept_num & 0x7FU;
    if (num == (CFW_USB_EP_GAMEPAD_IN & 0x7FU)) {
        g_gp_tx_busy = false;
    } else if (num == (CFW_USB_EP_KEYBOARD_IN & 0x7FU)) {
        g_kb_tx_busy = false;
    } else if (num == (CFW_USB_EP_CHANNEL_IN & 0x7FU)) {
        g_ch_tx_busy = false;
    } else if (num == (CFW_USB_EP_CONTROLS_IN & 0x7FU)) {
        g_ctrl_tx_busy = false;
    } else if (num == (CFW_USB_EP_ANALOG_IN & 0x7FU)) {
        g_analog_tx_busy = false;
    }
    return USB_OK;
}

static size_t channel_report_total_len(uint8_t report_id) {
    switch (report_id) {
    case 1U:
        return 33U;
    case 2U:
        return 63U;
    case 3U:
        return 255U;
    case 4U:
        return 511U;
    case 5U:
        return 1023U;
    case 6U:
        return 2047U;
    default:
        return 0U;
    }
}

static usb_sts_type class_out(void *udev, uint8_t ept_num) {
    usbd_core_type *pudev = (usbd_core_type *)udev;
    if ((ept_num & 0x7FU) == (CFW_USB_EP_CHANNEL_OUT & 0x7FU)) {
        uint32_t rx_len = usbd_get_recv_len(pudev, CFW_USB_EP_CHANNEL_OUT);
        if (rx_len > 0U) {
            if (g_ch_out_accum_len == 0U) {
                size_t expected = channel_report_total_len(g_ch_out_pkt[0]);
                if (expected == 0U || expected > sizeof(g_ch_out_accum)) {
                    expected = (size_t)rx_len;
                }
                g_ch_out_expected_len = expected;
            }
            size_t space = sizeof(g_ch_out_accum) - g_ch_out_accum_len;
            size_t copy_len = ((size_t)rx_len < space) ? (size_t)rx_len : space;
            memcpy(&g_ch_out_accum[g_ch_out_accum_len], g_ch_out_pkt, copy_len);
            g_ch_out_accum_len += copy_len;

            if (g_ch_out_accum_len >= g_ch_out_expected_len || rx_len < sizeof(g_ch_out_pkt)) {
                /* 完整報表就緒：暫停重開 OUT 接收，利用 USB 硬體 NAK 流控直到主迴圈消費完成 */
                g_ch_out_ready = true;
                return USB_OK;
            }
        }
        usbd_ept_recv(pudev, CFW_USB_EP_CHANNEL_OUT, g_ch_out_pkt, sizeof(g_ch_out_pkt));
    }
    return USB_OK;
}

static usb_sts_type class_event(void *udev, usbd_event_type event) {
    (void)udev;
    /* 注意：Artery 官方 BSP 標頭檔中為拼寫 USBD_DISCONNECT_EVNET */
    if (event == USBD_RESET_EVENT || event == USBD_DISCONNECT_EVNET) {
        reset_channel_and_tx_state();
        g_usb_suspended = false;
        g_kb_leds = 0U;
        for (uint32_t i = 0U; i < CFW_USB_INTERFACE_COUNT; ++i) {
            g_hid_protocol[i] = 1U; /* 依 HID 規範 Reset 後回復 Report Protocol (NKRO) */
            g_hid_idle[i] = 0U;
        }
        /* 防禦性確保 Reset 後 SOF 中斷維持關閉 */
        if (g_otg_core.usb_reg != NULL) {
            usb_global_interrupt_enable(g_otg_core.usb_reg, USB_OTG_SOF_INT, FALSE);
            usb_global_clear_interrupt(g_otg_core.usb_reg, USB_OTG_SOF_FLAG);
        }
    } else if (event == USBD_SUSPEND_EVENT) {
        g_usb_suspended = true;
    } else if (event == USBD_WAKEUP_EVENT) {
        g_usb_suspended = false;
    }
    return USB_OK;
}

static usbd_class_handler g_woot_class_handler = {
    .init_handler = class_init,
    .clear_handler = class_clear,
    .setup_handler = class_setup,
    .ept0_tx_handler = NULL,
    .ept0_rx_handler = class_ept0_rx,
    .in_handler = class_in,
    .out_handler = class_out,
    .sof_handler = NULL,
    .event_handler = class_event,
    .pdata = NULL,
};

void OTGHS_IRQHandler(void) {
    usbd_irq_handler(&g_otg_core);
}

void bsp_usb_init(cfw_woot_ctx_t *woot_ctx) {
    g_woot_ctx = woot_ctx;
    memset(&g_otg_core, 0, sizeof(g_otg_core));

    /* 開啟 OTGHS 與內建 12 MHz High-Speed PHY 時脈（AT32F405 必備順序） */
    crm_periph_clock_enable(CRM_OTGHS_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_OTGHSPHY_PERIPH_CLOCK, TRUE);
    crm_usb_phy12_clock_select(CRM_USB_PHY12_CLOCK_HEXT_DIV_1);
    crm_pllu_output_set(TRUE);
    while (crm_flag_get(CRM_PLLU_STABLE_FLAG) != SET) {
    }
    crm_usb_clock_source_select(CRM_USB_CLOCK_SOURCE_PLLU);

    usbd_init(&g_otg_core, USB_SPEED_CORE_ID, USB_ID, &g_woot_class_handler, &g_woot_desc_handler);
    /* 關閉未使用的 USB HS SOF 中斷並清除旗標，最後再開啟 NVIC 避免初始化競態 */
    usb_global_interrupt_enable(g_otg_core.usb_reg, USB_OTG_SOF_INT, FALSE);
    usb_global_clear_interrupt(g_otg_core.usb_reg, USB_OTG_SOF_FLAG);
    nvic_irq_enable(OTGHS_IRQn, 1U, 0U);
}

void bsp_usb_soft_reconnect(void) {
    NVIC_DisableIRQ(OTGHS_IRQn);
    usbd_disconnect(&g_otg_core.dev);
    reset_channel_and_tx_state();
    g_usb_suspended = false;
    NVIC_EnableIRQ(OTGHS_IRQn);

    /* 保持斷開 80 ms 讓主機 USB 集線器完整移除舊 PID / Gamepad 介面後再以新描述子重新列舉 */
    bsp_delay_ms(80UL);

    NVIC_DisableIRQ(OTGHS_IRQn);
    usbd_connect(&g_otg_core.dev);
    NVIC_EnableIRQ(OTGHS_IRQn);
}

bool bsp_usb_is_configured(void) {
    return usbd_connect_state_get(&g_otg_core.dev) == USB_CONN_STATE_CONFIGURED;
}

bool bsp_usb_is_suspended(void) {
    return g_usb_suspended;
}

bool bsp_usb_is_boot_protocol(void) {
    return g_hid_protocol[CFW_USB_IF_KEYBOARD] == 0U;
}

uint8_t bsp_usb_get_kb_leds(void) {
    return g_kb_leds;
}

/* 短臨界區保護 configured/suspend 狀態與 usbd_ept_send 內部對 diepempmsk 的非原子 RMW */
bool bsp_usb_send_gamepad(const uint8_t report[12]) {
    if (report == NULL) {
        return false;
    }
    NVIC_DisableIRQ(OTGHS_IRQn);
    if (!bsp_usb_is_configured() || g_usb_suspended || g_gp_tx_busy) {
        NVIC_EnableIRQ(OTGHS_IRQn);
        return false;
    }
    memcpy(g_gp_tx_buf, report, CFW_USB_GAMEPAD_REPORT_SIZE);
    g_gp_tx_busy = true;
    usbd_ept_send(&g_otg_core.dev, CFW_USB_EP_GAMEPAD_IN, g_gp_tx_buf, CFW_USB_GAMEPAD_REPORT_SIZE);
    NVIC_EnableIRQ(OTGHS_IRQn);
    return true;
}

bool bsp_usb_send_keyboard(const uint8_t *report, size_t len) {
    if (report == NULL || len == 0U || len > sizeof(g_kb_tx_buf)) {
        return false;
    }
    NVIC_DisableIRQ(OTGHS_IRQn);
    if (!bsp_usb_is_configured() || g_usb_suspended || g_kb_tx_busy) {
        NVIC_EnableIRQ(OTGHS_IRQn);
        return false;
    }
    memcpy(g_kb_tx_buf, report, len);
    g_kb_tx_busy = true;
    usbd_ept_send(&g_otg_core.dev, CFW_USB_EP_KEYBOARD_IN, g_kb_tx_buf, (uint16_t)len);
    NVIC_EnableIRQ(OTGHS_IRQn);
    return true;
}

bool bsp_usb_send_controls(uint16_t consumer_usage) {
    NVIC_DisableIRQ(OTGHS_IRQn);
    if (!bsp_usb_is_configured() || g_usb_suspended || g_ctrl_tx_busy) {
        NVIC_EnableIRQ(OTGHS_IRQn);
        return false;
    }
    g_ctrl_report_buf[0] = 0x01U; /* Report ID 1: Consumer Control */
    g_ctrl_report_buf[1] = (uint8_t)(consumer_usage & 0xFFU);
    g_ctrl_report_buf[2] = (uint8_t)((consumer_usage >> 8) & 0xFFU);
    g_ctrl_tx_busy = true;
    usbd_ept_send(&g_otg_core.dev, CFW_USB_EP_CONTROLS_IN, g_ctrl_report_buf, 3U);
    NVIC_EnableIRQ(OTGHS_IRQn);
    return true;
}

bool bsp_usb_send_mouse(uint8_t buttons) {
    NVIC_DisableIRQ(OTGHS_IRQn);
    if (!bsp_usb_is_configured() || g_usb_suspended || g_ctrl_tx_busy) {
        NVIC_EnableIRQ(OTGHS_IRQn);
        return false;
    }
    g_ctrl_report_buf[0] = 0x02U; /* Report ID 2: Mouse 5 Buttons */
    g_ctrl_report_buf[1] = (uint8_t)(buttons & 0x1FU);
    g_ctrl_report_buf[2] = 0x00U;
    g_ctrl_report_buf[3] = 0x00U;
    g_ctrl_tx_busy = true;
    usbd_ept_send(&g_otg_core.dev, CFW_USB_EP_CONTROLS_IN, g_ctrl_report_buf, 4U);
    NVIC_EnableIRQ(OTGHS_IRQn);
    return true;
}

bool bsp_usb_send_system(uint8_t sys_bits) {
    NVIC_DisableIRQ(OTGHS_IRQn);
    if (!bsp_usb_is_configured() || g_usb_suspended || g_ctrl_tx_busy) {
        NVIC_EnableIRQ(OTGHS_IRQn);
        return false;
    }
    g_ctrl_report_buf[0] = 0x03U; /* Report ID 3: System Control */
    g_ctrl_report_buf[1] = (uint8_t)(sys_bits & 0x07U);
    g_ctrl_tx_busy = true;
    usbd_ept_send(&g_otg_core.dev, CFW_USB_EP_CONTROLS_IN, g_ctrl_report_buf, 2U);
    NVIC_EnableIRQ(OTGHS_IRQn);
    return true;
}

bool bsp_usb_send_analog(const uint8_t report[CFW_WOOT_ANALOG_REPORT_SIZE]) {
    if (report == NULL) {
        return false;
    }
    NVIC_DisableIRQ(OTGHS_IRQn);
    if (!bsp_usb_is_configured() || g_usb_suspended || g_analog_tx_busy) {
        NVIC_EnableIRQ(OTGHS_IRQn);
        return false;
    }
    memcpy(g_analog_tx_buf, report, CFW_WOOT_ANALOG_REPORT_SIZE);
    g_analog_tx_busy = true;
    usbd_ept_send(&g_otg_core.dev, CFW_USB_EP_ANALOG_IN, g_analog_tx_buf,
                  CFW_WOOT_ANALOG_REPORT_SIZE);
    NVIC_EnableIRQ(OTGHS_IRQn);
    return true;
}

void bsp_usb_poll_channel(void) {
    if (g_woot_ctx == NULL) {
        return;
    }

    /* 1. 優先於臨界區內快照並立刻重開 EP3 OUT 接收，再於主迴圈單執行緒解析（零 TOCTOU） */
    size_t work_len = 0U;
    NVIC_DisableIRQ(OTGHS_IRQn);
    if (bsp_usb_is_configured() && !g_usb_suspended && g_ch_out_ready) {
        work_len = g_ch_out_accum_len;
        if (work_len > sizeof(g_ch_out_work)) {
            work_len = sizeof(g_ch_out_work);
        }
        memcpy(g_ch_out_work, g_ch_out_accum, work_len);
        g_ch_out_accum_len = 0U;
        g_ch_out_expected_len = 0U;
        g_ch_out_ready = false;
        usbd_ept_recv(&g_otg_core.dev, CFW_USB_EP_CHANNEL_OUT, g_ch_out_pkt, sizeof(g_ch_out_pkt));
    }
    NVIC_EnableIRQ(OTGHS_IRQn);

    if (work_len > 0U) {
        size_t dummy_len = 0U;
        uint8_t dummy_resp[64];
        (void)cfw_woot_handle_output_packet(g_woot_ctx, g_ch_out_work, work_len, dummy_resp,
                                            sizeof(dummy_resp), &dummy_len);
    }

    /* 2. 僅在 USB 就緒、未休眠且 EP3 IN 閒置時消費 SPSC Feature Request 佇列 */
    uint8_t req_copy[64];
    uint16_t req_len = 0U;
    bool has_req = false;
    NVIC_DisableIRQ(OTGHS_IRQn);
    if (bsp_usb_is_configured() && !g_usb_suspended && !g_ch_tx_busy &&
        g_ch_fea_tail != g_ch_fea_head) {
        uint8_t tail = g_ch_fea_tail;
        req_len = g_ch_fea_q_len[tail];
        if (req_len > sizeof(req_copy)) {
            req_len = (uint16_t)sizeof(req_copy);
        }
        memcpy(req_copy, g_ch_fea_q[tail], req_len);
        g_ch_fea_tail = (uint8_t)((tail + 1U) % CFW_USB_FEA_QUEUE_CAP);
        has_req = true;
    }
    NVIC_EnableIRQ(OTGHS_IRQn);

    if (has_req) {
        size_t tx_len = 0U;
        if (cfw_woot_handle_packet(g_woot_ctx, req_copy, req_len, g_ch_tx_buf, sizeof(g_ch_tx_buf),
                                   &tx_len) == CFW_WOOT_OK &&
            tx_len > 0U) {
            size_t snap_len =
                (tx_len < sizeof(g_ch_get_rep_snap)) ? tx_len : sizeof(g_ch_get_rep_snap);
            NVIC_DisableIRQ(OTGHS_IRQn);
            if (bsp_usb_is_configured() && !g_usb_suspended && !g_ch_tx_busy) {
                memset(g_ch_get_rep_snap, 0, sizeof(g_ch_get_rep_snap));
                memcpy(g_ch_get_rep_snap, g_ch_tx_buf, snap_len);
                g_ch_tx_busy = true;
                usbd_ept_send(&g_otg_core.dev, CFW_USB_EP_CHANNEL_IN, g_ch_tx_buf,
                              (uint16_t)tx_len);
            }
            NVIC_EnableIRQ(OTGHS_IRQn);
            return;
        }
    }

    /* 3. 無待回覆命令且 EP3 IN 閒置時，於臨界區內二次確認並原子彈出 Event（防 Suspend 瞬時丟事件） */
    if (!bsp_usb_is_configured() || g_usb_suspended || g_ch_tx_busy) {
        return;
    }
    NVIC_DisableIRQ(OTGHS_IRQn);
    if (bsp_usb_is_configured() && !g_usb_suspended && !g_ch_tx_busy) {
        size_t ev_len = 0U;
        if (cfw_woot_pop_event_packet(g_woot_ctx, g_ch_tx_buf, sizeof(g_ch_tx_buf), &ev_len) &&
            ev_len > 0U) {
            size_t snap_len =
                (ev_len < sizeof(g_ch_get_rep_snap)) ? ev_len : sizeof(g_ch_get_rep_snap);
            memset(g_ch_get_rep_snap, 0, sizeof(g_ch_get_rep_snap));
            memcpy(g_ch_get_rep_snap, g_ch_tx_buf, snap_len);
            g_ch_tx_busy = true;
            usbd_ept_send(&g_otg_core.dev, CFW_USB_EP_CHANNEL_IN, g_ch_tx_buf, (uint16_t)ev_len);
        }
    }
    NVIC_EnableIRQ(OTGHS_IRQn);
}
