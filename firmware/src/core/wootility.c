#include "cfw/wootility.h"

#include "cfw/board_config.h"
#include "cfw/board_tables.h"
#include "cfw/version.h"

#include <string.h>

/* Wootility 通道支援的 6 種 Input/Output Report 大小（不含 1-byte Report ID） */
static const uint16_t k_report_sizes[6] = {32U, 62U, 254U, 510U, 1022U, 2046U};

static void write_u16_le(uint8_t *dst, uint16_t val) {
    dst[0] = (uint8_t)(val & 0xFFU);
    dst[1] = (uint8_t)((val >> 8) & 0xFFU);
}

static void write_u32_le(uint8_t *dst, uint32_t val) {
    dst[0] = (uint8_t)(val & 0xFFU);
    dst[1] = (uint8_t)((val >> 8) & 0xFFU);
    dst[2] = (uint8_t)((val >> 16) & 0xFFU);
    dst[3] = (uint8_t)((val >> 24) & 0xFFU);
}

static uint16_t read_u16_le(const uint8_t *src) {
    return (uint16_t)((uint16_t)src[0] | ((uint16_t)src[1] << 8));
}

static uint32_t read_u32_le(const uint8_t *src) {
    return (uint32_t)src[0] | ((uint32_t)src[1] << 8) | ((uint32_t)src[2] << 16) |
           ((uint32_t)src[3] << 24);
}

/* ---- 極簡零配置 Protobuf Varint 編解碼輔助（對齊 Wootility V5 ARM 訊息線路格式） ---- */

static size_t pb_write_varint(uint8_t *dst, size_t pos, size_t cap, uint32_t val) {
    while (pos < cap) {
        uint8_t b = (uint8_t)(val & 0x7FU);
        val >>= 7;
        if (val != 0U) {
            b |= 0x80U;
        }
        dst[pos++] = b;
        if (val == 0U) {
            break;
        }
    }
    return pos;
}

static size_t pb_write_u32_field(uint8_t *dst, size_t pos, size_t cap, uint8_t field_num,
                                 uint32_t val) {
    pos = pb_write_varint(dst, pos, cap, (uint32_t)(field_num << 3));
    return pb_write_varint(dst, pos, cap, val);
}

static size_t pb_write_bytes_field(uint8_t *dst, size_t pos, size_t cap, uint8_t field_num,
                                   const uint8_t *data, size_t len) {
    pos = pb_write_varint(dst, pos, cap, (((uint32_t)field_num) << 3) | 2U);
    pos = pb_write_varint(dst, pos, cap, (uint32_t)len);
    if (data != NULL && len > 0U && (pos + len) <= cap) {
        memcpy(&dst[pos], data, len);
        pos += len;
    }
    return pos;
}

static bool pb_read_varint(const uint8_t *src, size_t len, size_t *pos, uint32_t *out_val) {
    uint32_t result = 0U;
    uint32_t shift = 0U;
    while (*pos < len && shift < 35U) {
        uint8_t b = src[(*pos)++];
        result |= (uint32_t)(b & 0x7FU) << shift;
        if ((b & 0x80U) == 0U) {
            *out_val = result;
            return true;
        }
        shift += 7U;
    }
    return false;
}

/* 無溢位讀取 Protobuf length-delimited 子訊息長度（防止 32-bit ARM size_t 加法回繞） */
static bool pb_read_sub_len(const uint8_t *src, size_t end, size_t *pos, uint32_t *out_len) {
    uint32_t v = 0U;
    if (!pb_read_varint(src, end, pos, &v) || *pos > end || (size_t)v > (end - *pos)) {
        return false;
    }
    *out_len = v;
    return true;
}

static bool pb_skip_field(const uint8_t *src, size_t len, size_t *pos, uint8_t wire_type) {
    uint32_t v = 0U;
    if (*pos > len) {
        return false;
    }
    if (wire_type == 0U) {
        return pb_read_varint(src, len, pos, &v);
    }
    if (wire_type == 1U) {
        if ((len - *pos) < 8U) {
            return false;
        }
        *pos += 8U;
        return true;
    }
    if (wire_type == 2U) {
        if (!pb_read_sub_len(src, len, pos, &v)) {
            return false;
        }
        *pos += (size_t)v;
        return true;
    }
    if (wire_type == 5U) {
        if ((len - *pos) < 4U) {
            return false;
        }
        *pos += 4U;
        return true;
    }
    return false;
}

/* Wootility V5 距離編碼：raw = 16384 + round(mm * 4096) = 16384 + (cmm * 4096 + 50) / 100 */
static uint32_t cmm_to_woot_raw(uint16_t cmm) {
    return 16384U + (((uint32_t)cmm * 4096U + 50U) / 100U);
}

static uint16_t woot_raw_to_cmm(uint32_t raw) {
    if (raw <= 16384U) {
        return 10U;
    }
    uint32_t delta = raw - 16384U;
    uint32_t cmm = (delta * 100U + 2048U) >> 12;
    if (cmm < 5U) {
        cmm = 5U;
    } else if (cmm > 400U) {
        cmm = 400U;
    }
    return (uint16_t)cmm;
}

/* 標準 USB HID Usage ID <-> Wootility V5 1-byte HidCode 雙向轉換
 * （對齊 Wootility 公開鍵碼表：A=0x01..KP/=0x51 偏移 -3，修飾鍵 0xE0..0xE7 -> 0x63..0x6A，
 *   Menu 0x65 -> 0x77，Fn1/2/3 -> 0xE7/0xEA/0xEB，FnLock -> 0xE9，媒體鍵 -> 0xC0..0xC5） */
static uint8_t hid_to_woot_key(uint8_t hid, bool fn_if_zero) {
    if (hid == 0x00U) {
        return fn_if_zero ? 0xE7U : 0x00U;
    }
    switch (hid) {
    case CFW_KEYCODE_FN1_HOLD:
        return 0xE7U;
    case CFW_KEYCODE_FN2_HOLD:
        return 0xEAU;
    case CFW_KEYCODE_FN3_HOLD:
        return 0xEBU;
    case CFW_KEYCODE_FN1_TOGGLE:
        return 0xE9U;
    case CFW_KEYCODE_PROFILE_NEXT:
        return 0xECU;
    case CFW_KEYCODE_MODE_TOGGLE:
        return 0xE6U;
    case CFW_KEYCODE_PROFILE_0:
        return 0xE5U;
    case CFW_KEYCODE_PROFILE_1:
        return 0xE2U;
    case CFW_KEYCODE_PROFILE_2:
        return 0xE3U;
    case CFW_KEYCODE_PROFILE_3:
        return 0xE4U;
    case CFW_KEYCODE_BRIGHTNESS_UP:
        return 0xE0U;
    case CFW_KEYCODE_BRIGHTNESS_DOWN:
        return 0xE1U;
    case CFW_KEYCODE_DISABLED:
        return 0xE8U;
    case CFW_KEYCODE_MEDIA_NEXT:
        return 0xC0U;
    case CFW_KEYCODE_MEDIA_PREV:
        return 0xC1U;
    case CFW_KEYCODE_MEDIA_PLAY_PAUSE:
        return 0xC2U;
    case CFW_KEYCODE_MEDIA_MUTE:
        return 0xC3U;
    case CFW_KEYCODE_MEDIA_VOL_UP:
        return 0xC4U;
    case CFW_KEYCODE_MEDIA_VOL_DOWN:
        return 0xC5U;
    case CFW_KEYCODE_MEDIA_CTRL_PANEL:
        return 0xC6U;
    case CFW_KEYCODE_MEDIA_EMAIL:
        return 0xC7U;
    case CFW_KEYCODE_MEDIA_CALC:
        return 0xC8U;
    case CFW_KEYCODE_MEDIA_BROWSER:
        return 0xC9U;
    case CFW_KEYCODE_MEDIA_SEARCH:
        return 0xCAU;
    case CFW_KEYCODE_MEDIA_HOME:
        return 0xCBU;
    case CFW_KEYCODE_MEDIA_BACK:
        return 0xCCU;
    case CFW_KEYCODE_MEDIA_FORWARD:
        return 0xCDU;
    case CFW_KEYCODE_MEDIA_STOP:
        return 0xCEU;
    case CFW_KEYCODE_MEDIA_REFRESH:
        return 0xCFU;
    case CFW_KEYCODE_MEDIA_BOOKMARKS:
        return 0xD0U;
    case CFW_KEYCODE_SYS_POWER:
        return 0xD1U;
    case CFW_KEYCODE_SYS_SLEEP:
        return 0xD2U;
    case CFW_KEYCODE_MEDIA_MISSION_CTRL:
        return 0xD4U;
    case CFW_KEYCODE_MEDIA_LAUNCHPAD:
        return 0xD5U;
    case CFW_KEYCODE_DISP_BRIGHT_DOWN:
        return 0xD6U;
    case CFW_KEYCODE_DISP_BRIGHT_UP:
        return 0xD7U;
    case CFW_KEYCODE_MOUSE_1:
        return 0xD8U;
    case CFW_KEYCODE_MOUSE_2:
        return 0xD9U;
    case CFW_KEYCODE_MOUSE_3:
        return 0xDAU;
    case CFW_KEYCODE_MOUSE_4:
        return 0xDBU;
    case CFW_KEYCODE_MOUSE_5:
        return 0xDCU;
    default:
        break;
    }
    if (hid >= 0x87U && hid <= 0x8CU) {
        return (uint8_t)(0xF2U + (hid - 0x87U)); /* Int1..Int6 */
    }
    if (hid >= 0x92U && hid <= 0x94U) {
        return (uint8_t)(0xEFU + (hid - 0x92U)); /* Lang3..Lang5 */
    }
    if (hid >= 0x04U && hid <= 0x54U) {
        return (uint8_t)(hid - 3U);
    }
    if (hid == 0x63U) {
        return 0x52U;
    }
    if (hid >= 0x55U && hid <= 0x62U) {
        return (uint8_t)(hid - 2U);
    }
    if (hid == 0x64U) {
        return 0x61U;
    }
    if (hid >= 0xE0U && hid <= 0xE7U) {
        return (uint8_t)(0x63U + (hid - 0xE0U));
    }
    if (hid >= 0x68U && hid <= 0x73U) {
        return (uint8_t)(0x6BU + (hid - 0x68U));
    }
    if (hid == 0x65U) {
        return 0x77U;
    }
    return 0x00U;
}

static uint8_t woot_key_to_hid(uint8_t wb) {
    switch (wb) {
    case 0x00U:
    case 0xFFU:
        return CFW_KEYCODE_TRANSPARENT;
    case 0xE7U:
        return CFW_KEYCODE_FN1_HOLD;
    case 0xEAU:
        return CFW_KEYCODE_FN2_HOLD;
    case 0xEBU:
        return CFW_KEYCODE_FN3_HOLD;
    case 0xE9U:
        return CFW_KEYCODE_FN1_TOGGLE;
    case 0xE6U:
        return CFW_KEYCODE_MODE_TOGGLE;
    case 0xECU:
        return CFW_KEYCODE_PROFILE_NEXT;
    case 0xE5U:
        return CFW_KEYCODE_PROFILE_0;
    case 0xE2U:
        return CFW_KEYCODE_PROFILE_1;
    case 0xE3U:
        return CFW_KEYCODE_PROFILE_2;
    case 0xE4U:
        return CFW_KEYCODE_PROFILE_3;
    case 0xE0U:
        return CFW_KEYCODE_BRIGHTNESS_UP;
    case 0xE1U:
        return CFW_KEYCODE_BRIGHTNESS_DOWN;
    case 0xE8U:
        return CFW_KEYCODE_DISABLED;
    case 0xC0U:
        return CFW_KEYCODE_MEDIA_NEXT;
    case 0xC1U:
        return CFW_KEYCODE_MEDIA_PREV;
    case 0xC2U:
        return CFW_KEYCODE_MEDIA_PLAY_PAUSE;
    case 0xC3U:
        return CFW_KEYCODE_MEDIA_MUTE;
    case 0xC4U:
        return CFW_KEYCODE_MEDIA_VOL_UP;
    case 0xC5U:
        return CFW_KEYCODE_MEDIA_VOL_DOWN;
    case 0xC6U:
        return CFW_KEYCODE_MEDIA_CTRL_PANEL;
    case 0xC7U:
        return CFW_KEYCODE_MEDIA_EMAIL;
    case 0xC8U:
        return CFW_KEYCODE_MEDIA_CALC;
    case 0xC9U:
        return CFW_KEYCODE_MEDIA_BROWSER;
    case 0xCAU:
        return CFW_KEYCODE_MEDIA_SEARCH;
    case 0xCBU:
        return CFW_KEYCODE_MEDIA_HOME;
    case 0xCCU:
        return CFW_KEYCODE_MEDIA_BACK;
    case 0xCDU:
        return CFW_KEYCODE_MEDIA_FORWARD;
    case 0xCEU:
        return CFW_KEYCODE_MEDIA_STOP;
    case 0xCFU:
        return CFW_KEYCODE_MEDIA_REFRESH;
    case 0xD0U:
        return CFW_KEYCODE_MEDIA_BOOKMARKS;
    case 0xD1U:
        return CFW_KEYCODE_SYS_POWER;
    case 0xD2U:
        return CFW_KEYCODE_SYS_SLEEP;
    case 0xD4U:
        return CFW_KEYCODE_MEDIA_MISSION_CTRL;
    case 0xD5U:
        return CFW_KEYCODE_MEDIA_LAUNCHPAD;
    case 0xD6U:
        return CFW_KEYCODE_DISP_BRIGHT_DOWN;
    case 0xD7U:
        return CFW_KEYCODE_DISP_BRIGHT_UP;
    case 0xD8U:
        return CFW_KEYCODE_MOUSE_1;
    case 0xD9U:
        return CFW_KEYCODE_MOUSE_2;
    case 0xDAU:
        return CFW_KEYCODE_MOUSE_3;
    case 0xDBU:
        return CFW_KEYCODE_MOUSE_4;
    case 0xDCU:
        return CFW_KEYCODE_MOUSE_5;
    case 0xEDU:
        return 0x8AU; /* ImeOn / Int4 */
    case 0xEEU:
        return 0x8BU; /* ImeOff / Int5 */
    case 0xEFU:
    case 0xF0U:
    case 0xF1U:
        return (uint8_t)(0x92U + (wb - 0xEFU)); /* Lang3..Lang5 */
    case 0xF2U:
    case 0xF3U:
    case 0xF4U:
    case 0xF5U:
    case 0xF6U:
    case 0xF7U:
        return (uint8_t)(0x87U + (wb - 0xF2U)); /* Int1..Int6 */
    default:
        break;
    }
    if (wb >= 0x01U && wb <= 0x51U) {
        return (uint8_t)(wb + 3U);
    }
    if (wb == 0x52U) {
        return 0x63U;
    }
    if (wb >= 0x53U && wb <= 0x60U) {
        return (uint8_t)(wb + 2U);
    }
    if (wb == 0x61U) {
        return 0x64U;
    }
    if (wb >= 0x63U && wb <= 0x6AU) {
        return (uint8_t)(0xE0U + (wb - 0x63U));
    }
    if (wb >= 0x6BU && wb <= 0x76U) {
        return (uint8_t)(0x68U + (wb - 0x6BU));
    }
    if (wb == 0x77U) {
        return 0x65U;
    }
    return CFW_KEYCODE_TRANSPARENT;
}

static inline bool woot_row_to_board_row(uint8_t woot_row, uint8_t *out_row) {
#if CFW_WOOT_ROW_OFFSET > 0U
    if (woot_row < CFW_WOOT_ROW_OFFSET) {
        return false;
    }
#endif
    uint8_t br = (uint8_t)(woot_row - CFW_WOOT_ROW_OFFSET);
    if (br >= CFW_MATRIX_ROWS) {
        return false;
    }
    if (out_row != NULL) {
        *out_row = br;
    }
    return true;
}

/* Wootility keyIndex = (rowNr << 5) | colNr（60HE+ 為 rowNr = 1..5；Two HE / 75% 為 rowNr = 0..5） */
static uint8_t woot_key_index_to_key(uint32_t key_index) {
    uint8_t row = (uint8_t)((key_index >> 5) & 0x07U);
    uint8_t col = (uint8_t)(key_index & 0x1FU);
    uint8_t board_row = 0U;
    if (!woot_row_to_board_row(row, &board_row) || col >= CFW_WOOT_MATRIX_COLS) {
        return CFW_INVALID_INDEX;
    }
    return cfw_woot_matrix_to_key(board_row, col);
}

static uint32_t key_to_woot_key_index(uint8_t key_idx) {
    if (key_idx >= CFW_MATRIX_KEY_COUNT) {
        return 0xFFU;
    }
    uint32_t row = (uint32_t)CFW_BOARD_WOOTING_ROW[key_idx] + CFW_WOOT_ROW_OFFSET;
    uint32_t col = (uint32_t)CFW_BOARD_WOOTING_COL[key_idx];
    return (row << 5) | col;
}

/* 更新單鍵觸發點並自動調整釋放點（維持 0.15 mm 低遲滯，避免高觸發點出現過大遲滯） */
static void apply_key_actuation(cfw_hall_config_t *h, uint16_t act_cmm) {
    if (h == NULL) {
        return;
    }
    if (act_cmm < 10U) {
        act_cmm = 10U;
    } else if (act_cmm > h->full_travel_cmm) {
        act_cmm = h->full_travel_cmm;
    }
    h->actuation_cmm = act_cmm;
    h->release_cmm = (act_cmm > 15U) ? (uint16_t)(act_cmm - 15U) : 5U;
}

static uint16_t pct8_to_cmm(uint32_t val8) {
    if (val8 == 0U) {
        return 10U;
    }
    uint32_t cmm = (val8 * 400U + 127U) / 255U;
    if (cmm < 10U) {
        cmm = 10U;
    } else if (cmm > 400U) {
        cmm = 400U;
    }
    return (uint16_t)cmm;
}

/* Wootility Event Subscription 位元對應 profiles.Event oneof 欄位編號（1=ProfileChanged, 4=LinkedAppChanged） */
#define CFW_WOOT_EVT_PROFILE_CHANGED (1U << 1)
#define CFW_WOOT_EVT_LINKED_APP_CHANGED (1U << 4)

static void bump_profile_save_tracker(cfw_woot_ctx_t *ctx, cfw_user_profile_t *prof) {
    if (ctx != NULL) {
        ctx->save_tracker++;
    }
    if (prof != NULL) {
        prof->save_tracker++;
        if (prof->save_tracker == 0UL) {
            prof->save_tracker = 1UL;
        }
    }
}

static cfw_user_profile_t *profile_by_slot(cfw_config_blob_t *cfg, uint8_t slot) {
    if (cfg == NULL || slot >= CFW_TOTAL_PROFILES) {
        return NULL;
    }
    if (slot < CFW_MAX_PROFILES) {
        return &cfg->profiles[slot];
    }
    return &cfg->linked_profiles[slot - CFW_MAX_PROFILES];
}

static const cfw_user_profile_t *profile_by_slot_const(const cfw_config_blob_t *cfg, uint8_t slot) {
    if (cfg == NULL || slot >= CFW_TOTAL_PROFILES) {
        return NULL;
    }
    if (slot < CFW_MAX_PROFILES) {
        return &cfg->profiles[slot];
    }
    return &cfg->linked_profiles[slot - CFW_MAX_PROFILES];
}

static cfw_user_profile_t *resolve_profile_slot(cfw_woot_ctx_t *ctx, uint8_t prof_idx,
                                                uint8_t prof_ns, uint8_t *out_slot) {
    if (ctx == NULL || ctx->config == NULL) {
        return NULL;
    }
    if (prof_ns == 0U) {
        uint8_t idx = prof_idx;
        if (idx == 0xFFU) {
            idx =
                (ctx->config->active_profile < CFW_MAX_PROFILES) ? ctx->config->active_profile : 0U;
        }
        if (idx >= CFW_MAX_PROFILES) {
            return NULL;
        }
        if (out_slot != NULL) {
            *out_slot = idx;
        }
        return &ctx->config->profiles[idx];
    }
    if (prof_ns == 1U) {
        if (prof_idx < ctx->config->linked_profile_count && prof_idx < CFW_MAX_LINKED_PROFILES) {
            if (out_slot != NULL) {
                *out_slot = (uint8_t)(CFW_MAX_PROFILES + prof_idx);
            }
            return &ctx->config->linked_profiles[prof_idx];
        }
        return NULL;
    }
    return NULL;
}

static void sync_single_profile_cache(cfw_woot_ctx_t *ctx, uint8_t slot) {
    if (ctx == NULL || ctx->config == NULL || slot >= CFW_TOTAL_PROFILES) {
        return;
    }
    const cfw_user_profile_t *prof = profile_by_slot_const(ctx->config, slot);
    if (prof == NULL) {
        return;
    }
    uint16_t base_act = prof->hall[0].actuation_cmm;
    uint16_t base_rtp = prof->hall[0].rt_press_cmm;
    uint16_t base_rtl = prof->hall[0].rt_release_cmm;
    bool base_rt_en = prof->hall[0].rapid_trigger_enable;
    bool base_cont = prof->hall[0].continuous_rt;
    ctx->global_act_cmm[slot] = base_act;
    ctx->global_rt_press_cmm[slot] = base_rtp;
    ctx->global_rt_release_cmm[slot] = base_rtl;
    ctx->global_rt_enable[slot] = base_rt_en;
    ctx->global_cont_rt[slot] = base_cont;
    cfw_keymask_t act_mask;
    cfw_keymask_t rt_mask;
    cfw_keymask_clear(&act_mask);
    cfw_keymask_clear(&rt_mask);
    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        if (prof->hall[k].actuation_cmm != base_act) {
            cfw_keymask_set(&act_mask, k);
        }
        if (prof->hall[k].rapid_trigger_enable != base_rt_en ||
            prof->hall[k].rt_press_cmm != base_rtp || prof->hall[k].rt_release_cmm != base_rtl ||
            prof->hall[k].continuous_rt != base_cont) {
            cfw_keymask_set(&rt_mask, k);
        }
    }
    ctx->per_key_act_mask[slot] = act_mask;
    ctx->per_key_rt_mask[slot] = rt_mask;
}

static void sync_profile_global_cache(cfw_woot_ctx_t *ctx) {
    if (ctx == NULL || ctx->config == NULL) {
        return;
    }
    for (uint8_t slot = 0U; slot < CFW_TOTAL_PROFILES; ++slot) {
        sync_single_profile_cache(ctx, slot);
    }
}

/* ---- 每鍵觸發點（cmd=49 / OUT 0x15）Protobuf 雙向編解碼 ---- */

static size_t pb_encode_actuation_profile(const cfw_woot_ctx_t *ctx, uint8_t prof_slot,
                                          uint8_t *dst, size_t cap) {
    if (ctx == NULL || ctx->config == NULL || prof_slot >= CFW_TOTAL_PROFILES) {
        return 0U;
    }
    const cfw_user_profile_t *prof = profile_by_slot_const(ctx->config, prof_slot);
    uint16_t base_act = ctx->global_act_cmm[prof_slot];
    /* 以 packed varint 編碼（最多支援 88 鍵 × 5 B），避免全鍵覆寫時超出緩衝區截斷 */
    uint8_t packed[440];
    size_t ppos = 0U;
    uint32_t diff_cnt = 0U;
    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        if (prof->hall[k].actuation_cmm == base_act) {
            continue;
        }
        uint32_t raw = cmm_to_woot_raw(prof->hall[k].actuation_cmm) & 0xFFFFU;
        uint32_t entry = (raw << 16) | (key_to_woot_key_index(k) & 0xFFU);
        if (ppos + 5U > sizeof(packed)) {
            break;
        }
        ppos = pb_write_varint(packed, ppos, sizeof(packed), entry);
        diff_cnt++;
    }
    if (diff_cnt == 0U) {
        return 0U;
    }
    uint8_t entries_pb[456];
    size_t epos = pb_write_bytes_field(entries_pb, 0U, sizeof(entries_pb), 1U, packed, ppos);
    /* KeyMMPropertyProfile: field 4 = partialEncoded */
    return pb_write_bytes_field(dst, 0U, cap, 4U, entries_pb, epos);
}

static void pb_decode_actuation_profile(cfw_woot_ctx_t *ctx, uint8_t prof_idx, const uint8_t *pb,
                                        size_t pb_len) {
    if (ctx == NULL || ctx->config == NULL || prof_idx >= CFW_TOTAL_PROFILES) {
        return;
    }
    cfw_user_profile_t *prof = profile_by_slot(ctx->config, prof_idx);
    uint16_t base_act = ctx->global_act_cmm[prof_idx];
    /* 先將全部按鍵恢復全域觸發點，再套用本次每鍵覆寫 */
    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        apply_key_actuation(&prof->hall[k], base_act);
    }
    cfw_keymask_t act_mask;
    cfw_keymask_clear(&act_mask);

    size_t pos = 0U;
    while (pos < pb_len) {
        uint32_t tag = 0U;
        if (!pb_read_varint(pb, pb_len, &pos, &tag)) {
            break;
        }
        uint8_t fnum = (uint8_t)(tag >> 3);
        uint8_t wtype = (uint8_t)(tag & 0x07U);
        if (wtype != 2U) {
            if (!pb_skip_field(pb, pb_len, &pos, wtype)) {
                break;
            }
            continue;
        }
        uint32_t sub_len = 0U;
        if (!pb_read_sub_len(pb, pb_len, &pos, &sub_len)) {
            break;
        }
        size_t spos = pos;
        size_t send = pos + sub_len;

        if (fnum == 4U || fnum == 2U) {
            /* partialEncoded (4): (raw16 << 16) | keyIndex；partial (2): (pct8 << 8) | keyIndex */
            while (spos < send) {
                uint32_t stag = 0U;
                if (!pb_read_varint(pb, send, &spos, &stag)) {
                    break;
                }
                uint8_t sf = (uint8_t)(stag >> 3);
                uint8_t sw = (uint8_t)(stag & 0x07U);
                if (sf == 1U && sw == 0U) {
                    uint32_t entry = 0U;
                    if (!pb_read_varint(pb, send, &spos, &entry)) {
                        break;
                    }
                    uint8_t k = woot_key_index_to_key(entry & 0xFFU);
                    if (k < CFW_MATRIX_KEY_COUNT) {
                        uint16_t cmm = (fnum == 4U) ? woot_raw_to_cmm((entry >> 16) & 0xFFFFU)
                                                    : pct8_to_cmm((entry >> 8) & 0xFFU);
                        apply_key_actuation(&prof->hall[k], cmm);
                        cfw_keymask_set(&act_mask, k);
                    }
                } else if (sf == 1U && sw == 2U) {
                    uint32_t plen = 0U;
                    if (!pb_read_sub_len(pb, send, &spos, &plen)) {
                        break;
                    }
                    size_t pend = spos + plen;
                    while (spos < pend) {
                        uint32_t entry = 0U;
                        if (!pb_read_varint(pb, pend, &spos, &entry)) {
                            break;
                        }
                        uint8_t k = woot_key_index_to_key(entry & 0xFFU);
                        if (k < CFW_MATRIX_KEY_COUNT) {
                            uint16_t cmm = (fnum == 4U) ? woot_raw_to_cmm((entry >> 16) & 0xFFFFU)
                                                        : pct8_to_cmm((entry >> 8) & 0xFFU);
                            apply_key_actuation(&prof->hall[k], cmm);
                            cfw_keymask_set(&act_mask, k);
                        }
                    }
                    spos = pend;
                } else if (!pb_skip_field(pb, send, &spos, sw)) {
                    break;
                }
            }
        } else if (fnum == 3U || fnum == 1U) {
            /* fullEncoded (3): MatrixMMEncoded；full (1): MatrixBytes */
            uint8_t r = 0U;
            while (spos < send && r < 6U) {
                uint32_t rtag = 0U;
                if (!pb_read_varint(pb, send, &spos, &rtag)) {
                    break;
                }
                if ((rtag >> 3) == 1U && (rtag & 0x07U) == 2U) {
                    uint32_t rlen = 0U;
                    if (!pb_read_sub_len(pb, send, &spos, &rlen)) {
                        break;
                    }
                    size_t rp = spos;
                    size_t rend = spos + rlen;
                    uint8_t c = 0U;
                    uint8_t br = 0U;
                    bool valid_row = woot_row_to_board_row(r, &br);
                    while (rp < rend && c < CFW_WOOT_MATRIX_COLS) {
                        uint32_t vtag = 0U;
                        if (!pb_read_varint(pb, rend, &rp, &vtag)) {
                            break;
                        }
                        uint8_t vf = (uint8_t)(vtag >> 3);
                        uint8_t vw = (uint8_t)(vtag & 0x07U);
                        if (fnum == 1U && vf == 1U && vw == 2U) {
                            uint32_t blen = 0U;
                            if (!pb_read_sub_len(pb, rend, &rp, &blen)) {
                                break;
                            }
                            for (uint32_t i = 0U; i < blen && i < CFW_WOOT_MATRIX_COLS; ++i) {
                                uint8_t b = pb[rp + i];
                                if (b != 0U && valid_row) {
                                    uint8_t k = cfw_woot_matrix_to_key(br, (uint8_t)i);
                                    if (k < CFW_MATRIX_KEY_COUNT) {
                                        apply_key_actuation(&prof->hall[k], pct8_to_cmm(b));
                                        cfw_keymask_set(&act_mask, k);
                                    }
                                }
                            }
                            rp += blen;
                        } else if (fnum == 3U && vf == 1U && vw == 2U) {
                            uint32_t plen = 0U;
                            if (!pb_read_sub_len(pb, rend, &rp, &plen)) {
                                break;
                            }
                            size_t pend = rp + plen;
                            while (rp < pend && c < CFW_WOOT_MATRIX_COLS) {
                                uint32_t raw = 0U;
                                if (!pb_read_varint(pb, pend, &rp, &raw)) {
                                    break;
                                }
                                if (raw > 16384U && valid_row) {
                                    uint8_t k = cfw_woot_matrix_to_key(br, c);
                                    if (k < CFW_MATRIX_KEY_COUNT) {
                                        apply_key_actuation(&prof->hall[k], woot_raw_to_cmm(raw));
                                        cfw_keymask_set(&act_mask, k);
                                    }
                                }
                                c++;
                            }
                            rp = pend;
                        } else if (fnum == 3U && vf == 1U && vw == 0U) {
                            uint32_t raw = 0U;
                            if (!pb_read_varint(pb, rend, &rp, &raw)) {
                                break;
                            }
                            if (raw > 16384U && valid_row) {
                                uint8_t k = cfw_woot_matrix_to_key(br, c);
                                if (k < CFW_MATRIX_KEY_COUNT) {
                                    apply_key_actuation(&prof->hall[k], woot_raw_to_cmm(raw));
                                    cfw_keymask_set(&act_mask, k);
                                }
                            }
                            c++;
                        } else if (!pb_skip_field(pb, rend, &rp, vw)) {
                            break;
                        }
                    }
                    spos = rend;
                    r++;
                } else if (!pb_skip_field(pb, send, &spos, (uint8_t)(rtag & 0x07U))) {
                    break;
                }
            }
        }
        pos = send;
    }

    ctx->per_key_act_mask[prof_idx] = act_mask;
}

