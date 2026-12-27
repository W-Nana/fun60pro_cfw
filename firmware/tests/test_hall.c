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
    /* top_dz=5 cmm, span=1000 經實際慢路徑線性化驗證，精準 0 誤差 rest_zero_delta 為 5 LSB */
    CFW_ASSERT_EQ_UINT(5U, cal_u.rest_zero_delta);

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

static void test_hall_round1_review_regressions(void) {
    /* 1. 壓底擴展後的 bottom_adc 經溫壓補償不可被洗回舊 assumed_span */
    cfw_hall_thermal_ctx_t tctx;
    cfw_hall_calibration_t cal;
    cfw_hall_thermal_init(&tctx);
    cfw_hall_cal_init(&cal, true);
    cfw_hall_cal_seed_baseline(&cal, 2200U, 1000U, 400U);
    cfw_hall_thermal_update_sensors(&tctx, &cal, 1U, 250, 3300U);
    /* 使用者壓到底擴展了 200 LSB（實際 span=1200） */
    cfw_hall_cal_track(&cal, 1000U, 1000U, 16U);
    CFW_ASSERT_EQ_UINT(1000U, cal.bottom_adc);
    /* 溫度上升 +10°C（約 -1.2% -> scale ~988），跨度應以 1200 為基準縮放至 ~1186 而非 ~988 */
    for (uint32_t i = 0U; i < 20U; ++i) {
        cfw_hall_thermal_update_sensors(&tctx, &cal, 1U, 350, 3300U);
    }
    uint16_t span_expanded = (uint16_t)(cal.baseline_adc - cal.bottom_adc);
    CFW_ASSERT_TRUE(span_expanded >= 1170U && span_expanded <= 1200U);

    /* 2. 低 span (550) 升溫 -18 LSB 造成 travel_cmm > 20U，共模補償不可死鎖且單鍵穩態追蹤正常 */
    cfw_hall_calibration_t cals[8];
    cfw_hall_key_state_t states[8];
    cfw_hall_thermal_init(&tctx);
    for (uint32_t k = 0U; k < 8U; ++k) {
        cfw_hall_cal_init(&cals[k], true);
        cfw_hall_state_init(&states[k]);
        cfw_hall_cal_seed_baseline(&cals[k], 2200U, 550U, 400U);
        states[k].filtered_adc = 2182U; /* -18 LSB */
        states[k].filter_primed = true;
        states[k].travel_cmm = 30U; /* > 20 cmm，但未觸發 */
        states[k].pressed = false;
        states[k].rt_active = false;
    }
    int16_t step = cfw_hall_thermal_track_common(&tctx, cals, states, 8U);
    CFW_ASSERT_EQ_INT(-1, step);
    CFW_ASSERT_EQ_UINT(2199U, cals[0].baseline_adc);

    /* 3. 短行程 + 大 span (full=320, top=5, span=2200) 的 rest_zero_delta 與慢路徑 100% 零誤差
     *    以 rest_zero_delta=0 副本強制走慢路徑驗證，並覆蓋 press_decreases=true/false */
    cfw_hall_calibration_t short_cal;
    cfw_hall_key_state_t short_st;
    cfw_hall_config_t short_cfg;
    cfw_hall_cal_init(&short_cal, true);
    cfw_hall_state_init(&short_st);
    cfw_hall_config_default(&short_cfg);
    short_cfg.full_travel_cmm = 320U;
    short_cfg.actuation_cmm = 100U;
    short_cfg.top_deadzone_cmm = 5U;
    short_cfg.bottom_deadzone_cmm = 5U;
    cfw_hall_cal_seed_baseline(&short_cal, 3000U, 2200U, 320U);
    (void)cfw_hall_process_sample_fast(&short_st, &short_cal, 3000U, &short_cfg, NULL, NULL, 2200U,
                                       16U, 0U);
    CFW_ASSERT_TRUE(short_cal.rest_zero_delta > 0U);
    uint16_t edge_adc = (uint16_t)(short_cal.baseline_adc - short_cal.rest_zero_delta);
    cfw_hall_calibration_t slow_cal = short_cal;
    cfw_hall_key_state_t slow_st;
    cfw_hall_state_init(&slow_st);
    slow_cal.rest_zero_delta = 0U; /* 繞過快速直通，驗證慢路徑本身於 edge_adc 亦嚴格輸出 0 */
    (void)cfw_hall_process_sample_fast(&slow_st, &slow_cal, edge_adc, &short_cfg, NULL, NULL, 2200U,
                                       16U, 0U);
    CFW_ASSERT_EQ_UINT(0U, slow_st.travel_cmm);
    /* edge_adc - 1 處快慢路徑輸出必須完全一致 */
    cfw_hall_state_init(&short_st);
    cfw_hall_state_init(&slow_st);
    (void)cfw_hall_process_sample_fast(&short_st, &short_cal, (uint16_t)(edge_adc - 1U), &short_cfg,
                                       NULL, NULL, 2200U, 16U, 0U);
    (void)cfw_hall_process_sample_fast(&slow_st, &slow_cal, (uint16_t)(edge_adc - 1U), &short_cfg,
                                       NULL, NULL, 2200U, 16U, 0U);
    CFW_ASSERT_EQ_UINT(slow_st.travel_cmm, short_st.travel_cmm);

    /* press_decreases = false 同樣以慢路徑驗證零誤差 */
    cfw_hall_calibration_t inc_cal;
    cfw_hall_key_state_t inc_st;
    cfw_hall_cal_init(&inc_cal, false);
    cfw_hall_state_init(&inc_st);
    cfw_hall_cal_seed_baseline(&inc_cal, 1000U, 2200U, 320U);
    (void)cfw_hall_process_sample_fast(&inc_st, &inc_cal, 1000U, &short_cfg, NULL, NULL, 2200U, 16U,
                                       0U);
    CFW_ASSERT_TRUE(inc_cal.rest_zero_delta > 0U);
    uint16_t inc_edge = (uint16_t)(inc_cal.baseline_adc + inc_cal.rest_zero_delta);
    cfw_hall_calibration_t inc_slow_cal = inc_cal;
    cfw_hall_key_state_t inc_slow_st;
    cfw_hall_state_init(&inc_slow_st);
    inc_slow_cal.rest_zero_delta = 0U;
    (void)cfw_hall_process_sample_fast(&inc_slow_st, &inc_slow_cal, inc_edge, &short_cfg, NULL,
                                       NULL, 2200U, 16U, 0U);
    CFW_ASSERT_EQ_UINT(0U, inc_slow_st.travel_cmm);

    /* 4. 短行程 (320 cmm) 曲線歸一化平滑無斷崖 + 混軸共用 400-space LUT + curves[0] 自訂生效
     *    + 限幅曲線（尾點非 255）滿行程不暴跳 255 + curves=NULL 安全防禦 */
    cfw_analog_curve_t curves[CFW_MAX_ANALOG_CURVES];
    cfw_hall_curves_load_defaults(curves);
    /* 修改 curves[0] 成加速斜坡（中點 200 cmm -> 230/255） */
    curves[0].points[1].x_cmm = 100U;
    curves[0].points[1].y_u8 = 180U;
    curves[0].points[2].x_cmm = 200U;
    curves[0].points[2].y_u8 = 230U;
    cfw_analog_curve_lut_t lut0;
    cfw_hall_curve_bake_lut(&curves[0], CFW_HALL_FULL_TRAVEL_CMM, &lut0);
    CFW_ASSERT_EQ_UINT(CFW_HALL_FULL_TRAVEL_CMM, lut0.baked_full_cmm);

    /* 短行程 319/320 應緊貼 255，不應停在 ~203 再斷崖跳 255 */
    uint8_t y319 = cfw_hall_eval_curve(&curves[CFW_CURVE_AGGRESSIVE], 319U, 320U);
    CFW_ASSERT_TRUE(y319 >= 250U);

    /* 限幅自訂曲線（尾點 y=180）：滿行程 eval_curve / bake_lut / process_sample_fast 皆嚴格回 180 */
    cfw_analog_curve_t cap_curve = curves[CFW_CURVE_CUSTOM];
    cap_curve.points[1] = (cfw_analog_curve_point_t){150U, 90U, 0U};
    cap_curve.points[2] = (cfw_analog_curve_point_t){300U, 150U, 0U};
    cap_curve.points[3] = (cfw_analog_curve_point_t){400U, 180U, 0U};
    cfw_analog_curve_lut_t cap_lut;
    cfw_hall_curve_bake_lut(&cap_curve, CFW_HALL_FULL_TRAVEL_CMM, &cap_lut);
    CFW_ASSERT_EQ_UINT(180U, cfw_hall_eval_curve(&cap_curve, 400U, 400U));
    CFW_ASSERT_EQ_UINT(180U, cfw_hall_eval_curve(&cap_curve, 320U, 320U));
    CFW_ASSERT_EQ_UINT(180U, cap_lut.y[CFW_ANALOG_CURVE_LUT_SIZE - 1U]);
    cfw_hall_state_init(&short_st);
    short_cfg.curve_id = (uint8_t)CFW_CURVE_CUSTOM;
    short_cfg.top_deadzone_cmm = 0U;
    short_cfg.bottom_deadzone_cmm = 0U;
    (void)cfw_hall_process_sample_fast(&short_st, &short_cal, 800U, &short_cfg, &cap_curve,
                                       &cap_lut, 2200U, 16U, 0U);
    CFW_ASSERT_EQ_UINT(180U, short_st.analog_u8);

    /* 確認 curve_id=0 (LINEAR 槽位) 被自訂後，fast path 確實套用自訂 LUT 而非寫死線性 */
    cfw_hall_state_init(&short_st);
    short_cfg.curve_id = (uint8_t)CFW_CURVE_LINEAR;
    /* 壓到約半行程 -> 應依自訂曲線輸出遠高於線性 128 的值 */
    (void)cfw_hall_process_sample_fast(&short_st, &short_cal, 2200U, &short_cfg, &curves[0], &lut0,
                                       2200U, 16U, 0U);
    CFW_ASSERT_TRUE(short_st.analog_u8 >= 200U);

    /* 起點非零與垂直階躍自訂曲線：驗證 travel=0 與 travel=1..400 全程 eval_curve 與 LUT 一致 */
    cfw_analog_curve_t nz_curves[3];
    /* (a) {0, 80} -> {400, 240} */
    nz_curves[0].points[0] = (cfw_analog_curve_point_t){0U, 80U, 0U};
    nz_curves[0].points[1] = (cfw_analog_curve_point_t){100U, 120U, 0U};
    nz_curves[0].points[2] = (cfw_analog_curve_point_t){250U, 180U, 0U};
    nz_curves[0].points[3] = (cfw_analog_curve_point_t){400U, 240U, 0U};
    /* (b) {50, 90} 平台起點 -> {400, 255} */
    nz_curves[1].points[0] = (cfw_analog_curve_point_t){50U, 90U, 0U};
    nz_curves[1].points[1] = (cfw_analog_curve_point_t){150U, 140U, 0U};
    nz_curves[1].points[2] = (cfw_analog_curve_point_t){300U, 210U, 0U};
    nz_curves[1].points[3] = (cfw_analog_curve_point_t){400U, 255U, 0U};
    /* (c) {0, 0}, {0, 100} 垂直階躍起跳 -> {400, 255} */
    nz_curves[2].points[0] = (cfw_analog_curve_point_t){0U, 0U, 0U};
    nz_curves[2].points[1] = (cfw_analog_curve_point_t){0U, 100U, 0U};
    nz_curves[2].points[2] = (cfw_analog_curve_point_t){200U, 180U, 0U};
    nz_curves[2].points[3] = (cfw_analog_curve_point_t){400U, 255U, 0U};
    const uint16_t probe_xs[] = {0U, 1U, 2U, 3U, 5U, 6U, 25U, 200U, 400U};
    for (uint32_t c = 0U; c < 3U; ++c) {
        cfw_analog_curve_lut_t nz_lut;
        cfw_hall_curve_bake_lut(&nz_curves[c], CFW_HALL_FULL_TRAVEL_CMM, &nz_lut);
        for (uint32_t pi = 0U; pi < (sizeof(probe_xs) / sizeof(probe_xs[0])); ++pi) {
            uint16_t px = probe_xs[pi];
            uint8_t ref_y = cfw_hall_eval_curve(&nz_curves[c], px, 400U);
            uint8_t lut_y = cfw_hall_eval_curve_lut(&nz_lut, px, 400U, (1U << 16));
            if (px == 0U) {
                CFW_ASSERT_EQ_UINT(0U, ref_y);
                CFW_ASSERT_EQ_UINT(0U, lut_y);
            } else {
                int32_t diff_y = (int32_t)ref_y - (int32_t)lut_y;
                if (diff_y < 0) {
                    diff_y = -diff_y;
                }
                CFW_ASSERT_TRUE(diff_y <= 2);
            }
        }
    }

    /* 驗證 cfw_hall_process_key_stream 與 process_column_batch 在 curves=NULL 時，
     * 無論由靜止快轉慢分支或已按下慢路徑皆安全降級不崩潰 */
    bool null_pressed[1] = {false};
    uint16_t null_travel[1] = {0U};
    uint8_t null_analog[1] = {0U};
    short_cfg.curve_id = (uint8_t)CFW_CURVE_AGGRESSIVE;
    cfw_hall_state_init(&short_st);
    cfw_hall_stream_ctx_t null_sctx = {
        .states = &short_st,
        .cals = &short_cal,
        .cfgs = &short_cfg,
        .curves = NULL,
        .curve_luts = NULL,
        .pressed_arr = null_pressed,
        .travel_arr = null_travel,
        .analog_arr = null_analog,
        .assumed_span = 2200U,
        .noise_band = 16U,
        .filter_shift = 0U,
        .key_count = 1U,
    };
    /* 先靜止一幀使快取就緒，再深壓觸發快轉慢分支，最後再壓一次走已按下慢路徑 */
    cfw_hall_process_key_stream(&null_sctx, 0U, 3000U);
    CFW_ASSERT_EQ_UINT(0U, null_analog[0]);
    cfw_hall_process_key_stream(&null_sctx, 0U, 800U);
    CFW_ASSERT_EQ_UINT(255U, null_analog[0]);
    cfw_hall_process_key_stream(&null_sctx, 0U, 800U);
    CFW_ASSERT_EQ_UINT(255U, null_analog[0]);

    /* 同樣覆蓋 cfw_hall_process_column_batch 於 curves=NULL 的快轉慢與慢路徑 */
    uint16_t null_col_raw[CFW_MATRIX_ROWS] = {3000U, 0U, 0U, 0U, 0U, 0U};
    uint8_t null_col_map[CFW_MATRIX_ROWS] = {0U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0xFFU};
    cfw_hall_state_init(&short_st);
    null_pressed[0] = false;
    null_travel[0] = 0U;
    null_analog[0] = 0U;
    cfw_hall_col_batch_t null_batch = {
        .states = &short_st,
        .cals = &short_cal,
        .cfgs = &short_cfg,
        .curves = NULL,
        .curve_luts = NULL,
        .raw_adc_base = null_col_raw,
        .site_to_key_base = null_col_map,
        .pressed_arr = null_pressed,
        .travel_arr = null_travel,
        .analog_arr = null_analog,
        .assumed_span = 2200U,
        .noise_band = 16U,
        .row_mask = 1U,
        .filter_shift = 0U,
        .key_count = 1U,
    };
    cfw_hall_process_column_batch(&null_batch);
    CFW_ASSERT_EQ_UINT(0U, null_analog[0]);
    null_col_raw[0] = 800U;
    cfw_hall_process_column_batch(&null_batch);
    CFW_ASSERT_EQ_UINT(255U, null_analog[0]);
    cfw_hall_process_column_batch(&null_batch);
    CFW_ASSERT_EQ_UINT(255U, null_analog[0]);
}

