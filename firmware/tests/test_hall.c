#include "cfw/board_config.h"
#include "cfw/hall.h"
#include "test_harness.h"

static void test_adc_to_travel_press_decreases(void) {
    const cfw_hall_calibration_t cal = {
        .baseline_adc = 3200U,
        .bottom_adc = 1600U,
        .press_decreases = true,
        .initialized = true,
    };

    CFW_ASSERT_EQ_UINT(0U, cfw_hall_adc_to_travel_cmm(3200U, &cal, 400U));
    CFW_ASSERT_EQ_UINT(0U, cfw_hall_adc_to_travel_cmm(3400U, &cal, 400U));
    CFW_ASSERT_EQ_UINT(200U, cfw_hall_adc_to_travel_cmm(2400U, &cal, 400U));
    CFW_ASSERT_EQ_UINT(400U, cfw_hall_adc_to_travel_cmm(1600U, &cal, 400U));
    CFW_ASSERT_EQ_UINT(400U, cfw_hall_adc_to_travel_cmm(1200U, &cal, 400U));
}

static void test_deadzone_and_auto_calibration(void) {
    cfw_hall_config_t cfg;
    cfw_hall_config_default(&cfg);
    cfg.top_deadzone_cmm = 20U;
    cfg.bottom_deadzone_cmm = 20U;
    cfg.actuation_cmm = 100U;

    CFW_ASSERT_EQ_UINT(0U, cfw_hall_apply_deadzone(15U, &cfg));
    CFW_ASSERT_EQ_UINT(0U, cfw_hall_apply_deadzone(20U, &cfg));
    CFW_ASSERT_EQ_UINT(400U, cfw_hall_apply_deadzone(380U, &cfg));
    CFW_ASSERT_EQ_UINT(400U, cfw_hall_apply_deadzone(400U, &cfg));

    cfw_hall_calibration_t cal;
    cfw_hall_key_state_t state;
    cfw_hall_cal_init(&cal, true);
    cfw_hall_state_init(&state);

    /* 首筆樣本自動建立基準 3200 與預估底端 1600 */
    CFW_ASSERT_TRUE(!cfw_hall_process_sample(&state, &cal, 3200U, &cfg, 1600U, 16U));
    CFW_ASSERT_EQ_UINT(3200U, cal.baseline_adc);
    CFW_ASSERT_EQ_UINT(1600U, cal.bottom_adc);
    CFW_ASSERT_EQ_UINT(0U, state.analog_u8);

    /* 單次正向雜訊突波 (+8 LSB) 不可立刻拉高基準；連續 16 幀穩定偏高才緩慢上調 +1 */
    CFW_ASSERT_TRUE(!cfw_hall_process_sample(&state, &cal, 3208U, &cfg, 1600U, 16U));
    CFW_ASSERT_EQ_UINT(3200U, cal.baseline_adc);
    for (uint32_t i = 0U; i < 15U; ++i) {
        CFW_ASSERT_TRUE(!cfw_hall_process_sample(&state, &cal, 3208U, &cfg, 1600U, 16U));
    }
    CFW_ASSERT_EQ_UINT(3201U, cal.baseline_adc);

    /* 壓到底（ADC 1500 < 1600）應自動擴展底端極值並輸出 analog_u8 = 255 */
    CFW_ASSERT_TRUE(cfw_hall_process_sample(&state, &cal, 1500U, &cfg, 1600U, 16U));
    CFW_ASSERT_EQ_UINT(1500U, cal.bottom_adc);
    CFW_ASSERT_EQ_UINT(255U, state.analog_u8);

    /* 物理霍爾反平方線性化補償：ADC 下降約 32% 時應對應約 2.00 mm 中間行程 */
    cfw_hall_calibration_t cal2;
    cfw_hall_key_state_t st2;
    cfw_hall_cal_init(&cal2, true);
    cfw_hall_state_init(&st2);
    cfw_hall_cal_seed_baseline(&cal2, 2200U, 1000U, 400U);
    cfg.top_deadzone_cmm = 10U;
    cfg.bottom_deadzone_cmm = 20U;
    cfg.actuation_cmm = 200U;
    /* 下降 320 / 1000 (32%) 應跨過 2.00 mm 觸發點（未線性化前僅 1.28 mm） */
    CFW_ASSERT_TRUE(cfw_hall_process_sample(&st2, &cal2, 1880U, &cfg, 1000U, 16U));
    CFW_ASSERT_TRUE(st2.travel_cmm >= 200U && st2.travel_cmm <= 235U);
}