/* ---- 每鍵 Rapid Trigger（cmd=61 / OUT 0x1D）Protobuf 雙向編解碼 ---- */

static bool hall_rt_matches_global(const cfw_woot_ctx_t *ctx, uint8_t prof_idx,
                                   const cfw_hall_config_t *h) {
    if (h->rapid_trigger_enable != ctx->global_rt_enable[prof_idx]) {
        return false;
    }
    if (!h->rapid_trigger_enable) {
        return true;
    }
    return (h->rt_press_cmm == ctx->global_rt_press_cmm[prof_idx]) &&
           (h->rt_release_cmm == ctx->global_rt_release_cmm[prof_idx]) &&
           (h->continuous_rt == ctx->global_cont_rt[prof_idx]);
}

static size_t pb_encode_full_rt_profile(const cfw_woot_ctx_t *ctx, uint8_t prof_idx, uint8_t *dst,
                                        size_t cap) {
    if (ctx == NULL || ctx->config == NULL || prof_idx >= CFW_TOTAL_PROFILES) {
        return 0U;
    }
    const cfw_user_profile_t *prof = profile_by_slot_const(ctx->config, prof_idx);
    cfw_keymask_t visited;
    cfw_keymask_clear(&visited);
    size_t pos = 0U;

    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        if (cfw_keymask_test(visited, k)) {
            continue;
        }
        const cfw_hall_config_t *h = &prof->hall[k];
        /* 與全域 KBase RT 完全一致的按鍵不需要放進 per-key 覆寫（對齊 Wootility 原廠行為） */
        if (hall_rt_matches_global(ctx, prof_idx, h)) {
            continue;
        }
        /* 以 packed varint 打包相同參數的按鍵（82 鍵最多 164 B，絕不截斷） */
        uint8_t keys_pb[180];
        size_t kpos = 0U;
        for (uint8_t j = k; j < CFW_MATRIX_KEY_COUNT; ++j) {
            if (cfw_keymask_test(visited, j)) {
                continue;
            }
            const cfw_hall_config_t *hj = &prof->hall[j];
            if (hall_rt_matches_global(ctx, prof_idx, hj)) {
                continue;
            }
            bool same = (hj->rapid_trigger_enable == h->rapid_trigger_enable);
            if (same && h->rapid_trigger_enable) {
                same = (hj->rt_press_cmm == h->rt_press_cmm) &&
                       (hj->rt_release_cmm == h->rt_release_cmm) &&
                       (hj->continuous_rt == h->continuous_rt);
            }
            if (same && kpos + 2U <= sizeof(keys_pb)) {
                cfw_keymask_set(&visited, j);
                kpos = pb_write_varint(keys_pb, kpos, sizeof(keys_pb), key_to_woot_key_index(j));
            }
        }
        if (kpos == 0U) {
            continue;
        }
        uint8_t grp_pb[224];
        size_t gpos = pb_write_bytes_field(grp_pb, 0U, sizeof(grp_pb), 1U, keys_pb, kpos);
        if (h->rapid_trigger_enable) {
            uint8_t cfg_pb[24];
            size_t cpos = 0U;
            cpos = pb_write_u32_field(cfg_pb, cpos, sizeof(cfg_pb), 1U,
                                      cmm_to_woot_raw(h->rt_press_cmm));
            if (h->rt_release_cmm != h->rt_press_cmm) {
                cpos = pb_write_u32_field(cfg_pb, cpos, sizeof(cfg_pb), 2U,
                                          cmm_to_woot_raw(h->rt_release_cmm));
            }
            if (h->continuous_rt) {
                cpos = pb_write_u32_field(cfg_pb, cpos, sizeof(cfg_pb), 3U, 1U);
            }
            gpos = pb_write_bytes_field(grp_pb, gpos, sizeof(grp_pb), 2U, cfg_pb, cpos);
        } else {
            gpos = pb_write_u32_field(grp_pb, gpos, sizeof(grp_pb), 3U, 0U);
        }
        if (pos + gpos + 4U > cap) {
            break;
        }
        pos = pb_write_bytes_field(dst, pos, cap, 1U, grp_pb, gpos);
    }
    return pos;
}

static void pb_decode_full_rt_profile(cfw_woot_ctx_t *ctx, uint8_t prof_idx, const uint8_t *pb,
                                      size_t pb_len) {
    if (ctx == NULL || ctx->config == NULL || prof_idx >= CFW_TOTAL_PROFILES) {
        return;
    }
    cfw_user_profile_t *prof = profile_by_slot(ctx->config, prof_idx);
    /* 先還原所有鍵為跟隨全域基準，再套用本次每鍵覆寫 group */
    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        prof->hall[k].rapid_trigger_enable = ctx->global_rt_enable[prof_idx];
        prof->hall[k].continuous_rt = ctx->global_cont_rt[prof_idx];
        prof->hall[k].rt_press_cmm = ctx->global_rt_press_cmm[prof_idx];
        prof->hall[k].rt_release_cmm = ctx->global_rt_release_cmm[prof_idx];
    }
    cfw_keymask_t rt_mask;
    cfw_keymask_clear(&rt_mask);

    size_t pos = 0U;
    while (pos < pb_len) {
        uint32_t tag = 0U;
        if (!pb_read_varint(pb, pb_len, &pos, &tag)) {
            break;
        }
        if ((tag >> 3) != 1U || (tag & 0x07U) != 2U) {
            if (!pb_skip_field(pb, pb_len, &pos, (uint8_t)(tag & 0x07U))) {
                break;
            }
            continue;
        }
        uint32_t glen = 0U;
        if (!pb_read_sub_len(pb, pb_len, &pos, &glen)) {
            break;
        }
        size_t gpos = pos;
        size_t gend = pos + glen;

        uint8_t group_keys[CFW_MATRIX_KEY_COUNT];
        uint8_t group_key_cnt = 0U;
        bool has_config = false;
        bool has_enabled = false;
        bool enabled_val = false;
        uint16_t press_cmm = ctx->global_rt_press_cmm[prof_idx];
        uint16_t rel_cmm = ctx->global_rt_release_cmm[prof_idx];
        bool has_rel = false;
        bool cont_rt = false;

        while (gpos < gend) {
            uint32_t gtag = 0U;
            if (!pb_read_varint(pb, gend, &gpos, &gtag)) {
                break;
            }
            uint8_t gf = (uint8_t)(gtag >> 3);
            uint8_t gw = (uint8_t)(gtag & 0x07U);
            if (gf == 1U && gw == 0U) {
                uint32_t ki = 0U;
                if (!pb_read_varint(pb, gend, &gpos, &ki)) {
                    break;
                }
                uint8_t k = woot_key_index_to_key(ki);
                if (k < CFW_MATRIX_KEY_COUNT && group_key_cnt < CFW_MATRIX_KEY_COUNT) {
                    group_keys[group_key_cnt++] = k;
                }
            } else if (gf == 1U && gw == 2U) {
                uint32_t klen = 0U;
                if (!pb_read_sub_len(pb, gend, &gpos, &klen)) {
                    break;
                }
                size_t kend = gpos + klen;
                while (gpos < kend) {
                    uint32_t ki = 0U;
                    if (!pb_read_varint(pb, kend, &gpos, &ki)) {
                        break;
                    }
                    uint8_t k = woot_key_index_to_key(ki);
                    if (k < CFW_MATRIX_KEY_COUNT && group_key_cnt < CFW_MATRIX_KEY_COUNT) {
                        group_keys[group_key_cnt++] = k;
                    }
                }
                gpos = kend;
            } else if (gf == 2U && gw == 2U) {
                uint32_t clen = 0U;
                if (!pb_read_sub_len(pb, gend, &gpos, &clen)) {
                    break;
                }
                has_config = true;
                size_t cp = gpos;
                size_t cend = gpos + clen;
                while (cp < cend) {
                    uint32_t ctag = 0U;
                    if (!pb_read_varint(pb, cend, &cp, &ctag)) {
                        break;
                    }
                    uint8_t cf = (uint8_t)(ctag >> 3);
                    uint8_t cw = (uint8_t)(ctag & 0x07U);
                    uint32_t cv = 0U;
                    if (cw == 0U && pb_read_varint(pb, cend, &cp, &cv)) {
                        if (cf == 1U) {
                            press_cmm = woot_raw_to_cmm(cv);
                        } else if (cf == 2U) {
                            rel_cmm = woot_raw_to_cmm(cv);
                            has_rel = true;
                        } else if (cf == 3U) {
                            cont_rt = (cv != 0U);
                        }
                    } else if (!pb_skip_field(pb, cend, &cp, cw)) {
                        break;
                    }
                }
                gpos = cend;
            } else if (gf == 3U && gw == 0U) {
                uint32_t ev = 0U;
                if (!pb_read_varint(pb, gend, &gpos, &ev)) {
                    break;
                }
                has_enabled = true;
                enabled_val = (ev != 0U);
            } else if (!pb_skip_field(pb, gend, &gpos, gw)) {
                break;
            }
        }

        if (has_config && !has_rel) {
            rel_cmm = press_cmm;
        }
        for (uint8_t i = 0U; i < group_key_cnt; ++i) {
            uint8_t k = group_keys[i];
            if (has_config) {
                prof->hall[k].rapid_trigger_enable = true;
                prof->hall[k].rt_press_cmm = press_cmm;
                prof->hall[k].rt_release_cmm = rel_cmm;
                prof->hall[k].continuous_rt = cont_rt;
                cfw_keymask_set(&rt_mask, k);
            } else if (has_enabled) {
                prof->hall[k].rapid_trigger_enable = enabled_val;
                cfw_keymask_set(&rt_mask, k);
            }
        }
        pos = gend;
    }

    ctx->per_key_rt_mask[prof_idx] = rt_mask;
}

/* ---- 進階按鍵 AKC（cmd=52 / OUT 0x18）Protobuf 雙向編解碼 ---- */

static cfw_socd_mode_t woot_socd_to_cfw(uint32_t w) {
    switch (w) {
    case 1U:
        return CFW_SOCD_NEUTRAL;
    case 2U:
        return CFW_SOCD_PRIORITY_A;
    case 3U:
        return CFW_SOCD_PRIORITY_B;
    case 4U:
        return CFW_SOCD_LAST_INPUT;
    default:
        return CFW_SOCD_OFF;
    }
}

static uint32_t cfw_socd_to_woot(cfw_socd_mode_t m) {
    switch (m) {
    case CFW_SOCD_NEUTRAL:
        return 1U;
    case CFW_SOCD_PRIORITY_A:
        return 2U;
    case CFW_SOCD_PRIORITY_B:
        return 3U;
    case CFW_SOCD_LAST_INPUT:
    case CFW_SOCD_FIRST_INPUT:
        return 4U;
    default:
        return 0U;
    }
}

static uint8_t dks_points_to_flags(const uint8_t bmp[4], uint8_t action_idx) {
    uint8_t shift = (uint8_t)(action_idx * 2U);
    uint8_t p0 = (uint8_t)((bmp[0] >> shift) & 0x03U);
    uint8_t p1 = (uint8_t)((bmp[1] >> shift) & 0x03U);
    uint8_t p2 = (uint8_t)((bmp[2] >> shift) & 0x03U);
    uint8_t p3 = (uint8_t)((bmp[3] >> shift) & 0x03U);

    uint8_t flags = 0U;
    /* Wootility 2-bit: 0=HOLD(不變), 1=DOWN(按住開始), 2=UP(釋放), 3=SINGLE(單次脈衝) */
    if (p0 == 1U || p1 == 1U) {
        flags |= CFW_DKS_FLAG_HOLD;
        if (p0 == 1U) {
            flags |= CFW_DKS_FLAG_PRESS_ACT1;
            if (p1 != 2U) {
                flags |= CFW_DKS_FLAG_PRESS_ACT2;
            }
        }
        if (p1 == 1U) {
            flags |= CFW_DKS_FLAG_PRESS_ACT2;
        }
        return flags;
    }
    if (p0 == 3U) {
        flags |= CFW_DKS_FLAG_PRESS_ACT1;
    }
    if (p1 == 3U) {
        flags |= CFW_DKS_FLAG_PRESS_ACT2;
    }
    if (p2 == 3U) {
        flags |= CFW_DKS_FLAG_RELEASE_REL1;
    }
    if (p3 == 3U) {
        flags |= CFW_DKS_FLAG_RELEASE_REL2;
    }
    return flags;
}

static void dks_flags_to_points(uint8_t flags, uint8_t action_idx, uint8_t bmp[4]) {
    uint8_t shift = (uint8_t)(action_idx * 2U);
    uint8_t p0 = 0U;
    uint8_t p1 = 0U;
    uint8_t p2 = 0U;
    uint8_t p3 = 0U;
    if ((flags & CFW_DKS_FLAG_HOLD) != 0U) {
        bool a1 = ((flags & CFW_DKS_FLAG_PRESS_ACT1) != 0U);
        bool a2 = ((flags & CFW_DKS_FLAG_PRESS_ACT2) != 0U);
        if (a1 && a2) {
            p0 = 1U;
            p3 = 2U;
        } else if (a1) {
            p0 = 1U;
            p1 = 2U;
        } else if (a2) {
            p1 = 1U;
            p2 = 2U;
        }
    } else {
        if ((flags & CFW_DKS_FLAG_PRESS_ACT1) != 0U) {
            p0 = 3U;
        }
        if ((flags & CFW_DKS_FLAG_PRESS_ACT2) != 0U) {
            p1 = 3U;
        }
        if ((flags & CFW_DKS_FLAG_RELEASE_REL1) != 0U) {
            p2 = 3U;
        }
        if ((flags & CFW_DKS_FLAG_RELEASE_REL2) != 0U) {
            p3 = 3U;
        }
    }
    bmp[0] |= (uint8_t)(p0 << shift);
    bmp[1] |= (uint8_t)(p1 << shift);
    bmp[2] |= (uint8_t)(p2 << shift);
    bmp[3] |= (uint8_t)(p3 << shift);
}

static void reset_profile_akc(cfw_keymap_profile_t *km) {
    if (km == NULL) {
        return;
    }
    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        km->keys[k].mode = CFW_KEY_MODE_NORMAL;
        km->keys[k].hold_keycode = CFW_KEYCODE_TRANSPARENT;
        km->keys[k].dks_slot = 0U;
        km->keys[k].akc_layer = 0U;
    }
    km->socd_pair_count = 0U;
    km->rappy_pair_count = 0U;
}

static uint8_t dks_pack_raw_points(const uint8_t bmp[4], uint8_t action_idx) {
    uint8_t shift = (uint8_t)(action_idx * 2U);
    uint8_t p0 = (uint8_t)((bmp[0] >> shift) & 0x03U);
    uint8_t p1 = (uint8_t)((bmp[1] >> shift) & 0x03U);
    uint8_t p2 = (uint8_t)((bmp[2] >> shift) & 0x03U);
    uint8_t p3 = (uint8_t)((bmp[3] >> shift) & 0x03U);
    return (uint8_t)(p0 | (p1 << 2) | (p2 << 4) | (p3 << 6));
}

static void dks_unpack_raw_points(uint8_t raw_points, uint8_t action_idx, uint8_t bmp[4]) {
    uint8_t shift = (uint8_t)(action_idx * 2U);
    bmp[0] |= (uint8_t)((raw_points & 0x03U) << shift);
    bmp[1] |= (uint8_t)(((raw_points >> 2) & 0x03U) << shift);
    bmp[2] |= (uint8_t)(((raw_points >> 4) & 0x03U) << shift);
    bmp[3] |= (uint8_t)(((raw_points >> 6) & 0x03U) << shift);
}

static uint8_t dks_tick_rate_to_ms(uint8_t tick_rate) {
    if (tick_rate == 0U) {
        return 5U; /* NoTick */
    }
    if (tick_rate == 1U) {
        return 17U; /* Tick60 (60 Hz) */
    }
    return 34U; /* Tick30 (30 Hz，Wootility 預設) */
}

/* Wootility 官方全部 49 種支援磁軸規格表：{type, max_steps(每 step=0.05mm), sortOrder} */
#define CFW_SUPPORTED_SWITCH_COUNT 49U
#define CFW_SUPPORTED_SWITCH_PAGE_SIZE 18U
static const uint8_t k_supported_switches[CFW_SUPPORTED_SWITCH_COUNT][3] = {
    {0U, 80U, 0U},   /* Wooting Lekker V1/V2 (4.00 mm) */
    {1U, 80U, 0U},   /* Wooting Lekker Tikken (4.00 mm) */
    {2U, 66U, 0U},   /* Gateron Jade (3.30 mm) */
    {3U, 68U, 7U},   /* Geon Raw HE (3.40 mm) */
    {4U, 68U, 6U},   /* TTC x Woot KOM RGB (3.40 mm) */
    {5U, 68U, 6U},   /* TTC x Woot KOM POM (3.40 mm) */
    {6U, 70U, 6U},   /* TTC King / 萬磁王 (3.50 mm) */
    {7U, 68U, 6U},   /* TTC KOM RGB (3.40 mm) */
    {8U, 68U, 6U},   /* TTC KOM POM (3.40 mm) */
    {9U, 66U, 2U},   /* Gateron Jade Gaming (3.30 mm) */
    {10U, 68U, 3U},  /* Gateron Jade Pro (3.40 mm) */
    {11U, 64U, 5U},  /* Gateron Spark (3.20 mm) */
    {12U, 68U, 11U}, /* Owlab Ti HE (3.40 mm) */
    {13U, 66U, 11U}, /* PHYLINA Thunder Flash White (3.30 mm) */
    {14U, 70U, 14U}, /* UR Ice Ultra (3.50 mm) */
    {15U, 70U, 16U}, /* WS Flux Deep Clacky (3.50 mm) */
    {16U, 64U, 4U},  /* Gateron Jade Ultra (3.20 mm) */
    {17U, 68U, 3U},  /* Gateron Jade Ruby (3.40 mm) */
    {18U, 66U, 10U}, /* MMD C1 (3.30 mm) */
    {19U, 68U, 7U},  /* Geon Raptor HE V2 (3.40 mm) */
    {20U, 68U, 1U},  /* Gateron Jade Emerald (3.40 mm) */
    {21U, 70U, 6U},  /* TTC KOM Flip (3.50 mm) */
    {22U, 69U, 6U},  /* TTC Horse (3.45 mm) */
    {23U, 64U, 13U}, /* Unionwell Xueyao (3.20 mm) */
    {24U, 70U, 8U},  /* GravaStar UFO (3.50 mm) */
    {25U, 68U, 9U},  /* KeyTok Nova (3.40 mm) */
    {26U, 68U, 11U}, /* HMX SquisHE (3.40 mm) */
    {27U, 70U, 15U}, /* WS Diamond (3.50 mm) */
    {28U, 68U, 7U},  /* Akko Astrolink HE / 星引力磁軸 (3.40 mm) */
    {29U, 68U, 8U},  /* HMX Gamer Fuel (3.40 mm) */
    {30U, 66U, 4U},  /* Gateron Green Dragon (3.30 mm) */
    {31U, 64U, 12U}, /* Unionwell BingYao (3.20 mm) */
    {32U, 66U, 14U}, /* WS Dash (3.30 mm) */
    {33U, 70U, 2U},  /* Gateron Jade Max (3.50 mm) */
    {34U, 80U, 4U},  /* Gateron KS20 Dual Rail (4.00 mm) */
    {35U, 76U, 10U}, /* Neo Lavender HE (3.80 mm) */
    {36U, 68U, 7U},  /* Everglide Wukong (3.40 mm) */
    {37U, 70U, 0U},  /* Gateron Jade Air (3.50 mm) */
    {38U, 64U, 0U},  /* Gateron Jade Attraction (3.20 mm) */
    {39U, 70U, 0U},  /* Gateron Jade Delta (3.50 mm) */
    {40U, 64U, 0U},  /* Gateron Jade Dragon (3.20 mm) */
    {41U, 80U, 7U},  /* Glorious Raptor HE (4.00 mm) */
    {42U, 68U, 9U},  /* MelGeek TTC Zero 35 (3.40 mm) */
    {43U, 68U, 6U},  /* TTC Lite KOM (3.40 mm) */
    {44U, 68U, 6U},  /* TTC Pro KOM (3.40 mm) */
    {45U, 70U, 10U}, /* SixRealms HiFi (3.50 mm) */
    {46U, 70U, 11U}, /* UGAMING Mount Tai HE (3.50 mm) */
    {47U, 68U, 11U}, /* UGAMING Mount Tai GT HE (3.40 mm) */
    {48U, 68U, 11U}, /* UGAMING Berserk (3.40 mm) */
};

static uint16_t switch_type_to_travel_cmm(uint32_t sw_type, uint32_t spacer) {
    uint16_t travel = 400U;
    if (sw_type < CFW_SUPPORTED_SWITCH_COUNT) {
        /* stepsPerMM = 20 -> 每 1 step = 0.05 mm = 5 cmm */
        travel = (uint16_t)((uint32_t)k_supported_switches[sw_type][1] * 5U);
    }
    /* Wootility 允許最大墊片至 range.max - 1.00 mm（最長 4.00 mm 軸體可達 60 steps = 3.00 mm） */
    if (spacer > 0U && spacer <= 60U) {
        uint16_t cut = (uint16_t)(spacer * 5U);
        travel = (travel > (uint16_t)(100U + cut)) ? (uint16_t)(travel - cut) : 100U;
    }
    return travel;
}

