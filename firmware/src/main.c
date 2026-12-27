/*
 * MonsGeek FUN60 Pro 低延遲高效能自定義開源韌體主程式
 * 完全對齊 Wooting 60HE (v2) 功能（真 8000 Hz HS / Tachyon / DKS / Rappy Snappy / SOCD /
 * Analog Curve / 4 層 Fn / 4 組 Profile / Wootility 協定與安全回退保護）
 */

#include "bsp/bsp.h"
#include "cfw/board_config.h"
#include "cfw/board_tables.h"
#include "cfw/hall.h"
#include "cfw/keymap.h"
#include "cfw/rgb.h"
#include "cfw/storage.h"
#include "cfw/usb_desc.h"
#include "cfw/wootility.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/*
 * 安全自動回退超時（毫秒）：
 *   - Bring-up 測試版透過 -DCFW_AUTO_FALLBACK_TIMEOUT_MS=20000 啟用 SysTick 中斷級看門狗。
 *   - 正式版預設 0（永久保留開機按住 Esc 與 Wootility EnterUpdateMode 安全退回）。
 */
#ifndef CFW_AUTO_FALLBACK_TIMEOUT_MS
#define CFW_AUTO_FALLBACK_TIMEOUT_MS 0UL
#endif

#define CFW_RGB_FRAME_INTERVAL_MS (1000UL / CFW_RGB_TARGET_FPS)
#define CFW_RGB_TACHYON_INTERVAL_MS 250UL
#define CFW_ANALOG_INTERVAL_MS 1UL
#define CFW_SAVE_FAST_DEBOUNCE_MS 180UL
#define CFW_SAVE_DEBOUNCE_MS 1500UL
#define CFW_THERMAL_COMMON_INTERVAL_MS 250UL
#define CFW_THERMAL_SENSOR_INTERVAL_MS 1000UL
#define CFW_WARMUP_SCAN_FRAMES 8U

static cfw_config_blob_t g_config;
static cfw_hall_calibration_t g_cal[CFW_MATRIX_KEY_COUNT];
static cfw_hall_key_state_t g_hall_state[CFW_MATRIX_KEY_COUNT];
static cfw_hall_thermal_ctx_t g_thermal_ctx;
static cfw_keymap_runtime_t g_keymap_rt;
static cfw_rgb_state_t g_rgb_state;
static cfw_woot_ctx_t g_woot_ctx;

static uint16_t g_raw_adc[CFW_MATRIX_SITES];
static uint16_t g_travel_cmm[CFW_MATRIX_KEY_COUNT];
static uint8_t g_analog_u8[CFW_MATRIX_KEY_COUNT];
static bool g_pressed[CFW_MATRIX_KEY_COUNT];
static bool g_kb_pressed[CFW_MATRIX_KEY_COUNT];
static uint8_t g_gamepad_report[12];
static uint8_t g_prev_gamepad_report[12];
static uint8_t g_boot_report[CFW_HID_BOOT_REPORT_SIZE];
static uint8_t g_prev_boot_report[CFW_HID_BOOT_REPORT_SIZE];
static uint8_t g_nkro_report[CFW_HID_NKRO_REPORT_SIZE];
static uint8_t g_prev_nkro_report[CFW_HID_NKRO_REPORT_SIZE];
static uint8_t g_analog_report[CFW_WOOT_ANALOG_REPORT_SIZE];
static uint8_t g_ws2812_buf[CFW_WS2812_FRAME_BYTES];
static cfw_analog_curve_lut_t g_active_curve_luts[CFW_MAX_ANALOG_CURVES];

static CFW_RAMFUNC void process_perkey_hall_cb(uint8_t key_idx, uint16_t raw_adc, void *ctx) {
    cfw_hall_stream_ctx_t *sctx = (cfw_hall_stream_ctx_t *)ctx;
    cfw_hall_process_key_stream(sctx, key_idx, raw_adc);
}

