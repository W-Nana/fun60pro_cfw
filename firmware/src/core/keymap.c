#include "cfw/keymap.h"

#include "cfw/board_tables.h"

#include <stddef.h>
#include <string.h>

enum {
    MODTAP_IDLE = 0U,
    MODTAP_PENDING = 1U,
    MODTAP_HOLDING = 2U,
    MODTAP_TAP_PULSE = 3U,
};

enum {
    DKS_STAGE_IDLE = 0U,
    DKS_STAGE_PAST_ACT1 = 1U,
    DKS_STAGE_PAST_ACT2 = 2U,
};

static bool is_modifier_keycode(uint8_t kc) {
    return (kc >= 0xE0U && kc <= 0xE7U);
}

static bool is_special_keycode(uint8_t kc) {
    return (kc >= 0xC0U && kc <= 0xD5U) || (kc >= 0xE8U && kc <= 0xFEU);
}

static uint16_t special_to_consumer_usage(uint8_t kc) {
    switch (kc) {
    case CFW_KEYCODE_MEDIA_MUTE:
        return 0x00E2U;
    case CFW_KEYCODE_MEDIA_VOL_UP:
        return 0x00E9U;
    case CFW_KEYCODE_MEDIA_VOL_DOWN:
        return 0x00EAU;
    case CFW_KEYCODE_MEDIA_PLAY_PAUSE:
        return 0x00CDU;
    case CFW_KEYCODE_MEDIA_NEXT:
        return 0x00B5U;
    case CFW_KEYCODE_MEDIA_PREV:
        return 0x00B6U;
    case CFW_KEYCODE_MEDIA_STOP:
        return 0x00B7U;
    case CFW_KEYCODE_MEDIA_CTRL_PANEL:
        return 0x0183U;
    case CFW_KEYCODE_MEDIA_CALC:
        return 0x0192U;
    case CFW_KEYCODE_MEDIA_EMAIL:
        return 0x018AU;
    case CFW_KEYCODE_MEDIA_BROWSER:
        return 0x0194U;
    case CFW_KEYCODE_MEDIA_HOME:
        return 0x0223U;
    case CFW_KEYCODE_MEDIA_SEARCH:
        return 0x0221U;
    case CFW_KEYCODE_MEDIA_BACK:
        return 0x0224U;
    case CFW_KEYCODE_MEDIA_FORWARD:
        return 0x0225U;
    case CFW_KEYCODE_MEDIA_REFRESH:
        return 0x0227U;
    case CFW_KEYCODE_MEDIA_BOOKMARKS:
        return 0x022AU;
    case CFW_KEYCODE_MEDIA_MISSION_CTRL:
        return 0x029FU;
    case CFW_KEYCODE_MEDIA_LAUNCHPAD:
        return 0x02A2U;
    case CFW_KEYCODE_DISP_BRIGHT_DOWN:
        return 0x0070U;
    case CFW_KEYCODE_DISP_BRIGHT_UP:
        return 0x006FU;
    default:
        return 0U;
    }
}

static uint8_t highest_active_layer(uint8_t layer_mask) {
    if ((layer_mask & (1U << 3)) != 0U) {
        return 3U;
    }
    if ((layer_mask & (1U << 2)) != 0U) {
        return 2U;
    }
    if ((layer_mask & (1U << 1)) != 0U) {
        return 1U;
    }
    return 0U;
}