static void pb_decode_akc_item(cfw_user_profile_t *prof, uint8_t *next_dks_slot, const uint8_t *pb,
                               size_t pb_len) {
    cfw_keymap_profile_t *km = &prof->keymap;
    uint32_t key_index = 0xFFU;
    uint32_t akc_layer = 0U;
    uint8_t akc_kind = 0U;
    const uint8_t *sub_ptr = NULL;
    size_t sub_len = 0U;

    size_t pos = 0U;
    while (pos < pb_len) {
        uint32_t tag = 0U;
        if (!pb_read_varint(pb, pb_len, &pos, &tag)) {
            break;
        }
        uint8_t fnum = (uint8_t)(tag >> 3);
        uint8_t wtype = (uint8_t)(tag & 0x07U);
        if (fnum == 8U && wtype == 0U) {
            (void)pb_read_varint(pb, pb_len, &pos, &key_index);
        } else if (fnum == 9U && wtype == 0U) {
            (void)pb_read_varint(pb, pb_len, &pos, &akc_layer);
        } else if (fnum >= 1U && fnum <= 5U && wtype == 2U) {
            uint32_t sl = 0U;
            if (!pb_read_sub_len(pb, pb_len, &pos, &sl)) {
                break;
            }
            akc_kind = fnum;
            sub_ptr = &pb[pos];
            sub_len = (size_t)sl;
            pos += sl;
        } else if (!pb_skip_field(pb, pb_len, &pos, wtype)) {
            break;
        }
    }

    uint8_t k = woot_key_index_to_key(key_index);
    if (k >= CFW_MATRIX_KEY_COUNT || sub_ptr == NULL) {
        return;
    }
    uint8_t layer_clamped = (akc_layer < CFW_MAX_LAYERS) ? (uint8_t)akc_layer : 0U;

    size_t sp = 0U;
    if (akc_kind == 1U) { /* DKS */
        if (*next_dks_slot >= CFW_MAX_DKS_SLOTS) {
            return;
        }
        uint8_t slot_idx = (*next_dks_slot)++;
        cfw_dks_slot_t *slot = &km->dks_slots[slot_idx];
        uint16_t key_act = prof->hall[k].actuation_cmm;
        if (key_act < 20U || key_act > 350U) {
            key_act = 150U;
        }
        slot->act1_cmm = key_act;
        slot->act2_cmm = 360U;
        slot->rel1_cmm = 320U;
        slot->rel2_cmm = (key_act > 20U) ? (uint16_t)(key_act - 20U) : 5U;
        slot->tap_duration_ms = dks_tick_rate_to_ms(prof->dks_tick_rate);
        uint8_t keys_raw[4] = {0U, 0U, 0U, 0U};
        uint8_t bmp_raw[4] = {0U, 0U, 0U, 0U};
        while (sp < sub_len) {
            uint32_t stag = 0U;
            if (!pb_read_varint(sub_ptr, sub_len, &sp, &stag)) {
                break;
            }
            uint8_t sf = (uint8_t)(stag >> 3);
            uint8_t sw = (uint8_t)(stag & 0x07U);
            if ((sf == 1U || sf == 2U) && sw == 2U) {
                uint32_t bl = 0U;
                if (!pb_read_sub_len(sub_ptr, sub_len, &sp, &bl)) {
                    break;
                }
                size_t n = (bl < 4U) ? (size_t)bl : 4U;
                memcpy((sf == 1U) ? keys_raw : bmp_raw, &sub_ptr[sp], n);
                sp += bl;
            } else if (sf == 3U && sw == 0U) {
                uint32_t sec = 0U;
                if (pb_read_varint(sub_ptr, sub_len, &sp, &sec) && sec > 16384U) {
                    slot->act2_cmm = woot_raw_to_cmm(sec);
                    slot->rel1_cmm =
                        (slot->act2_cmm > 30U) ? (uint16_t)(slot->act2_cmm - 30U) : 50U;
                }
            } else if (!pb_skip_field(sub_ptr, sub_len, &sp, sw)) {
                break;
            }
        }
        for (uint8_t a = 0U; a < CFW_DKS_ACTIONS_PER_SLOT; ++a) {
            slot->actions[a].keycode = woot_key_to_hid(keys_raw[a]);
            slot->actions[a].raw_points = dks_pack_raw_points(bmp_raw, a);
            slot->actions[a].flags =
                (uint8_t)(dks_points_to_flags(bmp_raw, a) | CFW_DKS_FLAG_RAW_POINTS);
        }
        km->keys[k].mode = CFW_KEY_MODE_DKS;
        km->keys[k].dks_slot = slot_idx;
        km->keys[k].akc_layer = layer_clamped;
    } else if (akc_kind == 2U) { /* Mod-Tap */
        uint32_t tap_b = 0xFFU;
        uint32_t hold_b = 0xFFU;
        uint32_t hold_ms = 200U;
        while (sp < sub_len) {
            uint32_t stag = 0U;
            if (!pb_read_varint(sub_ptr, sub_len, &sp, &stag)) {
                break;
            }
            uint8_t sf = (uint8_t)(stag >> 3);
            uint8_t sw = (uint8_t)(stag & 0x07U);
            uint32_t v = 0U;
            if (sw == 0U && pb_read_varint(sub_ptr, sub_len, &sp, &v)) {
                if (sf == 1U) {
                    tap_b = v;
                } else if (sf == 2U) {
                    hold_b = v;
                } else if (sf == 3U && v > 0U && v <= 5000U) {
                    hold_ms = v;
                }
            } else if (!pb_skip_field(sub_ptr, sub_len, &sp, sw)) {
                break;
            }
        }
        km->keys[k].mode = CFW_KEY_MODE_MOD_TAP;
        km->keys[k].akc_layer = layer_clamped;
        if (tap_b < 0xFFU) {
            km->keys[k].base_keycode = woot_key_to_hid((uint8_t)tap_b);
        }
        if (hold_b < 0xFFU) {
            km->keys[k].hold_keycode = woot_key_to_hid((uint8_t)hold_b);
        }
        km->keys[k].hold_delay_ms = (uint16_t)hold_ms;
    } else if (akc_kind == 3U) { /* Toggle Key */
        uint32_t kb = 0xFFU;
        while (sp < sub_len) {
            uint32_t stag = 0U;
            if (!pb_read_varint(sub_ptr, sub_len, &sp, &stag)) {
                break;
            }
            uint8_t sf = (uint8_t)(stag >> 3);
            uint8_t sw = (uint8_t)(stag & 0x07U);
            if (sf == 1U && sw == 0U) {
                (void)pb_read_varint(sub_ptr, sub_len, &sp, &kb);
            } else if (!pb_skip_field(sub_ptr, sub_len, &sp, sw)) {
                break;
            }
        }
        km->keys[k].mode = CFW_KEY_MODE_TOGGLE;
        km->keys[k].akc_layer = layer_clamped;
        if (kb < 0xFFU) {
            km->keys[k].base_keycode = woot_key_to_hid((uint8_t)kb);
        }
    } else if (akc_kind == 4U || akc_kind == 5U) { /* Rappy Snappy (4) / SOCD (5) */
        uint32_t sec_ki = 0xFFU;
        uint32_t socd_type = 0U;
        bool both_bottom = false;
        while (sp < sub_len) {
            uint32_t stag = 0U;
            if (!pb_read_varint(sub_ptr, sub_len, &sp, &stag)) {
                break;
            }
            uint8_t sf = (uint8_t)(stag >> 3);
            uint8_t sw = (uint8_t)(stag & 0x07U);
            uint32_t v = 0U;
            if (sw == 0U && pb_read_varint(sub_ptr, sub_len, &sp, &v)) {
                if (sf == 1U) {
                    sec_ki = v;
                } else if (sf == 2U) {
                    socd_type = v;
                } else if (sf == 3U) {
                    both_bottom = (v != 0U);
                }
            } else if (!pb_skip_field(sub_ptr, sub_len, &sp, sw)) {
                break;
            }
        }
        uint8_t k2 = woot_key_index_to_key(sec_ki);
        if (k2 < CFW_MATRIX_KEY_COUNT && k2 != k) {
            cfw_socd_mode_t sm = woot_socd_to_cfw(socd_type);
            if (akc_kind == 4U && km->rappy_pair_count < CFW_MAX_RAPPY_PAIRS) {
                cfw_rappy_pair_t *rp = &km->rappy_pairs[km->rappy_pair_count++];
                rp->key_a = k;
                rp->key_b = k2;
                rp->hysteresis_cmm = 5U;
                rp->enabled = true;
                rp->socd_mode = sm;
                rp->layer = layer_clamped;
            } else if (akc_kind == 5U && sm != CFW_SOCD_OFF &&
                       km->socd_pair_count < CFW_MAX_SOCD_PAIRS) {
                cfw_socd_pair_t *spair = &km->socd_pairs[km->socd_pair_count++];
                spair->key_a = k;
                spair->key_b = k2;
                spair->mode = sm;
                spair->layer = layer_clamped;
                spair->input_both_bottom_out = both_bottom;
                uint16_t ft = prof->hall[k].full_travel_cmm;
                spair->bottom_out_cmm = (ft > 25U) ? (uint16_t)(ft - 25U) : 300U;
            }
        }
    }
}

static void pb_decode_akc_profile(cfw_user_profile_t *prof, const uint8_t *pb, size_t pb_len) {
    if (prof == NULL) {
        return;
    }
    cfw_keymap_profile_t *km = &prof->keymap;
    if (pb == NULL || pb_len == 0U) {
        reset_profile_akc(km);
        return;
    }
    /* 先掃描 startPoint（field 2）：只有 startPoint == 0 時才清空舊設定（支援分頁送入） */
    uint32_t start_point = 0U;
    size_t scan = 0U;
    while (scan < pb_len) {
        uint32_t tag = 0U;
        if (!pb_read_varint(pb, pb_len, &scan, &tag)) {
            break;
        }
        if ((tag >> 3) == 2U && (tag & 0x07U) == 0U) {
            (void)pb_read_varint(pb, pb_len, &scan, &start_point);
        } else if (!pb_skip_field(pb, pb_len, &scan, (uint8_t)(tag & 0x07U))) {
            break;
        }
    }
    uint8_t next_dks_slot = 0U;
    if (start_point == 0U) {
        reset_profile_akc(km);
    } else {
        for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
            if (km->keys[k].mode == CFW_KEY_MODE_DKS && km->keys[k].dks_slot >= next_dks_slot) {
                next_dks_slot = (uint8_t)(km->keys[k].dks_slot + 1U);
            }
        }
    }

    size_t pos = 0U;
    while (pos < pb_len) {
        uint32_t tag = 0U;
        if (!pb_read_varint(pb, pb_len, &pos, &tag)) {
            break;
        }
        if ((tag >> 3) == 1U && (tag & 0x07U) == 2U) {
            uint32_t ilen = 0U;
            if (!pb_read_sub_len(pb, pb_len, &pos, &ilen)) {
                break;
            }
            pb_decode_akc_item(prof, &next_dks_slot, &pb[pos], (size_t)ilen);
            pos += ilen;
        } else if (!pb_skip_field(pb, pb_len, &pos, (uint8_t)(tag & 0x07U))) {
            break;
        }
    }
}

static size_t pb_encode_akc_profile(const cfw_keymap_profile_t *km, uint8_t start_idx, uint8_t *dst,
                                    size_t cap) {
    if (km == NULL) {
        return 0U;
    }
    /* 先計算總項目數 */
    uint32_t total = 0U;
    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        if (km->keys[k].mode == CFW_KEY_MODE_DKS || km->keys[k].mode == CFW_KEY_MODE_MOD_TAP ||
            km->keys[k].mode == CFW_KEY_MODE_TOGGLE) {
            total++;
        }
    }
    for (uint8_t r = 0U; r < km->rappy_pair_count && r < CFW_MAX_RAPPY_PAIRS; ++r) {
        if (km->rappy_pairs[r].enabled) {
            total++;
        }
    }
    for (uint8_t s = 0U; s < km->socd_pair_count && s < CFW_MAX_SOCD_PAIRS; ++s) {
        if (km->socd_pairs[s].mode != CFW_SOCD_OFF) {
            total++;
        }
    }

    size_t pos = 0U;
    uint32_t cur_idx = 0U;
    size_t item_budget = (cap > 12U) ? (cap - 12U) : 0U;
    bool budget_full = false;

    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT && !budget_full; ++k) {
        const cfw_key_binding_t *b = &km->keys[k];
        if (b->mode != CFW_KEY_MODE_DKS && b->mode != CFW_KEY_MODE_MOD_TAP &&
            b->mode != CFW_KEY_MODE_TOGGLE) {
            continue;
        }
        if (cur_idx >= (uint32_t)start_idx) {
            uint8_t item_pb[40];
            size_t ipos = 0U;
            if (b->mode == CFW_KEY_MODE_DKS && b->dks_slot < CFW_MAX_DKS_SLOTS) {
                const cfw_dks_slot_t *sl = &km->dks_slots[b->dks_slot];
                uint8_t keys_raw[4];
                uint8_t bmp_raw[4] = {0U, 0U, 0U, 0U};
                for (uint8_t a = 0U; a < 4U; ++a) {
                    keys_raw[a] = hid_to_woot_key(sl->actions[a].keycode, false);
                    if ((sl->actions[a].flags & CFW_DKS_FLAG_RAW_POINTS) != 0U) {
                        dks_unpack_raw_points(sl->actions[a].raw_points, a, bmp_raw);
                    } else {
                        dks_flags_to_points(sl->actions[a].flags, a, bmp_raw);
                    }
                }
                uint8_t dks_pb[24];
                size_t dpos = 0U;
                dpos = pb_write_bytes_field(dks_pb, dpos, sizeof(dks_pb), 1U, keys_raw, 4U);
                dpos = pb_write_bytes_field(dks_pb, dpos, sizeof(dks_pb), 2U, bmp_raw, 4U);
                dpos = pb_write_u32_field(dks_pb, dpos, sizeof(dks_pb), 3U,
                                          cmm_to_woot_raw(sl->act2_cmm));
                ipos = pb_write_bytes_field(item_pb, ipos, sizeof(item_pb), 1U, dks_pb, dpos);
            } else if (b->mode == CFW_KEY_MODE_MOD_TAP) {
                uint8_t mt_pb[16];
                size_t mpos = 0U;
                mpos = pb_write_u32_field(mt_pb, mpos, sizeof(mt_pb), 1U,
                                          hid_to_woot_key(b->base_keycode, false));
                mpos = pb_write_u32_field(mt_pb, mpos, sizeof(mt_pb), 2U,
                                          hid_to_woot_key(b->hold_keycode, false));
                mpos = pb_write_u32_field(mt_pb, mpos, sizeof(mt_pb), 3U, b->hold_delay_ms);
                ipos = pb_write_bytes_field(item_pb, ipos, sizeof(item_pb), 2U, mt_pb, mpos);
            } else if (b->mode == CFW_KEY_MODE_TOGGLE) {
                uint8_t tg_pb[8];
                size_t tpos = pb_write_u32_field(tg_pb, 0U, sizeof(tg_pb), 1U,
                                                 hid_to_woot_key(b->base_keycode, false));
                ipos = pb_write_bytes_field(item_pb, ipos, sizeof(item_pb), 3U, tg_pb, tpos);
            }
            ipos = pb_write_u32_field(item_pb, ipos, sizeof(item_pb), 8U, key_to_woot_key_index(k));
            ipos = pb_write_u32_field(item_pb, ipos, sizeof(item_pb), 9U, b->akc_layer);
            if (pos + ipos + 3U > item_budget) {
                budget_full = true;
                break;
            }
            pos = pb_write_bytes_field(dst, pos, item_budget, 1U, item_pb, ipos);
        }
        cur_idx++;
    }

    for (uint8_t r = 0U; r < km->rappy_pair_count && r < CFW_MAX_RAPPY_PAIRS && !budget_full; ++r) {
        if (!km->rappy_pairs[r].enabled) {
            continue;
        }
        if (cur_idx >= (uint32_t)start_idx) {
            uint8_t rp_pb[12];
            size_t rpos = 0U;
            rpos = pb_write_u32_field(rp_pb, rpos, sizeof(rp_pb), 1U,
                                      key_to_woot_key_index(km->rappy_pairs[r].key_b));
            rpos = pb_write_u32_field(rp_pb, rpos, sizeof(rp_pb), 2U,
                                      cfw_socd_to_woot(km->rappy_pairs[r].socd_mode));
            uint8_t item_pb[24];
            size_t ipos = 0U;
            ipos = pb_write_bytes_field(item_pb, ipos, sizeof(item_pb), 4U, rp_pb, rpos);
            ipos = pb_write_u32_field(item_pb, ipos, sizeof(item_pb), 8U,
                                      key_to_woot_key_index(km->rappy_pairs[r].key_a));
            ipos = pb_write_u32_field(item_pb, ipos, sizeof(item_pb), 9U, km->rappy_pairs[r].layer);
            if (pos + ipos + 3U > item_budget) {
                budget_full = true;
                break;
            }
            pos = pb_write_bytes_field(dst, pos, item_budget, 1U, item_pb, ipos);
        }
        cur_idx++;
    }

    for (uint8_t s = 0U; s < km->socd_pair_count && s < CFW_MAX_SOCD_PAIRS && !budget_full; ++s) {
        if (km->socd_pairs[s].mode == CFW_SOCD_OFF) {
            continue;
        }
        if (cur_idx >= (uint32_t)start_idx) {
            uint8_t sc_pb[16];
            size_t spos = 0U;
            spos = pb_write_u32_field(sc_pb, spos, sizeof(sc_pb), 1U,
                                      key_to_woot_key_index(km->socd_pairs[s].key_b));
            spos = pb_write_u32_field(sc_pb, spos, sizeof(sc_pb), 2U,
                                      cfw_socd_to_woot(km->socd_pairs[s].mode));
            if (km->socd_pairs[s].input_both_bottom_out) {
                spos = pb_write_u32_field(sc_pb, spos, sizeof(sc_pb), 3U, 1U);
            }
            uint8_t item_pb[28];
            size_t ipos = 0U;
            ipos = pb_write_bytes_field(item_pb, ipos, sizeof(item_pb), 5U, sc_pb, spos);
            ipos = pb_write_u32_field(item_pb, ipos, sizeof(item_pb), 8U,
                                      key_to_woot_key_index(km->socd_pairs[s].key_a));
            ipos = pb_write_u32_field(item_pb, ipos, sizeof(item_pb), 9U, km->socd_pairs[s].layer);
            if (pos + ipos + 3U > item_budget) {
                budget_full = true;
                break;
            }
            pos = pb_write_bytes_field(dst, pos, item_budget, 1U, item_pb, ipos);
        }
        cur_idx++;
    }

    pos = pb_write_u32_field(dst, pos, cap, 2U, (uint32_t)start_idx);
    pos = pb_write_u32_field(dst, pos, cap, 3U, total);
    return pos;
}

/* 將 6×CFW_WOOT_MATRIX_COLS 矩陣編碼為 Wootility profiles.KeyMapping / profiles.MatrixBytes */
static size_t pb_encode_matrix_6xN(uint8_t *dst, size_t cap, const uint8_t *mat) {
    size_t pos = 0U;
    for (uint8_t r = 0U; r < 6U; ++r) {
        uint8_t row_msg[CFW_WOOT_MATRIX_COLS + 4U];
        size_t rpos = pb_write_bytes_field(row_msg, 0U, sizeof(row_msg), 1U,
                                           &mat[r * CFW_WOOT_MATRIX_COLS], CFW_WOOT_MATRIX_COLS);
        pos = pb_write_bytes_field(dst, pos, cap, 1U, row_msg, rpos);
    }
    return pos;
}

static uint16_t rgb_to_rgb565(cfw_rgb_color_t c) {
    return (uint16_t)((((uint16_t)(c.r >> 3)) << 11) | (((uint16_t)(c.g >> 2)) << 5) |
                      ((uint16_t)(c.b >> 3)));
}

/* 將指定 3 列（start_row..start_row+2）各 CFW_WOOT_MATRIX_COLS 欄之 RGB565 編碼為 profiles.PartialColors */
static size_t pb_encode_rgb_half(uint8_t *dst, size_t cap, const cfw_user_profile_t *prof,
                                 uint8_t start_row) {
    uint16_t mat[6][CFW_WOOT_MATRIX_COLS];
    memset(mat, 0, sizeof(mat));
    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        uint8_t r = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + CFW_WOOT_ROW_OFFSET);
        uint8_t c = CFW_BOARD_WOOTING_COL[k];
        if (r < 6U && c < CFW_WOOT_MATRIX_COLS) {
            cfw_rgb_color_t col = {0U, 200U, 255U};
            if (prof != NULL) {
                col = prof->rgb.use_per_key ? prof->rgb.per_key_colors[k] : prof->rgb.primary_color;
            }
            mat[r][c] = rgb_to_rgb565(col);
        }
    }

    size_t pos = 0U;
    for (uint8_t r = start_row; r < (uint8_t)(start_row + 3U) && r < 6U; ++r) {
        uint8_t packed[CFW_WOOT_MATRIX_COLS * 3U + 4U];
        size_t ppos = 0U;
        for (uint8_t c = 0U; c < CFW_WOOT_MATRIX_COLS; ++c) {
            ppos = pb_write_varint(packed, ppos, sizeof(packed), (uint32_t)mat[r][c]);
        }
        uint8_t row_msg[CFW_WOOT_MATRIX_COLS * 3U + 12U];
        size_t rpos = pb_write_bytes_field(row_msg, 0U, sizeof(row_msg), 1U, packed, ppos);
        pos = pb_write_bytes_field(dst, pos, cap, 1U, row_msg, rpos);
    }
    return pos;
}

static size_t pb_encode_rgb_layer_half(uint8_t *dst, size_t cap, const cfw_user_profile_t *prof,
                                       uint8_t layer_idx, uint8_t start_row) {
    uint16_t mat[6][CFW_WOOT_MATRIX_COLS];
    for (uint8_t r = 0U; r < 6U; ++r) {
        for (uint8_t c = 0U; c < CFW_WOOT_MATRIX_COLS; ++c) {
            mat[r][c] = 0xFFFFU;
        }
    }
    if (prof != NULL && layer_idx < 3U) {
        for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
            uint8_t r = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + CFW_WOOT_ROW_OFFSET);
            uint8_t c = CFW_BOARD_WOOTING_COL[k];
            if (r < 6U && c < CFW_WOOT_MATRIX_COLS) {
                mat[r][c] = prof->rgb.layer_colors_565[layer_idx][k];
            }
        }
    }

    size_t pos = 0U;
    for (uint8_t r = start_row; r < (uint8_t)(start_row + 3U) && r < 6U; ++r) {
        uint8_t packed[CFW_WOOT_MATRIX_COLS * 3U + 4U];
        size_t ppos = 0U;
        for (uint8_t c = 0U; c < CFW_WOOT_MATRIX_COLS; ++c) {
            ppos = pb_write_varint(packed, ppos, sizeof(packed), (uint32_t)mat[r][c]);
        }
        uint8_t row_msg[CFW_WOOT_MATRIX_COLS * 3U + 12U];
        size_t rpos = pb_write_bytes_field(row_msg, 0U, sizeof(row_msg), 1U, packed, ppos);
        pos = pb_write_bytes_field(dst, pos, cap, 1U, row_msg, rpos);
    }
    return pos;
}

static void pb_decode_rgb_half(cfw_user_profile_t *prof, uint8_t start_row, const uint8_t *pb,
                               size_t pb_len) {
    if (prof == NULL || pb == NULL || pb_len == 0U) {
        return;
    }
    uint16_t mat[3][CFW_WOOT_MATRIX_COLS];
    memset(mat, 0, sizeof(mat));
    size_t pos = 0U;
    uint8_t r = 0U;
    while (pos < pb_len && r < 3U) {
        uint32_t tag = 0U;
        if (!pb_read_varint(pb, pb_len, &pos, &tag)) {
            break;
        }
        uint8_t fnum = (uint8_t)(tag >> 3);
        uint8_t wtype = (uint8_t)(tag & 0x07U);
        if (fnum == 1U && wtype == 2U) {
            uint32_t row_len = 0U;
            if (!pb_read_sub_len(pb, pb_len, &pos, &row_len)) {
                break;
            }
            size_t rpos = pos;
            size_t rend = pos + row_len;
            uint8_t c = 0U;
            while (rpos < rend && c < CFW_WOOT_MATRIX_COLS) {
                uint32_t rtag = 0U;
                if (!pb_read_varint(pb, rend, &rpos, &rtag)) {
                    break;
                }
                uint8_t rf = (uint8_t)(rtag >> 3);
                uint8_t rw = (uint8_t)(rtag & 0x07U);
                if (rf == 1U && rw == 2U) {
                    uint32_t plen = 0U;
                    if (!pb_read_sub_len(pb, rend, &rpos, &plen)) {
                        break;
                    }
                    size_t pend = rpos + plen;
                    while (rpos < pend && c < CFW_WOOT_MATRIX_COLS) {
                        uint32_t v = 0U;
                        if (!pb_read_varint(pb, pend, &rpos, &v)) {
                            break;
                        }
                        mat[r][c++] = (uint16_t)(v & 0xFFFFU);
                    }
                    rpos = pend;
                } else if (rf == 1U && rw == 0U) {
                    uint32_t v = 0U;
                    if (!pb_read_varint(pb, rend, &rpos, &v)) {
                        break;
                    }
                    mat[r][c++] = (uint16_t)(v & 0xFFFFU);
                } else if (!pb_skip_field(pb, rend, &rpos, rw)) {
                    break;
                }
            }
            pos = rend;
            r++;
        } else if (!pb_skip_field(pb, pb_len, &pos, wtype)) {
            break;
        }
    }

    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        uint8_t kr = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + CFW_WOOT_ROW_OFFSET);
        uint8_t kc = CFW_BOARD_WOOTING_COL[k];
        if (kr >= start_row && kr < (uint8_t)(start_row + 3U) && kc < CFW_WOOT_MATRIX_COLS) {
            prof->rgb.per_key_colors[k] = cfw_rgb_from_rgb565(mat[kr - start_row][kc]);
        }
    }
    prof->rgb.use_per_key = true;
}

static cfw_user_profile_t *select_user_profile_ns(cfw_woot_ctx_t *ctx, uint8_t prof_idx,
                                                  uint8_t prof_ns) {
    return resolve_profile_slot(ctx, prof_idx, prof_ns, NULL);
}

static void get_effective_profile_id(const cfw_woot_ctx_t *ctx, uint8_t *out_idx, uint8_t *out_ns) {
    uint8_t idx = 0U;
    uint8_t ns = 0U;
    if (ctx != NULL && ctx->config != NULL) {
        if (ctx->linked_profile_active) {
            if (ctx->linked_profile_ns == 1U &&
                ctx->linked_profile_idx < ctx->config->linked_profile_count &&
                ctx->linked_profile_idx < CFW_MAX_LINKED_PROFILES) {
                idx = ctx->linked_profile_idx;
                ns = 1U;
            } else if (ctx->linked_profile_ns == 0U && ctx->linked_profile_idx < CFW_MAX_PROFILES) {
                idx = ctx->linked_profile_idx;
                ns = 0U;
            } else {
                idx = (ctx->config->active_profile < CFW_MAX_PROFILES) ? ctx->config->active_profile
                                                                       : 0U;
            }
        } else {
            idx =
                (ctx->config->active_profile < CFW_MAX_PROFILES) ? ctx->config->active_profile : 0U;
        }
    }
    if (out_idx != NULL) {
        *out_idx = idx;
    }
    if (out_ns != NULL) {
        *out_ns = ns;
    }
}

const cfw_user_profile_t *cfw_woot_get_effective_profile(const cfw_woot_ctx_t *ctx,
                                                         uint8_t *out_slot) {
    if (ctx == NULL || ctx->config == NULL) {
        if (out_slot != NULL) {
            *out_slot = 0U;
        }
        return NULL;
    }
    uint8_t idx = 0U;
    uint8_t ns = 0U;
    get_effective_profile_id(ctx, &idx, &ns);
    uint8_t slot = (ns == 1U) ? (uint8_t)(CFW_MAX_PROFILES + idx) : idx;
    if (out_slot != NULL) {
        *out_slot = slot;
    }
    return profile_by_slot_const(ctx->config, slot);
}

cfw_user_profile_t *cfw_woot_get_effective_profile_mut(cfw_woot_ctx_t *ctx, uint8_t *out_slot) {
    if (ctx == NULL || ctx->config == NULL) {
        if (out_slot != NULL) {
            *out_slot = 0U;
        }
        return NULL;
    }
    uint8_t idx = 0U;
    uint8_t ns = 0U;
    get_effective_profile_id(ctx, &idx, &ns);
    uint8_t slot = (ns == 1U) ? (uint8_t)(CFW_MAX_PROFILES + idx) : idx;
    if (out_slot != NULL) {
        *out_slot = slot;
    }
    return profile_by_slot(ctx->config, slot);
}

void cfw_woot_notify_profile_changed(cfw_woot_ctx_t *ctx) {
    if (ctx == NULL) {
        return;
    }
    ctx->linked_profile_active = false;
    ctx->pending_event_mask |= CFW_WOOT_EVT_PROFILE_CHANGED;
}

void cfw_woot_flush_deferred_events(cfw_woot_ctx_t *ctx) {
    if (ctx == NULL) {
        return;
    }
    if (ctx->deferred_event_mask != 0U) {
        ctx->pending_event_mask |= ctx->deferred_event_mask;
        ctx->deferred_event_mask = 0U;
    }
}

bool cfw_woot_pop_event_packet(cfw_woot_ctx_t *ctx, uint8_t *out_report, size_t cap,
                               size_t *out_len) {
    if (ctx == NULL || out_report == NULL || out_len == NULL || cap < 33U) {
        return false;
    }
    *out_len = 0U;
    uint8_t ready = (uint8_t)(ctx->pending_event_mask & ctx->event_sub_mask);
    if (ready == 0U) {
        return false;
    }
    uint8_t pb[24];
    size_t pb_len = 0U;
    if ((ready & CFW_WOOT_EVT_LINKED_APP_CHANGED) != 0U) {
        ctx->pending_event_mask &= (uint8_t)(~CFW_WOOT_EVT_LINKED_APP_CHANGED);
        /* profiles.Event { LinkedAppChangedEvent linkedAppChanged = 4; } -> tag 0x22, len 0 */
        pb[0] = 0x22U;
        pb[1] = 0x00U;
        pb_len = 2U;
    } else if ((ready & CFW_WOOT_EVT_PROFILE_CHANGED) != 0U) {
        ctx->pending_event_mask &= (uint8_t)(~CFW_WOOT_EVT_PROFILE_CHANGED);
        uint8_t idx = 0U;
        uint8_t ns = 0U;
        get_effective_profile_id(ctx, &idx, &ns);
        uint8_t inner[8];
        size_t ipos = 0U;
        ipos = pb_write_u32_field(inner, ipos, sizeof(inner), 1U, idx);
        ipos = pb_write_u32_field(inner, ipos, sizeof(inner), 2U, ns);
        pb_len = pb_write_bytes_field(pb, 0U, sizeof(pb), 1U, inner, ipos);
    } else {
        return false;
    }
    /* Wootility Event Input Report：Report ID 1 (33B) = [1, 0xEE, len_lo, len_hi, pb...] */
    memset(out_report, 0, 33U);
    out_report[0] = 1U;
    out_report[1] = 0xEEU;
    out_report[2] = (uint8_t)(pb_len & 0xFFU);
    out_report[3] = (uint8_t)((pb_len >> 8) & 0xFFU);
    memcpy(&out_report[4], pb, pb_len);
    *out_len = 33U;
    return true;
}

