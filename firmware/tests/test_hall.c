#include "cfw/board_config.h"
#include "cfw/hall.h"
#include "test_harness.h"

static void test_adc_to_travel_press_decreases(void) {
    const cfw_hall_calibration_t cal = {
        .baseline_adc = 3200U,
        .bottom_adc = 1600U,
        .press_decreases = true,
    };

    CFW_ASSERT_EQ_UINT(0U, cfw_hall_adc_to_travel_cmm(3200U, &cal, 400U));
    CFW_ASSERT_EQ_UINT(0U, cfw_hall_adc_to_travel_cmm(3400U, &cal, 400U));
    CFW_ASSERT_EQ_UINT(200U, cfw_hall_adc_to_travel_cmm(2400U, &cal, 400U));
    CFW_ASSERT_EQ_UINT(400U, cfw_hall_adc_to_travel_cmm(1600U, &cal, 400U));
    CFW_ASSERT_EQ_UINT(400U, cfw_hall_adc_to_travel_cmm(1200U, &cal, 400U));
}

static void test_fixed_actuation_with_hysteresis(void) {
    const cfw_hall_config_t cfg = {
        .full_travel_cmm = CFW_HALL_FULL_TRAVEL_CMM,
        .actuation_cmm = 200U,
        .release_cmm = 150U,
        .rt_press_cmm = 50U,
        .rt_release_cmm = 50U,
        .rapid_trigger_enable = false,
        .continuous_rt = false,
    };

    cfw_hall_key_state_t state;
    cfw_hall_state_init(&state);

    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 199U, &cfg));
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 200U, &cfg));
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 151U, &cfg));
    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 150U, &cfg));
}

static void test_rapid_trigger_retrigger_cycle(void) {
    const cfw_hall_config_t cfg = {
        .full_travel_cmm = 400U,
        .actuation_cmm = 100U,
        .release_cmm = 80U,
        .rt_press_cmm = 30U,
        .rt_release_cmm = 30U,
        .rapid_trigger_enable = true,
        .continuous_rt = false,
    };

    cfw_hall_key_state_t state;
    cfw_hall_state_init(&state);

    /* 首次跨過觸發點 1.00 mm */
    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 99U, &cfg));
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 100U, &cfg));
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 300U, &cfg));

    /* 回升 0.25 mm 尚未釋放，回升達 0.30 mm 即釋放 */
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 275U, &cfg));
    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 270U, &cfg));

    /* 再下壓 0.30 mm 立即重新觸發 */
    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 295U, &cfg));
    CFW_ASSERT_TRUE(cfw_hall_update(&state, 300U, &cfg));

    /* 回到觸發點以下後退出 RT 狀態 */
    CFW_ASSERT_TRUE(!cfw_hall_update(&state, 90U, &cfg));
    CFW_ASSERT_TRUE(!state.rt_active);
}

int main(void) {
    printf("執行 Hall 磁軸核心單元測試...\n");
    CFW_RUN_TEST(test_adc_to_travel_press_decreases);
    CFW_RUN_TEST(test_fixed_actuation_with_hysteresis);
    CFW_RUN_TEST(test_rapid_trigger_retrigger_cycle);
    CFW_TEST_SUMMARY();
}