static void test_fixed_actuation_with_hysteresis(void) {
    cfw_hall_config_t cfg;
    cfw_hall_config_default(&cfg);
    cfg.actuation_cmm = 200U;
    cfg.release_cmm = 150U;
    cfg.rapid_trigger_enable = false;

    cfw_hall_key_state_t state;
    cfw_hall_state_init(&state);

    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 199U, &cfg));
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 200U, &cfg));
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 151U, &cfg));
    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 150U, &cfg));
}

static void test_rapid_trigger_and_continuous_rt(void) {
    cfw_hall_config_t cfg;
    cfw_hall_config_default(&cfg);
    cfg.actuation_cmm = 100U;
    cfg.release_cmm = 80U;
    cfg.rt_press_cmm = 30U;
    cfg.rt_release_cmm = 30U;
    cfg.rapid_trigger_enable = true;
    cfg.continuous_rt = false;

    cfw_hall_key_state_t state;
    cfw_hall_state_init(&state);

    /* 標準 RT：首次跨過觸發點 1.00 mm */
    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 99U, &cfg));
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 100U, &cfg));
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 300U, &cfg));

    /* 回升 0.25 mm 尚未釋放，回升達 0.30 mm 即釋放 */
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 275U, &cfg));
    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 270U, &cfg));

    /* 再下壓 0.30 mm 立即重新觸發 */
    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 295U, &cfg));
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 300U, &cfg));

    /* 回到觸發點以下後退出標準 RT */
    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 90U, &cfg));
    CFW_ASSERT_TRUE(!state.rt_active);

    /* 連續 RT：低於 actuation 點仍保持啟用，直到行程歸零才退出 */
    cfg.continuous_rt = true;
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 120U, &cfg));
    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 50U, &cfg));
    CFW_ASSERT_TRUE(state.rt_active);
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 80U, &cfg));
    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 0U, &cfg));
    CFW_ASSERT_TRUE(!state.rt_active);
}