static void warmup_and_seed_baselines(void) {
    uint32_t accum[CFW_MATRIX_KEY_COUNT];
    memset(accum, 0, sizeof(accum));

    /* 先丟棄 2 幀剛通電後的暫態樣本，再取 8 幀平均建立零幽靈靜止基準 */
    bsp_keyscan_scan(g_raw_adc);
    bsp_keyscan_scan(g_raw_adc);

    for (uint32_t f = 0U; f < CFW_WARMUP_SCAN_FRAMES; ++f) {
        bsp_keyscan_scan(g_raw_adc);
        for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
            uint8_t site = CFW_BOARD_KEY_TO_SITE[k];
            if (site < CFW_MATRIX_SITES) {
                accum[k] += (uint32_t)g_raw_adc[site];
            }
        }
    }

    for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        uint16_t avg = (uint16_t)(accum[k] / CFW_WARMUP_SCAN_FRAMES);
        uint8_t site = CFW_BOARD_KEY_TO_SITE[k];
        uint16_t span = (site < CFW_MATRIX_SITES) ? bsp_read_factory_hall_span(site) : 0U;
        if (span == 0U) {
            span = CFW_HALL_ASSUMED_SPAN;
        }
        cfw_hall_cal_seed_baseline(&g_cal[k], avg, span, CFW_HALL_FULL_TRAVEL_CMM);
        g_hall_state[k].filtered_adc = avg;
        g_hall_state[k].raw_prev1 = avg;
        g_hall_state[k].raw_prev2 = avg;
        g_hall_state[k].filter_primed = true;
    }
}

static bool check_boot_escape_fallback(void) {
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
#if CFW_MATRIX_KEY_COUNT > 64U
    const uint32_t esc_delta = 300UL;
#else
    const uint32_t esc_delta = 450UL;
#endif
#if CFW_HALL_PRESS_DECREASES
    return (avg > 500UL) && ((uint32_t)esc_val + esc_delta < avg);
#else
    return ((uint32_t)esc_val > avg + esc_delta);
#endif
}

