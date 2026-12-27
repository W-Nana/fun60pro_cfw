#include "cfw/keymap.h"
#include "test_harness.h"

#include <string.h>

static bool nkro_has_key(const uint8_t nkro[CFW_HID_NKRO_REPORT_SIZE], uint8_t kc) {
    uint8_t byte_idx = (uint8_t)(1U + (kc >> 3));
    uint8_t mask = (uint8_t)(1U << (kc & 0x07U));
    return (nkro[byte_idx] & mask) != 0U;
}

static void test_keymap_4layers_media_and_nkro_rollover(void) {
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

    /* 按住 Fn1 (index 58) + 1 (index 1) 應送出 F1 (0x3A) */
    memset(pressed, 0, sizeof(pressed));
    pressed[58] = true;
    pressed[1] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 200U, boot, nkro);
    CFW_ASSERT_EQ_UINT(0x3AU, boot[2]);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x3AU));

    /* 按住 Fn1 + L (index 37) 應輸出 Consumer 音量加 (0x00E9) */
    memset(pressed, 0, sizeof(pressed));
    pressed[58] = true;
    pressed[37] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 210U, boot, nkro);
    CFW_ASSERT_EQ_UINT(0x00E9U, rt.consumer_usage);

    /* 按住 Fn1 + T (index 19) 應觸發 Tachyon 切換事件 */
    memset(pressed, 0, sizeof(pressed));
    pressed[58] = true;
    pressed[19] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 220U, boot, nkro);
    CFW_ASSERT_TRUE(rt.tachyon_toggle_event);

    /* 測試 Fn2 Toggle 層切換 */
    prof.keys[59].base_keycode = CFW_KEYCODE_FN2_TOGGLE;
    prof.keys[2].fn2_keycode = 0x4AU; /* Home */
    memset(pressed, 0, sizeof(pressed));
    pressed[59] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 230U, boot, nkro);
    memset(pressed, 0, sizeof(pressed));
    pressed[2] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 240U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x4AU));

    /* 同時按下 7 顆一般鍵：6KRO Boot 報表應回報 RollOver Error (0x01)，NKRO 全數保留 */
    memset(pressed, 0, sizeof(pressed));
    for (uint32_t i = 1U; i <= 7U; ++i) {
        pressed[i] = true;
    }
    cfw_keymap_build_reports(&rt, &prof, pressed, 300U, boot, nkro);
    CFW_ASSERT_EQ_UINT(0x01U, boot[2]);
    CFW_ASSERT_EQ_UINT(0x01U, boot[7]);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x1EU));
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x24U));
}

static void test_keymap_socd_all_modes(void) {
    cfw_keymap_profile_t prof;
    cfw_keymap_runtime_t rt;
    cfw_keymap_profile_load_default(&prof);
    cfw_keymap_runtime_init(&rt);

    /* A (29) 與 D (31) 配對 */
    prof.socd_pair_count = 1U;
    prof.socd_pairs[0].key_a = 29U;
    prof.socd_pairs[0].key_b = 31U;
    prof.socd_pairs[0].mode = CFW_SOCD_LAST_INPUT;

    bool pressed[CFW_MATRIX_KEY_COUNT];
    uint8_t boot[CFW_HID_BOOT_REPORT_SIZE];
    uint8_t nkro[CFW_HID_NKRO_REPORT_SIZE];

    memset(pressed, 0, sizeof(pressed));
    pressed[29] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 10U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x07U));

    /* Snap Tap：同按 D -> D 勝出 */
    pressed[31] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 20U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x07U));

    /* 放開 D -> A 立即恢復 */
    pressed[31] = false;
    cfw_keymap_build_reports(&rt, &prof, pressed, 30U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x04U));

    /* Neutral：雙鍵同按皆釋放 */
    prof.socd_pairs[0].mode = CFW_SOCD_NEUTRAL;
    pressed[31] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 40U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x07U));

    /* Priority A：雙鍵同按永遠輸出 A */
    prof.socd_pairs[0].mode = CFW_SOCD_PRIORITY_A;
    cfw_keymap_build_reports(&rt, &prof, pressed, 50U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x07U));

    /* Priority B：雙鍵同按永遠輸出 B */
    prof.socd_pairs[0].mode = CFW_SOCD_PRIORITY_B;
    cfw_keymap_build_reports(&rt, &prof, pressed, 60U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x07U));
}

