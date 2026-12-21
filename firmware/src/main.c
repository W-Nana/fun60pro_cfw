/*
 * MonsGeek FUN60 Pro 自定義開源韌體主程式（支援 Wootility 設定與內建安全回退保護）
 */

#include "bsp/bsp.h"
#include "cfw/board_config.h"
#include "cfw/board_tables.h"
#include "cfw/hall.h"
#include "cfw/keymap.h"
#include "cfw/rgb.h"
#include "cfw/storage.h"
#include "cfw/wootility.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/*
 * 安全自動回退超時（毫秒）：
 *   - Bring-up 測試版可透過編譯旗標 -DCFW_AUTO_FALLBACK_TIMEOUT_MS=15000 啟用：
 *     若開機後超過指定時間仍未完成 USB Configured，將自動寫入 Boot Mailbox 退回 3151:502A。
 *   - 正式版預設 0（停用自動逾時，但仍永久保留開機按住 Esc 鍵與 Wootility cmd=2 回退）。
 */
#ifndef CFW_AUTO_FALLBACK_TIMEOUT_MS
#define CFW_AUTO_FALLBACK_TIMEOUT_MS 0UL
#endif

#define CFW_RGB_FRAME_INTERVAL_MS (1000UL / CFW_RGB_TARGET_FPS)
#define CFW_ANALOG_INTERVAL_MS 2UL
#define CFW_SAVE_DEBOUNCE_MS 1500UL

static cfw_config_blob_t g_config;
static cfw_hall_calibration_t g_cal[CFW_MATRIX_KEY_COUNT];
static cfw_hall_key_state_t g_hall_state[CFW_MATRIX_KEY_COUNT];
static cfw_keymap_runtime_t g_keymap_rt;
static cfw_rgb_state_t g_rgb_state;
static cfw_woot_ctx_t g_woot_ctx;

static uint16_t g_raw_adc[CFW_MATRIX_SITES];
static bool g_pressed[CFW_MATRIX_KEY_COUNT];
static uint8_t g_boot_report[CFW_HID_BOOT_REPORT_SIZE];
static uint8_t g_nkro_report[CFW_HID_NKRO_REPORT_SIZE];
static uint8_t g_prev_nkro_report[CFW_HID_NKRO_REPORT_SIZE];
static uint8_t g_analog_report[CFW_WOOT_ANALOG_REPORT_SIZE];
static uint8_t g_ws2812_buf[CFW_WS2812_FRAME_BYTES];

static bool check_boot_escape_fallback(void) {
    /*
     * 開機掃描數次比較 Esc 鍵與其他未按鍵基準差異：
     * 若開機當下 Esc ADC 讀值明顯低於其他按鍵平均（壓下狀態），直接安全退回 Bootloader。
     */
    bsp_keyscan_scan(g_raw_adc);
    uint32_t sum = 0UL;
    uint32_t count = 0UL;
    for (uint32_t k = 1U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        uint8_t site = CFW_BOARD_KEY_TO_SITE[k];
        if (site < CFW_MATRIX_SITES) {
            sum += g_raw_adc[site];
            count++;
        }
    }
    if (count == 0UL) {
        return false;
    }
    uint32_t avg = sum / count;
    uint16_t esc_val = g_raw_adc[CFW_MATRIX_FALLBACK_KEY_SITE];
#if CFW_HALL_PRESS_DECREASES
    return (avg > 500UL) && ((uint32_t)esc_val + 450UL < avg);
#else
    return ((uint32_t)esc_val > avg + 450UL);
#endif
}

