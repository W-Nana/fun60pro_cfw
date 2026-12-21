#include "cfw/keymap.h"
#include "test_harness.h"

#include <string.h>

static bool nkro_has_key(const uint8_t nkro[CFW_HID_NKRO_REPORT_SIZE], uint8_t kc) {
    uint8_t byte_idx = (uint8_t)(1U + (kc >> 3));
    uint8_t mask = (uint8_t)(1U << (kc & 0x07U));
    return (nkro[byte_idx] & mask) != 0U;
}

static void test_keymap_basic_fn_and_nkro_rollover(void) {
    cfw_keymap_profile_t prof;
    cfw_keymap_runtime_t rt;
    cfw_keymap_profile_load_default(&prof);
    cfw_keymap_runtime_init(&rt);

    bool pressed[CFW_MATRIX_KEY_COUNT];
    uint8_t boot[CFW_HID_BOOT_REPORT_SIZE];
    uint8_t nkro[CFW_HID_NKRO_REPORT_SIZE];

    /* 同時按下 LShift (index 41) + A (index 29) */
    memset(pressed, 0, sizeof(pressed));
    pressed[41] = true; /* LShift = 0xE1 */
    pressed[29] = true; /* A = 0x04 */
    cfw_keymap_build_reports(&rt, &prof, pressed, 100U, boot, nkro);
    CFW_ASSERT_EQ_UINT(0x02U, boot[0]);
    CFW_ASSERT_EQ_UINT(0x02U, nkro[0]);
    CFW_ASSERT_EQ_UINT(0x04U, boot[2]);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x04U));

    /* 按住 Fn (index 58) + 1 (index 1) 應送出 F1 (0x3A) */
    memset(pressed, 0, sizeof(pressed));
    pressed[58] = true; /* Fn */
    pressed[1] = true;  /* 1 -> F1 */
    cfw_keymap_build_reports(&rt, &prof, pressed, 200U, boot, nkro);
    CFW_ASSERT_EQ_UINT(0x3AU, boot[2]);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x3AU));

    /* 同時按下 7 顆一般鍵：6KRO Boot 報表應回報 RollOver Error (0x01)，NKRO 全數保留 */
    memset(pressed, 0, sizeof(pressed));
    for (uint32_t i = 1U; i <= 7U; ++i) {
        pressed[i] = true; /* 1..7 */
    }
    cfw_keymap_build_reports(&rt, &prof, pressed, 300U, boot, nkro);
    CFW_ASSERT_EQ_UINT(0x01U, boot[2]);
    CFW_ASSERT_EQ_UINT(0x01U, boot[7]);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x1EU));
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x24U));
}

static void test_keymap_socd_last_input_and_neutral(void) {
    cfw_keymap_profile_t prof;
    cfw_keymap_runtime_t rt;
    cfw_keymap_profile_load_default(&prof);
    cfw_keymap_runtime_init(&rt);

    /* A (index 29) 與 D (index 31) 配對為 Snap Tap（後按覆蓋前按） */
    prof.socd_pair_count = 1U;
    prof.socd_pairs[0].key_a = 29U;
    prof.socd_pairs[0].key_b = 31U;
    prof.socd_pairs[0].mode = CFW_SOCD_LAST_INPUT;

    bool pressed[CFW_MATRIX_KEY_COUNT];
    uint8_t boot[CFW_HID_BOOT_REPORT_SIZE];
    uint8_t nkro[CFW_HID_NKRO_REPORT_SIZE];

    /* 先按 A */
    memset(pressed, 0, sizeof(pressed));
    pressed[29] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 10U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x07U));

    /* 按住 A 的同時按下 D -> D 勝出，A 被抑制 */
    pressed[31] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 20U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x07U));

    /* 放開 D -> 仍按著的 A 立即恢復 */
    pressed[31] = false;
    cfw_keymap_build_reports(&rt, &prof, pressed, 30U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x07U));

    /* 切換為 Neutral 模式：雙鍵同按應雙方皆釋放 */
    prof.socd_pairs[0].mode = CFW_SOCD_NEUTRAL;
    pressed[31] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 40U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x07U));
}

static void test_keymap_mod_tap_and_toggle(void) {
    cfw_keymap_profile_t prof;
    cfw_keymap_runtime_t rt;
    cfw_keymap_profile_load_default(&prof);
    cfw_keymap_runtime_init(&rt);

    /* CapsLock (index 28)：短按送 Esc (0x29)，長按 >= 150ms 送 LCtrl (0xE0) */
    prof.keys[28].base_keycode = 0x29U;
    prof.keys[28].hold_keycode = 0xE0U;
    prof.keys[28].hold_delay_ms = 150U;
    prof.keys[28].mode = CFW_KEY_MODE_MOD_TAP;

    /* Index 16 (W)：改為 Toggle 模式 */
    prof.keys[16].mode = CFW_KEY_MODE_TOGGLE;

    bool pressed[CFW_MATRIX_KEY_COUNT];
    uint8_t boot[CFW_HID_BOOT_REPORT_SIZE];
    uint8_t nkro[CFW_HID_NKRO_REPORT_SIZE];

    memset(pressed, 0, sizeof(pressed));
    pressed[28] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 1000U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x29U));
    CFW_ASSERT_EQ_UINT(0x00U, nkro[0]);

    /* 按住達 160ms 後改輸出 LCtrl */
    cfw_keymap_build_reports(&rt, &prof, pressed, 1160U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x29U));
    CFW_ASSERT_EQ_UINT(0x01U, nkro[0]);

    /* Toggle 鍵按一下後放開，應維持按下狀態；再按一下才解除 */
    memset(pressed, 0, sizeof(pressed));
    pressed[16] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 2000U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x1AU));

    pressed[16] = false;
    cfw_keymap_build_reports(&rt, &prof, pressed, 2050U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x1AU));

    pressed[16] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 2100U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x1AU));
}

int main(void) {
    printf("執行 Keymap / SOCD / Mod-Tap / NKRO 核心單元測試...\n");
    CFW_RUN_TEST(test_keymap_basic_fn_and_nkro_rollover);
    CFW_RUN_TEST(test_keymap_socd_last_input_and_neutral);
    CFW_RUN_TEST(test_keymap_mod_tap_and_toggle);
    CFW_TEST_SUMMARY();
}