static void test_q16_fast_path_filter_and_analog_curves(void) {
    cfw_hall_calibration_t cal;
    cfw_hall_cal_init(&cal, true);
    cal.baseline_adc = 3200U;
    cal.bottom_adc = 1600U;
    cal.initialized = true;
    cfw_hall_cal_refresh_cache(&cal, 400U);
    CFW_ASSERT_TRUE(cal.inv_span_q16 > 0UL);
    CFW_ASSERT_EQ_UINT(1600U, cal.cached_span);

    /* Q16 零除法快取結果應與標準精確除法誤差 <= 1 cmm (0.01 mm) */
    for (uint16_t raw = 1600U; raw <= 3200U; raw = (uint16_t)(raw + 40U)) {
        uint16_t fast = cfw_hall_adc_to_travel_cmm(raw, &cal, 400U);
        uint16_t exact = (uint16_t)(((uint32_t)(3200U - raw) * 400U) / 1600U);
        uint16_t diff = (fast >= exact) ? (uint16_t)(fast - exact) : (uint16_t)(exact - fast);
        CFW_ASSERT_TRUE(diff <= 1U);
    }

    /* 自適應濾波：小雜訊平滑、大位移立即直通不拖慢觸發 */
    cfw_hall_key_state_t st;
    cfw_hall_state_init(&st);
    CFW_ASSERT_EQ_UINT(3200U, cfw_hall_filter_adc(&st, 3200U, 2U, 16U));
    uint16_t smoothed = cfw_hall_filter_adc(&st, 3192U, 2U, 16U);
    CFW_ASSERT_EQ_UINT(3198U, smoothed); /* -8 >> 2 = -2 */
    /* 大位移 3198 -> 2500 (>= 2 * 16) 應零延遲直通 */
    CFW_ASSERT_EQ_UINT(2500U, cfw_hall_filter_adc(&st, 2500U, 2U, 16U));

    /* Analog Response Curves：Aggressive 前段高於 Linear、Slow 前段低於 Linear */
    cfw_analog_curve_t curves[CFW_MAX_ANALOG_CURVES];
    cfw_hall_curves_load_defaults(curves);
    uint8_t y_lin = cfw_hall_eval_curve(&curves[CFW_CURVE_LINEAR], 100U, 400U);
    uint8_t y_agg = cfw_hall_eval_curve(&curves[CFW_CURVE_AGGRESSIVE], 100U, 400U);
    uint8_t y_slow = cfw_hall_eval_curve(&curves[CFW_CURVE_SLOW], 100U, 400U);
    CFW_ASSERT_TRUE(y_agg > y_lin);
    CFW_ASSERT_TRUE(y_lin > y_slow);
    CFW_ASSERT_EQ_UINT(0U, cfw_hall_eval_curve(&curves[CFW_CURVE_AGGRESSIVE], 0U, 400U));
    CFW_ASSERT_EQ_UINT(255U, cfw_hall_eval_curve(&curves[CFW_CURVE_SLOW], 400U, 400U));

    /* 65 點預烘焙 LUT：對全部 4 條曲線與多種滿行程，0 除法查表與精確值誤差 <= 2 */
    const uint16_t travels[4] = {400U, 380U, 340U, 300U};
    for (uint32_t ti = 0U; ti < 4U; ++ti) {
        uint16_t full = travels[ti];
        uint32_t inv_400_q16 =
            (full == 400U) ? (1U << 16) : ((400U << 16) + (uint32_t)(full >> 1)) / full;
        for (uint32_t c = 0U; c < CFW_MAX_ANALOG_CURVES; ++c) {
            cfw_analog_curve_lut_t lut;
            cfw_hall_curve_bake_lut(&curves[c], full, &lut);
            CFW_ASSERT_TRUE(lut.valid);
            for (uint16_t t = 0U; t <= full; t = (uint16_t)(t + 10U)) {
                uint8_t exact = cfw_hall_eval_curve(&curves[c], t, full);
                uint8_t fast = cfw_hall_eval_curve_lut(&lut, t, full, inv_400_q16);
                uint8_t d = (exact >= fast) ? (uint8_t)(exact - fast) : (uint8_t)(fast - exact);
                CFW_ASSERT_TRUE(d <= 2U);
            }
        }
    }

    /* 驗證非 400mm 軸體 + 死區在 cfw_hall_process_sample_fast 下零除法端對端精度 */
    cfw_hall_config_t cfg340;
    cfw_hall_config_default(&cfg340);
    cfg340.full_travel_cmm = 340U;
    cfg340.top_deadzone_cmm = 15U;
    cfg340.bottom_deadzone_cmm = 20U;
    cfg340.actuation_cmm = 100U;
    cfg340.curve_id = (uint8_t)CFW_CURVE_AGGRESSIVE;

    cfw_analog_curve_lut_t agg_lut;
    cfw_hall_curve_bake_lut(&curves[CFW_CURVE_AGGRESSIVE], 340U, &agg_lut);

    cfw_hall_calibration_t cal340;
    cfw_hall_key_state_t st340;
    cfw_hall_cal_init(&cal340, true);
    cfw_hall_state_init(&st340);
    cfw_hall_cal_seed_baseline(&cal340, 2400U, 1000U, 340U);

    CFW_ASSERT_TRUE(!cfw_hall_process_sample_fast(
        &st340, &cal340, 2400U, &cfg340, &curves[CFW_CURVE_AGGRESSIVE], &agg_lut, 1000U, 16U, 0U));
    CFW_ASSERT_EQ_UINT(0U, st340.travel_cmm);
    CFW_ASSERT_EQ_UINT(0U, st340.analog_u8);

    CFW_ASSERT_TRUE(cfw_hall_process_sample_fast(
        &st340, &cal340, 1400U, &cfg340, &curves[CFW_CURVE_AGGRESSIVE], &agg_lut, 1000U, 16U, 0U));
    CFW_ASSERT_EQ_UINT(340U, st340.travel_cmm);
    CFW_ASSERT_EQ_UINT(255U, st340.analog_u8);
    CFW_ASSERT_TRUE(cal340.inv_eff_span_q16 == 0UL || cal340.inv_full_400_q16 > 0UL);

    /* 中間點觸發並建置死區快取 */
    CFW_ASSERT_TRUE(cfw_hall_process_sample_fast(
        &st340, &cal340, 1900U, &cfg340, &curves[CFW_CURVE_AGGRESSIVE], &agg_lut, 1000U, 16U, 0U));
    CFW_ASSERT_TRUE(cal340.inv_eff_span_q16 > 0UL);
    CFW_ASSERT_TRUE(cal340.rest_zero_delta > 0U);
    CFW_ASSERT_TRUE(st340.travel_cmm >= 200U && st340.travel_cmm <= 260U);

    /* 驗證靜止快路徑絕對不吃掉 0.10 mm 極淺觸發點（400mm 軸體，top_dz=5 cmm） */
    cfw_hall_config_t cfg_ultra;
    cfw_hall_config_default(&cfg_ultra);
    cfg_ultra.top_deadzone_cmm = 5U;
    cfg_ultra.actuation_cmm = 10U;
    cfg_ultra.release_cmm = 5U;
    cfw_hall_calibration_t cal_u;
    cfw_hall_key_state_t st_u;
    cfw_hall_cal_init(&cal_u, true);
    cfw_hall_state_init(&st_u);
    cfw_hall_cal_seed_baseline(&cal_u, 2200U, 1000U, 400U);
    CFW_ASSERT_TRUE(!cfw_hall_process_sample_fast(&st_u, &cal_u, 2200U, &cfg_ultra, NULL, NULL,
                                                  1000U, 16U, 0U));
    CFW_ASSERT_EQ_UINT(0U, st_u.travel_cmm);
    CFW_ASSERT_TRUE(
        cfw_hall_process_sample_fast(&st_u, &cal_u, 2175U, &cfg_ultra, NULL, NULL, 1000U, 16U, 0U));
    CFW_ASSERT_TRUE(st_u.travel_cmm >= 10U);
    /* top_dz=5 cmm, span=1000 精準 rest_zero_delta 應為 4 LSB（覆蓋靜止雜訊且 0 誤差） */
    CFW_ASSERT_EQ_UINT(4U, cal_u.rest_zero_delta);

    /* 驗證單欄批次引擎 cfw_hall_process_column_batch 正確處理靜止直通與按鍵觸發 */
    cfw_hall_key_state_t b_states[2];
    cfw_hall_calibration_t b_cals[2];
    cfw_hall_config_t b_cfgs[2];
    uint16_t b_raw[CFW_MATRIX_ROWS] = {2200U, 2198U, 1800U, 0U, 0U, 0U};
    uint8_t b_map[CFW_MATRIX_ROWS] = {0xFFU, 0U, 1U, 0xFFU, 0xFFU, 0xFFU};
    bool b_pressed[2] = {false, false};
    uint16_t b_travel[2] = {0U, 0U};
    uint8_t b_analog[2] = {0U, 0U};
    for (uint32_t i = 0U; i < 2U; ++i) {
        cfw_hall_state_init(&b_states[i]);
        cfw_hall_cal_init(&b_cals[i], true);
        cfw_hall_config_default(&b_cfgs[i]);
        cfw_hall_cal_seed_baseline(&b_cals[i], 2200U, 1000U, 400U);
    }
    cfw_hall_col_batch_t batch = {
        .states = b_states,
        .cals = b_cals,
        .cfgs = b_cfgs,
        .curves = curves,
        .curve_luts = NULL,
        .raw_adc_base = b_raw,
        .site_to_key_base = b_map,
        .pressed_arr = b_pressed,
        .travel_arr = b_travel,
        .analog_arr = b_analog,
        .assumed_span = 1000U,
        .noise_band = 16U,
        .row_mask = (1U << 1) | (1U << 2),
        .filter_shift = 0U,
        .key_count = 2U,
    };
    /* 第 1 幀建立死區快取，第 2 幀驗證 key0 走靜止直通、key1 觸發 */
    cfw_hall_process_column_batch(&batch);
    batch.any_pressed = false;
    batch.pressed_changed = false;
    batch.travel_changed = false;
    cfw_hall_process_column_batch(&batch);
    CFW_ASSERT_TRUE(!b_pressed[0]);
    CFW_ASSERT_EQ_UINT(0U, b_travel[0]);
    CFW_ASSERT_TRUE(b_pressed[1]);
    CFW_ASSERT_TRUE(b_travel[1] >= 200U);
    CFW_ASSERT_TRUE(batch.any_pressed);

    /* 驗證 Per-Key 串流引擎 cfw_hall_process_key_stream（靜止直通 + 觸發 + 釋放） */
    cfw_hall_stream_ctx_t sctx = {
        .states = b_states,
        .cals = b_cals,
        .cfgs = b_cfgs,
        .curves = curves,
        .curve_luts = NULL,
        .pressed_arr = b_pressed,
        .travel_arr = b_travel,
        .analog_arr = b_analog,
        .assumed_span = 1000U,
        .noise_band = 16U,
        .filter_shift = 0U,
        .key_count = 2U,
    };
    cfw_hall_process_key_stream(&sctx, 0U, 2198U);
    cfw_hall_process_key_stream(&sctx, 1U, 2200U);
    CFW_ASSERT_TRUE(!b_pressed[0]);
    CFW_ASSERT_TRUE(!b_pressed[1]);
    CFW_ASSERT_TRUE(sctx.pressed_changed);
    CFW_ASSERT_TRUE(!sctx.any_pressed);
}