static cfw_woot_status_t encode_reply(uint8_t cmd, cfw_woot_wire_status_t status,
                                      const uint8_t *payload, size_t payload_len, uint8_t *resp,
                                      size_t resp_cap, size_t *resp_len) {
    size_t frame_len = CFW_WOOT_REPLY_HDR_LEN + payload_len;
    uint8_t report_id = 0U;
    size_t report_payload_size = 0U;

    for (uint8_t i = 0U; i < 6U; ++i) {
        if (frame_len <= (size_t)k_report_sizes[i]) {
            report_id = (uint8_t)(i + 1U);
            report_payload_size = (size_t)k_report_sizes[i];
            break;
        }
    }
    if (report_id == 0U || (1U + report_payload_size) > resp_cap) {
        return CFW_WOOT_ERR_BUF_TOO_SMALL;
    }

    memset(resp, 0, 1U + report_payload_size);
    resp[0] = report_id;
    resp[1] = CFW_WOOT_MAGIC_0;
    resp[2] = CFW_WOOT_MAGIC_1;
    resp[3] = cmd;
    resp[4] = (uint8_t)status;
    resp[5] = (uint8_t)(payload_len & 0xFFU);
    resp[6] = (uint8_t)((payload_len >> 8) & 0xFFU);
    if (payload != NULL && payload_len > 0U) {
        memcpy(&resp[7], payload, payload_len);
    }

    *resp_len = 1U + report_payload_size;
    return CFW_WOOT_OK;
}

static cfw_user_profile_t *active_user_profile(cfw_woot_ctx_t *ctx) {
    return cfw_woot_get_effective_profile_mut(ctx, NULL);
}

void cfw_woot_init(cfw_woot_ctx_t *ctx, uint16_t vid, uint16_t pid, cfw_config_blob_t *config,
                   cfw_keymap_runtime_t *keymap_rt, cfw_rgb_state_t *rgb_state) {
    if (ctx == NULL) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->vid = vid;
    ctx->pid = pid;
    ctx->config = config;
    ctx->keymap_rt = keymap_rt;
    ctx->rgb_state = rgb_state;
    ctx->save_tracker = 1UL;
    ctx->perf.min_scan_us = 0xFFFFFFFFUL;
    sync_profile_global_cache(ctx);
}

void cfw_woot_sync_cache(cfw_woot_ctx_t *ctx) {
    sync_profile_global_cache(ctx);
}

void cfw_woot_set_mcu_uid(cfw_woot_ctx_t *ctx, const uint8_t uid[12]) {
    if (ctx == NULL || uid == NULL) {
        return;
    }
    memcpy(ctx->mcu_uid, uid, 12U);
}

static uint32_t ema_u32_shift3(uint32_t current, uint32_t sample) {
    int32_t diff = (int32_t)sample - (int32_t)current;
    int32_t step = (diff >= 0) ? (diff >> 3) : -((-diff) >> 3);
    if (step == 0 && diff != 0) {
        step = (diff > 0) ? 1 : -1;
    }
    int32_t next = (int32_t)current + step;
    return (next < 0) ? 0UL : (uint32_t)next;
}

static uint8_t perf_hist_bucket_index(uint32_t us) {
    if (us < 100UL) {
        return 0U;
    }
    if (us < 125UL) {
        return 1U;
    }
    if (us < 150UL) {
        return 2U;
    }
    if (us < 175UL) {
        return 3U;
    }
    if (us < 200UL) {
        return 4U;
    }
    if (us < 250UL) {
        return 5U;
    }
    if (us < 300UL) {
        return 6U;
    }
    return 7U;
}

void cfw_woot_reset_bench_window(cfw_woot_ctx_t *ctx) {
    if (ctx == NULL) {
        return;
    }
    ctx->perf.min_scan_us = 0xFFFFFFFFUL;
    ctx->perf.window_max_scan_us = 0UL;
    ctx->perf.window_frames = 0UL;
    memset(ctx->perf.hist_buckets, 0, sizeof(ctx->perf.hist_buckets));
}

void cfw_woot_record_scan_breakdown_us(cfw_woot_ctx_t *ctx, uint32_t total_us, uint32_t hw_us,
                                       uint32_t sw_us) {
    if (ctx == NULL) {
        return;
    }
    ctx->perf.last_scan_us = total_us;
    if (total_us > ctx->perf.peak_scan_us) {
        ctx->perf.peak_scan_us = total_us;
    }
    if (total_us < ctx->perf.min_scan_us) {
        ctx->perf.min_scan_us = total_us;
    }
    if (total_us > ctx->perf.window_max_scan_us) {
        ctx->perf.window_max_scan_us = total_us;
    }
    if (ctx->perf.scan_frames == 0UL || ctx->perf.window_frames == 0UL) {
        ctx->perf.avg_scan_us = total_us;
        ctx->perf.hw_scan_avg_us = hw_us;
        ctx->perf.sw_post_avg_us = sw_us;
    } else {
        ctx->perf.avg_scan_us = ema_u32_shift3(ctx->perf.avg_scan_us, total_us);
        ctx->perf.hw_scan_avg_us = ema_u32_shift3(ctx->perf.hw_scan_avg_us, hw_us);
        ctx->perf.sw_post_avg_us = ema_u32_shift3(ctx->perf.sw_post_avg_us, sw_us);
    }
    ctx->perf.hist_buckets[perf_hist_bucket_index(total_us)]++;
    ctx->perf.window_frames++;
    ctx->perf.scan_frames++;
}

void cfw_woot_record_scan_us(cfw_woot_ctx_t *ctx, uint32_t scan_us) {
    cfw_woot_record_scan_breakdown_us(ctx, scan_us, scan_us, 0UL);
}

void cfw_woot_bind_diagnostics(cfw_woot_ctx_t *ctx, const uint16_t *raw_adc,
                               const cfw_hall_calibration_t *cal,
                               const cfw_hall_key_state_t *hall) {
    if (ctx == NULL) {
        return;
    }
    ctx->diag_raw_adc = raw_adc;
    ctx->diag_cal = cal;
    ctx->diag_hall = hall;
}

void cfw_woot_bind_scan_timing(cfw_woot_ctx_t *ctx, const cfw_scan_timing_diag_t *diag,
                               cfw_scan_timing_apply_fn_t apply_fn) {
    if (ctx == NULL) {
        return;
    }
    ctx->diag_scan_timing = diag;
    ctx->scan_timing_apply_fn = apply_fn;
}

void cfw_woot_bind_thermal(cfw_woot_ctx_t *ctx, const cfw_hall_thermal_ctx_t *thermal) {
    if (ctx == NULL) {
        return;
    }
    ctx->diag_thermal = thermal;
}

uint8_t cfw_woot_matrix_to_key(uint8_t row, uint8_t col) {
    for (uint8_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        if (CFW_BOARD_WOOTING_ROW[i] == row && CFW_BOARD_WOOTING_COL[i] == col) {
            return i;
        }
    }
    return CFW_INVALID_INDEX;
}

