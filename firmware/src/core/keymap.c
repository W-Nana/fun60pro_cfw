#include "cfw/keymap.h"

#include "cfw/board_tables.h"

#include <stddef.h>
#include <string.h>

static bool is_modifier_keycode(uint8_t kc) {
    return (kc >= 0xE0U && kc <= 0xE7U);
}

static void add_keycode_to_reports(uint8_t kc, uint8_t boot_report[CFW_HID_BOOT_REPORT_SIZE],
                                   uint8_t nkro_report[CFW_HID_NKRO_REPORT_SIZE], uint8_t *boot_idx,
                                   bool *boot_overflow) {
    if (kc == CFW_KEYCODE_TRANSPARENT || kc == CFW_KEYCODE_FN_HOLD) {
        return;
    }

    if (is_modifier_keycode(kc)) {
        uint8_t mask = (uint8_t)(1U << (kc - 0xE0U));
        boot_report[0] |= mask;
        nkro_report[0] |= mask;
        return;
    }

    /* NKRO bitmap 涵蓋 HID Usage 0x00 .. 0xD7（27 bytes × 8 bits = 216 bits） */
    if (kc < 216U) {
        uint8_t byte_idx = (uint8_t)(1U + (kc >> 3));
        uint8_t bit_mask = (uint8_t)(1U << (kc & 0x07U));
        nkro_report[byte_idx] |= bit_mask;
    }

    /* 6KRO Boot 報表最多容納 6 顆一般鍵碼，避免重複填入 */
    for (uint8_t i = 2U; i < (uint8_t)(2U + *boot_idx); ++i) {
        if (boot_report[i] == kc) {
            return;
        }
    }

    if (*boot_idx < 6U) {
        boot_report[2U + *boot_idx] = kc;
        (*boot_idx)++;
    } else {
        *boot_overflow = true;
    }
}

void cfw_keymap_profile_load_default(cfw_keymap_profile_t *profile) {
    if (profile == NULL) {
        return;
    }
    memset(profile, 0, sizeof(*profile));

    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        uint8_t def_kc = CFW_BOARD_DEFAULT_KEYCODES[i];
        profile->keys[i].base_keycode = (def_kc == 0x00U) ? CFW_KEYCODE_FN_HOLD : def_kc;
        profile->keys[i].fn_keycode = CFW_KEYCODE_TRANSPARENT;
        profile->keys[i].hold_keycode = CFW_KEYCODE_TRANSPARENT;
        profile->keys[i].hold_delay_ms = 200U;
        profile->keys[i].mode = CFW_KEY_MODE_NORMAL;
    }

    /* 常見 60% 預設 Fn 層：Esc->`、1..= -> F1..F12、Backspace->Delete、WASD->方向鍵 */
    if (CFW_MATRIX_KEY_COUNT >= 14U) {
        profile->keys[0].fn_keycode = 0x35U; /* Grave/Tilde */
        for (uint32_t n = 1U; n <= 12U; ++n) {
            profile->keys[n].fn_keycode = (uint8_t)(0x3AU + (n - 1U)); /* F1..F12 */
        }
        profile->keys[13].fn_keycode = 0x4CU; /* Delete */
    }
    if (CFW_MATRIX_KEY_COUNT >= 31U) {
        profile->keys[16].fn_keycode = 0x52U; /* W -> Up */
        profile->keys[29].fn_keycode = 0x50U; /* A -> Left */
        profile->keys[30].fn_keycode = 0x51U; /* S -> Down */
        profile->keys[31].fn_keycode = 0x4FU; /* D -> Right */
    }
}

void cfw_keymap_runtime_init(cfw_keymap_runtime_t *rt) {
    if (rt == NULL) {
        return;
    }
    memset(rt, 0, sizeof(*rt));
}