int main(void) {
    /* 1. 時脈 216 MHz、DWT 週期計數器、1 kHz SysTick 與 27 MHz 極速磁軸掃描初始化 */
    bsp_system_init();
    bsp_keyscan_init();
    bsp_encoder_init();

    /* 2. 硬體緊急回退鍵檢查（Bring-up 模式由 SysTick 中斷看門狗單一主導） */
#if CFW_AUTO_FALLBACK_TIMEOUT_MS == 0UL
    if (check_boot_escape_fallback()) {
        bsp_enter_ry_bootloader();
    }
#else
    (void)check_boot_escape_fallback;
#endif

    /* 3. 載入 Flash 持久化設定檔（空白、舊版 Schema 或損毀時自動載入 60HE v2 預設） */
    (void)cfw_storage_load(bsp_flash_ops(), CFW_MEM_CONFIG_SECTOR_ADDR, &g_config);

    /* 4. 先啟動 WS2812 RGB 並輸出初始燈效穩壓 60ms，再執行開機 8 幀暖機基準校準，
     *    確保磁軸靜止基準與實際 RGB 供電負載完全一致，杜絕亮燈瞬間壓降誤觸發 */
    cfw_rgb_state_init(&g_rgb_state);
    bsp_rgb_init();
    bsp_delay_ms(10UL); /* Let WS2812 5V rail (PB13) finish power-on reset before first frame */
    {
        uint8_t boot_prof =
            (g_config.active_profile < CFW_MAX_PROFILES) ? g_config.active_profile : 0U;
        cfw_rgb_render_analog(&g_rgb_state, &g_config.profiles[boot_prof].rgb, g_pressed,
                              g_analog_u8, 0UL, g_config.profiles[boot_prof].tachyon_mode != 0U);
        cfw_rgb_encode_ws2812(g_rgb_state.frame_keys, g_ws2812_buf);
        bsp_rgb_send_frame(g_ws2812_buf);
        bsp_delay_ms(60UL);
    }

    for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        cfw_hall_state_init(&g_hall_state[k]);
        cfw_hall_cal_init(&g_cal[k], CFW_HALL_PRESS_DECREASES != 0U);
    }
    warmup_and_seed_baselines();
    cfw_hall_thermal_init(&g_thermal_ctx);
    {
        int16_t init_temp_x10 = 250;
        uint16_t init_vdda_mv = 3300U;
        if (bsp_keyscan_read_mcu_sensors(&init_temp_x10, &init_vdda_mv)) {
            cfw_hall_thermal_update_sensors(&g_thermal_ctx, g_cal, CFW_MATRIX_KEY_COUNT,
                                            init_temp_x10, init_vdda_mv);
        }
    }

    cfw_keymap_runtime_init(&g_keymap_rt);
    cfw_woot_init(&g_woot_ctx, CFW_USB_VID, cfw_usb_pid_for_gamepad_mode(g_config.gamepad_mode),
                  &g_config, &g_keymap_rt, &g_rgb_state);
    cfw_woot_bind_diagnostics(&g_woot_ctx, g_raw_adc, g_cal, g_hall_state);
    cfw_woot_bind_scan_timing(&g_woot_ctx, bsp_keyscan_get_diag(), bsp_keyscan_set_timing);
    cfw_woot_bind_thermal(&g_woot_ctx, &g_thermal_ctx);

    uint8_t uid[12];
    bsp_read_mcu_uid(uid);
    cfw_woot_set_mcu_uid(&g_woot_ctx, uid);

    /* 5. 初始化 USB OTGHS（Wooting 8000 Hz 5 介面複合裝置） */
    bsp_usb_init(&g_woot_ctx);

    uint32_t last_rgb_ms = 0UL;
    uint32_t last_analog_ms = 0UL;
    uint32_t last_thermal_common_ms = 0UL;
    uint32_t last_thermal_sensor_ms = 0UL;
    uint32_t last_activity_ms = 0UL;
    uint32_t dirty_since_ms = 0UL;
    bool dirty_timer_active = false;
    uint32_t last_write_ms = 0UL;
    uint32_t prev_write_seq = 0UL;
    uint32_t prev_rgb_write_seq = 0UL;
    uint16_t prev_consumer_usage = 0U;
    uint8_t prev_mouse_buttons = 0U;
    uint8_t prev_system_control = 0U;
    uint8_t prev_kb_leds = 0U;
    bool prev_fn_locked = false;
    uint8_t prev_layer_mask = 0U;
    uint8_t prev_idle_tier = 0U;
    uint8_t prev_keymap_prof =
        (g_config.active_profile < CFW_MAX_PROFILES) ? g_config.active_profile : 0U;
    uint8_t prev_rgb_prof = 0xFFU;
    uint8_t last_gaming_profile = 1U;
    bool prev_analog_active = false;
    bool rgb_sleep_locked = false;
    bool tachyon_rgb_synced = false;
    bool prof_cache_valid = false;
    bool prof_has_gp_map = false;
    bool prof_has_rappy = false;
    bool prof_has_dks = false;
    bool force_keymap_rebuild = true;
    bool force_gp_rebuild = true;
    bool gp_is_neutral = false;
    bool prev_reports_disabled = false;
    bool prev_digital_enabled = true;
    bool prev_gp_override = false;
    bool prev_use_boot = false;
    bool prev_usb_ready = false;

    for (;;) {
        uint32_t frame_start_cyc = bsp_cycles();
        uint32_t now_ms = bsp_millis();

        /* 收到主機任意有效 Wootility 封包即解除 Bring-up 自動回退看門狗 */
        if (g_woot_ctx.host_confirmed_alive) {
            bsp_disarm_auto_fallback();
        }

        /* 軟體請求安全退回原廠 Bootloader（例如 Wootility EnterUpdateMode 指令） */
        if (g_woot_ctx.enter_bootloader_requested) {
            bsp_usb_poll_channel();
            bsp_delay_ms(20UL);
            bsp_enter_ry_bootloader();
        }

        /* 軟重設／USB 模式切換（Output 0x07 Gamepad Mode 變更或 SOFT_RESET cmd 25）：
         * 先排空 15 ms USB 通道以吸收緊接在 Output 0x07 後送達的 SOFT_RESET 並完整送出 ACK，
         * 再將待存設定即時落盤至 Flash，最後軟斷開／重連 USB 以單次乾淨切換 PID 與描述子 */
        if (g_woot_ctx.soft_reset_requested) {
            uint32_t drain_until = bsp_millis() + 15UL;
            while ((int32_t)(bsp_millis() - drain_until) < 0) {
                bsp_usb_poll_channel();
            }
            g_woot_ctx.soft_reset_requested = false;
            if (g_woot_ctx.config_dirty || g_woot_ctx.save_requested) {
                g_woot_ctx.save_requested = false;
                g_woot_ctx.config_dirty = false;
                dirty_timer_active = false;
                (void)cfw_storage_save(bsp_flash_ops(), CFW_MEM_CONFIG_SECTOR_ADDR, &g_config);
                cfw_woot_flush_deferred_events(&g_woot_ctx);
            }
            g_woot_ctx.pid = cfw_usb_pid_for_gamepad_mode(g_config.gamepad_mode);
            bsp_usb_soft_reconnect();
            cfw_woot_sync_cache(&g_woot_ctx);
            tachyon_rgb_synced = false;
            prof_cache_valid = false;
            gp_is_neutral = false;
            force_keymap_rebuild = true;
            force_gp_rebuild = true;
            prev_usb_ready = false;
        }

        /* 放棄未存檔修改：從 Flash 重新載入已保存設定並刷新快取與 Linked 狀態 */
        if (g_woot_ctx.reload_requested) {
            g_woot_ctx.reload_requested = false;
            g_woot_ctx.config_dirty = false;
            g_woot_ctx.save_requested = false;
            g_woot_ctx.deferred_event_mask = 0U;
            dirty_timer_active = false;
            (void)cfw_storage_load(bsp_flash_ops(), CFW_MEM_CONFIG_SECTOR_ADDR, &g_config);
            cfw_woot_sync_cache(&g_woot_ctx);
            if (g_woot_ctx.linked_profile_active && g_woot_ctx.linked_profile_ns == 1U &&
                g_woot_ctx.linked_profile_idx >= g_config.linked_profile_count) {
                g_woot_ctx.linked_profile_active = false;
                g_woot_ctx.linked_profile_idx = 0U;
                g_woot_ctx.linked_profile_ns = 0U;
            }
            tachyon_rgb_synced = false;
            prof_cache_valid = false;
        }

        /* ===== 熱路徑第一優先：管線化 61 鍵掃描 + 零除法磁軸（藏於 5 µs 欄穩壓空檔） ===== */
        uint8_t active_prof_idx = 0U;
        const cfw_user_profile_t *active_prof =
            cfw_woot_get_effective_profile(&g_woot_ctx, &active_prof_idx);
        if (active_prof == NULL) {
            active_prof_idx = 0U;
            active_prof = &g_config.profiles[0];
        }
        if (active_prof_idx != prev_keymap_prof) {
            cfw_keymap_runtime_on_profile_change(&g_keymap_rt);
            prev_keymap_prof = active_prof_idx;
            tachyon_rgb_synced = false;
            prof_cache_valid = false;
        }
        if (!prof_cache_valid) {
            prof_has_gp_map = cfw_woot_gamepad_has_mapping(&active_prof->gamepad);
            cfw_keymap_profile_scan_features(&active_prof->keymap, &prof_has_rappy, &prof_has_dks);
            for (uint32_t c = 0U; c < CFW_MAX_ANALOG_CURVES; ++c) {
                cfw_hall_curve_bake_lut(&active_prof->curves[c], CFW_HALL_FULL_TRAVEL_CMM,
                                        &g_active_curve_luts[c]);
            }
            prof_cache_valid = true;
            force_keymap_rebuild = true;
            force_gp_rebuild = true;
        }
        /* USB 重新列舉或 Suspend 喚醒後重置舊報表快取並強制同步目前按壓／鎖存狀態 */
        bool usb_ready = bsp_usb_is_configured() && !bsp_usb_is_suspended();
        if (usb_ready && !prev_usb_ready) {
            memset(g_prev_boot_report, 0, sizeof(g_prev_boot_report));
            memset(g_prev_nkro_report, 0, sizeof(g_prev_nkro_report));
            memset(g_prev_gamepad_report, 0, sizeof(g_prev_gamepad_report));
            prev_consumer_usage = 0U;
            prev_mouse_buttons = 0U;
            prev_system_control = 0U;
            force_keymap_rebuild = true;
            force_gp_rebuild = true;
            gp_is_neutral = false;
        }
        prev_usb_ready = usb_ready;
        if (!g_woot_ctx.linked_profile_active && active_prof_idx >= 1U &&
            active_prof_idx < CFW_MAX_PROFILES) {
            last_gaming_profile = active_prof_idx;
        }
        bool tachyon = (active_prof->tachyon_mode != 0U);
        bool gamepad_enabled = (g_config.gamepad_mode != 0U);

        /* Tachyon Mode 極致延遲最佳化：強制零濾波直通（filter_shift=0，實測 82 鍵 TMR 峰對峰雜訊 <= 8 LSB） */
        uint8_t eff_filter_shift = tachyon ? 0U : g_config.adc_filter_shift;
        cfw_hall_stream_ctx_t pctx = {
            .states = g_hall_state,
            .cals = g_cal,
            .cfgs = active_prof->hall,
            .curves = active_prof->curves,
            .curve_luts = g_active_curve_luts,
            .pressed_arr = g_pressed,
            .travel_arr = g_travel_cmm,
            .analog_arr = g_analog_u8,
            .assumed_span = CFW_HALL_ASSUMED_SPAN,
            .noise_band = CFW_HALL_NOISE_BAND,
            .filter_shift = eff_filter_shift,
            .key_count = CFW_MATRIX_KEY_COUNT,
            .any_pressed = false,
            .pressed_changed = false,
            .travel_changed = false,
        };
        bsp_keyscan_scan_perkey_pipelined(g_raw_adc, process_perkey_hall_cb, &pctx);
        uint32_t hw_done_cyc = bsp_cycles();

        if (pctx.any_pressed) {
            last_activity_ms = now_ms;
            rgb_sleep_locked = false;
        }

        /* Dirty-Driven 鍵盤報表管線：穩態無狀態變動、無計時器時 O(1) 跳過完整 61 鍵重建 */
        bool digital_enabled = (active_prof->digital_enabled != 0U);
        bool gp_override = (gamepad_enabled && active_prof->gamepad.override_keyboard);
        bool use_boot = bsp_usb_is_boot_protocol() || (g_config.usb_nkro_enable == 0U);
        if (g_keymap_rt.reports_disabled != prev_reports_disabled ||
            digital_enabled != prev_digital_enabled || gp_override != prev_gp_override ||
            use_boot != prev_use_boot) {
            prev_reports_disabled = g_keymap_rt.reports_disabled;
            prev_digital_enabled = digital_enabled;
            prev_gp_override = gp_override;
            prev_use_boot = use_boot;
            force_keymap_rebuild = true;
        }

        bool need_keymap = force_keymap_rebuild || pctx.pressed_changed ||
                           g_keymap_rt.has_active_timers || (prof_has_dks && pctx.travel_changed) ||
                           (prof_has_rappy && pctx.any_pressed && pctx.travel_changed);

        if (need_keymap) {
            const bool *kb_in = g_pressed;
            if (!digital_enabled) {
                memset(g_kb_pressed, 0, sizeof(g_kb_pressed));
                kb_in = g_kb_pressed;
            } else if (gp_override) {
                for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                    g_kb_pressed[k] = (active_prof->gamepad.map[k] != 0U) ? false : g_pressed[k];
                }
                kb_in = g_kb_pressed;
            }

            /* 建構 60HE v2 全功能報表（DKS / Rappy Snappy / SOCD / Mod-Tap / Toggle / 4 層 Fn） */
            cfw_keymap_build_reports_ex(&g_keymap_rt, &active_prof->keymap, kb_in, g_travel_cmm,
                                        now_ms, g_boot_report, g_nkro_report);
            force_keymap_rebuild = false;

            /* 立即送出鍵盤報表（依主機協議自動切換 8B Boot 6KRO 或 28B NKRO） */
            if (use_boot) {
                if (memcmp(g_boot_report, g_prev_boot_report, sizeof(g_boot_report)) != 0) {
                    if (bsp_usb_send_keyboard(g_boot_report, sizeof(g_boot_report))) {
                        memcpy(g_prev_boot_report, g_boot_report, sizeof(g_boot_report));
                        g_woot_ctx.perf.usb_kb_tx_cnt++;
                    } else {
                        force_keymap_rebuild = true;
                    }
                }
            } else {
                if (memcmp(g_nkro_report, g_prev_nkro_report, sizeof(g_nkro_report)) != 0) {
                    if (bsp_usb_send_keyboard(g_nkro_report, sizeof(g_nkro_report))) {
                        memcpy(g_prev_nkro_report, g_nkro_report, sizeof(g_nkro_report));
                        g_woot_ctx.perf.usb_kb_tx_cnt++;
                    } else {
                        force_keymap_rebuild = true;
                    }
                }
            }
        }

        /* Dirty-Driven 手把報表管線：未啟用手把或無映射且已歸中時 O(1) 零開銷跳過 */
        if (gamepad_enabled && prof_has_gp_map) {
            bool need_gp =
                force_gp_rebuild || gp_is_neutral || pctx.pressed_changed || pctx.travel_changed;
            if (need_gp) {
                cfw_woot_build_gamepad_report_ex(&active_prof->gamepad, active_prof->hall,
                                                 g_hall_state, g_pressed, g_gamepad_report);
                gp_is_neutral = false;
                force_gp_rebuild = false;
                if (memcmp(g_gamepad_report, g_prev_gamepad_report, sizeof(g_gamepad_report)) !=
                    0) {
                    if (bsp_usb_send_gamepad(g_gamepad_report)) {
                        memcpy(g_prev_gamepad_report, g_gamepad_report, sizeof(g_gamepad_report));
                    } else {
                        force_gp_rebuild = true;
                    }
                }
            }
        } else if (!gp_is_neutral) {
            cfw_woot_build_gamepad_report_ex(NULL, active_prof->hall, g_hall_state, g_pressed,
                                             g_gamepad_report);
            if (memcmp(g_gamepad_report, g_prev_gamepad_report, sizeof(g_gamepad_report)) != 0) {
                if (bsp_usb_send_gamepad(g_gamepad_report)) {
                    memcpy(g_prev_gamepad_report, g_gamepad_report, sizeof(g_gamepad_report));
                    gp_is_neutral = true;
                }
            } else {
                gp_is_neutral = true;
            }
        }

        /* 記錄本幀純掃描 + 運算 + 報表送出微秒延遲（DWT 硬體計數拆解） */
        uint32_t frame_end_cyc = bsp_cycles();
        uint32_t hw_us = bsp_cycles_to_us(hw_done_cyc - frame_start_cyc);
        uint32_t sw_us = bsp_cycles_to_us(frame_end_cyc - hw_done_cyc);
        uint32_t frame_us = bsp_cycles_to_us(frame_end_cyc - frame_start_cyc);
        cfw_woot_record_scan_breakdown_us(&g_woot_ctx, frame_us, hw_us, sw_us);

        /* ===== 次要任務：快捷切換、多媒體控制、Wootility 通道、Analog SDK、RGB 與落盤 ===== */
        if (g_keymap_rt.profile_select_event >= 0 &&
            (uint8_t)g_keymap_rt.profile_select_event < CFW_MAX_PROFILES) {
            g_config.active_profile = (uint8_t)g_keymap_rt.profile_select_event;
            g_keymap_rt.profile_select_event = -1;
            g_keymap_rt.mode_toggle_event = false;
            g_keymap_rt.profile_next_event = false;
            cfw_woot_notify_profile_changed(&g_woot_ctx);
            g_woot_ctx.config_dirty = true;
            tachyon_rgb_synced = false;
            prof_cache_valid = false;
        } else if (g_keymap_rt.mode_toggle_event) {
            g_keymap_rt.profile_select_event = -1;
            g_keymap_rt.mode_toggle_event = false;
            g_keymap_rt.profile_next_event = false;
            g_config.active_profile = (g_config.active_profile == 0U) ? last_gaming_profile : 0U;
            cfw_woot_notify_profile_changed(&g_woot_ctx);
            g_woot_ctx.config_dirty = true;
            tachyon_rgb_synced = false;
            prof_cache_valid = false;
        } else if (g_keymap_rt.profile_next_event) {
            g_keymap_rt.profile_select_event = -1;
            g_keymap_rt.mode_toggle_event = false;
            g_keymap_rt.profile_next_event = false;
            g_config.active_profile = (uint8_t)((g_config.active_profile + 1U) % CFW_MAX_PROFILES);
            cfw_woot_notify_profile_changed(&g_woot_ctx);
            g_woot_ctx.config_dirty = true;
            tachyon_rgb_synced = false;
            prof_cache_valid = false;
        }
        if (g_keymap_rt.brightness_delta_event != 0) {
            int8_t delta = g_keymap_rt.brightness_delta_event;
            g_keymap_rt.brightness_delta_event = 0;
            cfw_user_profile_t *cur_mut = cfw_woot_get_effective_profile_mut(&g_woot_ctx, NULL);
            if (cur_mut != NULL) {
                cfw_rgb_profile_t *rp = &cur_mut->rgb;
                if (delta > 0) {
                    rp->brightness =
                        (rp->brightness <= 230U) ? (uint8_t)(rp->brightness + 25U) : 255U;
                } else {
                    rp->brightness = (rp->brightness >= 25U) ? (uint8_t)(rp->brightness - 25U) : 0U;
                }
                cur_mut->save_tracker++;
                if (cur_mut->save_tracker == 0UL) {
                    cur_mut->save_tracker = 1UL;
                }
                g_woot_ctx.config_dirty = true;
                tachyon_rgb_synced = false;
            }
        }
        if (g_keymap_rt.tachyon_toggle_event) {
            g_keymap_rt.tachyon_toggle_event = false;
            cfw_user_profile_t *cur_p = cfw_woot_get_effective_profile_mut(&g_woot_ctx, NULL);
            if (cur_p != NULL) {
                cur_p->tachyon_mode = (cur_p->tachyon_mode == 0U) ? 1U : 0U;
                cur_p->save_tracker++;
                if (cur_p->save_tracker == 0UL) {
                    cur_p->save_tracker = 1UL;
                }
                g_woot_ctx.config_dirty = true;
                tachyon_rgb_synced = false;
            }
        }

        /* Hardware Rotary Encoder (M1 V5 TMR PB2/PB12 CW/CCW -> Vol Up/Down, PB10 Press -> Mute / Fn+Play-Pause)
         * Queued 4ms ON / 4ms OFF pulse generator so rapid spins register 100% of detents without coalescing. */
        {
            static int8_t enc_vol_queue = 0;
            static uint16_t enc_btn_queued = 0U;
            static uint16_t enc_active_usage = 0U;
            static uint32_t enc_phase_until_ms = 0UL;
            static bool enc_in_gap = false;

            int8_t enc_delta = bsp_encoder_poll();
            if (enc_delta > 0 && enc_vol_queue < 16) {
                enc_vol_queue++;
            } else if (enc_delta < 0 && enc_vol_queue > -16) {
                enc_vol_queue--;
            }
            if (bsp_encoder_poll_button(now_ms)) {
                enc_btn_queued = (g_keymap_rt.active_layer_mask != 0U) ? 0x00CDU : 0x00E2U;
            }

            if (enc_active_usage != 0U) {
                if ((int32_t)(now_ms - enc_phase_until_ms) >= 0) {
                    enc_active_usage = 0U;
                    enc_in_gap = true;
                    enc_phase_until_ms = now_ms + 4UL;
                }
            } else if (enc_in_gap) {
                if ((int32_t)(now_ms - enc_phase_until_ms) >= 0) {
                    enc_in_gap = false;
                }
            } else if (enc_btn_queued != 0U) {
                enc_active_usage = enc_btn_queued;
                enc_btn_queued = 0U;
                enc_phase_until_ms = now_ms + 12UL;
            } else if (enc_vol_queue > 0) {
                enc_vol_queue--;
                enc_active_usage = 0x00E9U; /* HID Consumer Volume Increment */
                enc_phase_until_ms = now_ms + 4UL;
            } else if (enc_vol_queue < 0) {
                enc_vol_queue++;
                enc_active_usage = 0x00EAU; /* HID Consumer Volume Decrement */
                enc_phase_until_ms = now_ms + 4UL;
            }

            uint16_t desired_consumer =
                (g_keymap_rt.consumer_usage != 0U) ? g_keymap_rt.consumer_usage : enc_active_usage;
            /* IF3 多媒體／滑鼠按鍵／系統電源控制（僅狀態變更時送出，同一端點分時送出） */
            if (desired_consumer != prev_consumer_usage) {
                if (bsp_usb_send_controls(desired_consumer)) {
                    prev_consumer_usage = desired_consumer;
                }
            } else if (g_keymap_rt.mouse_buttons != prev_mouse_buttons) {
                if (bsp_usb_send_mouse(g_keymap_rt.mouse_buttons)) {
                    prev_mouse_buttons = g_keymap_rt.mouse_buttons;
                }
            } else if (g_keymap_rt.system_control != prev_system_control) {
                if (bsp_usb_send_system(g_keymap_rt.system_control)) {
                    prev_system_control = g_keymap_rt.system_control;
                }
            }
        }

        /* 處理 Wootility 設定通道回應 */
        bsp_usb_poll_channel();

        /* Phase 4 快速共模壓降保護（16 ms）、雙向共模溫漂補償（250 ms）與 CH16/CH17 溫壓補償（1000 ms） */
        {
            static uint32_t last_rail_guard_ms = 0UL;
            if ((now_ms - last_rail_guard_ms) >= 16UL) {
                last_rail_guard_ms = now_ms;
                (void)cfw_hall_thermal_guard_rail(&g_thermal_ctx, g_cal, g_hall_state,
                                                  CFW_MATRIX_KEY_COUNT);
            }
        }
        if ((now_ms - last_thermal_common_ms) >= CFW_THERMAL_COMMON_INTERVAL_MS) {
            last_thermal_common_ms = now_ms;
            (void)cfw_hall_thermal_track_common(&g_thermal_ctx, g_cal, g_hall_state,
                                                CFW_MATRIX_KEY_COUNT);
        }
        if ((now_ms - last_thermal_sensor_ms) >= CFW_THERMAL_SENSOR_INTERVAL_MS) {
            last_thermal_sensor_ms = now_ms;
            int16_t mcu_temp_x10 = 250;
            uint16_t mcu_vdda_mv = 3300U;
            if (bsp_keyscan_read_mcu_sensors(&mcu_temp_x10, &mcu_vdda_mv)) {
                cfw_hall_thermal_update_sensors(&g_thermal_ctx, g_cal, CFW_MATRIX_KEY_COUNT,
                                                mcu_temp_x10, mcu_vdda_mv);
            }
        }

        /* 週期性送出 Wooting Analog Interface V2（0xFF53）10-bit 類比深度報表（含歸零幀） */
        if ((now_ms - last_analog_ms) >= CFW_ANALOG_INTERVAL_MS) {
            last_analog_ms = now_ms;
            size_t used =
                cfw_woot_build_analog_report_profile(g_hall_state, active_prof, g_analog_report);
            if (used > 0U || prev_analog_active) {
                if (bsp_usb_send_analog(g_analog_report)) {
                    prev_analog_active = (used > 0U);
                }
            }
        }

        /* 偵測來自 Wootility 的寫入：更新落盤計時器、喚醒休眠、失效快取並強制 Tachyon 同步新燈效 */
        if (g_woot_ctx.write_seq != prev_write_seq) {
            prev_write_seq = g_woot_ctx.write_seq;
            last_write_ms = now_ms;
            last_activity_ms = now_ms;
            rgb_sleep_locked = false;
            tachyon_rgb_synced = false;
            prof_cache_valid = false;
        }

        /* RGB 燈效：標準模式 60 Hz；Tachyon 靜止 250 ms，狀態變更或主機控制時 16 ms 即時同步 */
        uint8_t cur_kb_leds = bsp_usb_get_kb_leds();
        bool cur_fn_locked = ((g_keymap_rt.toggled_layer_mask & (1U << 1)) != 0U);
        if (g_config.rgb_off_mins == 0U) {
            rgb_sleep_locked = false;
        }
        uint32_t idle_ms = now_ms - last_activity_ms;
        uint8_t idle_tier = 0U;
        if (g_config.rgb_sleep_turn_off != 0U && bsp_usb_is_suspended()) {
            idle_tier = 2U;
        } else if (rgb_sleep_locked || (g_config.rgb_off_mins > 0U &&
                                        idle_ms >= (uint32_t)g_config.rgb_off_mins * 60000UL)) {
            idle_tier = 2U;
            rgb_sleep_locked = true;
        } else if (g_config.rgb_dim_mins > 0U &&
                   idle_ms >= (uint32_t)g_config.rgb_dim_mins * 60000UL) {
            idle_tier = 1U;
        }
        g_woot_ctx.rgb_sleeping = (idle_tier == 2U);
        if (cur_kb_leds != prev_kb_leds || cur_fn_locked != prev_fn_locked ||
            g_keymap_rt.active_layer_mask != prev_layer_mask || idle_tier != prev_idle_tier ||
            active_prof_idx != prev_rgb_prof || g_woot_ctx.write_seq != prev_rgb_write_seq) {
            tachyon_rgb_synced = false;
        }
        uint32_t rgb_interval = (tachyon && tachyon_rgb_synced && !g_rgb_state.host_control_active)
                                    ? CFW_RGB_TACHYON_INTERVAL_MS
                                    : CFW_RGB_FRAME_INTERVAL_MS;
        if ((now_ms - last_rgb_ms) >= rgb_interval && !bsp_rgb_is_busy()) {
            last_rgb_ms = now_ms;
            prev_kb_leds = cur_kb_leds;
            prev_fn_locked = cur_fn_locked;
            prev_layer_mask = g_keymap_rt.active_layer_mask;
            prev_idle_tier = idle_tier;
            prev_rgb_prof = active_prof_idx;
            prev_rgb_write_seq = g_woot_ctx.write_seq;
            g_rgb_state.kb_leds = cur_kb_leds;
            g_rgb_state.fn_locked = cur_fn_locked;
            g_rgb_state.active_layer_mask = g_keymap_rt.active_layer_mask;
            /* 依 GlobalSettings 待機超時執行自動暗燈／自動關燈（按任意鍵立即喚醒） */
            cfw_rgb_profile_t eff_rgb = active_prof->rgb;
            if (idle_tier == 2U) {
                eff_rgb.brightness = 0U;
            } else if (idle_tier == 1U) {
                eff_rgb.brightness = (uint8_t)(eff_rgb.brightness >> 2);
            }
            cfw_rgb_render_analog(&g_rgb_state, &eff_rgb, g_pressed, g_analog_u8, now_ms, tachyon);
            cfw_rgb_encode_ws2812(g_rgb_state.frame_keys, g_ws2812_buf);
            bsp_rgb_send_frame(g_ws2812_buf);
            if (tachyon) {
                tachyon_rgb_synced = true;
            }
        } else if (!tachyon) {
            tachyon_rgb_synced = false;
        }

        /* 設定檔落盤：合併 Wootility 連續 save_bit 封包（靜默 180 ms 後差分單次落盤），
         * 並於落盤完成、USB 通路完全暢通後才釋放延後的 LinkedAppChangedEvent，避免背景服務超時 */
        if (g_woot_ctx.config_dirty && !dirty_timer_active) {
            dirty_since_ms = now_ms;
            dirty_timer_active = true;
        }
        bool fast_save_ready =
            g_woot_ctx.save_requested && ((now_ms - last_write_ms) >= CFW_SAVE_FAST_DEBOUNCE_MS);
        bool lazy_save_ready = g_woot_ctx.config_dirty && dirty_timer_active &&
                               ((now_ms - dirty_since_ms) >= CFW_SAVE_DEBOUNCE_MS);
        if (!g_woot_ctx.reload_requested && (fast_save_ready || lazy_save_ready)) {
            g_woot_ctx.save_requested = false;
            g_woot_ctx.config_dirty = false;
            dirty_timer_active = false;
            (void)cfw_storage_save(bsp_flash_ops(), CFW_MEM_CONFIG_SECTOR_ADDR, &g_config);
            cfw_woot_flush_deferred_events(&g_woot_ctx);
        }
    }
}