static void test_keymap_rappy_snappy(void) {
    cfw_keymap_profile_t prof;
    cfw_keymap_runtime_t rt;
    cfw_keymap_profile_load_default(&prof);
    cfw_keymap_runtime_init(&rt);

    /* A (29) 與 D (31) 設定 Rappy Snappy（遲滯 10 cmm） */
    prof.rappy_pair_count = 1U;
    prof.rappy_pairs[0].key_a = 29U;
    prof.rappy_pairs[0].key_b = 31U;
    prof.rappy_pairs[0].hysteresis_cmm = 10U;
    prof.rappy_pairs[0].enabled = true;

    bool pressed[CFW_MATRIX_KEY_COUNT];
    uint16_t travel[CFW_MATRIX_KEY_COUNT];
    uint8_t boot[CFW_HID_BOOT_REPORT_SIZE];
    uint8_t nkro[CFW_HID_NKRO_REPORT_SIZE];

    memset(pressed, 0, sizeof(pressed));
    memset(travel, 0, sizeof(travel));

    /* 同時按下 A (2.00mm) 與 D (1.20mm) -> A 壓得較深勝出 */
    pressed[29] = true;
    pressed[31] = true;
    travel[29] = 200U;
    travel[31] = 120U;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 10U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x07U));

    /* D 加深至 2.05mm（差異僅 5 cmm < 遲滯 10 cmm）-> 仍維持 A 避免抖動切換 */
    travel[31] = 205U;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 20U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x07U));

    /* D 加深至 2.40mm -> D 明顯更深，立即切換輸出 D */
    travel[31] = 240U;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 30U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x07U));
}

static void test_keymap_dks_four_point_actions(void) {
    cfw_keymap_profile_t prof;
    cfw_keymap_runtime_t rt;
    cfw_keymap_profile_load_default(&prof);
    cfw_keymap_runtime_init(&rt);

    /* 將 W (index 16) 設為 DKS 槽位 0：
     *   動作 0：半壓區間 Hold LShift (0xE1)（走路）
     *   動作 1：跨過 act1 即全程 Hold W (0x1A)
     *   動作 2：壓底 act2 觸發 Space (0x2C) Tap 脈衝（20 ms）
     *   動作 3：回彈離開 rel2 觸發 C (0x06) Tap 脈衝
     */
    prof.keys[16].mode = CFW_KEY_MODE_DKS;
    prof.keys[16].dks_slot = 0U;
    cfw_dks_slot_t *slot = &prof.dks_slots[0];
    slot->act1_cmm = 150U;
    slot->act2_cmm = 350U;
    slot->rel1_cmm = 300U;
    slot->rel2_cmm = 100U;
    slot->tap_duration_ms = 20U;
    slot->actions[0] = (cfw_dks_action_t){0xE1U, CFW_DKS_FLAG_PRESS_ACT1 | CFW_DKS_FLAG_HOLD, 0U};
    slot->actions[1] = (cfw_dks_action_t){
        0x1AU, CFW_DKS_FLAG_PRESS_ACT1 | CFW_DKS_FLAG_PRESS_ACT2 | CFW_DKS_FLAG_HOLD, 0U};
    slot->actions[2] = (cfw_dks_action_t){0x2CU, CFW_DKS_FLAG_PRESS_ACT2, 0U};
    slot->actions[3] = (cfw_dks_action_t){0x06U, CFW_DKS_FLAG_RELEASE_REL2, 0U};

    bool pressed[CFW_MATRIX_KEY_COUNT];
    uint16_t travel[CFW_MATRIX_KEY_COUNT];
    uint8_t boot[CFW_HID_BOOT_REPORT_SIZE];
    uint8_t nkro[CFW_HID_NKRO_REPORT_SIZE];
    memset(pressed, 0, sizeof(pressed));
    memset(travel, 0, sizeof(travel));

    /* 半壓 2.00 mm -> 應同時送 LShift + W，尚未送 Space */
    travel[16] = 200U;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 100U, boot, nkro);
    CFW_ASSERT_EQ_UINT(0x02U, nkro[0]);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x1AU));
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x2CU));

    /* 壓底 3.70 mm -> LShift 放開、維持 W、觸發 Space 脈衝 */
    travel[16] = 370U;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 110U, boot, nkro);
    CFW_ASSERT_EQ_UINT(0x00U, nkro[0]);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x1AU));
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x2CU));

    /* 脈衝過期後（+25 ms）Space 自動釋放，W 持續 */
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 135U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x1AU));
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x2CU));

    /* 完全鬆開至 0.50 mm -> W 放開並觸發回頂 C 脈衝 */
    travel[16] = 50U;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 150U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x1AU));
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x06U));
}