static void test_no_bottom_adc_ratchet_under_resting_noise(void) {
    /* 長時間靜置雜訊 (±3 LSB) + 週期共模溫補不可將 bottom_adc 單向棘輪拉到 0 */
    cfw_hall_thermal_ctx_t tctx;
    cfw_hall_calibration_t cals[CFW_MATRIX_KEY_COUNT];
    cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT];
    cfw_hall_config_t cfgs[CFW_MATRIX_KEY_COUNT];
    bool pressed[CFW_MATRIX_KEY_COUNT];
    uint16_t travel[CFW_MATRIX_KEY_COUNT];
    uint8_t analog[CFW_MATRIX_KEY_COUNT];

    cfw_hall_thermal_init(&tctx);
    for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        cfw_hall_cal_init(&cals[k], true);
        cfw_hall_state_init(&states[k]);
        cfw_hall_config_default(&cfgs[k]);
        cfw_hall_cal_seed_baseline(&cals[k], 1182U, 550U, 350U);
        pressed[k] = false;
        travel[k] = 0U;
        analog[k] = 0U;
    }
    cfw_hall_thermal_update_sensors(&tctx, cals, (uint8_t)CFW_MATRIX_KEY_COUNT, 360, 3300U);

    cfw_hall_stream_ctx_t sctx = {
        .states = states,
        .cals = cals,
        .cfgs = cfgs,
        .curves = NULL,
        .curve_luts = NULL,
        .pressed_arr = pressed,
        .travel_arr = travel,
        .analog_arr = analog,
        .assumed_span = 550U,
        .noise_band = 12U,
        .filter_shift = 1U,
        .key_count = (uint8_t)CFW_MATRIX_KEY_COUNT,
    };

    /* 模擬 400 個溫補窗、每窗 32 幀 (±3 LSB 隨機起伏，含連續 20 幀 +3 LSB 偏移) */
    for (uint32_t w = 0U; w < 400U; ++w) {
        for (uint32_t f = 0U; f < 32U; ++f) {
            int16_t jitter = (f < 20U) ? 3 : -2;
            uint16_t raw = (uint16_t)(1182 + jitter);
            for (uint8_t k = 0U; k < (uint8_t)CFW_MATRIX_KEY_COUNT; ++k) {
                cfw_hall_process_key_stream(&sctx, k, raw);
            }
        }
        (void)cfw_hall_thermal_track_common(&tctx, cals, states, (uint8_t)CFW_MATRIX_KEY_COUNT);
        if ((w & 15U) == 0U) {
            cfw_hall_thermal_update_sensors(&tctx, cals, (uint8_t)CFW_MATRIX_KEY_COUNT, 390, 3298U);
        }
    }

    /* 驗證 bottom_adc 嚴守 ~632 區間、跨度不暴衝、common_shift_lsb 不發散 */
    CFW_ASSERT_TRUE(cals[0].bottom_adc >= 615U && cals[0].bottom_adc <= 650U);
    uint16_t span0 = (uint16_t)(cals[0].baseline_adc - cals[0].bottom_adc);
    CFW_ASSERT_TRUE(span0 >= 535U && span0 <= 565U);
    CFW_ASSERT_TRUE(tctx.common_shift_lsb >= -4 && tctx.common_shift_lsb <= 4);

    /* 驗證單鍵真實正向漂移 (+8 LSB 連續 16 幀) 同步平移 baseline 與 bottom，維持跨度守恆 */
    uint16_t base_before = cals[0].baseline_adc;
    uint16_t bot_before = cals[0].bottom_adc;
    for (uint32_t i = 0U; i < 16U; ++i) {
        cfw_hall_cal_track(&cals[0], (uint16_t)(base_before + 8U), 550U, 12U);
    }
    CFW_ASSERT_EQ_UINT((uint16_t)(base_before + 1U), cals[0].baseline_adc);
    CFW_ASSERT_EQ_UINT((uint16_t)(bot_before + 1U), cals[0].bottom_adc);
}

int main(void) {
    printf("執行 Hall 磁軸核心單元測試...\n");
    CFW_RUN_TEST(test_adc_to_travel_press_decreases);
    CFW_RUN_TEST(test_deadzone_and_auto_calibration);
    CFW_RUN_TEST(test_fixed_actuation_with_hysteresis);
    CFW_RUN_TEST(test_rapid_trigger_and_continuous_rt);
    CFW_RUN_TEST(test_q16_fast_path_filter_and_analog_curves);
    CFW_RUN_TEST(test_thermal_bidirectional_common_steady_and_sensors);
    CFW_RUN_TEST(test_hall_round1_review_regressions);
    CFW_RUN_TEST(test_no_bottom_adc_ratchet_under_resting_noise);
    CFW_TEST_SUMMARY();
}
