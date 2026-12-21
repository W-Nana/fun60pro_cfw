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

    /* 基準在雜訊帶內小幅漂移至 3208 應自動跟隨 */
    CFW_ASSERT_TRUE(!cfw_hall_process_sample(&state, &cal, 3208U, &cfg, 1600U, 16U));
    CFW_ASSERT_EQ_UINT(3208U, cal.baseline_adc);

    /* 壓到底（ADC 1500 < 1600）應自動擴展底端極值並輸出 analog_u8 = 255 */
    CFW_ASSERT_TRUE(cfw_hall_process_sample(&state, &cal, 1500U, &cfg, 1600U, 16U));
    CFW_ASSERT_EQ_UINT(1500U, cal.bottom_adc);
    CFW_ASSERT_EQ_UINT(255U, state.analog_u8);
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

int main(void) {
    printf("執行 Hall 磁軸核心單元測試...\n");
    CFW_RUN_TEST(test_adc_to_travel_press_decreases);
    CFW_RUN_TEST(test_deadzone_and_auto_calibration);
    CFW_RUN_TEST(test_fixed_actuation_with_hysteresis);
    CFW_RUN_TEST(test_rapid_trigger_and_continuous_rt);
    CFW_TEST_SUMMARY();
}