static void test_thermal_bidirectional_common_steady_and_sensors(void) {
    cfw_hall_thermal_ctx_t tctx;
    cfw_hall_calibration_t cals[CFW_MATRIX_KEY_COUNT];
    cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT];

    cfw_hall_thermal_init(&tctx);
    for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        cfw_hall_cal_init(&cals[k], true);
        cfw_hall_state_init(&states[k]);
        cfw_hall_cal_seed_baseline(&cals[k], 2200U, 1000U, 400U);
        states[k].filtered_adc = 2200U;
        states[k].filter_primed = true;
    }

    /* 1. 模擬 PCB 發熱全盤零點下移 -6 LSB，同時有 8 鍵被按壓深壓 -500 LSB（不影響中位數） */
    for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        if (k < 8U) {
            states[k].filtered_adc = 1700U;
            states[k].pressed = true;
            states[k].travel_cmm = 220U;
        } else {
            states[k].filtered_adc = 2194U;
        }
    }
    int16_t step1 =
        cfw_hall_thermal_track_common(&tctx, cals, states, (uint8_t)CFW_MATRIX_KEY_COUNT);
    CFW_ASSERT_EQ_INT(-1, step1);
    CFW_ASSERT_EQ_INT(-1, tctx.common_shift_lsb);
    /* 包含按壓中的 key 0 在內全盤 61 鍵同步平移 -1 LSB，跨度維持 1000 不變 */
    CFW_ASSERT_EQ_UINT(2199U, cals[0].baseline_adc);
    CFW_ASSERT_EQ_UINT(1199U, cals[0].bottom_adc);
    CFW_ASSERT_EQ_UINT(2199U, cals[30].baseline_adc);

    /* 連續呼叫直到收斂至 ±1 LSB 死區內不再過度補償 */
    for (uint32_t i = 0U; i < 8U; ++i) {
        (void)cfw_hall_thermal_track_common(&tctx, cals, states, (uint8_t)CFW_MATRIX_KEY_COUNT);
    }
    CFW_ASSERT_TRUE(cals[30].baseline_adc == 2195U || cals[30].baseline_adc == 2194U);

    /* 2. 模擬單鍵局部發熱殘餘 -5 LSB：連續 16 窗紋絲不動才下調 1 LSB；晃動則鎖定不誤調 */
    for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        states[k].pressed = false;
        states[k].travel_cmm = 0U;
        states[k].filtered_adc = cals[k].baseline_adc;
    }
    uint16_t base10_before = cals[10].baseline_adc;
    uint16_t base11_before = cals[11].baseline_adc;
    states[10].filtered_adc = (uint16_t)(base10_before - 5U);
    cals[10].steady_ref_adc = states[10].filtered_adc;
    for (uint32_t w = 0U; w < 16U; ++w) {
        /* key 11 模擬手指微晃（-5 / -9 交錯變化 >= 4 LSB），絕不可觸發慢追蹤 */
        states[11].filtered_adc =
            (uint16_t)((w & 1U) ? (base11_before - 5U) : (base11_before - 9U));
        (void)cfw_hall_thermal_track_common(&tctx, cals, states, (uint8_t)CFW_MATRIX_KEY_COUNT);
    }
    CFW_ASSERT_EQ_UINT((uint16_t)(base10_before - 1U), cals[10].baseline_adc);
    CFW_ASSERT_EQ_UINT(base11_before, cals[11].baseline_adc);

    /* 3. 模擬 MCU 溫度與 VDDA 補償：基準 25.0°C / 3300 mV -> 45.0°C (+20°C) / 3234 mV (-2%) */
    cfw_hall_thermal_update_sensors(&tctx, cals, (uint8_t)CFW_MATRIX_KEY_COUNT, 250, 3300U);
    CFW_ASSERT_EQ_UINT(1000U, tctx.span_scale_permille);
    for (uint32_t i = 0U; i < 20U; ++i) {
        cfw_hall_thermal_update_sensors(&tctx, cals, (uint8_t)CFW_MATRIX_KEY_COUNT, 450, 3234U);
    }
    /* -2.4% (熱退磁) + -2.0% (VDDA 壓降) ≈ 956 千分比，bottom_adc 對應上移 */
    CFW_ASSERT_TRUE(tctx.span_scale_permille >= 950U && tctx.span_scale_permille <= 965U);
    uint16_t span_after = (uint16_t)(cals[0].baseline_adc - cals[0].bottom_adc);
    CFW_ASSERT_TRUE(span_after >= 950U && span_after <= 965U);
}

int main(void) {
    printf("執行 Hall 磁軸核心單元測試...\n");
    CFW_RUN_TEST(test_adc_to_travel_press_decreases);
    CFW_RUN_TEST(test_deadzone_and_auto_calibration);
    CFW_RUN_TEST(test_fixed_actuation_with_hysteresis);
    CFW_RUN_TEST(test_rapid_trigger_and_continuous_rt);
    CFW_RUN_TEST(test_q16_fast_path_filter_and_analog_curves);
    CFW_RUN_TEST(test_thermal_bidirectional_common_steady_and_sensors);
    CFW_TEST_SUMMARY();
}
