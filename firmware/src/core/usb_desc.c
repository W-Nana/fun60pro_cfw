#include "cfw/usb_desc.h"

#include "cfw/board_config.h"

/* 1. IF0 Standard HID Gamepad Report Descriptor（12 bytes：16 Buttons + Hat + 6 軸 8-bit 類比） */
static const uint8_t g_report_desc_placeholder[] = {
    0x05U,
    0x01U, /* Usage Page (Generic Desktop) */
    0x09U,
    0x05U, /* Usage (Game Pad) */
    0xA1U,
    0x01U, /* Collection (Application) */
    /* 16 Buttons (2 bytes) */
    0x05U,
    0x09U, /*   Usage Page (Button) */
    0x19U,
    0x01U, /*   Usage Minimum (1) */
    0x29U,
    0x10U, /*   Usage Maximum (16) */
    0x15U,
    0x00U, /*   Logical Minimum (0) */
    0x25U,
    0x01U, /*   Logical Maximum (1) */
    0x75U,
    0x01U, /*   Report Size (1) */
    0x95U,
    0x10U, /*   Report Count (16) */
    0x81U,
    0x02U, /*   Input (Data, Var, Abs) */
    /* Hat Switch (4 bits) + 4 bits padding (1 byte) */
    0x05U,
    0x01U, /*   Usage Page (Generic Desktop) */
    0x09U,
    0x39U, /*   Usage (Hat switch) */
    0x15U,
    0x00U, /*   Logical Minimum (0) */
    0x25U,
    0x07U, /*   Logical Maximum (7) */
    0x35U,
    0x00U, /*   Physical Minimum (0) */
    0x46U,
    0x3BU,
    0x01U, /*   Physical Maximum (315) */
    0x65U,
    0x14U, /*   Unit (Eng Rot: Angular Pos) */
    0x75U,
    0x04U, /*   Report Size (4) */
    0x95U,
    0x01U, /*   Report Count (1) */
    0x81U,
    0x42U, /*   Input (Data, Var, Abs, Null) */
    0x65U,
    0x00U, /*   Unit (None) */
    0x75U,
    0x04U, /*   Report Size (4) */
    0x95U,
    0x01U, /*   Report Count (1) */
    0x81U,
    0x01U, /*   Input (Const) */
    /* 7 Analog Axes: X, Y, Z, Rx, Ry, Rz, Slider(Rudder) (7 bytes, 0..255) */
    0x09U,
    0x30U, /*   Usage (X) */
    0x09U,
    0x31U, /*   Usage (Y) */
    0x09U,
    0x32U, /*   Usage (Z) */
    0x09U,
    0x33U, /*   Usage (Rx) */
    0x09U,
    0x34U, /*   Usage (Ry) */
    0x09U,
    0x35U, /*   Usage (Rz) */
    0x09U,
    0x36U, /*   Usage (Slider / Rudder) */
    0x15U,
    0x00U, /*   Logical Minimum (0) */
    0x26U,
    0xFFU,
    0x00U, /*   Logical Maximum (255) */
    0x75U,
    0x08U, /*   Report Size (8) */
    0x95U,
    0x07U, /*   Report Count (7) */
    0x81U,
    0x02U, /*   Input (Data, Var, Abs) */
    /* 2 bytes padding -> 12 bytes total */
    0x75U,
    0x08U, /*   Report Size (8) */
    0x95U,
    0x02U, /*   Report Count (2) */
    0x81U,
    0x01U, /*   Input (Const) */
    0xC0U, /* End Collection */
};