cfw_woot_status_t cfw_woot_handle_packet(cfw_woot_ctx_t *ctx, const uint8_t *req, size_t req_len,
                                         uint8_t *resp, size_t resp_cap, size_t *resp_len) {
    if (ctx == NULL || req == NULL || resp == NULL || resp_len == NULL) {
        return CFW_WOOT_ERR_INVALID_ARG;
    }
    *resp_len = 0U;

    /* 容許主機傳入帶前導 Feature Report ID (0x01) 或無前導 ID 的原始封包 */
    const uint8_t *pkt = req;
    size_t pkt_len = req_len;
    if (pkt_len >= 4U && pkt[0] == CFW_WOOT_FEATURE_REPORT_ID && pkt[1] == CFW_WOOT_MAGIC_0 &&
        pkt[2] == CFW_WOOT_MAGIC_1) {
        pkt = &req[1];
        pkt_len = req_len - 1U;
    }

    if (pkt_len < 3U) {
        return CFW_WOOT_ERR_SHORT_PACKET;
    }
    if (pkt[0] != CFW_WOOT_MAGIC_0 || pkt[1] != CFW_WOOT_MAGIC_1) {
        return CFW_WOOT_ERR_BAD_MAGIC;
    }

    ctx->host_confirmed_alive = true;

    uint8_t cmd = pkt[2];
    uint8_t a0 = (pkt_len > 3U) ? pkt[3] : 0U;
    uint8_t a1 = (pkt_len > 4U) ? pkt[4] : 0U;
    uint8_t a2 = (pkt_len > 5U) ? pkt[5] : 0U;
    uint8_t a3 = (pkt_len > 6U) ? pkt[6] : 0U;
    const uint8_t *ext = (pkt_len > 7U) ? &pkt[7] : NULL;
    size_t ext_len = (pkt_len > 7U) ? (pkt_len - 7U) : 0U;

    /* 記錄來自 Wootility 官方區 (0..88) 的請求以供即時除錯（不含讀取 log 本身） */
    if (cmd < CFW_WOOT_COMMAND_COUNT && ctx->cmd_log_count < CFW_WOOT_CMD_LOG_CAP) {
        ctx->cmd_log[ctx->cmd_log_count++] = (cfw_woot_cmd_log_entry_t){cmd, a0, a1, 0x88U};
    }

    switch (cmd) {
    case CFW_WOOT_CMD_PING: {
        uint8_t inv = (uint8_t)(~a0);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &inv, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_VERSION: {
        /* 回報現行最新版 v2.14.2，解鎖完整功能集並屏蔽 Wootility 官方韌體更新彈窗 */
        const uint8_t ver[3] = {2U, 14U, 2U};
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, ver, sizeof(ver), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SAVE_RGB_PROFILE:
    case CFW_WOOT_CMD_SAVE_AKC_PROFILE:
    case CFW_WOOT_CMD_SAVE_KB_PROFILE: {
        cfw_user_profile_t *tprof = select_user_profile_ns(ctx, a0, a1);
        if (tprof == NULL) {
            tprof = active_user_profile(ctx);
        }
        ctx->save_requested = true;
        ctx->write_seq++;
        bump_profile_save_tracker(ctx, tprof);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_RESET_SETTINGS: {
        if (ctx->config != NULL) {
            cfw_config_load_defaults(ctx->config);
            ctx->linked_profile_active = false;
            ctx->linked_profile_idx = 0U;
            ctx->linked_profile_ns = 0U;
            ctx->pending_event_mask = CFW_WOOT_EVT_PROFILE_CHANGED;
            ctx->deferred_event_mask = CFW_WOOT_EVT_LINKED_APP_CHANGED;
            sync_profile_global_cache(ctx);
            ctx->config_dirty = true;
            ctx->save_requested = true;
            ctx->write_seq++;
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_RAW_SCANNING: {
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_CREATE_PROFILE: {
        /* Wootility createProfile($t): a0=index, a1=namespace (1=Linked) */
        if (ctx->config == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        if (a1 == 1U) {
            if (a0 >= CFW_MAX_LINKED_PROFILES ||
                ctx->config->linked_profile_count >= CFW_MAX_LINKED_PROFILES) {
                return encode_reply(cmd, CFW_WOOT_WIRE_OVERFLOW, NULL, 0U, resp, resp_cap,
                                    resp_len);
            }
            uint8_t slot_idx = a0;
            cfw_user_profile_load_defaults(&ctx->config->linked_profiles[slot_idx], slot_idx, true);
            /* 繼承目前 Default Profile 0 的每鍵軸體滿行程，確保新建 Linked Profile 軸體一致 */
            for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                uint16_t ft = ctx->config->profiles[0].hall[k].full_travel_cmm;
                ctx->config->linked_profiles[slot_idx].hall[k].full_travel_cmm = ft;
                if (ctx->config->linked_profiles[slot_idx].hall[k].actuation_cmm > ft) {
                    apply_key_actuation(&ctx->config->linked_profiles[slot_idx].hall[k], ft);
                }
            }
            memset(&ctx->config->linked_apps[slot_idx], 0,
                   sizeof(ctx->config->linked_apps[slot_idx]));
            if ((uint8_t)(slot_idx + 1U) > ctx->config->linked_profile_count) {
                ctx->config->linked_profile_count = (uint8_t)(slot_idx + 1U);
            }
            sync_single_profile_cache(ctx, (uint8_t)(CFW_MAX_PROFILES + slot_idx));
            ctx->config_dirty = true;
            ctx->save_requested = true;
            ctx->write_seq++;
            ctx->save_tracker++;
            ctx->deferred_event_mask |= CFW_WOOT_EVT_LINKED_APP_CHANGED;
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_DELETE_PROFILE: {
        /* Wootility deleteProfile($t): a0=index, a1=namespace (1=Linked) */
        if (ctx->config != NULL && a1 == 1U && a0 < ctx->config->linked_profile_count) {
            uint8_t last = (uint8_t)(ctx->config->linked_profile_count - 1U);
            for (uint8_t i = a0; i < last; ++i) {
                ctx->config->linked_profiles[i] = ctx->config->linked_profiles[i + 1U];
                ctx->config->linked_apps[i] = ctx->config->linked_apps[i + 1U];
                sync_single_profile_cache(ctx, (uint8_t)(CFW_MAX_PROFILES + i));
            }
            cfw_user_profile_load_defaults(&ctx->config->linked_profiles[last], last, true);
            memset(&ctx->config->linked_apps[last], 0, sizeof(ctx->config->linked_apps[last]));
            sync_single_profile_cache(ctx, (uint8_t)(CFW_MAX_PROFILES + last));
            ctx->config->linked_profile_count = last;
            if (ctx->linked_profile_active && ctx->linked_profile_ns == 1U) {
                if (ctx->linked_profile_idx == a0) {
                    ctx->linked_profile_active = false;
                    ctx->linked_profile_idx = 0U;
                    ctx->linked_profile_ns = 0U;
                    ctx->pending_event_mask |= CFW_WOOT_EVT_PROFILE_CHANGED;
                } else if (ctx->linked_profile_idx > a0) {
                    ctx->linked_profile_idx--;
                    ctx->pending_event_mask |= CFW_WOOT_EVT_PROFILE_CHANGED;
                }
            }
            ctx->config_dirty = true;
            ctx->save_requested = true;
            ctx->write_seq++;
            ctx->save_tracker++;
            ctx->deferred_event_mask |= CFW_WOOT_EVT_LINKED_APP_CHANGED;
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_EVENT_SUBSCRIPTION: {
        /* Wootility / Background Service 事件訂閱（a0=profiles.Event field id 1..7, a1=enable 0/1；
         * a0==0 表示全事件廣播訂閱；未知 a0>=8 直接忽略不誤清既有訂閱） */
        if (a0 < 8U) {
            uint8_t bit = (a0 == 0U) ? 0xFFU : (uint8_t)(1U << a0);
            if (a1 != 0U) {
                ctx->event_sub_mask |= bit;
            } else {
                ctx->event_sub_mask &= (uint8_t)(~bit);
            }
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_CURRENT_PROFILE: {
        /* 對齊 Wootility getCurrentKeyboardProfileIndex：回傳 2 bytes [idx, namespace] */
        uint8_t id[2] = {0U, 0U};
        get_effective_profile_id(ctx, &id[0], &id[1]);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, id, sizeof(id), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_ANALOG_VALUES: {
        uint8_t mat[6][CFW_WOOT_MATRIX_COLS];
        memset(mat, 0, sizeof(mat));
        if (ctx->diag_hall != NULL) {
            for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                uint8_t r = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + CFW_WOOT_ROW_OFFSET);
                uint8_t c = CFW_BOARD_WOOTING_COL[k];
                if (r < 6U && c < CFW_WOOT_MATRIX_COLS) {
                    mat[r][c] = ctx->diag_hall[k].analog_u8;
                }
            }
        }
        uint8_t pb[6U * (CFW_WOOT_MATRIX_COLS + 6U)];
        size_t pos = pb_encode_matrix_6xN(pb, sizeof(pb), &mat[0][0]);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_KEYMAP_LAYER: {
        /* Wootility optionalProfile ($t): a0=profileIdx, a1=namespace, a2=layer(0..3) */
        cfw_user_profile_t *prof = select_user_profile_ns(ctx, a0, a1);
        if (prof == NULL || a2 >= 4U) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint8_t mat[6][CFW_WOOT_MATRIX_COLS];
        memset(mat, 0, sizeof(mat));
        for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
            uint8_t r = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + CFW_WOOT_ROW_OFFSET);
            uint8_t c = CFW_BOARD_WOOTING_COL[k];
            if (r < 6U && c < CFW_WOOT_MATRIX_COLS) {
                uint8_t kc = 0U;
                if (a2 == 0U) {
                    kc = hid_to_woot_key(prof->keymap.keys[k].base_keycode, false);
                } else if (a2 == 1U) {
                    kc = hid_to_woot_key(prof->keymap.keys[k].fn_keycode, false);
                } else if (a2 == 2U) {
                    kc = hid_to_woot_key(prof->keymap.keys[k].fn2_keycode, false);
                } else {
                    kc = hid_to_woot_key(prof->keymap.keys[k].fn3_keycode, false);
                }
                mat[r][c] = kc;
            }
        }
        uint8_t pb[6U * (CFW_WOOT_MATRIX_COLS + 6U)];
        size_t pos = pb_encode_matrix_6xN(pb, sizeof(pb), &mat[0][0]);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_KEYBOARD_COLORS: {
        uint8_t colors[6U * CFW_WOOT_MATRIX_COLS * 2U];
        memset(colors, 0, sizeof(colors));
        if (ctx->rgb_state != NULL) {
            for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                uint8_t r = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + CFW_WOOT_ROW_OFFSET);
                uint8_t c = CFW_BOARD_WOOTING_COL[k];
                if (r < 6U && c < CFW_WOOT_MATRIX_COLS) {
                    size_t idx = ((size_t)r * CFW_WOOT_MATRIX_COLS + (size_t)c) * 2U;
                    write_u16_le(&colors[idx], rgb_to_rgb565(ctx->rgb_state->frame_keys[k]));
                }
            }
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, colors, sizeof(colors), resp, resp_cap,
                            resp_len);
    }

    case CFW_WOOT_CMD_ACTIVATE_PROFILE_WOOT: {
        if (ctx->config != NULL) {
            if (a1 == 0U && a0 < CFW_MAX_PROFILES) {
                ctx->config->active_profile = a0;
                ctx->linked_profile_active = false;
                ctx->config_dirty = true;
                ctx->pending_event_mask |= CFW_WOOT_EVT_PROFILE_CHANGED;
            } else if (a1 == 1U && a0 < ctx->config->linked_profile_count &&
                       a0 < CFW_MAX_LINKED_PROFILES) {
                ctx->linked_profile_active = true;
                ctx->linked_profile_idx = a0;
                ctx->linked_profile_ns = 1U;
                ctx->pending_event_mask |= CFW_WOOT_EVT_PROFILE_CHANGED;
            }
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SOFT_RESET: {
        /* Wootility 變更 DeviceSettings（例如關閉/切換 Gamepad Mode 或 8kHz HS）後會緊接送出
         * SOFT_RESET (cmd 25)：嚴禁放棄未落盤之 Output 0x07/0x27 設定！
         * 改為通知主迴圈先將待存設定寫入 Flash，再執行 USB 軟斷開／重新列舉以套用新 PID 與描述子。 */
        ctx->soft_reset_requested = true;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_RELOAD_PROFILE: {
        /* 放棄未存檔 RAM 修改，要求主迴圈從 Flash 重新載入已保存設定檔（同步清除待落盤旗標） */
        ctx->reload_requested = true;
        ctx->config_dirty = false;
        ctx->save_requested = false;
        ctx->deferred_event_mask = 0U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_RGB_COLORS_P1:
    case CFW_WOOT_CMD_GET_RGB_COLORS_P2: {
        /* profiles.PartialColors：P1 回傳 rows 0..2，P2 回傳 rows 3..5（各 3×14 RGB565） */
        cfw_user_profile_t *prof = select_user_profile_ns(ctx, a0, a1);
        if (prof == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint8_t start_row = (cmd == CFW_WOOT_CMD_GET_RGB_COLORS_P1) ? 0U : 3U;
        uint8_t pb[256];
        size_t pos = pb_encode_rgb_half(pb, sizeof(pb), prof, start_row);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_KB_PROFILE_BASE: {
        uint8_t pslot = 0U;
        cfw_user_profile_t *prof = resolve_profile_slot(ctx, a0, a1, &pslot);
        if (prof == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        /* profiles.KeyboardProfile { KBase base = 1; }
         * KBase: 1=actuation, 2=digital(1), 3=rt_en, 4=rt_sens, 5=tachyon_en,
         *        6=tick(1), 7=strict(0), 8=rt_rel, 9=tachyon_mode */
        uint16_t act_cmm = (ctx->global_act_cmm[pslot] > 0U) ? ctx->global_act_cmm[pslot] : 200U;
        uint16_t rtp_cmm =
            (ctx->global_rt_press_cmm[pslot] > 0U) ? ctx->global_rt_press_cmm[pslot] : 30U;
        uint16_t rtl_cmm =
            (ctx->global_rt_release_cmm[pslot] > 0U) ? ctx->global_rt_release_cmm[pslot] : 30U;
        uint32_t rt_en = ctx->global_rt_enable[pslot] ? 1U : 0U;
        uint32_t strict_rt = ctx->global_cont_rt[pslot] ? 0U : 1U;
        uint32_t dig_on = prof->digital_enabled ? 1U : 0U;
        uint32_t tach = (prof->tachyon_mode != 0U) ? 1U : 0U;
        uint32_t tick_rate = (uint32_t)prof->dks_tick_rate;
        uint8_t kbase[48];
        size_t kpos = 0U;
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 1U, cmm_to_woot_raw(act_cmm));
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 2U, dig_on);
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 3U, rt_en);
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 4U, cmm_to_woot_raw(rtp_cmm));
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 5U, tach);
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 6U, tick_rate);
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 7U, strict_rt);
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 8U, cmm_to_woot_raw(rtl_cmm));
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 9U, tach);
        uint8_t pb[56];
        size_t pos = pb_write_bytes_field(pb, 0U, sizeof(pb), 1U, kbase, kpos);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_PER_KEY_ACTUATION: {
        uint8_t pslot = 0U;
        if (resolve_profile_slot(ctx, a0, a1, &pslot) == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint8_t pb[480];
        size_t pos = pb_encode_actuation_profile(ctx, pslot, pb, sizeof(pb));
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, (pos > 0U) ? pb : NULL, pos, resp, resp_cap,
                            resp_len);
    }

    case CFW_WOOT_CMD_GET_FULL_RT_PROFILE: {
        uint8_t pslot = 0U;
        if (resolve_profile_slot(ctx, a0, a1, &pslot) == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint8_t pb[480];
        size_t pos = pb_encode_full_rt_profile(ctx, pslot, pb, sizeof(pb));
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, (pos > 0U) ? pb : NULL, pos, resp, resp_cap,
                            resp_len);
    }

    case CFW_WOOT_CMD_GET_GAMEPAD_MAPPING: {
        /* profiles.GamepadMapping { KeyPropertyProfile mapping = 1; bool override = 2; } */
        cfw_user_profile_t *prof = select_user_profile_ns(ctx, a0, a1);
        if (prof == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint8_t packed[256];
        size_t ppos = 0U;
        uint32_t cnt = 0U;
        for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
            uint8_t code = prof->gamepad.map[k];
            if (code == 0U) {
                continue;
            }
            uint32_t entry = (((uint32_t)code) << 8) | (key_to_woot_key_index(k) & 0xFFU);
            if (ppos + 3U > sizeof(packed)) {
                break;
            }
            ppos = pb_write_varint(packed, ppos, sizeof(packed), entry);
            cnt++;
        }
        if (cnt == 0U && !prof->gamepad.override_keyboard) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint8_t partial_pb[268];
        size_t part_len =
            pb_write_bytes_field(partial_pb, 0U, sizeof(partial_pb), 1U, packed, ppos);
        uint8_t kpp_pb[276];
        size_t kpp_len = pb_write_bytes_field(kpp_pb, 0U, sizeof(kpp_pb), 2U, partial_pb, part_len);
        uint8_t pb[296];
        size_t pos = 0U;
        if (cnt > 0U) {
            pos = pb_write_bytes_field(pb, pos, sizeof(pb), 1U, kpp_pb, kpp_len);
        }
        if (prof->gamepad.override_keyboard) {
            pos = pb_write_u32_field(pb, pos, sizeof(pb), 2U, 1U);
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_GAMEPAD_PROFILE: {
        /* profiles.GamepadProfile { AnalogCurvePoints mainCurve = 1; AnalogAngles angles = 2; } */
        cfw_user_profile_t *prof = select_user_profile_ns(ctx, a0, a1);
        if (prof == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint8_t curve_pb[48];
        size_t cpos = 0U;
        for (uint8_t i = 0U; i < CFW_ANALOG_CURVE_POINTS; ++i) {
            uint32_t x255 =
                ((uint32_t)prof->gamepad.main_curve.points[i].x_cmm * 255U + 200U) / 400U;
            if (x255 > 255U) {
                x255 = 255U;
            }
            uint8_t pt_pb[10];
            size_t pt_len = 0U;
            pt_len = pb_write_u32_field(pt_pb, pt_len, sizeof(pt_pb), 1U, x255);
            pt_len = pb_write_u32_field(pt_pb, pt_len, sizeof(pt_pb), 2U,
                                        prof->gamepad.main_curve.points[i].y_u8);
            cpos = pb_write_bytes_field(curve_pb, cpos, sizeof(curve_pb), 1U, pt_pb, pt_len);
        }
        uint8_t pb[80];
        size_t pos = pb_write_bytes_field(pb, 0U, sizeof(pb), 1U, curve_pb, cpos);
        /* angles: 1=fortniteStrafeAngle, 2=joystickShape, 3=snappyJoystick, 4=angleAdjustment */
        uint8_t angles_pb[16];
        size_t apos = 0U;
        apos = pb_write_u32_field(angles_pb, apos, sizeof(angles_pb), 1U,
                                  prof->gamepad.fortnite_strafe_angle ? 1U : 0U);
        apos = pb_write_u32_field(angles_pb, apos, sizeof(angles_pb), 2U,
                                  prof->gamepad.joystick_shape);
        apos = pb_write_u32_field(angles_pb, apos, sizeof(angles_pb), 3U,
                                  prof->gamepad.snappy_joystick ? 1U : 0U);
        apos = pb_write_u32_field(angles_pb, apos, sizeof(angles_pb), 4U,
                                  prof->gamepad.angle_adjustment);
        pos = pb_write_bytes_field(pb, pos, sizeof(pb), 2U, angles_pb, apos);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_RGB_LAYER: {
        /* Wootility getRgbLayer: a0=profileIdx, a1=layer(1..3), a2=part(0/1), a3=namespace */
        cfw_user_profile_t *prof = select_user_profile_ns(ctx, a0, a3);
        if (prof == NULL || a1 < 1U || a1 > 3U || !prof->rgb.layer_enabled[a1 - 1U]) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint8_t start_row = (a2 == 0U) ? 0U : 3U;
        uint8_t pb[256];
        size_t pos = pb_encode_rgb_layer_half(pb, sizeof(pb), prof, (uint8_t)(a1 - 1U), start_row);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_HEARTBEAT_STATUS: {
        /* profiles.Heartbeat: f1=currentProfileIndex, f2=isWootDevActive,
         * f3=isRgbSleeping, f4=currentProfileNamespace */
        uint8_t hb[16];
        size_t hpos = 0U;
        uint8_t cur_p = 0U;
        uint8_t cur_ns = 0U;
        get_effective_profile_id(ctx, &cur_p, &cur_ns);
        uint32_t wdev = (ctx->rgb_state != NULL && ctx->rgb_state->host_control_active) ? 1U : 0U;
        uint32_t sleep_flag = ctx->rgb_sleeping ? 1U : 0U;
        hpos = pb_write_u32_field(hb, hpos, sizeof(hb), 1U, (uint32_t)cur_p);
        hpos = pb_write_u32_field(hb, hpos, sizeof(hb), 2U, wdev);
        hpos = pb_write_u32_field(hb, hpos, sizeof(hb), 3U, sleep_flag);
        hpos = pb_write_u32_field(hb, hpos, sizeof(hb), 4U, (uint32_t)cur_ns);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, hb, hpos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_LINKED_PROFILE: {
        /* Wooting Background Service set_linked_profile (0x54):
         * a0=0xFF && a1=0xFF -> 取消臨時 Linked 覆寫，還原原本手動選擇之 Default Profile；
         * 否則 a0=profileIdx, a1=namespace(0=Default, 1=Linked) -> 臨時切換至目標 Profile */
        if (a0 == 0xFFU && a1 == 0xFFU) {
            if (ctx->linked_profile_active) {
                ctx->linked_profile_active = false;
                ctx->pending_event_mask |= CFW_WOOT_EVT_PROFILE_CHANGED;
            }
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        if (resolve_profile_slot(ctx, a0, a1, NULL) == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        ctx->linked_profile_active = true;
        ctx->linked_profile_idx = a0;
        ctx->linked_profile_ns = a1;
        ctx->pending_event_mask |= CFW_WOOT_EVT_PROFILE_CHANGED;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_LINKED_PROFILE_ID: {
        if (ctx->linked_profile_active &&
            resolve_profile_slot(ctx, ctx->linked_profile_idx, ctx->linked_profile_ns, NULL) !=
                NULL) {
            const uint8_t id[2] = {ctx->linked_profile_idx, ctx->linked_profile_ns};
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, id, sizeof(id), resp, resp_cap,
                                resp_len);
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_LINKED_APP_COUNT: {
        /* a0=profileIdx, a1=namespace (1=Linked) */
        uint8_t cnt = 0U;
        if (ctx->config != NULL && a1 == 1U && a0 < ctx->config->linked_profile_count &&
            a0 < CFW_MAX_LINKED_PROFILES) {
            cnt = ctx->config->linked_apps[a0].count;
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &cnt, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_LINKED_APP_PROFILES: {
        /* a0=profileIdx, a1=namespace (1=Linked), a2=appIdx */
        if (ctx->config != NULL && a1 == 1U && a0 < ctx->config->linked_profile_count &&
            a0 < CFW_MAX_LINKED_PROFILES && a2 < ctx->config->linked_apps[a0].count &&
            a2 < CFW_MAX_LINKED_APPS_PER_PROFILE) {
            uint16_t len = ctx->config->linked_apps[a0].lengths[a2];
            if (len > CFW_LINKED_APP_PB_MAX) {
                len = CFW_LINKED_APP_PB_MAX;
            }
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS,
                                (len > 0U) ? ctx->config->linked_apps[a0].entries[a2] : NULL, len,
                                resp, resp_cap, resp_len);
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_LEGACY_RT_PROFILE:
    case CFW_WOOT_CMD_GET_RGB_BINS:
    case CFW_WOOT_CMD_GET_LEDBAR_PROFILE:
    case CFW_WOOT_CMD_GET_GLOBAL_LEDBAR:
    case CFW_WOOT_CMD_GET_LEDBAR_COLORS:
    case CFW_WOOT_CMD_GET_LEDBAR_META:
    case CFW_WOOT_CMD_GET_GLOBAL_LEDBAR_META:
    case CFW_WOOT_CMD_INIT_STATUS_79: {
        /* 合法空回傳（Protobuf3 預設或無客製化項目） */
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_SENSOR_CONFIG_PROFILE: {
        /* a0 == 1 為 getDefaultSensorConfigProfile（依板級預設軸體：FUN60=Lekker 0, M1 V5 TMR=Astrolink 28） */
#ifdef CFW_HALL_DEFAULT_SWITCH_TYPE
        const uint8_t def_sw = (uint8_t)CFW_HALL_DEFAULT_SWITCH_TYPE;
#else
        const uint8_t def_sw = 0U;
#endif
        const uint8_t default_sc_pb[6] = {0x12U, 0x02U, 0x08U, def_sw, 0x18U, 0x01U};
        if (a0 == 0U && ctx->config != NULL && ctx->config->sensor_cfg_len > 0U &&
            ctx->config->sensor_cfg_len <= CFW_SENSOR_CFG_MAX) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, ctx->config->sensor_cfg_pb,
                                ctx->config->sensor_cfg_len, resp, resp_cap, resp_len);
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, default_sc_pb, sizeof(default_sc_pb), resp,
                            resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_SUPPORTED_SWITCHES: {
        /* profiles.SupportedSwitches（a0=分頁起始 offset，每頁最多 18 顆穩放進 Report ID 3 254B）：
         * 涵蓋 Wootility 全部 49 種支援磁軸（含 Akko Astrolink HE 星引力磁軸） */
        uint8_t pb[246];
        size_t pos = 0U;
        uint32_t end_i = (uint32_t)a0 + CFW_SUPPORTED_SWITCH_PAGE_SIZE;
        if (end_i > CFW_SUPPORTED_SWITCH_COUNT) {
            end_i = CFW_SUPPORTED_SWITCH_COUNT;
        }
        for (uint32_t i = a0; i < end_i; ++i) {
            uint8_t item[14];
            size_t ipos = 0U;
            ipos = pb_write_u32_field(item, ipos, sizeof(item), 1U, k_supported_switches[i][0]);
            ipos = pb_write_u32_field(item, ipos, sizeof(item), 2U, 20U); /* stepsPerMM = 20 */
            ipos = pb_write_u32_field(item, ipos, sizeof(item), 3U, 2U);  /* min = 0.10 mm */
            ipos = pb_write_u32_field(item, ipos, sizeof(item), 4U, k_supported_switches[i][1]);
            ipos = pb_write_u32_field(item, ipos, sizeof(item), 5U, k_supported_switches[i][2]);
            if (pos + ipos + 6U > sizeof(pb)) {
                break;
            }
            pos = pb_write_bytes_field(pb, pos, sizeof(pb), 1U, item, ipos);
        }
        pos = pb_write_u32_field(pb, pos, sizeof(pb), 2U, CFW_SUPPORTED_SWITCH_COUNT);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_FLASH_CONNECTED: {
        const uint8_t connected = 1U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &connected, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_PROFILE_COUNT: {
        /* a0=namespace：Default(0) 回 4 組 Profile；Linked(1) 回已建立 Linked Profile 數 */
        uint8_t cnt = 0U;
        if (a0 == 0U) {
            cnt = CFW_MAX_PROFILES;
        } else if (a0 == 1U && ctx->config != NULL) {
            cnt = ctx->config->linked_profile_count;
            if (cnt > CFW_MAX_LINKED_PROFILES) {
                cnt = CFW_MAX_LINKED_PROFILES;
            }
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &cnt, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_HS: {
        uint8_t hs = (ctx->config != NULL) ? ctx->config->hs_mode : 0x01U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &hs, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_RGB_PROFILE_CORE: {
        /* RgbProfileCore: field 1 = Base { 1=brightness, 2..5=指示燈色 RGB565 }, field 4 = effectsV2 */
        cfw_user_profile_t *prof = select_user_profile_ns(ctx, a0, a1);
        if (prof == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint32_t bright = (prof != NULL) ? (uint32_t)prof->rgb.brightness : 180U;
        uint32_t caps_c = (prof != NULL) ? (uint32_t)prof->rgb.caps_color_565 : 0xFFFFU;
        uint32_t fn_c = (prof != NULL) ? (uint32_t)prof->rgb.fn_lock_color_565 : 0xFFFFU;
        uint32_t scr_c = (prof != NULL) ? (uint32_t)prof->rgb.scroll_color_565 : 0xFFFFU;
        uint32_t num_c = (prof != NULL) ? (uint32_t)prof->rgb.num_color_565 : 0xFFFFU;
        uint8_t base_pb[24];
        size_t bpos = 0U;
        bpos = pb_write_u32_field(base_pb, bpos, sizeof(base_pb), 1U, bright);
        bpos = pb_write_u32_field(base_pb, bpos, sizeof(base_pb), 2U, caps_c);
        bpos = pb_write_u32_field(base_pb, bpos, sizeof(base_pb), 3U, fn_c);
        bpos = pb_write_u32_field(base_pb, bpos, sizeof(base_pb), 4U, scr_c);
        bpos = pb_write_u32_field(base_pb, bpos, sizeof(base_pb), 5U, num_c);
        uint8_t pb[256];
        size_t pos = 0U;
        pos = pb_write_bytes_field(pb, pos, sizeof(pb), 1U, base_pb, bpos);
        if (prof != NULL && prof->rgb.woot_effects_len > 0U &&
            prof->rgb.woot_effects_len <= CFW_RGB_WOOT_EFFECTS_MAX) {
            pos = pb_write_bytes_field(pb, pos, sizeof(pb), 4U, prof->rgb.woot_effects_pb,
                                       prof->rgb.woot_effects_len);
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_GLOBAL_SETTINGS: {
        if (ctx->config != NULL && ctx->config->global_settings_len > 0U &&
            ctx->config->global_settings_len <= CFW_GLOBAL_SETTINGS_MAX) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, ctx->config->global_settings_pb,
                                ctx->config->global_settings_len, resp, resp_cap, resp_len);
        }
        const uint8_t gs[8] = {0x0AU, 0x04U, 0x08U, 0x05U, 0x10U, 0x0AU, 0x10U, 0x00U};
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, gs, sizeof(gs), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_AKC_PROFILE: {
        /* Wootility optionalProfile ($t): a0=profileIdx, a1=namespace, a2=startPoint */
        cfw_user_profile_t *prof = select_user_profile_ns(ctx, a0, a1);
        if (prof == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint8_t pb[384];
        size_t pos = pb_encode_akc_profile(&prof->keymap, a2, pb, sizeof(pb));
        if (pos == 0U) {
            const uint8_t empty_akc[4] = {0x10U, 0x00U, 0x18U, 0x00U};
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, empty_akc, sizeof(empty_akc), resp,
                                resp_cap, resp_len);
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_PROFILE_METADATA: {
        cfw_user_profile_t *prof = select_user_profile_ns(ctx, a0, a1);
        if (prof == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        if (prof->meta_len > 0U && prof->meta_len <= CFW_PROFILE_META_MAX) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, prof->meta_pb, prof->meta_len, resp,
                                resp_cap, resp_len);
        }
        uint8_t idx = (a0 < 9U) ? a0 : 0U;
        uint8_t name[9] = {'P', 'r', 'o', 'f', 'i', 'l', 'e', ' ', (uint8_t)('1' + idx)};
        uint8_t pb[16];
        size_t pos = pb_write_bytes_field(pb, 0U, sizeof(pb), 1U, name, sizeof(name));
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_SAVE_TRACKER: {
        /* Wootility getProfileSaveTracker($t): a0=idx, a1=ns；不存在之 Profile 回傳空 body */
        cfw_user_profile_t *prof = select_user_profile_ns(ctx, a0, a1);
        if (prof == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint8_t tracker[4];
        uint32_t v = (prof->save_tracker == 0UL) ? 1UL : prof->save_tracker;
        write_u32_le(tracker, v);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, tracker, sizeof(tracker), resp, resp_cap,
                            resp_len);
    }

    case CFW_WOOT_CMD_ENTER_UPDATE_MODE: {
        ctx->enter_bootloader_requested = true;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_SERIAL: {
        if (a0 == 0U) {
            /* Legacy 11-byte serial: supplier(u16), year, week, product(u16), rev(u16), id(u16), stage */
            const uint8_t legacy[11] = {
                0x01U, 0x00U, 25U, 1U, 0x01U, 0x00U, 0x02U, 0x00U, 0x01U, 0x00U, 0x00U,
            };
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, legacy, sizeof(legacy), resp, resp_cap,
                                resp_len);
        }
        if (a0 == 1U) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, ctx->mcu_uid, 12U, resp, resp_cap,
                                resp_len);
        }
        if (a0 == 2U) {
            /* Protobuf SerialNumber（Wootility V4 規範：Fields 1..7 + 9..11 全為 Varint） */
            const uint8_t pb_serial[] = {
                0x08U, 0x01U, /* field 1: supplier = 1 */
                0x10U, 0x19U, /* field 2: year = 25 */
                0x18U, 0x01U, /* field 3: week = 1 */
                0x20U, 0x01U, /* field 4: product = 1 */
                0x28U, 0x02U, /* field 5: revision = 2 */
                0x30U, 0x01U, /* field 6: product_id = 1 */
                0x38U, 0x00U, /* field 7: stage = 0 */
                0x48U, 0x00U, /* field 9: edition = 0 */
                0x50U, 0x00U, /* field 10: pcb_design = 0 */
                0x58U, 0x00U, /* field 11: minor_revision = 0 */
            };
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb_serial, sizeof(pb_serial), resp,
                                resp_cap, resp_len);
        }
        if (a0 == 3U) {
            const uint8_t fids[10] = {0x41U, 0x32U, 0x04U, 0x05U, 0U, 0U, 0U, 0U, 0U, 0U};
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, fids, sizeof(fids), resp, resp_cap,
                                resp_len);
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_DEVICE_SETTINGS: {
        /* Wootility 官方 7-byte DeviceSettings 精確佈局：
         * byte 0: speed(bit3=ForceFS) | rollover(bit4=6KRO)
         * byte 1..3: 0
         * byte 4: 0x11 (READ_UNPROTECTED)
         * byte 5: layout (0x00 = ANSI)
         * byte 6: (usb_mode << 1) | (gamepad_polling << 3)
         *         usb_mode: 0=Xbox, 1=Classic, 2=NoGamepad
         *         polling:  0=4ms, 1=1ms, 2=125us (8kHz) */
        uint8_t b0 = 0U;
        uint8_t usb_mode = 2U; /* NoGamepad */
        uint8_t gp_poll = 2U;  /* 125 us (8000 Hz) */
        if (ctx->config != NULL) {
            if (ctx->config->usb_force_fs != 0U) {
                b0 |= (uint8_t)(1U << 3);
            }
            if (ctx->config->usb_nkro_enable == 0U) {
                b0 |= (uint8_t)(1U << 4);
            }
            if (ctx->config->gamepad_mode == 1U) {
                usb_mode = 0U;
            } else if (ctx->config->gamepad_mode == 2U) {
                usb_mode = 1U;
            }
            if (ctx->config->polling_rate_hz <= 1000U) {
                gp_poll = 1U;
            }
        }
        const uint8_t settings[7] = {
            b0, 0x00U, 0x00U, 0x00U, 0x11U, 0x00U, (uint8_t)((usb_mode << 1) | (gp_poll << 3)),
        };
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, settings, sizeof(settings), resp, resp_cap,
                            resp_len);
    }

    case CFW_WOOT_CMD_DISABLE_KEY_REPORTS:
        if (ctx->keymap_rt != NULL) {
            ctx->keymap_rt->reports_disabled = true;
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);

    case CFW_WOOT_CMD_ENABLE_KEY_REPORTS:
        if (ctx->keymap_rt != NULL) {
            ctx->keymap_rt->reports_disabled = false;
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);

    case CFW_WOOT_CMD_SET_KEY_COLOR: {
        uint8_t key_idx = cfw_woot_matrix_to_key(a0, a1);
        if (key_idx == CFW_INVALID_INDEX) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        if (ctx->rgb_state != NULL) {
            uint16_t rgb565 = (uint16_t)((uint16_t)a2 | ((uint16_t)a3 << 8));
            cfw_rgb_host_set_key(ctx->rgb_state, key_idx, cfw_rgb_from_rgb565(rgb565));
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_RESET_KEY_COLOR: {
        uint8_t key_idx = cfw_woot_matrix_to_key(a0, a1);
        if (key_idx != CFW_INVALID_INDEX && ctx->rgb_state != NULL) {
            cfw_rgb_host_reset_key(ctx->rgb_state, key_idx);
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_LEAVE_HOST_CONTROL:
        if (ctx->rgb_state != NULL) {
            cfw_rgb_host_leave(ctx->rgb_state);
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);

    case CFW_WOOT_CMD_ENTER_HOST_CONTROL:
        if (ctx->rgb_state != NULL) {
            cfw_rgb_host_enter(ctx->rgb_state);
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);

    case CFW_WOOT_CMD_START_GAMEPAD_DETECTION:
    case CFW_WOOT_CMD_STOP_GAMEPAD_DETECTION:
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);

    case CFW_WOOT_CMD_GET_ACTIVE_PROFILE: {
        uint8_t prof = (ctx->config != NULL) ? ctx->config->active_profile : 0U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &prof, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_ACTIVATE_PROFILE: {
        if (ctx->config == NULL || a0 >= CFW_MAX_PROFILES) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        ctx->config->active_profile = a0;
        ctx->linked_profile_active = false;
        ctx->linked_profile_idx = 0U;
        ctx->linked_profile_ns = 0U;
        ctx->pending_event_mask |= CFW_WOOT_EVT_PROFILE_CHANGED;
        ctx->config_dirty = true;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &a0, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SAVE_CONFIG: {
        cfw_user_profile_t *prof = cfw_woot_get_effective_profile_mut(ctx, NULL);
        if (prof != NULL) {
            bump_profile_save_tracker(ctx, prof);
        }
        ctx->save_requested = true;
        ctx->write_seq++;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_KEY_HALL: {
        cfw_user_profile_t *prof = active_user_profile(ctx);
        if (prof == NULL || a0 >= CFW_MATRIX_KEY_COUNT) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        const cfw_hall_config_t *h = &prof->hall[a0];
        uint8_t flags = (uint8_t)((h->rapid_trigger_enable ? 1U : 0U) |
                                  (h->continuous_rt ? 2U : 0U) | ((h->curve_id & 0x03U) << 2));
        uint8_t out[13];
        out[0] = a0;
        write_u16_le(&out[1], h->actuation_cmm);
        write_u16_le(&out[3], h->release_cmm);
        write_u16_le(&out[5], h->rt_press_cmm);
        write_u16_le(&out[7], h->rt_release_cmm);
        out[9] = (uint8_t)(h->top_deadzone_cmm & 0xFFU);
        out[10] = (uint8_t)(h->bottom_deadzone_cmm & 0xFFU);
        out[11] = flags;
        out[12] = (uint8_t)CFW_VERSION_PATCH;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, out, sizeof(out), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_KEY_HALL: {
        uint8_t prof_slot = 0U;
        cfw_user_profile_t *prof = cfw_woot_get_effective_profile_mut(ctx, &prof_slot);
        if (prof == NULL || a0 >= CFW_MATRIX_KEY_COUNT) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        cfw_hall_config_t *h = &prof->hall[a0];
        uint16_t act = (uint16_t)((uint16_t)a2 | ((uint16_t)a3 << 8));
        if (act >= 10U && act <= h->full_travel_cmm) {
            apply_key_actuation(h, act);
        }
        h->rapid_trigger_enable = ((a1 & 0x01U) != 0U);
        h->continuous_rt = ((a1 & 0x02U) != 0U);
        h->curve_id = (uint8_t)((a1 >> 2) & 0x03U);
        if (ext != NULL && ext_len >= 8U) {
            uint16_t rtp = read_u16_le(&ext[0]);
            uint16_t rtl = read_u16_le(&ext[2]);
            uint16_t rel = read_u16_le(&ext[4]);
            if (rtp >= 5U && rtp <= h->full_travel_cmm) {
                h->rt_press_cmm = rtp;
            }
            if (rtl >= 5U && rtl <= h->full_travel_cmm) {
                h->rt_release_cmm = rtl;
            }
            if (rel <= h->full_travel_cmm) {
                h->release_cmm = rel;
            }
            h->top_deadzone_cmm = ext[6];
            h->bottom_deadzone_cmm = ext[7];
        }
        sync_single_profile_cache(ctx, prof_slot);
        bump_profile_save_tracker(ctx, prof);
        ctx->config_dirty = true;
        ctx->write_seq++;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &a0, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_KEY_BINDING: {
        cfw_user_profile_t *prof = active_user_profile(ctx);
        if (prof == NULL || a0 >= CFW_MATRIX_KEY_COUNT) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        const cfw_key_binding_t *b = &prof->keymap.keys[a0];
        uint8_t out[10] = {
            a0,
            b->base_keycode,
            b->fn_keycode,
            b->hold_keycode,
            (uint8_t)b->mode,
            (uint8_t)(b->hold_delay_ms & 0xFFU),
            (uint8_t)((b->hold_delay_ms >> 8) & 0xFFU),
            b->fn2_keycode,
            b->fn3_keycode,
            b->dks_slot,
        };
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, out, sizeof(out), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_KEY_BINDING: {
        cfw_user_profile_t *prof = active_user_profile(ctx);
        if (prof == NULL || a0 >= CFW_MATRIX_KEY_COUNT) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        cfw_key_binding_t *b = &prof->keymap.keys[a0];
        b->base_keycode = a1;
        b->fn_keycode = a2;
        b->mode = (cfw_key_mode_t)a3;
        if (ext != NULL && ext_len >= 3U) {
            b->hold_keycode = ext[0];
            b->hold_delay_ms = read_u16_le(&ext[1]);
        }
        if (ext != NULL && ext_len >= 6U) {
            b->fn2_keycode = ext[3];
            b->fn3_keycode = ext[4];
            if (ext[5] < CFW_MAX_DKS_SLOTS) {
                b->dks_slot = ext[5];
            }
        }
        bump_profile_save_tracker(ctx, prof);
        ctx->config_dirty = true;
        ctx->write_seq++;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &a0, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_RGB_PROFILE: {
        cfw_user_profile_t *prof = active_user_profile(ctx);
        if (prof == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        prof->rgb.effect = (cfw_rgb_effect_t)a0;
        prof->rgb.brightness = a1;
        prof->rgb.speed = (a2 == 0U) ? 1U : a2;
        if (ext != NULL && ext_len >= 3U) {
            prof->rgb.primary_color.r = ext[0];
            prof->rgb.primary_color.g = ext[1];
            prof->rgb.primary_color.b = ext[2];
        }
        bump_profile_save_tracker(ctx, prof);
        ctx->config_dirty = true;
        ctx->write_seq++;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_SOCD_PAIR: {
        uint8_t prof_slot = 0U;
        cfw_user_profile_t *prof = cfw_woot_get_effective_profile_mut(ctx, &prof_slot);
        if (prof == NULL || a0 >= CFW_MAX_SOCD_PAIRS || a1 >= CFW_MATRIX_KEY_COUNT ||
            a2 >= CFW_MATRIX_KEY_COUNT || a3 > (uint8_t)CFW_SOCD_PRIORITY_B) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        prof->keymap.socd_pairs[a0].key_a = a1;
        prof->keymap.socd_pairs[a0].key_b = a2;
        prof->keymap.socd_pairs[a0].mode = (cfw_socd_mode_t)a3;
        prof->keymap.socd_pairs[a0].layer = 0U;
        prof->keymap.socd_pairs[a0].input_both_bottom_out = false;
        prof->keymap.socd_pairs[a0].bottom_out_cmm = 0U;
        if (a3 != (uint8_t)CFW_SOCD_OFF && a0 >= prof->keymap.socd_pair_count) {
            prof->keymap.socd_pair_count = (uint8_t)(a0 + 1U);
        } else if (a3 == (uint8_t)CFW_SOCD_OFF) {
            while (prof->keymap.socd_pair_count > 0U &&
                   prof->keymap.socd_pairs[prof->keymap.socd_pair_count - 1U].mode ==
                       CFW_SOCD_OFF) {
                prof->keymap.socd_pair_count--;
            }
        }
        sync_single_profile_cache(ctx, prof_slot);
        bump_profile_save_tracker(ctx, prof);
        ctx->config_dirty = true;
        ctx->write_seq++;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &a0, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_TACHYON: {
        const cfw_user_profile_t *prof = active_user_profile(ctx);
        uint8_t en = (prof != NULL && prof->tachyon_mode != 0U) ? 1U : 0U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &en, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_TACHYON: {
        cfw_user_profile_t *prof = active_user_profile(ctx);
        if (prof == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        prof->tachyon_mode = (a0 != 0U) ? 1U : 0U;
        bump_profile_save_tracker(ctx, prof);
        ctx->config_dirty = true;
        ctx->write_seq++;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &prof->tachyon_mode, 1U, resp, resp_cap,
                            resp_len);
    }

    case CFW_WOOT_CMD_GET_POLLING_RATE: {
        uint8_t out[3];
        uint16_t hz =
            (ctx->config != NULL) ? ctx->config->polling_rate_hz : CFW_USB_POLLING_RATE_HZ;
        write_u16_le(&out[0], hz);
        out[2] = (ctx->config != NULL) ? ctx->config->adc_filter_shift : 1U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, out, sizeof(out), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_POLLING_RATE: {
        if (ctx->config == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint16_t hz = (uint16_t)((uint16_t)a0 | ((uint16_t)a1 << 8));
        if (hz != 1000U && hz != 2000U && hz != 4000U && hz != 8000U) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        ctx->config->polling_rate_hz = hz;
        ctx->config->usb_force_fs = (hz <= 1000U) ? 1U : 0U;
        if (a2 <= 3U) {
            ctx->config->adc_filter_shift = a2;
        }
        ctx->config_dirty = true;
        ctx->write_seq++;
        uint8_t out[3];
        write_u16_le(&out[0], ctx->config->polling_rate_hz);
        out[2] = ctx->config->adc_filter_shift;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, out, sizeof(out), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_RAPPY_PAIR: {
        /* a0=slot, a1=key_a, a2=key_b, a3=flags(bit7=enable, bits0..6=hysteresis_cmm) */
        cfw_user_profile_t *prof = active_user_profile(ctx);
        if (prof == NULL || a0 >= CFW_MAX_RAPPY_PAIRS || a1 >= CFW_MATRIX_KEY_COUNT ||
            a2 >= CFW_MATRIX_KEY_COUNT || a1 == a2) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        prof->keymap.rappy_pairs[a0].key_a = a1;
        prof->keymap.rappy_pairs[a0].key_b = a2;
        prof->keymap.rappy_pairs[a0].enabled = ((a3 & 0x80U) != 0U);
        prof->keymap.rappy_pairs[a0].hysteresis_cmm = (uint8_t)(a3 & 0x7FU);
        prof->keymap.rappy_pairs[a0].socd_mode = CFW_SOCD_OFF;
        if (a0 >= prof->keymap.rappy_pair_count) {
            prof->keymap.rappy_pair_count = (uint8_t)(a0 + 1U);
        }
        ctx->config_dirty = true;
        ctx->write_seq++;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &a0, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_DKS_SLOT: {
        /* a0=slot, a1=tap_duration_ms, a2..a3=act1_cmm(u16 LE),
         * ext[0..5]=act2/rel1/rel2 (3x u16 LE), ext[6..13]=4 組 (keycode, flags) */
        cfw_user_profile_t *prof = active_user_profile(ctx);
        if (prof == NULL || a0 >= CFW_MAX_DKS_SLOTS || ext == NULL || ext_len < 14U) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        cfw_dks_slot_t *slot = &prof->keymap.dks_slots[a0];
        slot->tap_duration_ms = (a1 == 0U) ? 20U : a1;
        slot->act1_cmm = (uint16_t)((uint16_t)a2 | ((uint16_t)a3 << 8));
        slot->act2_cmm = read_u16_le(&ext[0]);
        slot->rel1_cmm = read_u16_le(&ext[2]);
        slot->rel2_cmm = read_u16_le(&ext[4]);
        for (uint32_t i = 0U; i < CFW_DKS_ACTIONS_PER_SLOT; ++i) {
            slot->actions[i].keycode = ext[6U + i * 2U];
            slot->actions[i].flags = ext[7U + i * 2U];
            slot->actions[i].raw_points = 0U;
        }
        ctx->config_dirty = true;
        ctx->write_seq++;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &a0, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_PERF_STATS: {
        /* 回傳 23 bytes：last_us(u32), peak_us(u32), avg_us(u32), scan_frames(u32),
         * usb_kb_tx(u32), polling_hz(u16), tachyon(u8) */
        uint8_t out[23];
        write_u32_le(&out[0], ctx->perf.last_scan_us);
        write_u32_le(&out[4], ctx->perf.peak_scan_us);
        write_u32_le(&out[8], ctx->perf.avg_scan_us);
        write_u32_le(&out[12], ctx->perf.scan_frames);
        write_u32_le(&out[16], ctx->perf.usb_kb_tx_cnt);
        uint16_t hz =
            (ctx->config != NULL) ? ctx->config->polling_rate_hz : CFW_USB_POLLING_RATE_HZ;
        write_u16_le(&out[20], hz);
        const cfw_user_profile_t *prof = active_user_profile(ctx);
        out[22] = (prof != NULL) ? prof->tachyon_mode : 0U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, out, sizeof(out), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_ANALOG_CURVE: {
        /* a0=curve_id (0..3), ext[0..11]=4 組 (x_cmm u16 LE, y_u8 u8) 共 12 bytes */
        cfw_user_profile_t *prof = active_user_profile(ctx);
        if (prof == NULL || a0 >= CFW_MAX_ANALOG_CURVES || ext == NULL || ext_len < 12U) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        for (uint32_t i = 0U; i < CFW_ANALOG_CURVE_POINTS; ++i) {
            prof->curves[a0].points[i].x_cmm = read_u16_le(&ext[i * 3U]);
            prof->curves[a0].points[i].y_u8 = ext[i * 3U + 2U];
            prof->curves[a0].points[i].reserved = 0U;
        }
        ctx->config_dirty = true;
        ctx->write_seq++;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &a0, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_KEY_LAYERS: {
        /* a0=key_idx, a1=fn2_keycode, a2=fn3_keycode, a3=dks_slot */
        cfw_user_profile_t *prof = active_user_profile(ctx);
        if (prof == NULL || a0 >= CFW_MATRIX_KEY_COUNT || a3 >= CFW_MAX_DKS_SLOTS) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        prof->keymap.keys[a0].fn2_keycode = a1;
        prof->keymap.keys[a0].fn3_keycode = a2;
        prof->keymap.keys[a0].dks_slot = a3;
        ctx->config_dirty = true;
        ctx->write_seq++;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &a0, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_KEY_RAW_ADC: {
        if (a0 >= CFW_MATRIX_KEY_COUNT || ctx->diag_raw_adc == NULL || ctx->diag_cal == NULL ||
            ctx->diag_hall == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint8_t site = CFW_BOARD_KEY_TO_SITE[a0];
        uint16_t raw = (site < CFW_MATRIX_SITES) ? ctx->diag_raw_adc[site] : 0U;
        uint8_t out[10];
        out[0] = a0;
        write_u16_le(&out[1], raw);
        write_u16_le(&out[3], ctx->diag_cal[a0].baseline_adc);
        write_u16_le(&out[5], ctx->diag_cal[a0].bottom_adc);
        write_u16_le(&out[7], ctx->diag_hall[a0].travel_cmm);
        out[9] = ctx->diag_hall[a0].pressed ? 1U : 0U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, out, sizeof(out), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_CMD_LOG: {
        /* 分頁讀取指令紀錄：a0=clear(0/1), a1=offset；回傳 [total_count, page_cnt, entries...] */
        uint8_t out[2U + CFW_WOOT_CMD_LOG_PAGE_SIZE * 4U];
        uint8_t total = ctx->cmd_log_count;
        if (total > CFW_WOOT_CMD_LOG_CAP) {
            total = CFW_WOOT_CMD_LOG_CAP;
        }
        uint8_t offset = a1;
        uint8_t page_cnt = 0U;
        if (offset < total) {
            uint8_t rem = (uint8_t)(total - offset);
            page_cnt = (rem > CFW_WOOT_CMD_LOG_PAGE_SIZE) ? CFW_WOOT_CMD_LOG_PAGE_SIZE : rem;
        }
        out[0] = total;
        out[1] = page_cnt;
        for (uint8_t i = 0U; i < page_cnt; ++i) {
            const cfw_woot_cmd_log_entry_t *e = &ctx->cmd_log[offset + i];
            out[2U + i * 4U] = e->cmd;
            out[3U + i * 4U] = e->a0;
            out[4U + i * 4U] = e->a1;
            out[5U + i * 4U] = e->status;
        }
        if (a0 == 1U) {
            ctx->cmd_log_count = 0U;
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, out, (size_t)(2U + page_cnt * 4U), resp,
                            resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_BENCH_STATS: {
        /* 讀取 56B 基準統計（min, window_max, avg, hw_avg, sw_avg, window_frames, hist[8]）；
         * a0 == 1 時於讀取後立即重置統計視窗 */
        if (a0 > 1U) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint8_t out[24U + CFW_PERF_HIST_BUCKETS * 4U];
        uint32_t min_us = (ctx->perf.window_frames > 0UL) ? ctx->perf.min_scan_us : 0UL;
        write_u32_le(&out[0], min_us);
        write_u32_le(&out[4], ctx->perf.window_max_scan_us);
        write_u32_le(&out[8], ctx->perf.avg_scan_us);
        write_u32_le(&out[12], ctx->perf.hw_scan_avg_us);
        write_u32_le(&out[16], ctx->perf.sw_post_avg_us);
        write_u32_le(&out[20], ctx->perf.window_frames);
        for (uint32_t b = 0U; b < CFW_PERF_HIST_BUCKETS; ++b) {
            write_u32_le(&out[24U + b * 4U], ctx->perf.hist_buckets[b]);
        }
        if (a0 == 1U) {
            cfw_woot_reset_bench_window(ctx);
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, out, sizeof(out), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_ALL_RAW_ADC: {
        /* 單次快照回傳全盤 61 鍵 16-bit 陣列（122B）：
         *   a0=0: raw_adc | a0=1: baseline_adc | a0=2: travel_cmm | a0=3: bottom_adc */
        if (ctx->diag_raw_adc == NULL || ctx->diag_cal == NULL || ctx->diag_hall == NULL ||
            a0 > 3U) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        uint8_t out[CFW_MATRIX_KEY_COUNT * 2U];
        for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
            uint16_t val = 0U;
            if (a0 == 0U) {
                uint8_t site = CFW_BOARD_KEY_TO_SITE[k];
                val = (site < CFW_MATRIX_SITES) ? ctx->diag_raw_adc[site] : 0U;
            } else if (a0 == 1U) {
                val = ctx->diag_cal[k].baseline_adc;
            } else if (a0 == 2U) {
                val = ctx->diag_hall[k].travel_cmm;
            } else {
                val = ctx->diag_cal[k].bottom_adc;
            }
            write_u16_le(&out[k * 2U], val);
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, out, sizeof(out), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SCAN_TIMING: {
        /* a0=0: 讀取掃描時序與 4 段硬體內部微秒拆解 (24B)；
         * a0=1: 套用 RAM-Only 掃描時序（a1=col_us_x10 [10..80], a2=mux_us_x10 [2..30],
         *       a3=adc_sampletime [0..2]；a1=a2=0 表示恢復預設安全值），絕不寫 Flash */
        if (ctx->diag_scan_timing == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        if (a0 == 1U) {
            if (ctx->scan_timing_apply_fn == NULL) {
                return encode_reply(cmd, CFW_WOOT_WIRE_UNSUPPORTED, NULL, 0U, resp, resp_cap,
                                    resp_len);
            }
            uint16_t col_cyc = CFW_MATRIX_SETTLE_COL_CYCLES;
            uint16_t mux_cyc = CFW_MATRIX_SETTLE_MUX_CYCLES;
#ifdef CFW_MATRIX_ADC_SAMPLETIME
            uint8_t stime = CFW_MATRIX_ADC_SAMPLETIME;
#else
            uint8_t stime = 1U;
#endif
            if (a3 > 6U) {
                return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
            }
            if (a1 != 0U || a2 != 0U) {
                if (a1 < 10U || a1 > 120U || a2 < 2U || a2 > 100U) {
                    return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap,
                                        resp_len);
                }
                /* 216 MHz 下每 0.1 µs = 21.6 cycles（採 ceil: (x * 216 + 9) / 10） */
                col_cyc = (uint16_t)(((uint32_t)a1 * 216U + 9U) / 10U);
                mux_cyc = (uint16_t)(((uint32_t)a2 * 216U + 9U) / 10U);
                stime = a3;
            }
            if (!ctx->scan_timing_apply_fn(col_cyc, mux_cyc, stime)) {
                return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
            }
        } else if (a0 != 0U) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        const cfw_scan_timing_diag_t *d = ctx->diag_scan_timing;
        uint8_t out[24];
        write_u16_le(&out[0], d->settle_col_cycles);
        write_u16_le(&out[2], d->settle_mux_cycles);
        out[4] = d->adc_sampletime;
        out[5] = d->adc_div;
        write_u16_le(&out[6], 0U);
        write_u32_le(&out[8], d->col_settle_us);
        write_u32_le(&out[12], d->col_cb_us);
        write_u32_le(&out[16], d->mux_settle_us);
        write_u32_le(&out[20], d->adc_conv_us);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, out, sizeof(out), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_THERMAL_INFO: {
        /* 唯讀回報 16B 磁軸溫壓補償遙測：
         * cur_temp_x10(i16), ref_temp_x10(i16), cur_vdda_mv(u16), ref_vdda_mv(u16),
         * common_shift_lsb(i16), span_scale_permille(u16), update_count(u32) */
        if (ctx->diag_thermal == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        const cfw_hall_thermal_ctx_t *t = ctx->diag_thermal;
        uint8_t out[16];
        write_u16_le(&out[0], (uint16_t)t->cur_temp_c_x10);
        write_u16_le(&out[2], (uint16_t)t->ref_temp_c_x10);
        write_u16_le(&out[4], t->cur_vdda_mv);
        write_u16_le(&out[6], t->ref_vdda_mv);
        write_u16_le(&out[8], (uint16_t)t->common_shift_lsb);
        write_u16_le(&out[10], t->span_scale_permille);
        write_u32_le(&out[12], t->update_count);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, out, sizeof(out), resp, resp_cap, resp_len);
    }

    default: {
        cfw_woot_wire_status_t st =
            (cmd >= CFW_WOOT_FIRST_CURRENT_CMD && cmd < CFW_WOOT_COMMAND_COUNT)
                ? CFW_WOOT_WIRE_UNSUPPORTED
                : CFW_WOOT_WIRE_UNKNOWN;
        if (ctx->cmd_log_count > 0U && ctx->cmd_log[ctx->cmd_log_count - 1U].cmd == cmd) {
            ctx->cmd_log[ctx->cmd_log_count - 1U].status = (uint8_t)st;
        }
        return encode_reply(cmd, st, NULL, 0U, resp, resp_cap, resp_len);
    }
    }
}

cfw_woot_status_t cfw_woot_handle_output_packet(cfw_woot_ctx_t *ctx, const uint8_t *report,
                                                size_t report_len, uint8_t *resp, size_t resp_cap,
                                                size_t *resp_len) {
    if (ctx == NULL || report == NULL || resp == NULL || resp_len == NULL) {
        return CFW_WOOT_ERR_INVALID_ARG;
    }
    *resp_len = 0U;

    /* Output Report 格式：[report_id(1..6), 0xD1, 0xDA, out_cmd, flags, len_lo, len_hi, pb...] */
    const uint8_t *pkt = report;
    size_t pkt_len = report_len;
    if (pkt_len >= 4U && pkt[0] >= 1U && pkt[0] <= 6U && pkt[1] == CFW_WOOT_MAGIC_0 &&
        pkt[2] == CFW_WOOT_MAGIC_1) {
        pkt = &report[1];
        pkt_len = report_len - 1U;
    }
    if (pkt_len < 6U) {
        return CFW_WOOT_ERR_SHORT_PACKET;
    }
    if (pkt[0] != CFW_WOOT_MAGIC_0 || pkt[1] != CFW_WOOT_MAGIC_1) {
        return CFW_WOOT_ERR_BAD_MAGIC;
    }

    ctx->host_confirmed_alive = true;
    uint8_t out_cmd = pkt[2];
    if (out_cmd != 0x0BU) {
        ctx->write_seq++;
    }
    uint8_t flags = pkt[3];
    uint16_t body_len = read_u16_le(&pkt[4]);
    const uint8_t *body = &pkt[6];
    if ((size_t)body_len > (pkt_len - 6U)) {
        body_len = (uint16_t)(pkt_len - 6U);
    }

    bool save_bit = ((flags & 0x01U) != 0U);
    uint8_t prof_idx = (uint8_t)((flags >> 1) & 0x1FU);
    uint8_t prof_ns = (uint8_t)((flags >> 6) & 0x03U);
    uint8_t prof_slot = 0U;
    cfw_user_profile_t *prof = resolve_profile_slot(ctx, prof_idx, prof_ns, &prof_slot);

    if (ctx->cmd_log_count < CFW_WOOT_CMD_LOG_CAP) {
        ctx->cmd_log[ctx->cmd_log_count++] =
            (cfw_woot_cmd_log_entry_t){(uint8_t)(out_cmd | 0x80U), flags, (uint8_t)body_len, 0x88U};
    }

    switch (out_cmd) {
    case 0x07U: { /* Output 0x07: saveDeviceConfig (raw 7 bytes: pkt[3..9]) */
        if (ctx->config != NULL && pkt_len >= 10U) {
            const uint8_t *cfg_bytes = &pkt[3];
            uint8_t prev_gp = ctx->config->gamepad_mode;
            uint8_t prev_fs = ctx->config->usb_force_fs;
            uint16_t prev_hz = ctx->config->polling_rate_hz;
            ctx->config->usb_nkro_enable = ((cfg_bytes[0] & (1U << 4)) == 0U) ? 1U : 0U;
            uint8_t usb_mode = (uint8_t)((cfg_bytes[6] >> 1) & 0x03U);
            ctx->config->gamepad_mode = (usb_mode == 2U) ? 0U : (uint8_t)(usb_mode + 1U);
#if defined(CFW_USB_FORCE_8K) && CFW_USB_FORCE_8K
            ctx->config->usb_force_fs = 0U;
            ctx->config->hs_mode = 1U;
            ctx->config->polling_rate_hz = 8000U;
#else
            ctx->config->usb_force_fs = ((cfg_bytes[0] & (1U << 3)) != 0U) ? 1U : 0U;
            uint8_t gp_poll = (uint8_t)((cfg_bytes[6] >> 3) & 0x03U);
#if defined(CFW_BOARD_USB_HIGH_SPEED) && CFW_BOARD_USB_HIGH_SPEED
            /* Wootility 80HE Keyboard Settings Polling Rate (8000 Hz <-> 1000 Hz) maps directly
             * to byte 0 bit 3 (usbForceFullSpeed): 0 -> 8000 Hz (bInterval=1), 1 -> 1000 Hz (bInterval=4).
             * Also stays 8000 Hz on Two HE (which always sends ForceFS=0). */
            (void)gp_poll;
            ctx->config->polling_rate_hz = (ctx->config->usb_force_fs != 0U) ? 1000U : 8000U;
#else
            if (ctx->config->usb_force_fs != 0U || gp_poll == 0U) {
                ctx->config->polling_rate_hz = 1000U;
            } else if (gp_poll >= 2U) {
                ctx->config->polling_rate_hz = 8000U;
            }
#endif
#endif
            if (ctx->config->gamepad_mode != prev_gp || ctx->config->usb_force_fs != prev_fs ||
                ctx->config->polling_rate_hz != prev_hz) {
                /* Gamepad 模式或輪詢率變更時同步排程 USB 重新列舉以套用新 PID / bInterval */
                ctx->soft_reset_requested = true;
            }
            ctx->config_dirty = true;
            ctx->save_requested = true;
        }
        return CFW_WOOT_OK;
    }

    case 0x0BU: { /* Output 0x0B: wootDevRawReport (Live RGB / RGB SDK 6×21 RGB565 整幀覆寫) */
        if (ctx->rgb_state != NULL && pkt_len >= (3U + 6U * 21U * 2U)) {
            const uint8_t *raw565 = &pkt[3];
            cfw_rgb_host_enter(ctx->rgb_state);
            for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                uint8_t r = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + CFW_WOOT_ROW_OFFSET);
                uint8_t c = CFW_BOARD_WOOTING_COL[k];
                if (r < 6U && c < 21U) {
                    size_t off = ((size_t)r * 21U + (size_t)c) * 2U;
                    uint16_t v565 = read_u16_le(&raw565[off]);
                    cfw_rgb_host_set_key(ctx->rgb_state, k, cfw_rgb_from_rgb565(v565));
                }
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x0EU:
    case 0x0FU: { /* Output 0x0E/0x0F: saveRgbColors P1(rows 0..2) / P2(rows 3..5) */
        if (prof != NULL && body_len > 0U) {
            uint8_t start_row = (out_cmd == 0x0EU) ? 0U : 3U;
            pb_decode_rgb_half(prof, start_row, body, body_len);
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
                bump_profile_save_tracker(ctx, prof);
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x11U: { /* Output 0x11: profiles.KeyboardProfile { KBase base = 1; } 寫入 */
        if (prof != NULL) {
            uint8_t pidx = prof_slot;
            const uint8_t *kbuf = body;
            size_t klen = (size_t)body_len;
            /* 若外層為 KeyboardProfile (tag 0x0A = field 1 length-delimited)，自動解包進入 KBase */
            if (klen >= 2U && kbuf[0] == 0x0AU) {
                size_t outer_pos = 1U;
                uint32_t sub_len = 0U;
                if (pb_read_sub_len(kbuf, klen, &outer_pos, &sub_len)) {
                    kbuf = &kbuf[outer_pos];
                    klen = (size_t)sub_len;
                }
            }
            bool got_act = false;
            bool got_rt_en = false;
            bool got_rtp = false;
            bool got_rtl = false;
            bool got_cont = false;
            size_t pos = 0U;
            while (pos < klen) {
                uint32_t tag = 0U;
                if (!pb_read_varint(kbuf, klen, &pos, &tag)) {
                    break;
                }
                uint8_t fnum = (uint8_t)(tag >> 3);
                uint8_t wtype = (uint8_t)(tag & 0x07U);
                uint32_t val = 0U;
                if (wtype == 0U && pb_read_varint(kbuf, klen, &pos, &val)) {
                    if (fnum == 1U) {
                        ctx->global_act_cmm[pidx] = woot_raw_to_cmm(val);
                        got_act = true;
                    } else if (fnum == 2U) {
                        prof->digital_enabled = (val != 0U);
                    } else if (fnum == 3U) {
                        ctx->global_rt_enable[pidx] = (val != 0U);
                        got_rt_en = true;
                    } else if (fnum == 4U) {
                        uint16_t cmm = woot_raw_to_cmm(val);
                        ctx->global_rt_press_cmm[pidx] = cmm;
                        if (!got_rtl) {
                            ctx->global_rt_release_cmm[pidx] = cmm;
                        }
                        got_rtp = true;
                    } else if (fnum == 5U || fnum == 9U) {
                        prof->tachyon_mode = (val != 0U) ? 1U : 0U;
                    } else if (fnum == 6U) {
                        prof->dks_tick_rate = (val <= 2U) ? (uint8_t)val : 2U;
                        uint8_t tap_ms = dks_tick_rate_to_ms(prof->dks_tick_rate);
                        for (uint32_t s = 0U; s < CFW_MAX_DKS_SLOTS; ++s) {
                            prof->keymap.dks_slots[s].tap_duration_ms = tap_ms;
                        }
                    } else if (fnum == 7U) {
                        /* rapidTriggerStrictActuationRange: 0=Continuous RT 開啟, 1=關閉 */
                        ctx->global_cont_rt[pidx] = (val == 0U);
                        got_cont = true;
                    } else if (fnum == 8U) {
                        ctx->global_rt_release_cmm[pidx] = woot_raw_to_cmm(val);
                        got_rtl = true;
                    }
                } else if (!pb_skip_field(kbuf, klen, &pos, wtype)) {
                    break;
                }
            }
            /* 僅將全域參數套用於沒有每鍵覆寫的按鍵，避免洗掉 OUT 0x15 / 0x1D 的獨立設定 */
            cfw_keymask_t act_mask = ctx->per_key_act_mask[pidx];
            cfw_keymask_t rt_mask = ctx->per_key_rt_mask[pidx];
            for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                if (got_act && !cfw_keymask_test(act_mask, (uint8_t)k)) {
                    apply_key_actuation(&prof->hall[k], ctx->global_act_cmm[pidx]);
                }
                if (!cfw_keymask_test(rt_mask, (uint8_t)k)) {
                    if (got_rt_en) {
                        prof->hall[k].rapid_trigger_enable = ctx->global_rt_enable[pidx];
                    }
                    if (got_rtp) {
                        prof->hall[k].rt_press_cmm = ctx->global_rt_press_cmm[pidx];
                        if (!got_rtl) {
                            prof->hall[k].rt_release_cmm = ctx->global_rt_press_cmm[pidx];
                        }
                    }
                    if (got_rtl) {
                        prof->hall[k].rt_release_cmm = ctx->global_rt_release_cmm[pidx];
                    }
                    if (got_cont) {
                        prof->hall[k].continuous_rt = ctx->global_cont_rt[pidx];
                    }
                }
            }
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
                bump_profile_save_tracker(ctx, prof);
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x12U: { /* Output 0x12: sendGamepadMapping (profiles.GamepadMapping) */
        if (prof != NULL) {
            memset(prof->gamepad.map, 0, sizeof(prof->gamepad.map));
            prof->gamepad.override_keyboard = false;
            size_t pos = 0U;
            while (pos < (size_t)body_len) {
                uint32_t tag = 0U;
                if (!pb_read_varint(body, body_len, &pos, &tag)) {
                    break;
                }
                uint8_t fnum = (uint8_t)(tag >> 3);
                uint8_t wtype = (uint8_t)(tag & 0x07U);
                if (fnum == 2U && wtype == 0U) {
                    uint32_t ov = 0U;
                    if (pb_read_varint(body, body_len, &pos, &ov)) {
                        prof->gamepad.override_keyboard = (ov != 0U);
                    }
                } else if (fnum == 1U && wtype == 2U) {
                    /* KeyPropertyProfile: field 1 = full (MatrixBytes), field 2 = partial */
                    uint32_t mlen = 0U;
                    if (!pb_read_sub_len(body, body_len, &pos, &mlen)) {
                        break;
                    }
                    size_t mpos = pos;
                    size_t mend = pos + mlen;
                    while (mpos < mend) {
                        uint32_t mtag = 0U;
                        if (!pb_read_varint(body, mend, &mpos, &mtag)) {
                            break;
                        }
                        uint8_t mf = (uint8_t)(mtag >> 3);
                        uint8_t mw = (uint8_t)(mtag & 0x07U);
                        if (mw != 2U) {
                            if (!pb_skip_field(body, mend, &mpos, mw)) {
                                break;
                            }
                            continue;
                        }
                        uint32_t slen = 0U;
                        if (!pb_read_sub_len(body, mend, &mpos, &slen)) {
                            break;
                        }
                        size_t sp = mpos;
                        size_t send = mpos + slen;
                        if (mf ==
                            2U) { /* partial: repeated uint32 entries = 1 (code<<8 | keyIndex) */
                            while (sp < send) {
                                uint32_t etag = 0U;
                                if (!pb_read_varint(body, send, &sp, &etag)) {
                                    break;
                                }
                                uint8_t ef = (uint8_t)(etag >> 3);
                                uint8_t ew = (uint8_t)(etag & 0x07U);
                                if (ef == 1U && ew == 0U) {
                                    uint32_t ev = 0U;
                                    if (!pb_read_varint(body, send, &sp, &ev)) {
                                        break;
                                    }
                                    uint8_t k = woot_key_index_to_key(ev & 0xFFU);
                                    if (k < CFW_MATRIX_KEY_COUNT) {
                                        prof->gamepad.map[k] = (uint8_t)((ev >> 8) & 0xFFU);
                                    }
                                } else if (ef == 1U && ew == 2U) {
                                    uint32_t plen = 0U;
                                    if (!pb_read_sub_len(body, send, &sp, &plen)) {
                                        break;
                                    }
                                    size_t pend = sp + plen;
                                    while (sp < pend) {
                                        uint32_t ev = 0U;
                                        if (!pb_read_varint(body, pend, &sp, &ev)) {
                                            break;
                                        }
                                        uint8_t k = woot_key_index_to_key(ev & 0xFFU);
                                        if (k < CFW_MATRIX_KEY_COUNT) {
                                            prof->gamepad.map[k] = (uint8_t)((ev >> 8) & 0xFFU);
                                        }
                                    }
                                    sp = pend;
                                } else if (!pb_skip_field(body, send, &sp, ew)) {
                                    break;
                                }
                            }
                        } else if (mf == 1U) { /* full: MatrixBytes (6 rows × 14 cols) */
                            uint8_t r = 0U;
                            while (sp < send && r < 6U) {
                                uint32_t rtag = 0U;
                                if (!pb_read_varint(body, send, &sp, &rtag)) {
                                    break;
                                }
                                if ((rtag >> 3) == 1U && (rtag & 0x07U) == 2U) {
                                    uint32_t rlen = 0U;
                                    if (!pb_read_sub_len(body, send, &sp, &rlen)) {
                                        break;
                                    }
                                    size_t rp = sp;
                                    size_t rend = sp + rlen;
                                    while (rp < rend) {
                                        uint32_t vtag = 0U;
                                        if (!pb_read_varint(body, rend, &rp, &vtag)) {
                                            break;
                                        }
                                        if ((vtag >> 3) == 1U && (vtag & 0x07U) == 2U) {
                                            uint32_t blen = 0U;
                                            if (!pb_read_sub_len(body, rend, &rp, &blen)) {
                                                break;
                                            }
                                            uint8_t br = 0U;
                                            bool valid_row = woot_row_to_board_row(r, &br);
                                            for (uint32_t c = 0U;
                                                 c < blen && c < CFW_WOOT_MATRIX_COLS; ++c) {
                                                if (valid_row) {
                                                    uint8_t k = cfw_woot_matrix_to_key(
                                                        br, (uint8_t)c);
                                                    if (k < CFW_MATRIX_KEY_COUNT) {
                                                        prof->gamepad.map[k] = body[rp + c];
                                                    }
                                                }
                                            }
                                            rp += blen;
                                        } else if (!pb_skip_field(body, rend, &rp,
                                                                  (uint8_t)(vtag & 0x07U))) {
                                            break;
                                        }
                                    }
                                    sp = rend;
                                    r++;
                                } else if (!pb_skip_field(body, send, &sp,
                                                          (uint8_t)(rtag & 0x07U))) {
                                    break;
                                }
                            }
                        }
                        mpos = send;
                    }
                    pos = mend;
                } else if (!pb_skip_field(body, body_len, &pos, wtype)) {
                    break;
                }
            }
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
                bump_profile_save_tracker(ctx, prof);
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x13U: { /* Output 0x13: sendGamepadProfile (profiles.GamepadProfile) */
        if (prof != NULL) {
            size_t pos = 0U;
            while (pos < (size_t)body_len) {
                uint32_t tag = 0U;
                if (!pb_read_varint(body, body_len, &pos, &tag)) {
                    break;
                }
                uint8_t fnum = (uint8_t)(tag >> 3);
                uint8_t wtype = (uint8_t)(tag & 0x07U);
                if (fnum == 1U && wtype == 2U) {
                    /* mainCurve: repeated AnalogCurvePoint points = 1 { uint32 x=1; uint32 y=2; } */
                    uint32_t clen = 0U;
                    if (!pb_read_sub_len(body, body_len, &pos, &clen)) {
                        break;
                    }
                    size_t cp = pos;
                    size_t cend = pos + clen;
                    uint8_t idx = 0U;
                    while (cp < cend && idx < CFW_ANALOG_CURVE_POINTS) {
                        uint32_t ptag = 0U;
                        if (!pb_read_varint(body, cend, &cp, &ptag)) {
                            break;
                        }
                        if ((ptag >> 3) == 1U && (ptag & 0x07U) == 2U) {
                            uint32_t plen = 0U;
                            if (!pb_read_sub_len(body, cend, &cp, &plen)) {
                                break;
                            }
                            size_t pp = cp;
                            size_t pend = cp + plen;
                            uint32_t px = 0U;
                            uint32_t py = 0U;
                            while (pp < pend) {
                                uint32_t xytag = 0U;
                                uint32_t xyv = 0U;
                                if (!pb_read_varint(body, pend, &pp, &xytag)) {
                                    break;
                                }
                                if ((xytag & 0x07U) == 0U &&
                                    pb_read_varint(body, pend, &pp, &xyv)) {
                                    if ((xytag >> 3) == 1U) {
                                        px = (xyv > 255U) ? 255U : xyv;
                                    } else if ((xytag >> 3) == 2U) {
                                        py = (xyv > 255U) ? 255U : xyv;
                                    }
                                } else if (!pb_skip_field(body, pend, &pp,
                                                          (uint8_t)(xytag & 0x07U))) {
                                    break;
                                }
                            }
                            prof->gamepad.main_curve.points[idx].x_cmm =
                                (uint16_t)((px * 400U + 127U) / 255U);
                            prof->gamepad.main_curve.points[idx].y_u8 = (uint8_t)py;
                            cp = pend;
                            idx++;
                        } else if (!pb_skip_field(body, cend, &cp, (uint8_t)(ptag & 0x07U))) {
                            break;
                        }
                    }
                    pos = cend;
                } else if (fnum == 2U && wtype == 2U) {
                    /* angles (profiles.AnalogAngles): 1=fortnite, 2=shape, 3=snappy, 4=angle */
                    uint32_t alen = 0U;
                    if (!pb_read_sub_len(body, body_len, &pos, &alen)) {
                        break;
                    }
                    size_t ap = pos;
                    size_t aend = pos + alen;
                    while (ap < aend) {
                        uint32_t atag = 0U;
                        uint32_t av = 0U;
                        if (!pb_read_varint(body, aend, &ap, &atag)) {
                            break;
                        }
                        if ((atag & 0x07U) == 0U && pb_read_varint(body, aend, &ap, &av)) {
                            uint8_t af = (uint8_t)(atag >> 3);
                            if (af == 1U) {
                                prof->gamepad.fortnite_strafe_angle = (av != 0U);
                            } else if (af == 2U) {
                                prof->gamepad.joystick_shape = (uint8_t)(av & 0x03U);
                            } else if (af == 3U) {
                                prof->gamepad.snappy_joystick = (av != 0U);
                            } else if (af == 4U && av <= 255U) {
                                prof->gamepad.angle_adjustment = (uint8_t)av;
                            }
                        } else if (!pb_skip_field(body, aend, &ap, (uint8_t)(atag & 0x07U))) {
                            break;
                        }
                    }
                    pos = aend;
                } else if (!pb_skip_field(body, body_len, &pos, wtype)) {
                    break;
                }
            }
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
                bump_profile_save_tracker(ctx, prof);
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x14U: { /* Output 0x14: saveKeymapLayer (profileExtended: flags[3], param1=layer[4],
                   * additional[5..6] u16, len16[7..8], pb[9..]) */
        if (prof != NULL && pkt_len >= 9U) {
            uint8_t layer = pkt[4];
            uint16_t km_len = read_u16_le(&pkt[7]);
            const uint8_t *km_pb = &pkt[9];
            if ((size_t)km_len > (pkt_len - 9U)) {
                km_len = (uint16_t)(pkt_len - 9U);
            }
            if (layer >= 1U && layer < 4U && km_len == 0U) {
                /* Wootility 傳入空 payload 表示清空該 Fn1..Fn3 層之所有按鍵映射 */
                for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                    if (layer == 1U) {
                        prof->keymap.keys[k].fn_keycode = CFW_KEYCODE_TRANSPARENT;
                    } else if (layer == 2U) {
                        prof->keymap.keys[k].fn2_keycode = CFW_KEYCODE_TRANSPARENT;
                    } else {
                        prof->keymap.keys[k].fn3_keycode = CFW_KEYCODE_TRANSPARENT;
                    }
                }
                ctx->config_dirty = true;
            } else if (layer < 4U && km_len > 0U) {
                uint8_t mat[6][CFW_WOOT_MATRIX_COLS];
                memset(mat, 0, sizeof(mat));
                size_t pos = 0U;
                uint8_t row_idx = 0U;
                while (pos < (size_t)km_len && row_idx < 6U) {
                    uint32_t tag = 0U;
                    if (!pb_read_varint(km_pb, km_len, &pos, &tag)) {
                        break;
                    }
                    uint8_t fnum = (uint8_t)(tag >> 3);
                    uint8_t wtype = (uint8_t)(tag & 0x07U);
                    if (fnum == 1U && wtype == 2U) {
                        uint32_t row_len = 0U;
                        if (!pb_read_sub_len(km_pb, km_len, &pos, &row_len)) {
                            break;
                        }
                        size_t rpos = pos;
                        size_t rend = pos + row_len;
                        while (rpos < rend) {
                            uint32_t rtag = 0U;
                            if (!pb_read_varint(km_pb, rend, &rpos, &rtag)) {
                                break;
                            }
                            if ((rtag >> 3) == 1U && (rtag & 0x07U) == 2U) {
                                uint32_t vlen = 0U;
                                if (!pb_read_sub_len(km_pb, rend, &rpos, &vlen)) {
                                    break;
                                }
                                size_t copy_n = (vlen < CFW_WOOT_MATRIX_COLS)
                                                    ? (size_t)vlen
                                                    : CFW_WOOT_MATRIX_COLS;
                                memcpy(mat[row_idx], &km_pb[rpos], copy_n);
                                rpos += vlen;
                            } else if (!pb_skip_field(km_pb, rend, &rpos,
                                                      (uint8_t)(rtag & 0x07U))) {
                                break;
                            }
                        }
                        pos = rend;
                        row_idx++;
                    } else if (!pb_skip_field(km_pb, km_len, &pos, wtype)) {
                        break;
                    }
                }
                /* 安全防呆：至少完整解析出 5 列才覆寫，避免異常封包洗白鍵位 */
                if (row_idx >= 5U) {
                    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                        uint8_t r = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + CFW_WOOT_ROW_OFFSET);
                        uint8_t c = CFW_BOARD_WOOTING_COL[k];
                        if (r < 6U && c < CFW_WOOT_MATRIX_COLS) {
                            uint8_t kc = woot_key_to_hid(mat[r][c]);
                            if (layer == 0U) {
                                prof->keymap.keys[k].base_keycode = kc;
                            } else if (layer == 1U) {
                                prof->keymap.keys[k].fn_keycode = kc;
                            } else if (layer == 2U) {
                                prof->keymap.keys[k].fn2_keycode = kc;
                            } else {
                                prof->keymap.keys[k].fn3_keycode = kc;
                            }
                        }
                    }
                    ctx->config_dirty = true;
                }
            }
            if (save_bit) {
                ctx->save_requested = true;
                bump_profile_save_tracker(ctx, prof);
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x15U: { /* Output 0x15: setActuationProfile (profiles.KeyMMPropertyProfile) */
        if (prof != NULL) {
            pb_decode_actuation_profile(ctx, prof_slot, body, body_len);
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
                bump_profile_save_tracker(ctx, prof);
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x18U: { /* Output 0x18: setAKCProfile (profiles.PartialAKCProfile / AKCProfile) */
        if (prof != NULL) {
            pb_decode_akc_profile(prof, body, body_len);
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
                bump_profile_save_tracker(ctx, prof);
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x1DU: { /* Output 0x1D: setFullRapidTriggerProfile (profiles.RapidTriggerProfile) */
        if (prof != NULL) {
            pb_decode_full_rt_profile(ctx, prof_slot, body, body_len);
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
                bump_profile_save_tracker(ctx, prof);
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x16U: { /* Output 0x16: RgbProfileCore 寫入（Base 亮度 + effectsV2 15 種特效與多層疊加） */
        if (prof != NULL) {
            bool got_effects = false;
            prof->rgb.overlay_effect = CFW_RGB_EFFECT_OFF;
            size_t pos = 0U;
            while (pos < (size_t)body_len) {
                uint32_t tag = 0U;
                if (!pb_read_varint(body, body_len, &pos, &tag)) {
                    break;
                }
                uint8_t fnum = (uint8_t)(tag >> 3);
                uint8_t wtype = (uint8_t)(tag & 0x07U);
                if (fnum == 1U && wtype == 2U) {
                    uint32_t sub_len = 0U;
                    if (!pb_read_sub_len(body, body_len, &pos, &sub_len)) {
                        break;
                    }
                    size_t spos = pos;
                    size_t send = pos + sub_len;
                    while (spos < send) {
                        uint32_t stag = 0U;
                        uint32_t sval = 0U;
                        if (!pb_read_varint(body, send, &spos, &stag)) {
                            break;
                        }
                        if ((stag & 0x07U) == 0U && pb_read_varint(body, send, &spos, &sval)) {
                            uint8_t bf = (uint8_t)(stag >> 3);
                            if (bf == 1U && sval <= 255U) {
                                prof->rgb.brightness = (uint8_t)sval;
                            } else if (bf == 2U) {
                                prof->rgb.caps_color_565 = (uint16_t)(sval & 0xFFFFU);
                            } else if (bf == 3U) {
                                prof->rgb.fn_lock_color_565 = (uint16_t)(sval & 0xFFFFU);
                            } else if (bf == 4U) {
                                prof->rgb.scroll_color_565 = (uint16_t)(sval & 0xFFFFU);
                            } else if (bf == 5U) {
                                prof->rgb.num_color_565 = (uint16_t)(sval & 0xFFFFU);
                            }
                        } else if (!pb_skip_field(body, send, &spos, (uint8_t)(stag & 0x07U))) {
                            break;
                        }
                    }
                    pos = send;
                } else if (fnum == 4U && wtype == 2U) {
                    /* field 4: effectsV2 (profiles.RgbEffects { repeated RgbEffectLayer layers = 1 }) */
                    uint32_t elen = 0U;
                    if (!pb_read_sub_len(body, body_len, &pos, &elen)) {
                        break;
                    }
                    if (elen > 0U && elen <= CFW_RGB_WOOT_EFFECTS_MAX) {
                        memcpy(prof->rgb.woot_effects_pb, &body[pos], elen);
                        prof->rgb.woot_effects_len = (uint8_t)elen;
                    }
                    size_t epos = pos;
                    size_t eend = pos + elen;
                    while (epos < eend) {
                        uint32_t ltag = 0U;
                        if (!pb_read_varint(body, eend, &epos, &ltag)) {
                            break;
                        }
                        if ((ltag >> 3) == 1U && (ltag & 0x07U) == 2U) {
                            uint32_t llen = 0U;
                            if (!pb_read_sub_len(body, eend, &epos, &llen)) {
                                break;
                            }
                            size_t lp = epos;
                            size_t lend = epos + llen;
                            while (lp < lend) {
                                uint32_t etag = 0U;
                                if (!pb_read_varint(body, lend, &lp, &etag)) {
                                    break;
                                }
                                uint8_t ef = (uint8_t)(etag >> 3);
                                uint8_t ew = (uint8_t)(etag & 0x07U);
                                if (ew == 2U && ef >= 1U && ef <= 15U) {
                                    uint32_t plen = 0U;
                                    if (!pb_read_sub_len(body, lend, &lp, &plen)) {
                                        break;
                                    }
                                    cfw_rgb_effect_t mapped_eff = CFW_RGB_EFFECT_STATIC;
                                    /* 將 Wootility RgbEffectLayer oneof (1..15) 精確映射至 15 種核心特效 */
                                    switch (ef) {
                                    case 1U:
                                        mapped_eff = CFW_RGB_EFFECT_WAVE;
                                        break;
                                    case 2U:
                                        mapped_eff = CFW_RGB_EFFECT_SCAN;
                                        break;
                                    case 3U:
                                        mapped_eff = CFW_RGB_EFFECT_BREATHING;
                                        break;
                                    case 4U:
                                        mapped_eff = CFW_RGB_EFFECT_RAINBOW;
                                        break;
                                    case 5U:
                                        mapped_eff = CFW_RGB_EFFECT_RIPPLE;
                                        break;
                                    case 6U:
                                        mapped_eff = CFW_RGB_EFFECT_REACTIVE;
                                        break;
                                    case 7U:
                                        mapped_eff = CFW_RGB_EFFECT_ANALOG_TOUCH;
                                        break;
                                    case 8U:
                                        mapped_eff = CFW_RGB_EFFECT_ANALOG_JELLY;
                                        break;
                                    case 9U:
                                        mapped_eff = CFW_RGB_EFFECT_ANALOG_BOMB;
                                        break;
                                    case 10U:
                                        mapped_eff = CFW_RGB_EFFECT_ANALOG_MIXING;
                                        break;
                                    case 11U:
                                        mapped_eff = CFW_RGB_EFFECT_RAPID_TRIGGER;
                                        break;
                                    case 12U:
                                        mapped_eff = CFW_RGB_EFFECT_SNAKE;
                                        break;
                                    case 13U:
                                        mapped_eff = CFW_RGB_EFFECT_HEATMAP;
                                        break;
                                    case 14U:
                                        mapped_eff = CFW_RGB_EFFECT_NOISE;
                                        break;
                                    case 15U:
                                        mapped_eff = CFW_RGB_EFFECT_SPIRAL;
                                        break;
                                    default:
                                        mapped_eff = CFW_RGB_EFFECT_STATIC;
                                        break;
                                    }
                                    if (!got_effects) {
                                        prof->rgb.effect = mapped_eff;
                                        got_effects = true;
                                    } else {
                                        prof->rgb.overlay_effect = mapped_eff;
                                    }
                                    /* 解析各特效常用參數（色盤、速度、方向、底色亮度） */
                                    size_t pp = lp;
                                    size_t pend = lp + plen;
                                    while (pp < pend) {
                                        uint32_t ptag = 0U;
                                        if (!pb_read_varint(body, pend, &pp, &ptag)) {
                                            break;
                                        }
                                        uint8_t pf = (uint8_t)(ptag >> 3);
                                        uint8_t pw = (uint8_t)(ptag & 0x07U);
                                        uint32_t pv = 0U;
                                        if (pw == 0U && pb_read_varint(body, pend, &pp, &pv)) {
                                            if (ef == 1U) { /* wave: 1=color, 2=speed, 3=dir */
                                                if (pf == 1U) {
                                                    prof->rgb.palette = (uint8_t)(pv & 0x07U);
                                                } else if (pf == 2U) {
                                                    uint32_t sp = (pv + 9U) / 10U;
                                                    prof->rgb.speed =
                                                        (uint8_t)((sp < 1U)
                                                                      ? 1U
                                                                      : ((sp > 20U) ? 20U : sp));
                                                } else if (pf == 3U) {
                                                    prof->rgb.direction = (uint8_t)(pv & 0x03U);
                                                }
                                            } else if (ef ==
                                                       2U) { /* scan: 2=speed, 3=base, 4=dir */
                                                if (pf == 2U) {
                                                    uint32_t sp = (pv + 9U) / 10U;
                                                    prof->rgb.speed =
                                                        (uint8_t)((sp < 1U)
                                                                      ? 1U
                                                                      : ((sp > 20U) ? 20U : sp));
                                                } else if (pf == 3U && pv <= 100U) {
                                                    prof->rgb.base_brightness = (uint8_t)pv;
                                                } else if (pf == 4U) {
                                                    prof->rgb.direction = (uint8_t)(pv & 0x03U);
                                                }
                                            } else if (ef == 3U) { /* breath: 1=speed, 3=sec */
                                                if (pf == 1U) {
                                                    uint32_t sp = (pv + 9U) / 10U;
                                                    prof->rgb.speed =
                                                        (uint8_t)((sp < 1U)
                                                                      ? 1U
                                                                      : ((sp > 20U) ? 20U : sp));
                                                } else if (pf == 3U && pv <= 100U) {
                                                    prof->rgb.base_brightness = (uint8_t)pv;
                                                }
                                            } else if (ef == 4U) { /* cycle: 1=color, 2=speed */
                                                if (pf == 1U) {
                                                    prof->rgb.palette = (uint8_t)(pv & 0x07U);
                                                } else if (pf == 2U) {
                                                    uint32_t sp = (pv + 9U) / 10U;
                                                    prof->rgb.speed =
                                                        (uint8_t)((sp < 1U)
                                                                      ? 1U
                                                                      : ((sp > 20U) ? 20U : sp));
                                                }
                                            } else if (ef == 5U) { /* key_ripple: 2=speed, 4=base */
                                                if (pf == 2U) {
                                                    uint32_t sp = (pv + 9U) / 10U;
                                                    prof->rgb.speed =
                                                        (uint8_t)((sp < 1U)
                                                                      ? 1U
                                                                      : ((sp > 20U) ? 20U : sp));
                                                } else if (pf == 4U && pv <= 100U) {
                                                    prof->rgb.base_brightness = (uint8_t)pv;
                                                }
                                            } else if (
                                                ef ==
                                                6U) { /* key_trail: 1=base, 2=speed, 4=color */
                                                if (pf == 1U && pv <= 100U) {
                                                    prof->rgb.base_brightness = (uint8_t)pv;
                                                } else if (pf == 2U) {
                                                    uint32_t sp = (pv + 9U) / 10U;
                                                    prof->rgb.speed =
                                                        (uint8_t)((sp < 1U)
                                                                      ? 1U
                                                                      : ((sp > 20U) ? 20U : sp));
                                                } else if (pf == 4U && pv != 0xFFFFU) {
                                                    prof->rgb.primary_color =
                                                        cfw_rgb_from_rgb565((uint16_t)pv);
                                                }
                                            } else if (ef == 12U) { /* snake: 2=base, 3=dir */
                                                if (pf == 2U && pv <= 100U) {
                                                    prof->rgb.base_brightness = (uint8_t)pv;
                                                } else if (pf == 3U) {
                                                    prof->rgb.direction = (uint8_t)(pv & 0x03U);
                                                }
                                            } else if (ef ==
                                                       14U) { /* noise: 1=primary, 2=sec, 3=speed */
                                                if (pf == 1U && pv != 0xFFFFU) {
                                                    prof->rgb.primary_color =
                                                        cfw_rgb_from_rgb565((uint16_t)pv);
                                                } else if (pf == 2U && pv != 0xFFFFU) {
                                                    prof->rgb.secondary_color =
                                                        cfw_rgb_from_rgb565((uint16_t)pv);
                                                } else if (pf == 3U) {
                                                    uint32_t sp = (pv + 9U) / 10U;
                                                    prof->rgb.speed =
                                                        (uint8_t)((sp < 1U)
                                                                      ? 1U
                                                                      : ((sp > 20U) ? 20U : sp));
                                                }
                                            } else if (
                                                ef == 15U) { /* spiral: 1=primary, 2=sec, 3=speed */
                                                if (pf == 1U && pv != 0xFFFFU) {
                                                    prof->rgb.primary_color =
                                                        cfw_rgb_from_rgb565((uint16_t)pv);
                                                } else if (pf == 2U && pv != 0xFFFFU) {
                                                    prof->rgb.secondary_color =
                                                        cfw_rgb_from_rgb565((uint16_t)pv);
                                                } else if (pf == 3U) {
                                                    /* sint32 zigzag 解碼取絕對值作為速度 */
                                                    int32_t sv =
                                                        (int32_t)((pv >> 1) ^ (0U - (pv & 1U)));
                                                    uint32_t av =
                                                        (sv >= 0) ? (uint32_t)sv : (uint32_t)(-sv);
                                                    uint32_t sp = (av + 9U) / 10U;
                                                    prof->rgb.speed =
                                                        (uint8_t)((sp < 1U)
                                                                      ? 1U
                                                                      : ((sp > 20U) ? 20U : sp));
                                                }
                                            } else if ((ef == 7U || ef == 8U || ef == 9U ||
                                                        ef == 11U) &&
                                                       pf == 1U && pv <= 100U) {
                                                prof->rgb.base_brightness = (uint8_t)pv;
                                            }
                                        } else if (!pb_skip_field(body, pend, &pp, pw)) {
                                            break;
                                        }
                                    }
                                    lp = pend;
                                    break; /* 套用第一個生效特效層 */
                                } else if (!pb_skip_field(body, lend, &lp, ew)) {
                                    break;
                                }
                            }
                            epos = lend;
                        } else if (!pb_skip_field(body, eend, &epos, (uint8_t)(ltag & 0x07U))) {
                            break;
                        }
                    }
                    pos = eend;
                } else if (!pb_skip_field(body, body_len, &pos, wtype)) {
                    break;
                }
            }
            /* 若 Wootility 關閉所有動態特效（無 effectsV2 layer），立即切回靜態 Per-Key 配色 */
            if (!got_effects) {
                prof->rgb.effect = CFW_RGB_EFFECT_STATIC;
                prof->rgb.use_per_key = true;
                prof->rgb.woot_effects_len = 0U;
            }
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
                bump_profile_save_tracker(ctx, prof);
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x17U: { /* Output 0x17: setGlobalSettings (profiles.GlobalSettings) */
        if (ctx->config != NULL && body_len > 0U) {
            size_t copy_n =
                (body_len <= CFW_GLOBAL_SETTINGS_MAX) ? (size_t)body_len : CFW_GLOBAL_SETTINGS_MAX;
            memcpy(ctx->config->global_settings_pb, body, copy_n);
            ctx->config->global_settings_len = (uint8_t)copy_n;
            /* 解析 field 1: RgbSleepTimeout { 1=dimMins, 2=offMins, 3=turnOff } */
            size_t pos = 0U;
            while (pos < (size_t)body_len) {
                uint32_t tag = 0U;
                if (!pb_read_varint(body, body_len, &pos, &tag)) {
                    break;
                }
                if ((tag >> 3) == 1U && (tag & 0x07U) == 2U) {
                    uint32_t slen = 0U;
                    if (!pb_read_sub_len(body, body_len, &pos, &slen)) {
                        break;
                    }
                    size_t sp = pos;
                    size_t send = pos + slen;
                    while (sp < send) {
                        uint32_t stag = 0U;
                        uint32_t sv = 0U;
                        if (!pb_read_varint(body, send, &sp, &stag)) {
                            break;
                        }
                        if ((stag & 0x07U) == 0U && pb_read_varint(body, send, &sp, &sv)) {
                            uint8_t sf = (uint8_t)(stag >> 3);
                            if (sf == 1U && sv <= 255U) {
                                ctx->config->rgb_dim_mins = (uint8_t)sv;
                            } else if (sf == 2U && sv <= 255U) {
                                ctx->config->rgb_off_mins = (uint8_t)sv;
                            } else if (sf == 3U) {
                                ctx->config->rgb_sleep_turn_off = (sv != 0U) ? 1U : 0U;
                            }
                        } else if (!pb_skip_field(body, send, &sp, (uint8_t)(stag & 0x07U))) {
                            break;
                        }
                    }
                    pos = send;
                } else if ((tag >> 3) == 3U && (tag & 0x07U) == 0U) {
                    /* field 3: debounceFilter (bool) -> 聯動自適應雜訊濾波強度 */
                    uint32_t df = 0U;
                    if (pb_read_varint(body, body_len, &pos, &df)) {
                        ctx->config->debounce_filter = (df != 0U) ? 1U : 0U;
                        ctx->config->adc_filter_shift = (df != 0U) ? 1U : 0U;
                    }
                } else if (!pb_skip_field(body, body_len, &pos, (uint8_t)(tag & 0x07U))) {
                    break;
                }
            }
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x19U: { /* Output 0x19: setRapidTriggerProfile (Legacy 每鍵布林 RT 覆寫相容) */
        if (prof != NULL) {
            uint8_t pidx = prof_slot;
            cfw_keymask_t rt_mask;
            cfw_keymask_clear(&rt_mask);
            size_t pos = 0U;
            while (pos < (size_t)body_len) {
                uint32_t tag = 0U;
                if (!pb_read_varint(body, body_len, &pos, &tag)) {
                    break;
                }
                if ((tag >> 3) == 2U && (tag & 0x07U) == 2U) {
                    uint32_t slen = 0U;
                    if (!pb_read_sub_len(body, body_len, &pos, &slen)) {
                        break;
                    }
                    size_t sp = pos;
                    size_t send = pos + slen;
                    while (sp < send) {
                        uint32_t etag = 0U;
                        uint32_t ev = 0U;
                        if (!pb_read_varint(body, send, &sp, &etag)) {
                            break;
                        }
                        if ((etag >> 3) == 1U && (etag & 0x07U) == 0U &&
                            pb_read_varint(body, send, &sp, &ev)) {
                            uint8_t k = woot_key_index_to_key(ev & 0xFFU);
                            if (k < CFW_MATRIX_KEY_COUNT) {
                                prof->hall[k].rapid_trigger_enable = (((ev >> 8) & 0xFFU) != 0U);
                                cfw_keymask_set(&rt_mask, k);
                            }
                        } else if (!pb_skip_field(body, send, &sp, (uint8_t)(etag & 0x07U))) {
                            break;
                        }
                    }
                    pos = send;
                } else if (!pb_skip_field(body, body_len, &pos, (uint8_t)(tag & 0x07U))) {
                    break;
                }
            }
            ctx->per_key_rt_mask[pidx] = rt_mask;
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
                bump_profile_save_tracker(ctx, prof);
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x1AU: { /* Output 0x1A: setProfileMetadata (profiles.ProfileMetadata 名稱/顏色/圖示) */
        if (prof != NULL && body_len > 0U) {
            size_t copy_n =
                (body_len <= CFW_PROFILE_META_MAX) ? (size_t)body_len : CFW_PROFILE_META_MAX;
            memcpy(prof->meta_pb, body, copy_n);
            prof->meta_len = (uint8_t)copy_n;
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
                bump_profile_save_tracker(ctx, prof);
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x1BU: { /* Output 0x1B: setRgbLayer (Wootility G6: pkt[3]=hdr, pkt[4..255]=6×21 RGB565,
                   * 末尾 pkt[254]=namespace&3, pkt[255]=0xAE 魔數) */
        if (pkt_len >= 4U) {
            uint8_t hdr = pkt[3];
            bool enabled = ((hdr & 0x01U) != 0U);
            uint8_t p_idx = (uint8_t)((hdr >> 1) & 0x0FU);
            uint8_t layer = (uint8_t)((hdr >> 5) & 0x07U);
            uint8_t l_ns = 0U;
            if (pkt_len >= 256U && pkt[255] == 0xAEU) {
                l_ns = (uint8_t)(pkt[254] & 0x03U);
            }
            cfw_user_profile_t *lprof = resolve_profile_slot(ctx, p_idx, l_ns, NULL);
            if (lprof != NULL && layer >= 1U && layer <= 3U) {
                uint8_t lidx = (uint8_t)(layer - 1U);
                lprof->rgb.layer_enabled[lidx] = enabled;
                if (enabled && pkt_len >= (4U + 6U * 21U * 2U)) {
                    const uint8_t *raw565 = &pkt[4];
                    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                        uint8_t r = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + CFW_WOOT_ROW_OFFSET);
                        uint8_t c = CFW_BOARD_WOOTING_COL[k];
                        if (r < 6U && c < 21U) {
                            size_t off = ((size_t)r * 21U + (size_t)c) * 2U;
                            lprof->rgb.layer_colors_565[lidx][k] = read_u16_le(&raw565[off]);
                        }
                    }
                } else {
                    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                        lprof->rgb.layer_colors_565[lidx][k] = 0xFFFFU;
                    }
                }
                ctx->config_dirty = true;
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x27U: { /* Output 0x27: setHs (withLength: pkt[3..4]=len16, pkt[5]=hs_byte,
                   * pkt[6..9]=0x7A45465E 魔數) */
        if (ctx->config != NULL && pkt_len >= 6U) {
            uint16_t hs_len = read_u16_le(&pkt[3]);
            bool magic_ok = (hs_len == 1U) || (hs_len >= 5U && pkt_len >= 10U &&
                                               read_u32_le(&pkt[6]) == 0x7A45465EUL);
            if (magic_ok) {
#if defined(CFW_USB_FORCE_8K) && CFW_USB_FORCE_8K
                (void)pkt[5];
                ctx->config->hs_mode = 1U;
                ctx->config->polling_rate_hz = 8000U;
#else
                uint8_t hs = pkt[5];
                ctx->config->hs_mode = (hs != 0U) ? 1U : 0U;
                ctx->config->polling_rate_hz = (hs != 0U) ? 8000U : 1000U;
#endif
                ctx->config_dirty = true;
                ctx->save_requested = true;
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x28U: { /* Output 0x28: setSensorConfigProfile (全域預設軸體 + 每鍵混軸 SwitchGroup) */
        if (ctx->config != NULL && body_len > 0U && body_len <= CFW_SENSOR_CFG_MAX) {
            /* 嚴禁截斷或半套用；超限整包拒絕以保持 raw PB 與 hall[] 原子一致 */
            memcpy(ctx->config->sensor_cfg_pb, body, body_len);
            ctx->config->sensor_cfg_len = body_len;
            uint32_t base_sw = ctx->config->switch_type;
            uint32_t base_spacer = 0U;
            /* 第一遍：先找 field 2 (base Switch) 並套用至全鍵 */
            size_t pos = 0U;
            while (pos < (size_t)body_len) {
                uint32_t tag = 0U;
                if (!pb_read_varint(body, body_len, &pos, &tag)) {
                    break;
                }
                if ((tag >> 3) == 2U && (tag & 0x07U) == 2U) {
                    uint32_t slen = 0U;
                    if (!pb_read_sub_len(body, body_len, &pos, &slen)) {
                        break;
                    }
                    size_t sp = pos;
                    size_t send = pos + slen;
                    while (sp < send) {
                        uint32_t stag = 0U;
                        uint32_t sv = 0U;
                        if (!pb_read_varint(body, send, &sp, &stag)) {
                            break;
                        }
                        if ((stag & 0x07U) == 0U && pb_read_varint(body, send, &sp, &sv)) {
                            if ((stag >> 3) == 1U) {
                                base_sw = sv;
                            } else if ((stag >> 3) == 3U) {
                                base_spacer = sv;
                            }
                        } else if (!pb_skip_field(body, send, &sp, (uint8_t)(stag & 0x07U))) {
                            break;
                        }
                    }
                    pos = send;
                } else if (!pb_skip_field(body, body_len, &pos, (uint8_t)(tag & 0x07U))) {
                    break;
                }
            }
            ctx->config->switch_type = (uint8_t)(base_sw & 0xFFU);
            uint16_t base_travel = switch_type_to_travel_cmm(base_sw, base_spacer);
            for (uint8_t p = 0U; p < CFW_TOTAL_PROFILES; ++p) {
                cfw_user_profile_t *tp = profile_by_slot(ctx->config, p);
                if (tp == NULL) {
                    continue;
                }
                for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                    tp->hall[k].full_travel_cmm = base_travel;
                    if (tp->hall[k].actuation_cmm > base_travel) {
                        apply_key_actuation(&tp->hall[k], base_travel);
                    }
                }
            }
            /* 第二遍：解析 field 1 (sensors: SensorConfig { repeated SwitchGroup switchGroup = 1 }) */
            pos = 0U;
            while (pos < (size_t)body_len) {
                uint32_t tag = 0U;
                if (!pb_read_varint(body, body_len, &pos, &tag)) {
                    break;
                }
                if ((tag >> 3) == 1U && (tag & 0x07U) == 2U) {
                    uint32_t slen = 0U;
                    if (!pb_read_sub_len(body, body_len, &pos, &slen)) {
                        break;
                    }
                    size_t sc_pos = pos;
                    size_t sc_end = pos + slen;
                    while (sc_pos < sc_end) {
                        uint32_t gtag = 0U;
                        if (!pb_read_varint(body, sc_end, &sc_pos, &gtag)) {
                            break;
                        }
                        if ((gtag >> 3) == 1U && (gtag & 0x07U) == 2U) {
                            uint32_t glen = 0U;
                            if (!pb_read_sub_len(body, sc_end, &sc_pos, &glen)) {
                                break;
                            }
                            size_t gp = sc_pos;
                            size_t gend = sc_pos + glen;
                            uint8_t grp_keys[CFW_MATRIX_KEY_COUNT];
                            uint8_t grp_cnt = 0U;
                            uint32_t grp_sw = base_sw;
                            uint32_t grp_spacer = 0U;
                            while (gp < gend) {
                                uint32_t ftag = 0U;
                                if (!pb_read_varint(body, gend, &gp, &ftag)) {
                                    break;
                                }
                                uint8_t ff = (uint8_t)(ftag >> 3);
                                uint8_t fw = (uint8_t)(ftag & 0x07U);
                                if (ff == 1U && fw == 0U) {
                                    uint32_t ki = 0U;
                                    if (pb_read_varint(body, gend, &gp, &ki)) {
                                        uint8_t k = woot_key_index_to_key(ki);
                                        if (k < CFW_MATRIX_KEY_COUNT &&
                                            grp_cnt < CFW_MATRIX_KEY_COUNT) {
                                            grp_keys[grp_cnt++] = k;
                                        }
                                    }
                                } else if (ff == 1U && fw == 2U) {
                                    uint32_t klen = 0U;
                                    if (!pb_read_sub_len(body, gend, &gp, &klen)) {
                                        break;
                                    }
                                    size_t kend = gp + klen;
                                    while (gp < kend) {
                                        uint32_t ki = 0U;
                                        if (!pb_read_varint(body, kend, &gp, &ki)) {
                                            break;
                                        }
                                        uint8_t k = woot_key_index_to_key(ki);
                                        if (k < CFW_MATRIX_KEY_COUNT &&
                                            grp_cnt < CFW_MATRIX_KEY_COUNT) {
                                            grp_keys[grp_cnt++] = k;
                                        }
                                    }
                                    gp = kend;
                                } else if (ff == 2U && fw == 2U) {
                                    uint32_t swlen = 0U;
                                    if (!pb_read_sub_len(body, gend, &gp, &swlen)) {
                                        break;
                                    }
                                    size_t swp = gp;
                                    size_t swend = gp + swlen;
                                    while (swp < swend) {
                                        uint32_t swt = 0U;
                                        uint32_t swv = 0U;
                                        if (!pb_read_varint(body, swend, &swp, &swt)) {
                                            break;
                                        }
                                        if ((swt & 0x07U) == 0U &&
                                            pb_read_varint(body, swend, &swp, &swv)) {
                                            if ((swt >> 3) == 1U) {
                                                grp_sw = swv;
                                            } else if ((swt >> 3) == 3U) {
                                                grp_spacer = swv;
                                            }
                                        } else if (!pb_skip_field(body, swend, &swp,
                                                                  (uint8_t)(swt & 0x07U))) {
                                            break;
                                        }
                                    }
                                    gp = swend;
                                } else if (!pb_skip_field(body, gend, &gp, fw)) {
                                    break;
                                }
                            }
                            uint16_t grp_travel = switch_type_to_travel_cmm(grp_sw, grp_spacer);
                            for (uint8_t i = 0U; i < grp_cnt; ++i) {
                                uint8_t k = grp_keys[i];
                                for (uint8_t p = 0U; p < CFW_TOTAL_PROFILES; ++p) {
                                    cfw_user_profile_t *tp = profile_by_slot(ctx->config, p);
                                    if (tp == NULL) {
                                        continue;
                                    }
                                    tp->hall[k].full_travel_cmm = grp_travel;
                                    if (tp->hall[k].actuation_cmm > grp_travel) {
                                        apply_key_actuation(&tp->hall[k], grp_travel);
                                    }
                                }
                            }
                            sc_pos = gend;
                        } else if (!pb_skip_field(body, sc_end, &sc_pos, (uint8_t)(gtag & 0x07U))) {
                            break;
                        }
                    }
                    pos = sc_end;
                } else if (!pb_skip_field(body, body_len, &pos, (uint8_t)(tag & 0x07U))) {
                    break;
                }
            }
            /* 軸體或墊片夾緊各鍵觸發點後，同步全域快取確保 cmd=39 與 cmd=49 一致 */
            sync_profile_global_cache(ctx);
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
            }
        }
        return CFW_WOOT_OK;
    }

    case 0x2CU: { /* Output 0x2C: setLinkedAppProfiles (profileExtended: flags[3], appIdx[4],
                   * additional[5..6], len16[7..8], pb[9..]) */
        if (ctx->config != NULL && prof_ns == 1U && prof_idx < ctx->config->linked_profile_count &&
            prof_idx < CFW_MAX_LINKED_PROFILES && pkt_len >= 9U) {
            uint8_t app_idx = pkt[4];
            uint16_t app_len = read_u16_le(&pkt[7]);
            const uint8_t *app_pb = &pkt[9];
            if ((size_t)app_len > (pkt_len - 9U)) {
                app_len = (uint16_t)(pkt_len - 9U);
            }
            if (app_idx < CFW_MAX_LINKED_APPS_PER_PROFILE) {
                cfw_linked_app_list_t *list = &ctx->config->linked_apps[prof_idx];
                if (app_len == 0U) {
                    /* 清零該槽並從尾端往回重算實際有效 count（容許非嚴格尾端刪除不丟失後方項目） */
                    list->lengths[app_idx] = 0U;
                    memset(list->entries[app_idx], 0, sizeof(list->entries[app_idx]));
                    uint8_t new_cnt = 0U;
                    for (uint8_t i = 0U; i < CFW_MAX_LINKED_APPS_PER_PROFILE; ++i) {
                        if (list->lengths[i] > 0U) {
                            new_cnt = (uint8_t)(i + 1U);
                        }
                    }
                    list->count = new_cnt;
                } else if (app_len <= CFW_LINKED_APP_PB_MAX) {
                    /* 僅於未超限時寫入完整有效 Protobuf，絕不截斷 */
                    memcpy(list->entries[app_idx], app_pb, app_len);
                    list->lengths[app_idx] = app_len;
                    if ((uint8_t)(app_idx + 1U) > list->count) {
                        list->count = (uint8_t)(app_idx + 1U);
                    }
                }
                ctx->config_dirty = true;
                ctx->save_requested = true;
                ctx->deferred_event_mask |= CFW_WOOT_EVT_LINKED_APP_CHANGED;
                if (save_bit) {
                    bump_profile_save_tracker(ctx, prof);
                }
            }
        }
        return CFW_WOOT_OK;
    }

    default:
        /* Wootility Output Report 為單向寫入（不送 Input 回應，避免污染後續 Feature 指令佇列） */
        if (save_bit) {
            ctx->save_requested = true;
            ctx->save_tracker++;
        }
        (void)resp;
        (void)resp_cap;
        return CFW_WOOT_OK;
    }
}

size_t cfw_woot_build_analog_report_profile(const cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT],
                                            const cfw_user_profile_t *profile,
                                            uint8_t out_report[CFW_WOOT_ANALOG_REPORT_SIZE]) {
    if (out_report == NULL) {
        return 0U;
    }
    memset(out_report, 0, CFW_WOOT_ANALOG_REPORT_SIZE);
    if (states == NULL) {
        return 0U;
    }

    /* Wooting Analog Interface V2（Usage Page 0xFF53，max=1023）：每筆 4 bytes，最多 16 鍵：
     *   b0: (rowNr << 5) | colNr（60HE+ 實體排 rowNr = 1..5）
     *   b1: 標準 USB HID 鍵碼（namespace = 0）
     *   b2: bit0=actuated | bits2..5=ns(0) | bits6..7=(val10 & 0x03)
     *   b3: (val10 >> 2) & 0xFF */
    size_t pos = 0U;
    for (uint8_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        uint16_t full_cmm = (profile != NULL && profile->hall[i].full_travel_cmm > 0U)
                                ? profile->hall[i].full_travel_cmm
                                : CFW_HALL_FULL_TRAVEL_CMM;
        uint32_t val10 = 0U;
        if (states[i].travel_cmm > 0U) {
            val10 = ((uint32_t)states[i].travel_cmm * 1023U + (uint32_t)(full_cmm >> 1)) /
                    (uint32_t)full_cmm;
        } else if (states[i].analog_u8 > 0U) {
            val10 = ((uint32_t)states[i].analog_u8 * 1023U + 127U) / 255U;
        }
        if (val10 == 0U) {
            continue;
        }
        if (val10 > 1023U) {
            val10 = 1023U;
        }
        if (pos + 4U > CFW_WOOT_ANALOG_REPORT_SIZE) {
            break;
        }
        uint8_t row_nr = (uint8_t)((CFW_BOARD_WOOTING_ROW[i] + CFW_WOOT_ROW_OFFSET) & 0x07U);
        uint8_t col_nr = (uint8_t)(CFW_BOARD_WOOTING_COL[i] & 0x1FU);
        uint8_t kc = (profile != NULL) ? profile->keymap.keys[i].base_keycode
                                       : CFW_BOARD_DEFAULT_KEYCODES[i];
        out_report[pos] = (uint8_t)((row_nr << 5) | col_nr);
        out_report[pos + 1U] = kc;
        out_report[pos + 2U] =
            (uint8_t)((states[i].pressed ? 0x01U : 0x00U) | ((val10 & 0x03U) << 6U));
        out_report[pos + 3U] = (uint8_t)((val10 >> 2) & 0xFFU);
        pos += 4U;
    }
    return pos;
}

size_t cfw_woot_build_analog_report_v2(const cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT],
                                       const cfw_keymap_profile_t *keymap,
                                       uint8_t out_report[CFW_WOOT_ANALOG_REPORT_SIZE]) {
    if (out_report == NULL) {
        return 0U;
    }
    memset(out_report, 0, CFW_WOOT_ANALOG_REPORT_SIZE);
    if (states == NULL) {
        return 0U;
    }
    size_t pos = 0U;
    for (uint8_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        uint32_t val10 = 0U;
        if (states[i].travel_cmm > 0U) {
            val10 = ((uint32_t)states[i].travel_cmm * 1023U + 200U) / 400U;
        } else if (states[i].analog_u8 > 0U) {
            val10 = ((uint32_t)states[i].analog_u8 * 1023U + 127U) / 255U;
        }
        if (val10 == 0U) {
            continue;
        }
        if (val10 > 1023U) {
            val10 = 1023U;
        }
        if (pos + 4U > CFW_WOOT_ANALOG_REPORT_SIZE) {
            break;
        }
        uint8_t row_nr = (uint8_t)((CFW_BOARD_WOOTING_ROW[i] + CFW_WOOT_ROW_OFFSET) & 0x07U);
        uint8_t col_nr = (uint8_t)(CFW_BOARD_WOOTING_COL[i] & 0x1FU);
        uint8_t kc =
            (keymap != NULL) ? keymap->keys[i].base_keycode : CFW_BOARD_DEFAULT_KEYCODES[i];
        out_report[pos] = (uint8_t)((row_nr << 5) | col_nr);
        out_report[pos + 1U] = kc;
        out_report[pos + 2U] =
            (uint8_t)((states[i].pressed ? 0x01U : 0x00U) | ((val10 & 0x03U) << 6U));
        out_report[pos + 3U] = (uint8_t)((val10 >> 2) & 0xFFU);
        pos += 4U;
    }
    return pos;
}

size_t cfw_woot_build_analog_report(const cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT],
                                    uint8_t out_report[CFW_WOOT_ANALOG_REPORT_SIZE]) {
    return cfw_woot_build_analog_report_v2(states, NULL, out_report);
}

static uint8_t combine_axis(uint8_t neg_u8, uint8_t pos_u8, bool snappy) {
    int32_t delta = 0;
    if (snappy && neg_u8 > 0U && pos_u8 > 0U) {
        /* Snappy Joystick：雙向同按時取深度較大側，避免抵消歸中 */
        delta = (pos_u8 >= neg_u8) ? ((int32_t)pos_u8 / 2) : -((int32_t)neg_u8 / 2);
    } else {
        delta = ((int32_t)pos_u8 - (int32_t)neg_u8) / 2;
    }
    int32_t v = 128 + delta;
    if (v < 0) {
        return 0U;
    }
    if (v > 255) {
        return 255U;
    }
    return (uint8_t)v;
}

static void apply_strafe_angle(uint8_t *ax, uint8_t *ay, bool fortnite, uint8_t angle_adj) {
    /* 斜向角度微調（Fortnite Double Movement / Angle Adjustment）：
     * 當同時有前後(dy)與左右(dx)輸入時，依設定增加橫向傾角並縮減前向分量（零浮點） */
    int32_t dx = (int32_t)(*ax) - 128;
    int32_t dy = (int32_t)(*ay) - 128;
    if (dx == 0 || dy == 0) {
        return;
    }
    uint32_t extra_deg = 0U;
    if (fortnite) {
        extra_deg = 25U; /* 標準 45° -> 70° 經典 Fortnite 雙重移動傾角 */
    }
    if (angle_adj > 0U) {
        extra_deg = (angle_adj > 40U) ? 40U : (uint32_t)angle_adj;
    }
    if (extra_deg == 0U) {
        return;
    }
    /* 減少前後軸比例（每 1° 約減 2.1% 縱向分量，保留最大斜向移動速度），零浮點定點計算 */
    int32_t y_scale = 256 - (int32_t)(extra_deg * 5U);
    if (y_scale < 64) {
        y_scale = 64;
    }
    dy = (dy * y_scale) / 256;
    *ay = (uint8_t)(128 + dy);
}

static void apply_circle_clamp(uint8_t *ax, uint8_t *ay) {
    /* 圓形搖桿形狀限幅：對角線滿壓超過半徑 127 時平滑拉回單位圓（零浮點） */
    int32_t dx = (int32_t)(*ax) - 128;
    int32_t dy = (int32_t)(*ay) - 128;
    int32_t r2 = dx * dx + dy * dy;
    if (r2 > (127 * 127)) {
        /* 雙軸對角滿壓最壞 r2 = 32258，以定點 181/256 ≈ 0.707 近似縮放 */
        dx = (dx * 181) / 256;
        dy = (dy * 181) / 256;
        *ax = (uint8_t)(128 + dx);
        *ay = (uint8_t)(128 + dy);
    }
}

static uint8_t max_u8(uint8_t a, uint8_t b) {
    return (a > b) ? a : b;
}

bool cfw_woot_gamepad_has_mapping(const cfw_gamepad_profile_t *gp) {
    if (gp == NULL) {
        return false;
    }
    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        if (gp->map[k] >= 0x78U) {
            return true;
        }
    }
    return false;
}

void cfw_woot_build_gamepad_report_ex(const cfw_gamepad_profile_t *gp,
                                      const cfw_hall_config_t hall_cfg[CFW_MATRIX_KEY_COUNT],
                                      const cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT],
                                      const bool pressed[CFW_MATRIX_KEY_COUNT],
                                      uint8_t out_report[12]) {
    if (out_report == NULL) {
        return;
    }
    memset(out_report, 0, 12U);
    out_report[2] = 0x08U; /* Hat Switch 中立（Null State） */
    out_report[3] = 128U;  /* X 中立 */
    out_report[4] = 128U;  /* Y 中立 */
    out_report[5] = 0U;    /* Z / LeftTrigger 歸零 */
    out_report[6] = 128U;  /* Rx 中立 */
    out_report[7] = 128U;  /* Ry 中立 */
    out_report[8] = 0U;    /* Rz / RightTrigger 歸零 */
    out_report[9] = 0U;    /* Slider / Rudder 歸零 */

    if (gp == NULL || states == NULL) {
        return;
    }

    uint16_t btns = 0U;
    bool hat_u = false;
    bool hat_d = false;
    bool hat_l = false;
    bool hat_r = false;
    uint8_t lx_neg = 0U;
    uint8_t lx_pos = 0U;
    uint8_t ly_neg = 0U;
    uint8_t ly_pos = 0U;
    uint8_t rx_neg = 0U;
    uint8_t rx_pos = 0U;
    uint8_t ry_neg = 0U;
    uint8_t ry_pos = 0U;
    uint8_t z_neg = 0U;
    uint8_t z_pos = 0U;
    uint8_t rz_neg = 0U;
    uint8_t rz_pos = 0U;
    uint8_t lt_val = 0U;
    uint8_t rt_val = 0U;
    uint8_t slider_val = 0U;
    bool has_z_bidir = false;
    bool has_rz_bidir = false;

    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        uint8_t code = gp->map[k];
        if (code < 0x78U) {
            continue;
        }
        bool is_pressed = (pressed != NULL && pressed[k]);
        if (states[k].travel_cmm == 0U && !is_pressed && gp->main_curve.points[0].y_u8 == 0U) {
            continue;
        }
        uint16_t full_cmm = (hall_cfg != NULL && hall_cfg[k].full_travel_cmm > 0U)
                                ? hall_cfg[k].full_travel_cmm
                                : CFW_HALL_FULL_TRAVEL_CMM;
        uint16_t scaled_travel =
            (full_cmm == 400U)
                ? states[k].travel_cmm
                : (uint16_t)(((uint32_t)states[k].travel_cmm * 400U + (uint32_t)(full_cmm >> 1)) /
                             (uint32_t)full_cmm);
        if (scaled_travel > 400U) {
            scaled_travel = 400U;
        }
        uint8_t val = cfw_hall_eval_curve(&gp->main_curve, scaled_travel, 400U);
        bool dig = is_pressed || (val >= 128U);
        uint8_t off = (uint8_t)(code - 0x78U);

        if (off <= 12U) { /* 0x78..0x84: Buttons 1..13 (A/B/X/Y/Start/Select/DPad/LB/RB/Home) */
            if (dig) {
                btns |= (uint16_t)(1U << off);
            }
        } else if (off == 21U) { /* LS_Press -> Button 14 */
            if (dig) {
                btns |= (uint16_t)(1U << 13);
            }
        } else if (off == 22U) { /* RS_Press -> Button 15 */
            if (dig) {
                btns |= (uint16_t)(1U << 14);
            }
        } else if (off == 13U) { /* LS_Up / Y1 */
            ly_neg = max_u8(ly_neg, val);
        } else if (off == 14U) { /* LS_Down / Y2 */
            ly_pos = max_u8(ly_pos, val);
        } else if (off == 15U) { /* LS_Left / X1 */
            lx_neg = max_u8(lx_neg, val);
        } else if (off == 16U) { /* LS_Right / X2 */
            lx_pos = max_u8(lx_pos, val);
        } else if (off == 17U) { /* RS_Up / RY1 */
            ry_neg = max_u8(ry_neg, val);
        } else if (off == 18U) { /* RS_Down / RY2 */
            ry_pos = max_u8(ry_pos, val);
        } else if (off == 19U) { /* RS_Left / RX1 */
            rx_neg = max_u8(rx_neg, val);
        } else if (off == 20U) { /* RS_Right / RX2 */
            rx_pos = max_u8(rx_pos, val);
        } else if (off == 23U || off == 25U) { /* LT / Throttle / Accelerator */
            lt_val = max_u8(lt_val, val);
        } else if (off == 24U || off == 27U) { /* RT / Elevator / Trigger */
            rt_val = max_u8(rt_val, val);
        } else if (off == 26U) { /* Rudder -> Slider 軸 */
            slider_val = max_u8(slider_val, val);
        } else if (off == 28U) { /* Z1 (Z 軸負向) */
            z_neg = max_u8(z_neg, val);
            has_z_bidir = true;
        } else if (off == 29U) { /* Z2 (Z 軸正向) */
            z_pos = max_u8(z_pos, val);
            has_z_bidir = true;
        } else if (off == 30U) { /* RZ1 (Rz 軸負向) */
            rz_neg = max_u8(rz_neg, val);
            has_rz_bidir = true;
        } else if (off == 31U) { /* RZ2 (Rz 軸正向) */
            rz_pos = max_u8(rz_pos, val);
            has_rz_bidir = true;
        } else if (off == 32U && dig) { /* HatUp */
            hat_u = true;
        } else if (off == 33U && dig) { /* HatDown */
            hat_d = true;
        } else if (off == 34U && dig) { /* HatLeft */
            hat_l = true;
        } else if (off == 35U && dig) { /* HatRight */
            hat_r = true;
        }
    }

    uint8_t hat = 0x08U;
    if (hat_u && hat_r) {
        hat = 1U;
    } else if (hat_d && hat_r) {
        hat = 3U;
    } else if (hat_d && hat_l) {
        hat = 5U;
    } else if (hat_u && hat_l) {
        hat = 7U;
    } else if (hat_u) {
        hat = 0U;
    } else if (hat_r) {
        hat = 2U;
    } else if (hat_d) {
        hat = 4U;
    } else if (hat_l) {
        hat = 6U;
    }

    uint8_t lx = combine_axis(lx_neg, lx_pos, gp->snappy_joystick);
    uint8_t ly = combine_axis(ly_neg, ly_pos, gp->snappy_joystick);
    uint8_t rx = combine_axis(rx_neg, rx_pos, gp->snappy_joystick);
    uint8_t ry = combine_axis(ry_neg, ry_pos, gp->snappy_joystick);
    apply_strafe_angle(&lx, &ly, gp->fortnite_strafe_angle, gp->angle_adjustment);
    if (gp->joystick_shape == 0U) {
        apply_circle_clamp(&lx, &ly);
        apply_circle_clamp(&rx, &ry);
    }

    out_report[0] = (uint8_t)(btns & 0xFFU);
    out_report[1] = (uint8_t)((btns >> 8) & 0xFFU);
    out_report[2] = hat;
    out_report[3] = lx;
    out_report[4] = ly;
    out_report[5] = has_z_bidir ? combine_axis(z_neg, z_pos, gp->snappy_joystick) : lt_val;
    out_report[6] = rx;
    out_report[7] = ry;
    out_report[8] = has_rz_bidir ? combine_axis(rz_neg, rz_pos, gp->snappy_joystick) : rt_val;
    out_report[9] = slider_val;
}

void cfw_woot_build_gamepad_report(const cfw_gamepad_profile_t *gp,
                                   const cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT],
                                   const bool pressed[CFW_MATRIX_KEY_COUNT],
                                   uint8_t out_report[12]) {
    cfw_woot_build_gamepad_report_ex(gp, NULL, states, pressed, out_report);
}