static void add_keycode_to_reports(uint8_t kc, uint8_t boot_report[CFW_HID_BOOT_REPORT_SIZE],
                                   uint8_t nkro_report[CFW_HID_NKRO_REPORT_SIZE], uint8_t *boot_idx,
                                   bool *boot_overflow, uint16_t *consumer_usage,
                                   uint8_t *mouse_buttons, uint8_t *system_control) {
    if (kc == CFW_KEYCODE_TRANSPARENT) {
        return;
    }

    if (is_special_keycode(kc)) {
        if (kc >= CFW_KEYCODE_MOUSE_1 && kc <= CFW_KEYCODE_MOUSE_5) {
            if (mouse_buttons != NULL) {
                *mouse_buttons |= (uint8_t)(1U << (kc - CFW_KEYCODE_MOUSE_1));
            }
            return;
        }
        if (kc == CFW_KEYCODE_SYS_POWER) {
            if (system_control != NULL) {
                *system_control |= 0x01U;
            }
            return;
        }
        if (kc == CFW_KEYCODE_SYS_SLEEP) {
            if (system_control != NULL) {
                *system_control |= 0x02U;
            }
            return;
        }
        uint16_t cu = special_to_consumer_usage(kc);
        if (cu != 0U && consumer_usage != NULL) {
            *consumer_usage = cu;
        }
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

static uint8_t resolve_layered_keycode(const cfw_key_binding_t *bind, uint8_t active_layer_mask) {
    if ((active_layer_mask & (1U << 3)) != 0U && bind->fn3_keycode != CFW_KEYCODE_TRANSPARENT) {
        return bind->fn3_keycode;
    }
    if ((active_layer_mask & (1U << 2)) != 0U && bind->fn2_keycode != CFW_KEYCODE_TRANSPARENT) {
        return bind->fn2_keycode;
    }
    if ((active_layer_mask & (1U << 1)) != 0U && bind->fn_keycode != CFW_KEYCODE_TRANSPARENT) {
        return bind->fn_keycode;
    }
    return bind->base_keycode;
}

static void process_dks_key(cfw_keymap_runtime_t *rt, uint32_t key_idx, const cfw_dks_slot_t *slot,
                            uint16_t travel, uint32_t now_ms,
                            uint8_t boot_report[CFW_HID_BOOT_REPORT_SIZE],
                            uint8_t nkro_report[CFW_HID_NKRO_REPORT_SIZE], uint8_t *boot_idx,
                            bool *boot_overflow, uint16_t *consumer_usage, uint8_t *mouse_buttons,
                            uint8_t *system_control) {
    uint8_t stage = rt->dks_stage[key_idx];
    uint8_t edge_mask = 0U;

    /* 4 觸發點狀態機：下行跨過 act1 / act2，上行離開 rel1 / rel2 */
    if (stage == DKS_STAGE_IDLE) {
        if (travel >= slot->act1_cmm) {
            edge_mask |= CFW_DKS_FLAG_PRESS_ACT1;
            stage = DKS_STAGE_PAST_ACT1;
            if (travel >= slot->act2_cmm) {
                edge_mask |= CFW_DKS_FLAG_PRESS_ACT2;
                stage = DKS_STAGE_PAST_ACT2;
            }
        }
    } else if (stage == DKS_STAGE_PAST_ACT1) {
        if (travel >= slot->act2_cmm) {
            edge_mask |= CFW_DKS_FLAG_PRESS_ACT2;
            stage = DKS_STAGE_PAST_ACT2;
        } else if (travel <= slot->rel2_cmm) {
            edge_mask |= CFW_DKS_FLAG_RELEASE_REL2;
            stage = DKS_STAGE_IDLE;
        }
    } else {
        /* DKS_STAGE_PAST_ACT2 */
        if (travel <= slot->rel1_cmm) {
            edge_mask |= CFW_DKS_FLAG_RELEASE_REL1;
            stage = DKS_STAGE_PAST_ACT1;
            if (travel <= slot->rel2_cmm) {
                edge_mask |= CFW_DKS_FLAG_RELEASE_REL2;
                stage = DKS_STAGE_IDLE;
            }
        }
    }
    rt->dks_stage[key_idx] = stage;

    uint32_t pulse_ms = (slot->tap_duration_ms > 0U) ? (uint32_t)slot->tap_duration_ms : 20UL;

    for (uint32_t a = 0U; a < CFW_DKS_ACTIONS_PER_SLOT; ++a) {
        const cfw_dks_action_t *act = &slot->actions[a];
        if (act->keycode == CFW_KEYCODE_TRANSPARENT ||
            (act->flags == 0U && act->raw_points == 0U)) {
            continue;
        }

        bool active = false;
        if ((act->flags & CFW_DKS_FLAG_RAW_POINTS) != 0U) {
            /* Wootility 原生 4 點 2-bit 狀態機（0=不變, 1=DOWN, 2=UP, 3=SINGLE 脈衝） */
            uint8_t pts[4] = {
                (uint8_t)(act->raw_points & 0x03U),
                (uint8_t)((act->raw_points >> 2) & 0x03U),
                (uint8_t)((act->raw_points >> 4) & 0x03U),
                (uint8_t)((act->raw_points >> 6) & 0x03U),
            };
            const uint8_t edge_bits[4] = {
                CFW_DKS_FLAG_PRESS_ACT1,
                CFW_DKS_FLAG_PRESS_ACT2,
                CFW_DKS_FLAG_RELEASE_REL1,
                CFW_DKS_FLAG_RELEASE_REL2,
            };
            uint8_t hbit = (uint8_t)(1U << a);
            for (uint32_t p = 0U; p < 4U; ++p) {
                if ((edge_mask & edge_bits[p]) == 0U) {
                    continue;
                }
                if (pts[p] == 1U) {
                    rt->dks_hold_mask[key_idx] |= hbit;
                } else if (pts[p] == 2U) {
                    rt->dks_hold_mask[key_idx] &= (uint8_t)(~hbit);
                } else if (pts[p] == 3U) {
                    rt->dks_pulse_until_ms[key_idx][a] = now_ms + pulse_ms;
                }
            }
            /* 完全釋放回頂端時強制清除保持位元，避免卡鍵 */
            if (stage == DKS_STAGE_IDLE) {
                rt->dks_hold_mask[key_idx] &= (uint8_t)(~hbit);
            }
            if ((rt->dks_hold_mask[key_idx] & hbit) != 0U) {
                active = true;
            }
            if (rt->dks_pulse_until_ms[key_idx][a] != 0UL) {
                if ((int32_t)(rt->dks_pulse_until_ms[key_idx][a] - now_ms) > 0) {
                    active = true;
                } else {
                    rt->dks_pulse_until_ms[key_idx][a] = 0UL;
                }
            }
        } else if ((act->flags & CFW_DKS_FLAG_HOLD) != 0U) {
            /* Hold 模式：依勾選觸發點對應之區間決定持續按住 */
            bool hold_act1 = ((act->flags & CFW_DKS_FLAG_PRESS_ACT1) != 0U);
            bool hold_act2 = ((act->flags & CFW_DKS_FLAG_PRESS_ACT2) != 0U);
            if (hold_act1 && hold_act2) {
                active = (stage >= DKS_STAGE_PAST_ACT1);
            } else if (hold_act1) {
                /* 只在半壓區間保持（常見：半壓走路，壓底切換跑步） */
                active = (stage == DKS_STAGE_PAST_ACT1);
            } else if (hold_act2) {
                /* 壓底區間保持 */
                active = (stage == DKS_STAGE_PAST_ACT2);
            }
        } else {
            /* Tap 脈衝模式：在任一勾選邊緣觸發單次脈衝 */
            if ((edge_mask & (act->flags & 0x0FU)) != 0U) {
                rt->dks_pulse_until_ms[key_idx][a] = now_ms + pulse_ms;
            }
            if (rt->dks_pulse_until_ms[key_idx][a] != 0UL) {
                if ((int32_t)(rt->dks_pulse_until_ms[key_idx][a] - now_ms) > 0) {
                    active = true;
                } else {
                    rt->dks_pulse_until_ms[key_idx][a] = 0UL;
                }
            }
        }

        if (active) {
            add_keycode_to_reports(act->keycode, boot_report, nkro_report, boot_idx, boot_overflow,
                                   consumer_usage, mouse_buttons, system_control);
        }
    }
}

static int find_key_by_base_hid(const cfw_keymap_profile_t *profile, uint8_t hid) {
    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        if (profile->keys[i].base_keycode == hid) {
            return (int)i;
        }
    }
    return -1;
}

static void set_fn_by_base_hid(cfw_keymap_profile_t *profile, uint8_t hid, uint8_t fn_kc) {
    int idx = find_key_by_base_hid(profile, hid);
    if (idx >= 0) {
        profile->keys[idx].fn_keycode = fn_kc;
    }
}

void cfw_keymap_profile_load_default(cfw_keymap_profile_t *profile) {
    if (profile == NULL) {
        return;
    }
    memset(profile, 0, sizeof(*profile));

    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        uint8_t def_kc = CFW_BOARD_DEFAULT_KEYCODES[i];
        profile->keys[i].base_keycode = (def_kc == 0x00U) ? CFW_KEYCODE_FN1_HOLD : def_kc;
        profile->keys[i].fn_keycode = CFW_KEYCODE_TRANSPARENT;
        profile->keys[i].fn2_keycode = CFW_KEYCODE_TRANSPARENT;
        profile->keys[i].fn3_keycode = CFW_KEYCODE_TRANSPARENT;
        profile->keys[i].hold_keycode = CFW_KEYCODE_TRANSPARENT;
        profile->keys[i].dks_slot = 0U;
        profile->keys[i].hold_delay_ms = 200U;
        profile->keys[i].mode = CFW_KEY_MODE_NORMAL;
    }

    for (uint32_t s = 0U; s < CFW_MAX_DKS_SLOTS; ++s) {
        profile->dks_slots[s].act1_cmm = 150U;
        profile->dks_slots[s].act2_cmm = 360U;
        profile->dks_slots[s].rel1_cmm = 320U;
        profile->dks_slots[s].rel2_cmm = 100U;
        profile->dks_slots[s].tap_duration_ms = 20U;
    }

    /* 通用預設 Fn1 層（依實體 HID 鍵碼自動定位，60%/68%/75% M1 V5 TMR 皆精準對應） */
    set_fn_by_base_hid(profile, 0x29U, 0x35U); /* Esc -> Grave/Tilde */
    if (find_key_by_base_hid(profile, 0x3AU) < 0) {
        /* 60% 無實體 F 列時將 1..= 映射為 F1..F12 */
        static const uint8_t k_num_row[12] = {0x1EU, 0x1FU, 0x20U, 0x21U, 0x22U, 0x23U,
                                              0x24U, 0x25U, 0x26U, 0x27U, 0x2DU, 0x2EU};
        for (uint32_t n = 0U; n < 12U; ++n) {
            set_fn_by_base_hid(profile, k_num_row[n], (uint8_t)(0x3AU + n));
        }
    } else {
        /* 75%/TKL 具備實體 F 列時，Fn+1..4 直切 4 組板載 Profile */
        set_fn_by_base_hid(profile, 0x1EU, CFW_KEYCODE_PROFILE_0);
        set_fn_by_base_hid(profile, 0x1FU, CFW_KEYCODE_PROFILE_1);
        set_fn_by_base_hid(profile, 0x20U, CFW_KEYCODE_PROFILE_2);
        set_fn_by_base_hid(profile, 0x21U, CFW_KEYCODE_PROFILE_3);
    }
    set_fn_by_base_hid(profile, 0x2AU, 0x4CU); /* Backspace -> Delete */
    set_fn_by_base_hid(profile, 0x1AU, 0x52U); /* W -> Up */
    set_fn_by_base_hid(profile, 0x04U, 0x50U); /* A -> Left */
    set_fn_by_base_hid(profile, 0x16U, 0x51U); /* S -> Down */
    set_fn_by_base_hid(profile, 0x07U, 0x4FU); /* D -> Right */
    set_fn_by_base_hid(profile, 0x0CU, CFW_KEYCODE_MEDIA_PREV);       /* I -> 上一首 */
    set_fn_by_base_hid(profile, 0x12U, CFW_KEYCODE_MEDIA_PLAY_PAUSE); /* O -> 播放/暫停 */
    set_fn_by_base_hid(profile, 0x13U, CFW_KEYCODE_MEDIA_NEXT);       /* P -> 下一首 */
    set_fn_by_base_hid(profile, 0x0DU, CFW_KEYCODE_MEDIA_MUTE);       /* J -> 靜音 */
    set_fn_by_base_hid(profile, 0x0EU, CFW_KEYCODE_MEDIA_VOL_DOWN);   /* K -> 音量減 */
    set_fn_by_base_hid(profile, 0x0FU, CFW_KEYCODE_MEDIA_VOL_UP);     /* L -> 音量加 */
    set_fn_by_base_hid(profile, 0x17U, CFW_KEYCODE_TACHYON_TOGGLE);   /* T -> 切換 Tachyon Mode */
    set_fn_by_base_hid(profile, 0x31U, CFW_KEYCODE_PROFILE_NEXT);     /* \ -> 切換下一組 Profile */
}