/* 2. IF1 Keyboard NKRO HID Report Descriptor（1B Modifiers + 27B Bitmap = 28 bytes） */
static const uint8_t g_report_desc_keyboard[] = {
    0x05U,
    0x01U, /* Usage Page (Generic Desktop) */
    0x09U,
    0x06U, /* Usage (Keyboard) */
    0xA1U,
    0x01U, /* Collection (Application) */
    /* Modifiers (8 bits) */
    0x05U,
    0x07U, /*   Usage Page (Keyboard/Keypad) */
    0x19U,
    0xE0U, /*   Usage Minimum (Left Control) */
    0x29U,
    0xE7U, /*   Usage Maximum (Right GUI) */
    0x15U,
    0x00U, /*   Logical Minimum (0) */
    0x25U,
    0x01U, /*   Logical Maximum (1) */
    0x75U,
    0x01U, /*   Report Size (1) */
    0x95U,
    0x08U, /*   Report Count (8) */
    0x81U,
    0x02U, /*   Input (Data, Var, Abs) */
    /* LED Output (5 bits + 3 bits padding) */
    0x05U,
    0x08U, /*   Usage Page (LEDs) */
    0x19U,
    0x01U, /*   Usage Minimum (Num Lock) */
    0x29U,
    0x05U, /*   Usage Maximum (Kana) */
    0x95U,
    0x05U, /*   Report Count (5) */
    0x75U,
    0x01U, /*   Report Size (1) */
    0x91U,
    0x02U, /*   Output (Data, Var, Abs) */
    0x95U,
    0x01U, /*   Report Count (1) */
    0x75U,
    0x03U, /*   Report Size (3) */
    0x91U,
    0x01U, /*   Output (Constant) */
    /* NKRO Key Bitmap (216 keys = 27 bytes, Usage 0x00..0xD7) */
    0x05U,
    0x07U, /*   Usage Page (Keyboard/Keypad) */
    0x19U,
    0x00U, /*   Usage Minimum (0x00) */
    0x29U,
    0xD7U, /*   Usage Maximum (0xD7) */
    0x15U,
    0x00U, /*   Logical Minimum (0) */
    0x25U,
    0x01U, /*   Logical Maximum (1) */
    0x75U,
    0x01U, /*   Report Size (1) */
    0x95U,
    0xD8U, /*   Report Count (216) */
    0x81U,
    0x02U, /*   Input (Data, Var, Abs) */
    0xC0U, /* End Collection */
};

/*
 * 3. IF2 Wootility Configuration Channel HID Report Descriptor
 *    Usage Page 0xFF55, Report IDs 1..6 (32, 62, 254, 510, 1022, 2046 B) + 7B Feature Report ID 1
 */
static const uint8_t g_report_desc_channel[] = {
    0x06U,
    0x55U,
    0xFFU, /* Usage Page (Vendor 0xFF55) */
    0x09U,
    0x01U, /* Usage (0x01) */
    0xA1U,
    0x01U, /* Collection (Application) */
    /* Report ID 1: 32B IN / 32B OUT / 7B FEATURE */
    0x85U,
    0x01U, /*   Report ID (1) */
    0x09U,
    0x0CU, /*   Usage (0x0C) */
    0x15U,
    0x00U, /*   Logical Minimum (0) */
    0x26U,
    0xFFU,
    0x00U, /*   Logical Maximum (255) */
    0x75U,
    0x08U, /*   Report Size (8) */
    0x95U,
    0x20U, /*   Report Count (32) */
    0x81U,
    0x02U, /*   Input (Data, Var, Abs) */
    0x09U,
    0x0EU, /*   Usage (0x0E) */
    0x91U,
    0x02U, /*   Output (Data, Var, Abs) */
    0x09U,
    0x10U, /*   Usage (0x10) */
    0x95U,
    0x07U, /*   Report Count (7) */
    0xB1U,
    0x02U, /*   Feature (Data, Var, Abs) */
    /* Report ID 2: 62B IN / OUT */
    0x85U,
    0x02U,
    0x09U,
    0x16U,
    0x95U,
    0x3EU,
    0x81U,
    0x02U,
    0x09U,
    0x18U,
    0x91U,
    0x02U,
    /* Report ID 3: 254B IN / OUT */
    0x85U,
    0x03U,
    0x09U,
    0x20U,
    0x95U,
    0xFEU,
    0x81U,
    0x02U,
    0x09U,
    0x22U,
    0x91U,
    0x02U,
    /* Report ID 4: 510B IN / OUT */
    0x85U,
    0x04U,
    0x09U,
    0x2AU,
    0x96U,
    0xFEU,
    0x01U,
    0x81U,
    0x02U,
    0x09U,
    0x2CU,
    0x91U,
    0x02U,
    /* Report ID 5: 1022B IN / OUT */
    0x85U,
    0x05U,
    0x09U,
    0x34U,
    0x96U,
    0xFEU,
    0x03U,
    0x81U,
    0x02U,
    0x09U,
    0x36U,
    0x91U,
    0x02U,
    /* Report ID 6: 2046B IN / OUT */
    0x85U,
    0x06U,
    0x09U,
    0x3EU,
    0x96U,
    0xFEU,
    0x07U,
    0x81U,
    0x02U,
    0x09U,
    0x40U,
    0x91U,
    0x02U,
    0xC0U, /* End Collection */
};