void cfw_keymap_build_reports(cfw_keymap_runtime_t *rt, const cfw_keymap_profile_t *profile,
                              const bool *raw_pressed, uint32_t now_ms,
                              uint8_t boot_report[CFW_HID_BOOT_REPORT_SIZE],
                              uint8_t nkro_report[CFW_HID_NKRO_REPORT_SIZE]) {
    if (boot_report != NULL) {
        memset(boot_report, 0, CFW_HID_BOOT_REPORT_SIZE);
    }
    if (nkro_report != NULL) {
        memset(nkro_report, 0, CFW_HID_NKRO_REPORT_SIZE);
    }
    if (rt == NULL || profile == NULL || raw_pressed == NULL || boot_report == NULL ||
        nkro_report == NULL) {
        return;
    }

    bool effective[CFW_MATRIX_KEY_COUNT];

    /* 步驟 1：更新按壓時間戳與 Toggle 鎖存狀態 */
    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        bool curr = raw_pressed[i];
        bool prev = rt->prev_raw[i];
        if (curr && !prev) {
            rt->press_timestamp_ms[i] = now_ms;
            if (profile->keys[i].mode == CFW_KEY_MODE_TOGGLE) {
                rt->toggle_latched[i] = !rt->toggle_latched[i];
            }
        }
        effective[i] =
            (profile->keys[i].mode == CFW_KEY_MODE_TOGGLE) ? rt->toggle_latched[i] : curr;
    }

    /* 步驟 2：執行 SOCD（Snap Tap / Neutral / First Input）仲裁 */
    uint8_t pair_count = profile->socd_pair_count;
    if (pair_count > CFW_MAX_SOCD_PAIRS) {
        pair_count = CFW_MAX_SOCD_PAIRS;
    }
    for (uint8_t p = 0U; p < pair_count; ++p) {
        const cfw_socd_pair_t *pair = &profile->socd_pairs[p];
        if (pair->mode == CFW_SOCD_OFF || pair->key_a >= CFW_MATRIX_KEY_COUNT ||
            pair->key_b >= CFW_MATRIX_KEY_COUNT || pair->key_a == pair->key_b) {
            continue;
        }
        uint8_t a = pair->key_a;
        uint8_t b = pair->key_b;
        bool a_on = effective[a];
        bool b_on = effective[b];
        bool a_edge = raw_pressed[a] && !rt->prev_raw[a];
        bool b_edge = raw_pressed[b] && !rt->prev_raw[b];

        if (a_on && !b_on) {
            rt->socd_last_winner[p] = 1U;
        } else if (b_on && !a_on) {
            rt->socd_last_winner[p] = 2U;
        } else if (!a_on && !b_on) {
            rt->socd_last_winner[p] = 0U;
        } else {
            /* 雙鍵同時按下 */
            if (pair->mode == CFW_SOCD_LAST_INPUT) {
                if (a_edge && !b_edge) {
                    rt->socd_last_winner[p] = 1U;
                } else if (b_edge && !a_edge) {
                    rt->socd_last_winner[p] = 2U;
                }
                if (rt->socd_last_winner[p] == 1U) {
                    effective[b] = false;
                } else if (rt->socd_last_winner[p] == 2U) {
                    effective[a] = false;
                }
            } else if (pair->mode == CFW_SOCD_NEUTRAL) {
                effective[a] = false;
                effective[b] = false;
            } else if (pair->mode == CFW_SOCD_FIRST_INPUT) {
                if (rt->socd_last_winner[p] == 1U) {
                    effective[b] = false;
                } else if (rt->socd_last_winner[p] == 2U) {
                    effective[a] = false;
                }
            }
        }
    }

    /* 記錄本幀原始按壓供下一幀邊緣偵測 */
    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        rt->prev_raw[i] = raw_pressed[i];
    }

    if (rt->reports_disabled) {
        return;
    }

    /* 步驟 3：偵測 Fn 層是否被按住 */
    bool fn_active = false;
    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        if (effective[i] && profile->keys[i].base_keycode == CFW_KEYCODE_FN_HOLD) {
            fn_active = true;
            break;
        }
    }

    /* 步驟 4：建構 6KRO Boot 與 28B NKRO HID 報表 */
    uint8_t boot_idx = 0U;
    bool boot_overflow = false;
    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        if (!effective[i]) {
            continue;
        }
        const cfw_key_binding_t *bind = &profile->keys[i];
        uint8_t kc = bind->base_keycode;

        if (fn_active && bind->fn_keycode != CFW_KEYCODE_TRANSPARENT) {
            kc = bind->fn_keycode;
        } else if (bind->mode == CFW_KEY_MODE_MOD_TAP &&
                   bind->hold_keycode != CFW_KEYCODE_TRANSPARENT) {
            uint32_t held_ms = now_ms - rt->press_timestamp_ms[i];
            if (held_ms >= (uint32_t)bind->hold_delay_ms) {
                kc = bind->hold_keycode;
            }
        }

        add_keycode_to_reports(kc, boot_report, nkro_report, &boot_idx, &boot_overflow);
    }

    /* Boot 協定規範：超過 6 鍵時填入 RollOver Error (0x01) */
    if (boot_overflow) {
        memset(&boot_report[2], 0x01, 6U);
    }
}