void cfw_keymap_runtime_init(cfw_keymap_runtime_t *rt) {
    if (rt == NULL) {
        return;
    }
    memset(rt, 0, sizeof(*rt));
    rt->profile_select_event = -1;
}

void cfw_keymap_runtime_on_profile_change(cfw_keymap_runtime_t *rt) {
    if (rt == NULL) {
        return;
    }
    memset(rt->toggle_latched, 0, sizeof(rt->toggle_latched));
    memset(rt->modtap_state, 0, sizeof(rt->modtap_state));
    memset(rt->modtap_pulse_until_ms, 0, sizeof(rt->modtap_pulse_until_ms));
    memset(rt->dks_stage, 0, sizeof(rt->dks_stage));
    memset(rt->dks_hold_mask, 0, sizeof(rt->dks_hold_mask));
    memset(rt->dks_pulse_until_ms, 0, sizeof(rt->dks_pulse_until_ms));
    memset(rt->socd_last_winner, 0, sizeof(rt->socd_last_winner));
    memset(rt->rappy_last_winner, 0, sizeof(rt->rappy_last_winner));
    rt->toggled_layer_mask = 0U;
    rt->active_layer_mask = 0U;
    rt->consumer_usage = 0U;
    rt->mouse_buttons = 0U;
    rt->system_control = 0U;
    rt->profile_select_event = -1;
    rt->brightness_delta_event = 0;
    rt->profile_next_event = false;
    rt->mode_toggle_event = false;
    rt->tachyon_toggle_event = false;
    rt->has_active_timers = false;
}