/* 4. IF3 複合控制介面 HID Report Descriptor（ID 1: Consumer, ID 2: Mouse 5Btns, ID 3: System） */
static const uint8_t g_report_desc_controls[] = {
    /* Report ID 1: Consumer Control (3 bytes) */
    0x05U,
    0x0CU, /* Usage Page (Consumer) */
    0x09U,
    0x01U, /* Usage (Consumer Control) */
    0xA1U,
    0x01U, /* Collection (Application) */
    0x85U,
    0x01U, /*   Report ID (1) */
    0x15U,
    0x00U, /*   Logical Minimum (0) */
    0x26U,
    0xA2U,
    0x02U, /*   Logical Maximum (0x02A2) */
    0x19U,
    0x00U, /*   Usage Minimum (0) */
    0x2AU,
    0xA2U,
    0x02U, /*   Usage Maximum (0x02A2) */
    0x75U,
    0x10U, /*   Report Size (16) */
    0x95U,
    0x01U, /*   Report Count (1) */
    0x81U,
    0x00U, /*   Input (Data, Array) */
    0xC0U, /* End Collection */

    /* Report ID 2: Mouse 5 Buttons (4 bytes: ID, buttons, dx, dy) */
    0x05U,
    0x01U, /* Usage Page (Generic Desktop) */
    0x09U,
    0x02U, /* Usage (Mouse) */
    0xA1U,
    0x01U, /* Collection (Application) */
    0x09U,
    0x01U, /*   Usage (Pointer) */
    0xA1U,
    0x00U, /*   Collection (Physical) */
    0x85U,
    0x02U, /*     Report ID (2) */
    0x05U,
    0x09U, /*     Usage Page (Button) */
    0x19U,
    0x01U, /*     Usage Minimum (1) */
    0x29U,
    0x05U, /*     Usage Maximum (5) */
    0x15U,
    0x00U, /*     Logical Minimum (0) */
    0x25U,
    0x01U, /*     Logical Maximum (1) */
    0x95U,
    0x05U, /*     Report Count (5) */
    0x75U,
    0x01U, /*     Report Size (1) */
    0x81U,
    0x02U, /*     Input (Data, Var, Abs) */
    0x95U,
    0x01U, /*     Report Count (1) */
    0x75U,
    0x03U, /*     Report Size (3) */
    0x81U,
    0x01U, /*     Input (Const) */
    0x05U,
    0x01U, /*     Usage Page (Generic Desktop) */
    0x09U,
    0x30U, /*     Usage (X) */
    0x09U,
    0x31U, /*     Usage (Y) */
    0x15U,
    0x81U, /*     Logical Minimum (-127) */
    0x25U,
    0x7FU, /*     Logical Maximum (127) */
    0x75U,
    0x08U, /*     Report Size (8) */
    0x95U,
    0x02U, /*     Report Count (2) */
    0x81U,
    0x06U, /*     Input (Data, Var, Rel) */
    0xC0U, /*   End Collection */
    0xC0U, /* End Collection */

    /* Report ID 3: System Control Power / Sleep / Wake (2 bytes) */
    0x05U,
    0x01U, /* Usage Page (Generic Desktop) */
    0x09U,
    0x80U, /* Usage (System Control) */
    0xA1U,
    0x01U, /* Collection (Application) */
    0x85U,
    0x03U, /*   Report ID (3) */
    0x15U,
    0x00U, /*   Logical Minimum (0) */
    0x25U,
    0x01U, /*   Logical Maximum (1) */
    0x75U,
    0x01U, /*   Report Size (1) */
    0x95U,
    0x03U, /*   Report Count (3) */
    0x09U,
    0x81U, /*   Usage (System Power Down) */
    0x09U,
    0x82U, /*   Usage (System Sleep) */
    0x09U,
    0x83U, /*   Usage (System Wake Up) */
    0x81U,
    0x02U, /*   Input (Data, Var, Abs) */
    0x95U,
    0x05U, /*   Report Count (5) */
    0x81U,
    0x01U, /*   Input (Const) */
    0xC0U, /* End Collection */
};