static void test_keymap_mod_tap_permissive_and_toggle_hold_cancel(void) {
    cfw_keymap_profile_t prof;
    cfw_keymap_runtime_t rt;
    cfw_keymap_profile_load_default(&prof);
    cfw_keymap_runtime_init(&rt);

    /* CapsLock (28)：短按釋放送 Esc (0x29)，長按 >= 150ms 或同時按他鍵送 LCtrl (0xE0) */
    prof.keys[28].base_keycode = 0x29U;
    prof.keys[28].hold_keycode = 0xE0U;
    prof.keys[28].hold_delay_ms = 150U;
    prof.keys[28].mode = CFW_KEY_MODE_MOD_TAP;

    /* W (16)：Toggle 模式（按住 >= 250ms 放開自動取消鎖存） */
    prof.keys[16].mode = CFW_KEY_MODE_TOGGLE;
    prof.keys[16].hold_delay_ms = 250U;

    bool pressed[CFW_MATRIX_KEY_COUNT];
    uint8_t boot[CFW_HID_BOOT_REPORT_SIZE];
    uint8_t nkro[CFW_HID_NKRO_REPORT_SIZE];

    /* 短按 50ms 後釋放 -> 應於釋放瞬間送出 Esc 脈衝 */
    memset(pressed, 0, sizeof(pressed));
    pressed[28] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 1000U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x29U));
    CFW_ASSERT_EQ_UINT(0x00U, nkro[0]);

    pressed[28] = false;
    cfw_keymap_build_reports(&rt, &prof, pressed, 1050U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x29U));

    /* 脈衝過期後（+25ms）自動釋放 */
    cfw_keymap_build_reports(&rt, &prof, pressed, 1075U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x29U));

    /* Permissive Hold：按下 CapsLock 後僅過 20ms 就按下 A -> 立刻轉為 LCtrl + A */
    pressed[28] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 1200U, boot, nkro);
    pressed[29] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 1220U, boot, nkro);
    CFW_ASSERT_EQ_UINT(0x01U, nkro[0]);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x04U));

    /* Toggle 輕按鎖存，再長按 300ms 放開應自動解除鎖存 */
    memset(pressed, 0, sizeof(pressed));
    pressed[16] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 2000U, boot, nkro);
    pressed[16] = false;
    cfw_keymap_build_reports(&rt, &prof, pressed, 2040U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x1AU));

    /* 重新按下並按住 300ms 後放開 -> 自動解除鎖存 */
    pressed[16] = true;
    cfw_keymap_build_reports(&rt, &prof, pressed, 2100U, boot, nkro);
    pressed[16] = false;
    cfw_keymap_build_reports(&rt, &prof, pressed, 2400U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x1AU));
}