int main(void) {
    /* 1. 時脈 216 MHz、1 kHz SysTick 與類比鍵盤掃描初始化 */
    bsp_system_init();
    bsp_keyscan_init();

    /* 2. 硬體緊急回退鍵檢查（開機按住 Esc 直接進入原廠 3151:502A Bootloader） */
    if (check_boot_escape_fallback()) {
        bsp_enter_ry_bootloader();
    }

    /* 3. 載入 Flash 持久化設定檔（空白或損毀時自動載入安全預設） */
    (void)cfw_storage_load(bsp_flash_ops(), CFW_MEM_CONFIG_SECTOR_ADDR, &g_config);

    /* 4. 初始化磁軸狀態、校準、鍵位執行期、RGB 與 Wootility 協定 */
    for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        cfw_hall_state_init(&g_hall_state[k]);
        cfw_hall_cal_init(&g_cal[k], CFW_HALL_PRESS_DECREASES != 0U);
    }
    cfw_keymap_runtime_init(&g_keymap_rt);
    cfw_rgb_state_init(&g_rgb_state);
    cfw_woot_init(&g_woot_ctx, CFW_USB_VID, CFW_USB_PID, &g_config, &g_keymap_rt, &g_rgb_state);

    uint8_t uid[12];
    bsp_read_mcu_uid(uid);
    cfw_woot_set_mcu_uid(&g_woot_ctx, uid);

    /* 5. 初始化 WS2812 RGB 與 USB OTGHS（Wooting 60HE+ 5 介面複合裝置） */
    bsp_rgb_init();
    bsp_usb_init(&g_woot_ctx);

    uint32_t last_rgb_ms = 0UL;
    uint32_t last_analog_ms = 0UL;
    uint32_t dirty_since_ms = 0UL;
    bool ever_configured = false;

    for (;;) {
        uint32_t now_ms = bsp_millis();

        /* 軟體請求安全退回原廠 Bootloader（例如 Wootility EnterUpdateMode 指令） */
        if (g_woot_ctx.enter_bootloader_requested) {
            bsp_usb_poll_channel();
            bsp_delay_ms(20UL);
            bsp_enter_ry_bootloader();
        }

        if (bsp_usb_is_configured()) {
            ever_configured = true;
        }
        (void)ever_configured;
#if CFW_AUTO_FALLBACK_TIMEOUT_MS > 0UL
        if (!ever_configured && now_ms >= CFW_AUTO_FALLBACK_TIMEOUT_MS) {
            bsp_enter_ry_bootloader();
        }
#endif

        /* 掃描 84 掃描點 ADC 並更新 61 鍵磁軸觸發與 Rapid Trigger 狀態 */
        bsp_keyscan_scan(g_raw_adc);
        uint8_t active_prof_idx =
            (g_config.active_profile < CFW_MAX_PROFILES) ? g_config.active_profile : 0U;
        const cfw_user_profile_t *active_prof = &g_config.profiles[active_prof_idx];

        for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
            uint8_t site = CFW_BOARD_KEY_TO_SITE[k];
            uint16_t raw = (site < CFW_MATRIX_SITES) ? g_raw_adc[site] : 0U;
            g_pressed[k] =
                cfw_hall_process_sample(&g_hall_state[k], &g_cal[k], raw, &active_prof->hall[k],
                                        CFW_HALL_ASSUMED_SPAN, CFW_HALL_NOISE_BAND);
        }

        /* 建構 6KRO/NKRO 報表，僅在報表變更時送出以降低匯流排負載 */
        cfw_keymap_build_reports(&g_keymap_rt, &active_prof->keymap, g_pressed, now_ms,
                                 g_boot_report, g_nkro_report);
        if (memcmp(g_nkro_report, g_prev_nkro_report, sizeof(g_nkro_report)) != 0) {
            if (bsp_usb_send_keyboard(g_nkro_report, sizeof(g_nkro_report))) {
                memcpy(g_prev_nkro_report, g_nkro_report, sizeof(g_nkro_report));
            }
        }

        /* 處理 Wootility 設定通道回應 */
        bsp_usb_poll_channel();

        /* 週期性送出 Wooting Analog SDK 類比深度報表 */
        if ((now_ms - last_analog_ms) >= CFW_ANALOG_INTERVAL_MS) {
            last_analog_ms = now_ms;
            size_t used = cfw_woot_build_analog_report(g_hall_state, g_analog_report);
            if (used > 0U) {
                (void)bsp_usb_send_analog(g_analog_report);
            }
        }

        /* 60 Hz 渲染 RGB 燈效並透過 SPI2 + DMA1 輸出 WS2812 */
        if ((now_ms - last_rgb_ms) >= CFW_RGB_FRAME_INTERVAL_MS && !bsp_rgb_is_busy()) {
            last_rgb_ms = now_ms;
            cfw_rgb_render(&g_rgb_state, &active_prof->rgb, g_pressed, now_ms);
            cfw_rgb_encode_ws2812(g_rgb_state.frame_keys, g_ws2812_buf);
            bsp_rgb_send_frame(g_ws2812_buf);
        }

        /* 設定檔落盤（即時存檔請求或去彈跳 1.5 秒後寫入 Flash） */
        if (g_woot_ctx.config_dirty && dirty_since_ms == 0UL) {
            dirty_since_ms = now_ms;
        }
        if (g_woot_ctx.save_requested ||
            (g_woot_ctx.config_dirty && (now_ms - dirty_since_ms) >= CFW_SAVE_DEBOUNCE_MS)) {
            g_woot_ctx.save_requested = false;
            g_woot_ctx.config_dirty = false;
            dirty_since_ms = 0UL;
            (void)cfw_storage_save(bsp_flash_ops(), CFW_MEM_CONFIG_SECTOR_ADDR, &g_config);
        }
    }
}