/* 5. IF4 Wooting Analog SDK Key States HID Report Descriptor（Usage Page 0xFF53，64B IN） */
static const uint8_t g_report_desc_analog[] = {
    0x06U, 0x53U, 0xFFU, /* Usage Page (Vendor 0xFF53) */
    0x09U, 0x01U,        /* Usage (0x01) */
    0xA1U, 0x01U,        /* Collection (Application) */
    0x09U, 0x02U,        /*   Usage (0x02) */
    0x15U, 0x00U,        /*   Logical Minimum (0) */
    0x26U, 0xFFU, 0x00U, /*   Logical Maximum (255) */
    0x75U, 0x08U,        /*   Report Size (8) */
    0x95U, 0x40U,        /*   Report Count (64) */
    0x81U, 0x02U,        /*   Input (Data, Var, Abs) */
    0xC0U,               /* End Collection */
};

/* 1b. IF0 No-Gamepad Vendor Placeholder HID Report Descriptor（Usage Page 0xFF00，不向 OS 註冊手把） */
static const uint8_t g_report_desc_no_gamepad[] = {
    0x06U, 0x00U, 0xFFU, /* Usage Page (Vendor 0xFF00) */
    0x09U, 0x01U,        /* Usage (0x01) */
    0xA1U, 0x01U,        /* Collection (Application) */
    0x09U, 0x02U,        /*   Usage (0x02) */
    0x15U, 0x00U,        /*   Logical Minimum (0) */
    0x26U, 0xFFU, 0x00U, /*   Logical Maximum (255) */
    0x75U, 0x08U,        /*   Report Size (8) */
    0x95U, 0x0CU,        /*   Report Count (12) */
    0x81U, 0x02U,        /*   Input (Data, Var, Abs) */
    0xC0U,               /* End Collection */
};

/* 標準 USB Device Descriptor（18 bytes，idProduct 可依 gamepad_mode 動態切換） */
static uint8_t g_device_desc[18] = {
    18U,   /* bLength */
    0x01U, /* bDescriptorType: DEVICE */
    0x00U,
    0x02U,                                        /* bcdUSB: 2.00 */
    0x00U,                                        /* bDeviceClass (defined per interface) */
    0x00U,                                        /* bDeviceSubClass */
    0x00U,                                        /* bDeviceProtocol */
    64U,                                          /* bMaxPacketSize0 */
    (uint8_t)(CFW_USB_VID & 0xFFU),               /* idVendor LSB */
    (uint8_t)((CFW_USB_VID >> 8) & 0xFFU),        /* idVendor MSB */
    (uint8_t)(CFW_USB_PID & 0xFFU),               /* idProduct LSB */
    (uint8_t)((CFW_USB_PID >> 8) & 0xFFU),        /* idProduct MSB */
    (uint8_t)(CFW_USB_BCD_DEVICE & 0xFFU),        /* bcdDevice LSB */
    (uint8_t)((CFW_USB_BCD_DEVICE >> 8) & 0xFFU), /* bcdDevice MSB */
    1U,                                           /* iManufacturer */
    2U,                                           /* iProduct */
    3U,                                           /* iSerialNumber */
    1U,                                           /* bNumConfigurations */
};

/*
 * 5 介面複合 Configuration Descriptor 總長度：
 *   9 (Config)
 * + 25 (IF0: 9+9+7)
 * + 25 (IF1: 9+9+7)
 * + 32 (IF2: 9+9+7+7)
 * + 25 (IF3: 9+9+7)
 * + 25 (IF4: 9+9+7)
 * = 141 bytes
 */
#define RDESC_LEN_LO(arr) ((uint8_t)(sizeof(arr) & 0xFFU))
#define RDESC_LEN_HI(arr) ((uint8_t)((sizeof(arr) >> 8) & 0xFFU))