static void test_keymap_review_regressions(void) {
    cfw_keymap_profile_t prof;
    cfw_keymap_runtime_t rt;
    cfw_keymap_profile_load_default(&prof);
    cfw_keymap_runtime_init(&rt);

    bool pressed[CFW_MATRIX_KEY_COUNT];
    uint16_t travel[CFW_MATRIX_KEY_COUNT];
    uint8_t boot[CFW_HID_BOOT_REPORT_SIZE];
    uint8_t nkro[CFW_HID_NKRO_REPORT_SIZE];
    memset(pressed, 0, sizeof(pressed));
    memset(travel, 0, sizeof(travel));

    /* 1. Mod-Tap Hold=Fn1：進入 Fn1 層後放開必須退出，絕不可鎖死 Fn1 */
    prof.keys[28].mode = CFW_KEY_MODE_MOD_TAP;
    prof.keys[28].base_keycode = 0x29U; /* Tap = Esc */
    prof.keys[28].hold_keycode = CFW_KEYCODE_FN1_HOLD;
    prof.keys[28].hold_delay_ms = 150U;

    pressed[28] = true;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 100U, boot, nkro);
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 300U, boot, nkro);
    /* 下一幀起進入 Fn1 層，按下 W(16) 應輸出 Up(0x52) */
    pressed[16] = true;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 310U, boot, nkro);
    CFW_ASSERT_EQ_UINT((uint8_t)(1U << 1), rt.active_layer_mask);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x52U));
    /* 放開 Mod-Tap 鍵與 W，下一幀必須回到 Base 層 (mask == 0) */
    pressed[28] = false;
    pressed[16] = false;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 320U, boot, nkro);
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 330U, boot, nkro);
    CFW_ASSERT_EQ_UINT(0U, rt.active_layer_mask);

    /* 2. 原生 4 點 DKS raw_points：p0=DOWN(1), p1=0, p2=UP(2), p3=0 */
    prof.keys[17].mode = CFW_KEY_MODE_DKS;
    prof.keys[17].dks_slot = 1U;
    prof.dks_slots[1].act1_cmm = 150U;
    prof.dks_slots[1].act2_cmm = 350U;
    prof.dks_slots[1].rel1_cmm = 300U;
    prof.dks_slots[1].rel2_cmm = 100U;
    prof.dks_slots[1].actions[0] = (cfw_dks_action_t){
        0x08U, CFW_DKS_FLAG_RAW_POINTS, (uint8_t)(1U | (2U << 4))}; /* E: act1 DOWN, rel1 UP */
    travel[17] = 200U;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 400U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x08U));
    travel[17] = 380U; /* 壓底仍按住 */
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 410U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x08U));
    travel[17] = 250U; /* 上行跨過 rel1 (300) -> 立即釋放 */
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 420U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x08U));

    /* 3. Rappy Snappy + SOCD Last Input 協同：雙鍵同壓底時後按勝出 */
    prof.rappy_pair_count = 1U;
    prof.rappy_pairs[0].key_a = 29U; /* A */
    prof.rappy_pairs[0].key_b = 31U; /* D */
    prof.rappy_pairs[0].hysteresis_cmm = 5U;
    prof.rappy_pairs[0].enabled = true;
    prof.rappy_pairs[0].socd_mode = CFW_SOCD_LAST_INPUT;
    memset(pressed, 0, sizeof(pressed));
    memset(travel, 0, sizeof(travel));
    pressed[29] = true;
    travel[29] = 400U;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 500U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x04U));
    /* D 隨後亦壓到底 (400 == 400) -> SOCD Last Input 介入由 D 勝出 */
    pressed[31] = true;
    travel[31] = 400U;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 510U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x07U));

    /* 4. SOCD inputBothOnBottomOut：半壓互斥，雙鍵壓底 (>=375 cmm) 同時輸出 A+D */
    prof.rappy_pair_count = 0U;
    prof.socd_pair_count = 1U;
    prof.socd_pairs[0].key_a = 29U;
    prof.socd_pairs[0].key_b = 31U;
    prof.socd_pairs[0].mode = CFW_SOCD_NEUTRAL;
    prof.socd_pairs[0].layer = 0U;
    prof.socd_pairs[0].input_both_bottom_out = true;
    prof.socd_pairs[0].bottom_out_cmm = 375U;
    travel[29] = 250U;
    travel[31] = 250U;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 520U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x07U));
    travel[29] = 390U;
    travel[31] = 390U;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 530U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x04U));
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x07U));

    /* 5. Mouse 1..5 與 System Power/Sleep 報表輸出 */
    prof.socd_pair_count = 0U;
    prof.keys[0].base_keycode = CFW_KEYCODE_MOUSE_1;
    prof.keys[1].base_keycode = CFW_KEYCODE_SYS_SLEEP;
    memset(pressed, 0, sizeof(pressed));
    pressed[0] = true;
    pressed[1] = true;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 540U, boot, nkro);
    CFW_ASSERT_EQ_UINT(0x01U, rt.mouse_buttons);
    CFW_ASSERT_EQ_UINT(0x02U, rt.system_control);

    /* 6. ModeKey 邊緣事件與切 Profile 清空跨檔狀態 */
    prof.keys[2].base_keycode = CFW_KEYCODE_MODE_TOGGLE;
    prof.keys[2].fn_keycode = CFW_KEYCODE_TRANSPARENT;
    rt.toggle_latched[16] = true;
    rt.toggled_layer_mask = (1U << 1);
    pressed[2] = true;
    cfw_keymap_build_reports_ex(&rt, &prof, pressed, travel, 550U, boot, nkro);
    CFW_ASSERT_TRUE(rt.mode_toggle_event);
    cfw_keymap_runtime_on_profile_change(&rt);
    CFW_ASSERT_TRUE(!rt.toggle_latched[16]);
    CFW_ASSERT_EQ_UINT(0U, rt.toggled_layer_mask);
    CFW_ASSERT_TRUE(!rt.has_active_timers);

    /* 7. Dirty-Driven 快路徑特徵掃描與 has_active_timers 狀態機追蹤 */
    bool has_rappy = true;
    bool has_dks = true;
    cfw_keymap_profile_t clean_prof;
    cfw_keymap_profile_load_default(&clean_prof);
    cfw_keymap_profile_scan_features(&clean_prof, &has_rappy, &has_dks);
    CFW_ASSERT_TRUE(!has_rappy);
    CFW_ASSERT_TRUE(!has_dks);

    clean_prof.rappy_pair_count = 1U;
    clean_prof.rappy_pairs[0].enabled = true;
    clean_prof.keys[5].mode = CFW_KEY_MODE_DKS;
    cfw_keymap_profile_scan_features(&clean_prof, &has_rappy, &has_dks);
    CFW_ASSERT_TRUE(has_rappy);
    CFW_ASSERT_TRUE(has_dks);

    clean_prof.keys[28].mode = CFW_KEY_MODE_MOD_TAP;
    clean_prof.keys[28].base_keycode = 0x29U;
    clean_prof.keys[28].hold_keycode = 0xE0U;
    clean_prof.keys[28].hold_delay_ms = 100U;
    memset(pressed, 0, sizeof(pressed));
    cfw_keymap_runtime_init(&rt);
    pressed[28] = true;
    cfw_keymap_build_reports_ex(&rt, &clean_prof, pressed, travel, 1000U, boot, nkro);
    CFW_ASSERT_TRUE(rt.has_active_timers); /* MODTAP_PENDING */
    pressed[28] = false;
    cfw_keymap_build_reports_ex(&rt, &clean_prof, pressed, travel, 1020U, boot, nkro);
    CFW_ASSERT_TRUE(rt.has_active_timers); /* MODTAP_TAP_PULSE */
    cfw_keymap_build_reports_ex(&rt, &clean_prof, pressed, travel, 1060U, boot, nkro);
    CFW_ASSERT_TRUE(!rt.has_active_timers); /* 脈衝過期回復 IDLE */

    /* 8. Round 1 審查回歸：profile_select_event 初始為 -1、Mod-Tap Hold=Fn 保持 active_timers、DKS 脈衝切層不斷 */
    cfw_keymap_runtime_init(&rt);
    CFW_ASSERT_EQ_INT(-1, rt.profile_select_event);
    rt.profile_select_event = 2;
    cfw_keymap_runtime_on_profile_change(&rt);
    CFW_ASSERT_EQ_INT(-1, rt.profile_select_event);

    /* Mod-Tap Hold = Fn1：剛跨越 hold_delay_ms 進入 HOLDING 當幀，has_active_timers 必須保持 true */
    cfw_keymap_profile_t fn_mt_prof;
    cfw_keymap_profile_load_default(&fn_mt_prof);
    fn_mt_prof.keys[28].mode = CFW_KEY_MODE_MOD_TAP;
    fn_mt_prof.keys[28].base_keycode = 0x29U;
    fn_mt_prof.keys[28].hold_keycode = CFW_KEYCODE_FN1_HOLD;
    fn_mt_prof.keys[28].hold_delay_ms = 100U;
    memset(pressed, 0, sizeof(pressed));
    memset(travel, 0, sizeof(travel));
    cfw_keymap_runtime_init(&rt);
    pressed[28] = true;
    cfw_keymap_build_reports_ex(&rt, &fn_mt_prof, pressed, travel, 2000U, boot, nkro);
    CFW_ASSERT_TRUE(rt.has_active_timers);
    cfw_keymap_build_reports_ex(&rt, &fn_mt_prof, pressed, travel, 2120U, boot, nkro);
    CFW_ASSERT_TRUE(rt.has_active_timers); /* 剛進 HOLDING，主迴圈下幀必定再評以生效 Fn1 */
    cfw_keymap_build_reports_ex(&rt, &fn_mt_prof, pressed, travel, 2121U, boot, nkro);
    CFW_ASSERT_EQ_UINT(1U << 1, rt.active_layer_mask);

    /* DKS 釋放邊緣 Tap 脈衝進行期間切換 Fn 層不得中斷該脈衝 */
    cfw_keymap_profile_t dks_prof;
    cfw_keymap_profile_load_default(&dks_prof);
    dks_prof.keys[16].mode = CFW_KEY_MODE_DKS;
    dks_prof.keys[16].dks_slot = 0U;
    dks_prof.dks_slots[0].tap_duration_ms = 30U;
    dks_prof.dks_slots[0].act1_cmm = 100U;
    dks_prof.dks_slots[0].act2_cmm = 300U;
    dks_prof.dks_slots[0].rel1_cmm = 250U;
    dks_prof.dks_slots[0].rel2_cmm = 80U;
    dks_prof.dks_slots[0].actions[0] = (cfw_dks_action_t){0x1AU, CFW_DKS_FLAG_RELEASE_REL2, 0U};
    dks_prof.keys[60].base_keycode = CFW_KEYCODE_FN1_HOLD;
    memset(pressed, 0, sizeof(pressed));
    memset(travel, 0, sizeof(travel));
    cfw_keymap_runtime_init(&rt);
    travel[16] = 200U;
    cfw_keymap_build_reports_ex(&rt, &dks_prof, pressed, travel, 3000U, boot, nkro);
    travel[16] = 20U; /* 跨過 REL2 -> 觸發 30ms Tap 脈衝（至 3030ms） */
    cfw_keymap_build_reports_ex(&rt, &dks_prof, pressed, travel, 3010U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x1AU));
    /* 在脈衝期間按下 Fn1 切換至第 1 層 -> 脈衝必須持續輸出直到 3030ms */
    pressed[60] = true;
    cfw_keymap_build_reports_ex(&rt, &dks_prof, pressed, travel, 3015U, boot, nkro);
    cfw_keymap_build_reports_ex(&rt, &dks_prof, pressed, travel, 3020U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x1AU));

    /* Fn+1 切換 Profile 時若先放開 Fn 再放開 1，不得漏送底層 '1' (0x1E) 鍵碼 */
    cfw_keymap_profile_t hk_prof;
    cfw_keymap_profile_load_default(&hk_prof);
    hk_prof.keys[1].base_keycode = 0x1EU;
    hk_prof.keys[1].fn_keycode = CFW_KEYCODE_PROFILE_0;
    hk_prof.keys[60].base_keycode = CFW_KEYCODE_FN1_HOLD;
    memset(pressed, 0, sizeof(pressed));
    cfw_keymap_runtime_init(&rt);
    pressed[60] = true;
    cfw_keymap_build_reports_ex(&rt, &hk_prof, pressed, NULL, 4000U, boot, nkro);
    pressed[1] = true;
    cfw_keymap_build_reports_ex(&rt, &hk_prof, pressed, NULL, 4005U, boot, nkro);
    CFW_ASSERT_EQ_INT(0, rt.profile_select_event);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x1EU));
    cfw_keymap_runtime_on_profile_change(&rt);
    /* 先放開 Fn，仍按住 1 -> 不得漏出 '1' */
    pressed[60] = false;
    cfw_keymap_build_reports_ex(&rt, &hk_prof, pressed, NULL, 4010U, boot, nkro);
    CFW_ASSERT_TRUE(!nkro_has_key(nkro, 0x1EU));
    /* 放開 1 再重新按下 1 -> 恢復正常輸出 '1' */
    pressed[1] = false;
    cfw_keymap_build_reports_ex(&rt, &hk_prof, pressed, NULL, 4015U, boot, nkro);
    pressed[1] = true;
    cfw_keymap_build_reports_ex(&rt, &hk_prof, pressed, NULL, 4020U, boot, nkro);
    CFW_ASSERT_TRUE(nkro_has_key(nkro, 0x1EU));
}

int main(void) {
    printf("執行 Wooting 60HE (v2) Keymap / DKS / Rappy Snappy / SOCD / Mod-Tap 單元測試...\n");
    CFW_RUN_TEST(test_keymap_4layers_media_and_nkro_rollover);
    CFW_RUN_TEST(test_keymap_socd_all_modes);
    CFW_RUN_TEST(test_keymap_rappy_snappy);
    CFW_RUN_TEST(test_keymap_dks_four_point_actions);
    CFW_RUN_TEST(test_keymap_mod_tap_permissive_and_toggle_hold_cancel);
    CFW_RUN_TEST(test_keymap_review_regressions);
    CFW_TEST_SUMMARY();
}