void cfw_keymap_profile_scan_features(const cfw_keymap_profile_t *profile, bool *out_has_rappy,
                                      bool *out_has_dks) {
    bool has_rappy = false;
    bool has_dks = false;
    if (profile != NULL) {
        uint8_t rp_cnt = profile->rappy_pair_count;
        if (rp_cnt > CFW_MAX_RAPPY_PAIRS) {
            rp_cnt = CFW_MAX_RAPPY_PAIRS;
        }
        for (uint8_t r = 0U; r < rp_cnt; ++r) {
            if (profile->rappy_pairs[r].enabled) {
                has_rappy = true;
                break;
            }
        }
        for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
            if (profile->keys[i].mode == CFW_KEY_MODE_DKS) {
                has_dks = true;
                break;
            }
        }
    }
    if (out_has_rappy != NULL) {
        *out_has_rappy = has_rappy;
    }
    if (out_has_dks != NULL) {
        *out_has_dks = has_dks;
    }
}

void cfw_keymap_build_reports_ex(cfw_keymap_runtime_t *rt, const cfw_keymap_profile_t *profile,
                                 const bool *raw_pressed, const uint16_t *travel_cmm,
                                 uint32_t now_ms, uint8_t boot_report[CFW_HID_BOOT_REPORT_SIZE],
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

    rt->consumer_usage = 0U;
    rt->mouse_buttons = 0U;
    rt->system_control = 0U;
    rt->profile_select_event = -1;
    rt->brightness_delta_event = 0;
    rt->profile_next_event = false;
    rt->mode_toggle_event = false;
    rt->tachyon_toggle_event = false;

    /* 步驟 0：先計算 4 層活躍遮罩（Toggle 邊緣 + Hold 鍵 + Mod-Tap Hold 層），供各層 AKC 精確判定 */
    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        bool rising = raw_pressed[i] && !rt->prev_raw[i];
        uint8_t base_kc = profile->keys[i].base_keycode;
        if (rising) {
            if (base_kc == CFW_KEYCODE_FN1_TOGGLE) {
                rt->toggled_layer_mask ^= (uint8_t)(1U << 1);
            } else if (base_kc == CFW_KEYCODE_FN2_TOGGLE) {
                rt->toggled_layer_mask ^= (uint8_t)(1U << 2);
            } else if (base_kc == CFW_KEYCODE_FN3_TOGGLE) {
                rt->toggled_layer_mask ^= (uint8_t)(1U << 3);
            }
        }
    }
    uint8_t active_layer_mask = rt->toggled_layer_mask;
    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        bool curr = raw_pressed[i];
        uint8_t base_kc = profile->keys[i].base_keycode;
        uint8_t hold_kc = profile->keys[i].hold_keycode;
        bool mt_holding = (profile->keys[i].mode == CFW_KEY_MODE_MOD_TAP &&
                           rt->modtap_state[i] == MODTAP_HOLDING && curr);
        if (curr) {
            if (base_kc == CFW_KEYCODE_FN1_HOLD ||
                (mt_holding && hold_kc == CFW_KEYCODE_FN1_HOLD)) {
                active_layer_mask |= (1U << 1);
            } else if (base_kc == CFW_KEYCODE_FN2_HOLD ||
                       (mt_holding && hold_kc == CFW_KEYCODE_FN2_HOLD)) {
                active_layer_mask |= (1U << 2);
            } else if (base_kc == CFW_KEYCODE_FN3_HOLD ||
                       (mt_holding && hold_kc == CFW_KEYCODE_FN3_HOLD)) {
                active_layer_mask |= (1U << 3);
            }
        }
    }
    rt->active_layer_mask = active_layer_mask;
    uint8_t cur_layer = highest_active_layer(active_layer_mask);

    bool effective[CFW_MATRIX_KEY_COUNT];
    bool any_other_rising_edge = false;
    uint32_t rising_edge_count = 0U;
    uint32_t first_rising_idx = CFW_MATRIX_KEY_COUNT;

    /* 步驟 1：統計新按下邊緣、更新時間戳、Toggle 鎖存（依 akc_layer 生效並支援長按放開自動取消） */
    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        bool curr = raw_pressed[i];
        bool prev = rt->prev_raw[i];
        if (!curr) {
            rt->hotkey_consumed[i] = false;
        }
        const cfw_key_binding_t *bind = &profile->keys[i];
        bool toggle_on_layer = (bind->mode == CFW_KEY_MODE_TOGGLE && bind->akc_layer == cur_layer);

        if (curr && !prev) {
            rt->press_timestamp_ms[i] = now_ms;
            rising_edge_count++;
            if (first_rising_idx == CFW_MATRIX_KEY_COUNT) {
                first_rising_idx = i;
            }
            if (toggle_on_layer) {
                rt->toggle_latched[i] = !rt->toggle_latched[i];
            }
        } else if (!curr && prev) {
            /* Wooting Toggle Key 行為：若按住超過 hold_delay_ms 後放開，自動解除鎖存防誤觸 */
            if (toggle_on_layer && bind->hold_delay_ms > 0U) {
                uint32_t held_ms = now_ms - rt->press_timestamp_ms[i];
                if (held_ms >= (uint32_t)bind->hold_delay_ms) {
                    rt->toggle_latched[i] = false;
                }
            }
        }

        effective[i] = toggle_on_layer ? rt->toggle_latched[i] : curr;
    }

    /* 步驟 2：Rappy Snappy（雙鍵物理深度優先仲裁，支援層級與附帶 SOCD 協同） */
    if (travel_cmm != NULL) {
        uint8_t rp_count = profile->rappy_pair_count;
        if (rp_count > CFW_MAX_RAPPY_PAIRS) {
            rp_count = CFW_MAX_RAPPY_PAIRS;
        }
        for (uint8_t r = 0U; r < rp_count; ++r) {
            const cfw_rappy_pair_t *rp = &profile->rappy_pairs[r];
            if (!rp->enabled || rp->layer != cur_layer || rp->key_a >= CFW_MATRIX_KEY_COUNT ||
                rp->key_b >= CFW_MATRIX_KEY_COUNT || rp->key_a == rp->key_b) {
                continue;
            }
            uint8_t a = rp->key_a;
            uint8_t b = rp->key_b;
            bool a_on = effective[a];
            bool b_on = effective[b];

            if (a_on && !b_on) {
                rt->rappy_last_winner[r] = 1U;
            } else if (b_on && !a_on) {
                rt->rappy_last_winner[r] = 2U;
            } else if (!a_on && !b_on) {
                rt->rappy_last_winner[r] = 0U;
            } else {
                uint16_t ta = travel_cmm[a];
                uint16_t tb = travel_cmm[b];
                uint16_t hyst = (uint16_t)rp->hysteresis_cmm;
                bool a_edge = raw_pressed[a] && !rt->prev_raw[a];
                bool b_edge = raw_pressed[b] && !rt->prev_raw[b];
                bool neutral = false;
                if (ta >= (uint16_t)(tb + hyst) && ta > tb) {
                    rt->rappy_last_winner[r] = 1U;
                } else if (tb >= (uint16_t)(ta + hyst) && tb > ta) {
                    rt->rappy_last_winner[r] = 2U;
                } else if (rp->socd_mode != CFW_SOCD_OFF) {
                    /* 深度相同或雙雙壓底時，由附帶的 SOCD 模式裁決勝出者 */
                    if (rp->socd_mode == CFW_SOCD_LAST_INPUT) {
                        if (a_edge && !b_edge) {
                            rt->rappy_last_winner[r] = 1U;
                        } else if (b_edge && !a_edge) {
                            rt->rappy_last_winner[r] = 2U;
                        }
                    } else if (rp->socd_mode == CFW_SOCD_NEUTRAL) {
                        neutral = true;
                    } else if (rp->socd_mode == CFW_SOCD_PRIORITY_A) {
                        rt->rappy_last_winner[r] = 1U;
                    } else if (rp->socd_mode == CFW_SOCD_PRIORITY_B) {
                        rt->rappy_last_winner[r] = 2U;
                    }
                } else if (rt->rappy_last_winner[r] == 0U) {
                    rt->rappy_last_winner[r] = (ta >= tb) ? 1U : 2U;
                }

                if (neutral) {
                    effective[a] = false;
                    effective[b] = false;
                } else if (rt->rappy_last_winner[r] == 1U) {
                    effective[b] = false;
                } else if (rt->rappy_last_winner[r] == 2U) {
                    effective[a] = false;
                }
            }
        }
    }

    /* 步驟 3：執行 SOCD / Snappy Tappy（4 模式 + 層級 + 壓底雙鍵同時輸出） */
    uint8_t pair_count = profile->socd_pair_count;
    if (pair_count > CFW_MAX_SOCD_PAIRS) {
        pair_count = CFW_MAX_SOCD_PAIRS;
    }
    for (uint8_t p = 0U; p < pair_count; ++p) {
        const cfw_socd_pair_t *pair = &profile->socd_pairs[p];
        if (pair->mode == CFW_SOCD_OFF || pair->layer != cur_layer ||
            pair->key_a >= CFW_MATRIX_KEY_COUNT || pair->key_b >= CFW_MATRIX_KEY_COUNT ||
            pair->key_a == pair->key_b) {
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
            /* 若啟用壓底雙鍵同時輸出且兩鍵均已壓至底端，直接保留雙鍵 */
            uint16_t bo_thresh = (pair->bottom_out_cmm > 0U) ? pair->bottom_out_cmm : 370U;
            if (pair->input_both_bottom_out && travel_cmm != NULL && travel_cmm[a] >= bo_thresh &&
                travel_cmm[b] >= bo_thresh) {
                continue;
            }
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
            } else if (pair->mode == CFW_SOCD_PRIORITY_A) {
                effective[b] = false;
            } else if (pair->mode == CFW_SOCD_PRIORITY_B) {
                effective[a] = false;
            }
        }
    }

    /* 記錄本幀原始按壓供下一幀邊緣偵測 */
    bool prev_snapshot[CFW_MATRIX_KEY_COUNT];
    memcpy(prev_snapshot, rt->prev_raw, sizeof(prev_snapshot));
    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        rt->prev_raw[i] = raw_pressed[i];
    }

    if (rt->reports_disabled) {
        rt->has_active_timers = false;
        return;
    }

    /* 步驟 5：建構 6KRO Boot、28B NKRO、Consumer、Mouse 與 System Control 報表 */
    uint8_t boot_idx = 0U;
    bool boot_overflow = false;
    uint16_t consumer = 0U;
    uint8_t mouse_btns = 0U;
    uint8_t sys_ctrl = 0U;
    bool active_timers = false;

    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        const cfw_key_binding_t *bind = &profile->keys[i];

        /* DKS 4 觸發點模式（對應 akc_layer 或已啟動／脈衝未過期之 DKS 必須完成釋放，避免切層卡鍵或斷脈衝） */
        bool dks_has_pulse = false;
        if (bind->mode == CFW_KEY_MODE_DKS) {
            for (uint32_t a = 0U; a < CFW_DKS_ACTIONS_PER_SLOT; ++a) {
                if (rt->dks_pulse_until_ms[i][a] != 0UL) {
                    dks_has_pulse = true;
                    break;
                }
            }
        }
        if (bind->mode == CFW_KEY_MODE_DKS && travel_cmm != NULL &&
            bind->dks_slot < CFW_MAX_DKS_SLOTS &&
            (bind->akc_layer == cur_layer || rt->dks_stage[i] != DKS_STAGE_IDLE ||
             rt->dks_hold_mask[i] != 0U || dks_has_pulse)) {
            process_dks_key(rt, i, &profile->dks_slots[bind->dks_slot], travel_cmm[i], now_ms,
                            boot_report, nkro_report, &boot_idx, &boot_overflow, &consumer,
                            &mouse_btns, &sys_ctrl);
            if (rt->dks_stage[i] != DKS_STAGE_IDLE || rt->dks_hold_mask[i] != 0U) {
                active_timers = true;
            } else {
                for (uint32_t a = 0U; a < CFW_DKS_ACTIONS_PER_SLOT; ++a) {
                    if (rt->dks_pulse_until_ms[i][a] != 0UL) {
                        active_timers = true;
                        break;
                    }
                }
            }
            continue;
        }

        /* Mod-Tap 完整狀態機（非 IDLE 時即使切層仍須完成釋放，杜絕 Hold=Fn 鎖死） */
        if (bind->mode == CFW_KEY_MODE_MOD_TAP && bind->hold_keycode != CFW_KEYCODE_TRANSPARENT &&
            (bind->akc_layer == cur_layer || rt->modtap_state[i] != MODTAP_IDLE)) {
            uint8_t prev_st = rt->modtap_state[i];
            uint8_t st = prev_st;
            any_other_rising_edge =
                (rising_edge_count > 1U) || (rising_edge_count == 1U && first_rising_idx != i);

            if (effective[i]) {
                if (st == MODTAP_IDLE || st == MODTAP_TAP_PULSE) {
                    st = MODTAP_PENDING;
                    rt->modtap_pulse_until_ms[i] = 0UL;
                }
                if (st == MODTAP_PENDING) {
                    uint32_t held_ms = now_ms - rt->press_timestamp_ms[i];
                    if (held_ms >= (uint32_t)bind->hold_delay_ms || any_other_rising_edge) {
                        st = MODTAP_HOLDING;
                    }
                }
                if (st == MODTAP_HOLDING) {
                    add_keycode_to_reports(bind->hold_keycode, boot_report, nkro_report, &boot_idx,
                                           &boot_overflow, &consumer, &mouse_btns, &sys_ctrl);
                }
            } else {
                if (st == MODTAP_PENDING) {
                    /* 短按釋放：觸發 Tap 脈衝 */
                    st = MODTAP_TAP_PULSE;
                    rt->modtap_pulse_until_ms[i] = now_ms + CFW_MODTAP_PULSE_MS;
                } else if (st == MODTAP_HOLDING) {
                    st = MODTAP_IDLE;
                }

                if (st == MODTAP_TAP_PULSE) {
                    if ((int32_t)(rt->modtap_pulse_until_ms[i] - now_ms) > 0) {
                        add_keycode_to_reports(bind->base_keycode, boot_report, nkro_report,
                                               &boot_idx, &boot_overflow, &consumer, &mouse_btns,
                                               &sys_ctrl);
                    } else {
                        st = MODTAP_IDLE;
                        rt->modtap_pulse_until_ms[i] = 0UL;
                    }
                }
            }
            rt->modtap_state[i] = st;
            /* 若 Mod-Tap Hold=Fn1/2/3 剛轉入 HOLDING，必須再排 1 幀更新 active_layer_mask */
            bool fn_hold_just_entered = (prev_st != MODTAP_HOLDING && st == MODTAP_HOLDING &&
                                         (bind->hold_keycode == CFW_KEYCODE_FN1_HOLD ||
                                          bind->hold_keycode == CFW_KEYCODE_FN2_HOLD ||
                                          bind->hold_keycode == CFW_KEYCODE_FN3_HOLD));
            if (st == MODTAP_PENDING || st == MODTAP_TAP_PULSE || fn_hold_just_entered) {
                active_timers = true;
            }
            continue;
        }

        if (!effective[i] || rt->hotkey_consumed[i]) {
            continue;
        }

        uint8_t kc = resolve_layered_keycode(bind, active_layer_mask);
        if (kc == CFW_KEYCODE_DISABLED) {
            continue;
        }
        bool rising = raw_pressed[i] && !prev_snapshot[i];
        if (rising) {
            if (kc == CFW_KEYCODE_PROFILE_NEXT) {
                rt->profile_next_event = true;
                rt->hotkey_consumed[i] = true;
                continue;
            }
            if (kc == CFW_KEYCODE_MODE_TOGGLE) {
                rt->mode_toggle_event = true;
                rt->hotkey_consumed[i] = true;
                continue;
            }
            if (kc == CFW_KEYCODE_TACHYON_TOGGLE) {
                rt->tachyon_toggle_event = true;
                rt->hotkey_consumed[i] = true;
                continue;
            }
            if (kc >= CFW_KEYCODE_PROFILE_0 && kc <= CFW_KEYCODE_PROFILE_3) {
                rt->profile_select_event = (int8_t)(kc - CFW_KEYCODE_PROFILE_0);
                rt->hotkey_consumed[i] = true;
                continue;
            }
            if (kc == CFW_KEYCODE_BRIGHTNESS_UP) {
                rt->brightness_delta_event = 1;
                rt->hotkey_consumed[i] = true;
                continue;
            }
            if (kc == CFW_KEYCODE_BRIGHTNESS_DOWN) {
                rt->brightness_delta_event = -1;
                rt->hotkey_consumed[i] = true;
                continue;
            }
        }

        add_keycode_to_reports(kc, boot_report, nkro_report, &boot_idx, &boot_overflow, &consumer,
                               &mouse_btns, &sys_ctrl);
    }

    rt->consumer_usage = consumer;
    rt->mouse_buttons = mouse_btns;
    rt->system_control = sys_ctrl;
    rt->has_active_timers = active_timers;

    /* Boot 協定規範：超過 6 鍵時填入 RollOver Error (0x01) */
    if (boot_overflow) {
        memset(&boot_report[2], 0x01, 6U);
    }
}

void cfw_keymap_build_reports(cfw_keymap_runtime_t *rt, const cfw_keymap_profile_t *profile,
                              const bool *raw_pressed, uint32_t now_ms,
                              uint8_t boot_report[CFW_HID_BOOT_REPORT_SIZE],
                              uint8_t nkro_report[CFW_HID_NKRO_REPORT_SIZE]) {
    cfw_keymap_build_reports_ex(rt, profile, raw_pressed, NULL, now_ms, boot_report, nkro_report);
}