static uint8_t g_config_desc[CFW_USB_CONFIG_DESC_LEN] = {
    /* Configuration Descriptor (9 bytes) */
    9U,
    0x02U,
    (uint8_t)(CFW_USB_CONFIG_DESC_LEN & 0xFFU),
    (uint8_t)((CFW_USB_CONFIG_DESC_LEN >> 8) & 0xFFU),
    CFW_USB_INTERFACE_COUNT,
    1U,    /* bConfigurationValue */
    0U,    /* iConfiguration */
    0xA0U, /* bmAttributes: Bus Powered + Remote Wakeup */
    200U,  /* bMaxPower: 400 mA */

    /* ---- Interface 0: Placeholder (offset 9) ---- */
    9U,
    0x04U,
    CFW_USB_IF_PLACEHOLDER,
    0U,
    1U,
    0x03U,
    0x00U,
    0x00U,
    0U,
    9U,
    0x21U,
    0x11U,
    0x01U,
    0U,
    1U,
    0x22U,
    RDESC_LEN_LO(g_report_desc_placeholder),
    RDESC_LEN_HI(g_report_desc_placeholder),
    7U,
    0x05U,
    CFW_USB_EP_PLACEHOLDER_IN,
    0x03U,
    16U,
    0U,
    1U,

    /* ---- Interface 1: Keyboard NKRO/Boot (offset 34) ---- */
    9U,
    0x04U,
    CFW_USB_IF_KEYBOARD,
    0U,
    1U,
    0x03U,
    0x01U,
    0x01U,
    0U,
    9U,
    0x21U,
    0x11U,
    0x01U,
    0U,
    1U,
    0x22U,
    RDESC_LEN_LO(g_report_desc_keyboard),
    RDESC_LEN_HI(g_report_desc_keyboard),
    7U,
    0x05U,
    CFW_USB_EP_KEYBOARD_IN,
    0x03U,
    28U,
    0U,
    1U,

    /* ---- Interface 2: Wootility Config Channel (offset 59) ---- */
    9U,
    0x04U,
    CFW_USB_IF_CHANNEL,
    0U,
    2U,
    0x03U,
    0x00U,
    0x00U,
    0U,
    9U,
    0x21U,
    0x11U,
    0x01U,
    0U,
    1U,
    0x22U,
    RDESC_LEN_LO(g_report_desc_channel),
    RDESC_LEN_HI(g_report_desc_channel),
    7U,
    0x05U,
    CFW_USB_EP_CHANNEL_OUT,
    0x03U,
    64U,
    0U,
    1U,
    7U,
    0x05U,
    CFW_USB_EP_CHANNEL_IN,
    0x03U,
    64U,
    0U,
    1U,

    /* ---- Interface 3: Controls (offset 91) ---- */
    9U,
    0x04U,
    CFW_USB_IF_CONTROLS,
    0U,
    1U,
    0x03U,
    0x00U,
    0x00U,
    0U,
    9U,
    0x21U,
    0x11U,
    0x01U,
    0U,
    1U,
    0x22U,
    RDESC_LEN_LO(g_report_desc_controls),
    RDESC_LEN_HI(g_report_desc_controls),
    7U,
    0x05U,
    CFW_USB_EP_CONTROLS_IN,
    0x03U,
    8U,
    0U,
    4U,

    /* ---- Interface 4: Analog Key States (offset 116) ---- */
    9U,
    0x04U,
    CFW_USB_IF_ANALOG,
    0U,
    1U,
    0x03U,
    0x00U,
    0x00U,
    0U,
    9U,
    0x21U,
    0x11U,
    0x01U,
    0U,
    1U,
    0x22U,
    RDESC_LEN_LO(g_report_desc_analog),
    RDESC_LEN_HI(g_report_desc_analog),
    7U,
    0x05U,
    CFW_USB_EP_ANALOG_IN,
    0x03U,
    64U,
    0U,
    1U,
};

uint8_t cfw_usb_polling_to_hs_binterval(uint16_t polling_rate_hz) {
    /* USB 2.0 High-Speed Interrupt Endpoint 週期 = 2^(bInterval - 1) * 125 us */
    if (polling_rate_hz >= 8000U) {
        return 1U; /* 125 us = 8000 Hz */
    }
    if (polling_rate_hz >= 4000U) {
        return 2U; /* 250 us = 4000 Hz */
    }
    if (polling_rate_hz >= 2000U) {
        return 3U; /* 500 us = 2000 Hz */
    }
    return 4U; /* 1000 us = 1000 Hz */
}

uint16_t cfw_usb_pid_for_gamepad_mode(uint8_t gamepad_mode) {
    uint16_t base = (uint16_t)(CFW_USB_PID & 0xFFF0U);
    if (gamepad_mode == 0U) {
        return (uint16_t)(base | 0x0002U); /* NoGamepad */
    }
    if (gamepad_mode == 1U) {
        return base; /* Xbox / XInput */
    }
    return (uint16_t)(base | 0x0001U); /* Classic HID Gamepad */
}

const uint8_t *cfw_usb_get_device_desc_for_mode(uint8_t gamepad_mode, size_t *out_len) {
    uint16_t pid = cfw_usb_pid_for_gamepad_mode(gamepad_mode);
    g_device_desc[10] = (uint8_t)(pid & 0xFFU);
    g_device_desc[11] = (uint8_t)((pid >> 8) & 0xFFU);
    if (out_len != NULL) {
        *out_len = sizeof(g_device_desc);
    }
    return g_device_desc;
}

const uint8_t *cfw_usb_get_device_desc(size_t *out_len) {
    g_device_desc[10] = (uint8_t)(CFW_USB_PID & 0xFFU);
    g_device_desc[11] = (uint8_t)((CFW_USB_PID >> 8) & 0xFFU);
    if (out_len != NULL) {
        *out_len = sizeof(g_device_desc);
    }
    return g_device_desc;
}

const uint8_t *cfw_usb_get_config_desc_ex(uint16_t polling_rate_hz, uint8_t gamepad_mode,
                                          size_t *out_len) {
    uint8_t binterval = cfw_usb_polling_to_hs_binterval(polling_rate_hz);
    /* IF0 HID Report Descriptor 長度位於 offset 18 + 7 = 25..26 */
    size_t if0_rdesc_len = (gamepad_mode == 0U) ? sizeof(g_report_desc_no_gamepad)
                                                : sizeof(g_report_desc_placeholder);
    g_config_desc[25] = (uint8_t)(if0_rdesc_len & 0xFFU);
    g_config_desc[26] = (uint8_t)((if0_rdesc_len >> 8) & 0xFFU);
    /* IF0 Endpoint bInterval 位於 offset 9 + 9 + 9 + 6 = 33 */
    g_config_desc[33] = (gamepad_mode == 0U) ? 8U : binterval;
    /* IF1 Keyboard Endpoint bInterval 位於 offset 34 + 9 + 9 + 6 = 58 */
    g_config_desc[58] = binterval;
    if (out_len != NULL) {
        *out_len = sizeof(g_config_desc);
    }
    return g_config_desc;
}

const uint8_t *cfw_usb_get_config_desc_for_rate(uint16_t polling_rate_hz, size_t *out_len) {
    return cfw_usb_get_config_desc_ex(polling_rate_hz, 2U, out_len);
}

const uint8_t *cfw_usb_get_config_desc(size_t *out_len) {
    return cfw_usb_get_config_desc_for_rate(CFW_USB_POLLING_RATE_HZ, out_len);
}

const uint8_t *cfw_usb_get_hid_report_desc_for_mode(uint8_t iface_num, uint8_t gamepad_mode,
                                                    size_t *out_len) {
    switch (iface_num) {
    case CFW_USB_IF_PLACEHOLDER:
        if (gamepad_mode == 0U) {
            if (out_len != NULL) {
                *out_len = sizeof(g_report_desc_no_gamepad);
            }
            return g_report_desc_no_gamepad;
        }
        if (out_len != NULL) {
            *out_len = sizeof(g_report_desc_placeholder);
        }
        return g_report_desc_placeholder;
    case CFW_USB_IF_KEYBOARD:
        if (out_len != NULL) {
            *out_len = sizeof(g_report_desc_keyboard);
        }
        return g_report_desc_keyboard;
    case CFW_USB_IF_CHANNEL:
        if (out_len != NULL) {
            *out_len = sizeof(g_report_desc_channel);
        }
        return g_report_desc_channel;
    case CFW_USB_IF_CONTROLS:
        if (out_len != NULL) {
            *out_len = sizeof(g_report_desc_controls);
        }
        return g_report_desc_controls;
    case CFW_USB_IF_ANALOG:
        if (out_len != NULL) {
            *out_len = sizeof(g_report_desc_analog);
        }
        return g_report_desc_analog;
    default:
        if (out_len != NULL) {
            *out_len = 0U;
        }
        return NULL;
    }
}

const uint8_t *cfw_usb_get_hid_report_desc(uint8_t iface_num, size_t *out_len) {
    return cfw_usb_get_hid_report_desc_for_mode(iface_num, 2U, out_len);
}

const uint8_t *cfw_usb_get_hid_class_desc(uint8_t iface_num, size_t *out_len) {
    static const uint16_t k_hid_offsets[CFW_USB_INTERFACE_COUNT] = {
        18U,  /* IF0: 9 + 9 */
        43U,  /* IF1: 34 + 9 */
        68U,  /* IF2: 59 + 9 */
        100U, /* IF3: 91 + 9 */
        125U, /* IF4: 116 + 9 */
    };
    if (iface_num >= CFW_USB_INTERFACE_COUNT) {
        if (out_len != NULL) {
            *out_len = 0U;
        }
        return NULL;
    }
    if (out_len != NULL) {
        *out_len = 9U;
    }
    return &g_config_desc[k_hid_offsets[iface_num]];
}
