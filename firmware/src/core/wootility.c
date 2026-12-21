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

static bool pb_skip_field(const uint8_t *src, size_t len, size_t *pos, uint8_t wire_type) {
    uint32_t v = 0U;
    if (wire_type == 0U) {
        return pb_read_varint(src, len, pos, &v);
    }
    if (wire_type == 1U) {
        if (*pos + 8U > len) {
            return false;
        }
        *pos += 8U;
        return true;
    }
    if (wire_type == 2U) {
        if (!pb_read_varint(src, len, pos, &v) || (*pos + (size_t)v) > len) {
            return false;
        }
        *pos += (size_t)v;
        return true;
    }
    if (wire_type == 5U) {
        if (*pos + 4U > len) {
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
 *   Menu 0x65 -> 0x77，Fn1 -> 0xE7） */
static uint8_t hid_to_woot_key(uint8_t hid, bool fn_if_zero) {
    if (hid == 0x00U) {
        return fn_if_zero ? 0xE7U : 0x00U;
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
    if (wb == 0x00U || wb == 0xE7U) {
        return 0x00U;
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
    return 0x00U;
}

/* 將 6×14 矩陣（平展 84 bytes）編碼為 Wootility profiles.KeyMapping / profiles.MatrixBytes（結構相同：
 * repeated Row rows = 1; message Row { bytes values = 1; }），共 6 * 18 = 108 bytes */
static size_t pb_encode_matrix_6x14(uint8_t *dst, size_t cap, const uint8_t *mat) {
    size_t pos = 0U;
    for (uint8_t r = 0U; r < 6U; ++r) {
        uint8_t row_msg[16];
        size_t rpos = pb_write_bytes_field(row_msg, 0U, sizeof(row_msg), 1U, &mat[r * 14U], 14U);
        pos = pb_write_bytes_field(dst, pos, cap, 1U, row_msg, rpos);
    }
    return pos;
}

static uint16_t rgb_to_rgb565(cfw_rgb_color_t c) {
    return (uint16_t)((((uint16_t)(c.r >> 3)) << 11) | (((uint16_t)(c.g >> 2)) << 5) |
                      ((uint16_t)(c.b >> 3)));
}

/* 將指定 3 列（start_row..start_row+2）各 14 欄之 RGB565 編碼為 profiles.PartialColors
 * （repeated ColorRow rows = 1; message ColorRow { repeated uint32 values = 1 [packed=true]; }） */
static size_t pb_encode_rgb_half(uint8_t *dst, size_t cap, const cfw_user_profile_t *prof,
                                 uint8_t start_row) {
    uint16_t mat[6][14];
    memset(mat, 0, sizeof(mat));
    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        uint8_t r = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + 1U);
        uint8_t c = CFW_BOARD_WOOTING_COL[k];
        if (r < 6U && c < 14U) {
            cfw_rgb_color_t col = {0U, 200U, 255U};
            if (prof != NULL) {
                col = prof->rgb.use_per_key ? prof->rgb.per_key_colors[k] : prof->rgb.primary_color;
            }
            mat[r][c] = rgb_to_rgb565(col);
        }
    }

    size_t pos = 0U;
    for (uint8_t r = start_row; r < (uint8_t)(start_row + 3U) && r < 6U; ++r) {
        uint8_t packed[48];
        size_t ppos = 0U;
        for (uint8_t c = 0U; c < 14U; ++c) {
            ppos = pb_write_varint(packed, ppos, sizeof(packed), (uint32_t)mat[r][c]);
        }
        uint8_t row_msg[56];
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
    uint16_t mat[3][14];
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
            if (!pb_read_varint(pb, pb_len, &pos, &row_len) || pos + row_len > pb_len) {
                break;
            }
            size_t rpos = pos;
            size_t rend = pos + row_len;
            uint8_t c = 0U;
            while (rpos < rend && c < 14U) {
                uint32_t rtag = 0U;
                if (!pb_read_varint(pb, rend, &rpos, &rtag)) {
                    break;
                }
                uint8_t rf = (uint8_t)(rtag >> 3);
                uint8_t rw = (uint8_t)(rtag & 0x07U);
                if (rf == 1U && rw == 2U) {
                    uint32_t plen = 0U;
                    if (!pb_read_varint(pb, rend, &rpos, &plen) || rpos + plen > rend) {
                        break;
                    }
                    size_t pend = rpos + plen;
                    while (rpos < pend && c < 14U) {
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
        uint8_t kr = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + 1U);
        uint8_t kc = CFW_BOARD_WOOTING_COL[k];
        if (kr >= start_row && kr < (uint8_t)(start_row + 3U) && kc < 14U) {
            prof->rgb.per_key_colors[k] = cfw_rgb_from_rgb565(mat[kr - start_row][kc]);
        }
    }
    prof->rgb.use_per_key = true;
}

static cfw_user_profile_t *select_user_profile(cfw_woot_ctx_t *ctx, uint8_t prof_idx) {
    if (ctx == NULL || ctx->config == NULL) {
        return NULL;
    }
    if (prof_idx == 0xFFU) {
        prof_idx = ctx->config->active_profile;
    }
    if (prof_idx >= CFW_MAX_PROFILES) {
        prof_idx = 0U;
    }
    return &ctx->config->profiles[prof_idx];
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
    if (ctx == NULL || ctx->config == NULL) {
        return NULL;
    }
    uint8_t p = ctx->config->active_profile;
    if (p >= CFW_MAX_PROFILES) {
        p = 0U;
    }
    return &ctx->config->profiles[p];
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
}

void cfw_woot_set_mcu_uid(cfw_woot_ctx_t *ctx, const uint8_t uid[12]) {
    if (ctx == NULL || uid == NULL) {
        return;
    }
    memcpy(ctx->mcu_uid, uid, 12U);
}

void cfw_woot_record_scan_us(cfw_woot_ctx_t *ctx, uint32_t scan_us) {
    if (ctx == NULL) {
        return;
    }
    ctx->perf.last_scan_us = scan_us;
    if (scan_us > ctx->perf.peak_scan_us) {
        ctx->perf.peak_scan_us = scan_us;
    }
    if (ctx->perf.scan_frames == 0UL) {
        ctx->perf.avg_scan_us = scan_us;
    } else {
        /* 零除法指數平滑平均（alpha = 1/8） */
        int32_t diff = (int32_t)scan_us - (int32_t)ctx->perf.avg_scan_us;
        int32_t step = (diff >= 0) ? (diff >> 3) : -((-diff) >> 3);
        ctx->perf.avg_scan_us = (uint32_t)((int32_t)ctx->perf.avg_scan_us + step);
    }
    ctx->perf.scan_frames++;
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
        /* 回報相容 Wooting 60HE v2 ARM 現行版本 v2.13.0（解鎖完整 RT/AKC 功能集） */
        const uint8_t ver[3] = {2U, 13U, 0U};
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, ver, sizeof(ver), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SAVE_RGB_PROFILE:
    case CFW_WOOT_CMD_SAVE_AKC_PROFILE:
    case CFW_WOOT_CMD_SAVE_KB_PROFILE: {
        ctx->save_requested = true;
        ctx->save_tracker++;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_RESET_SETTINGS: {
        if (ctx->config != NULL) {
            cfw_config_load_defaults(ctx->config);
            ctx->config_dirty = true;
            ctx->save_requested = true;
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_RAW_SCANNING:
    case CFW_WOOT_CMD_DELETE_PROFILE:
    case CFW_WOOT_CMD_CREATE_PROFILE:
    case CFW_WOOT_CMD_EVENT_SUBSCRIPTION: {
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_CURRENT_PROFILE: {
        uint8_t prof = (ctx->config != NULL) ? ctx->config->active_profile : 0U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &prof, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_ANALOG_VALUES: {
        /* 60HE+ 矩陣為 6 rows × 14 cols（row 0 空列，row 1..5 為實體 5 排） */
        uint8_t mat[6][14];
        memset(mat, 0, sizeof(mat));
        if (ctx->diag_hall != NULL) {
            for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                uint8_t r = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + 1U);
                uint8_t c = CFW_BOARD_WOOTING_COL[k];
                if (r < 6U && c < 14U) {
                    mat[r][c] = ctx->diag_hall[k].analog_u8;
                }
            }
        }
        uint8_t pb[128];
        size_t pos = pb_encode_matrix_6x14(pb, sizeof(pb), &mat[0][0]);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_KEYMAP_LAYER: {
        /* a0=profileIdx, a1=layer(0..3)；超過 4 層回空 payload 讓 getKeymapLayers 正常終止 */
        if (a1 >= 4U) {
            return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
        }
        cfw_user_profile_t *prof = select_user_profile(ctx, a0);
        uint8_t mat[6][14];
        memset(mat, 0, sizeof(mat));
        if (prof != NULL) {
            for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                uint8_t r = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + 1U);
                uint8_t c = CFW_BOARD_WOOTING_COL[k];
                if (r < 6U && c < 14U) {
                    uint8_t kc = 0U;
                    if (a1 == 0U) {
                        kc = hid_to_woot_key(prof->keymap.keys[k].base_keycode, true);
                    } else if (a1 == 1U) {
                        kc = hid_to_woot_key(prof->keymap.keys[k].fn_keycode, false);
                    } else if (a1 == 2U) {
                        kc = hid_to_woot_key(prof->keymap.keys[k].fn2_keycode, false);
                    } else {
                        kc = hid_to_woot_key(prof->keymap.keys[k].fn3_keycode, false);
                    }
                    mat[r][c] = kc;
                }
            }
        }
        uint8_t pb[128];
        size_t pos = pb_encode_matrix_6x14(pb, sizeof(pb), &mat[0][0]);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_KEYBOARD_COLORS: {
        /* 6 rows × 14 cols = 84 組 uint16 RGB565 LE = 168 bytes（由 Report ID 3 送出） */
        uint8_t colors[6U * 14U * 2U];
        memset(colors, 0, sizeof(colors));
        if (ctx->rgb_state != NULL) {
            for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                uint8_t r = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + 1U);
                uint8_t c = CFW_BOARD_WOOTING_COL[k];
                if (r < 6U && c < 14U) {
                    size_t idx = ((size_t)r * 14U + (size_t)c) * 2U;
                    write_u16_le(&colors[idx], rgb_to_rgb565(ctx->rgb_state->frame_keys[k]));
                }
            }
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, colors, sizeof(colors), resp, resp_cap,
                            resp_len);
    }

    case CFW_WOOT_CMD_ACTIVATE_PROFILE_WOOT: {
        if (ctx->config != NULL && a0 < CFW_MAX_PROFILES) {
            ctx->config->active_profile = a0;
            ctx->config_dirty = true;
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SOFT_RESET:
    case CFW_WOOT_CMD_RELOAD_PROFILE: {
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_RGB_COLORS_P1:
    case CFW_WOOT_CMD_GET_RGB_COLORS_P2: {
        /* profiles.PartialColors：P1 回傳 rows 0..2，P2 回傳 rows 3..5（各 3×14 RGB565） */
        cfw_user_profile_t *prof = select_user_profile(ctx, a0);
        uint8_t start_row = (cmd == CFW_WOOT_CMD_GET_RGB_COLORS_P1) ? 0U : 3U;
        uint8_t pb[200];
        size_t pos = pb_encode_rgb_half(pb, sizeof(pb), prof, start_row);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_KB_PROFILE_BASE: {
        /* profiles.KeyboardProfile { KBase base = 1; }
         * KBase: 1=actuation, 2=digital(1), 3=rt_en, 4=rt_sens, 5=tachyon_en,
         *        6=tick(1), 7=strict(0), 8=rt_rel, 9=tachyon_mode */
        cfw_user_profile_t *prof = select_user_profile(ctx, a0);
        uint16_t act_cmm = (prof != NULL) ? prof->hall[0].actuation_cmm : 200U;
        uint16_t rtp_cmm = (prof != NULL) ? prof->hall[0].rt_press_cmm : 30U;
        uint16_t rtl_cmm = (prof != NULL) ? prof->hall[0].rt_release_cmm : 30U;
        uint32_t rt_en = (prof != NULL && prof->hall[0].rapid_trigger_enable) ? 1U : 0U;
        uint32_t tach = (ctx->config != NULL && ctx->config->tachyon_mode != 0U) ? 1U : 0U;
        uint8_t kbase[48];
        size_t kpos = 0U;
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 1U, cmm_to_woot_raw(act_cmm));
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 2U, 1U);
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 3U, rt_en);
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 4U, cmm_to_woot_raw(rtp_cmm));
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 5U, tach);
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 6U, 1U);
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 7U, 0U);
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 8U, cmm_to_woot_raw(rtl_cmm));
        kpos = pb_write_u32_field(kbase, kpos, sizeof(kbase), 9U, tach);
        uint8_t pb[56];
        size_t pos = pb_write_bytes_field(pb, 0U, sizeof(pb), 1U, kbase, kpos);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_GAMEPAD_MAPPING:
    case CFW_WOOT_CMD_GET_GAMEPAD_PROFILE:
    case CFW_WOOT_CMD_GET_PER_KEY_ACTUATION:
    case CFW_WOOT_CMD_GET_LEGACY_RT_PROFILE:
    case CFW_WOOT_CMD_GET_RGB_LAYER:
    case CFW_WOOT_CMD_GET_RGB_BINS:
    case CFW_WOOT_CMD_GET_FULL_RT_PROFILE:
    case CFW_WOOT_CMD_GET_LEDBAR_PROFILE:
    case CFW_WOOT_CMD_GET_GLOBAL_LEDBAR:
    case CFW_WOOT_CMD_GET_LEDBAR_COLORS:
    case CFW_WOOT_CMD_GET_LEDBAR_META:
    case CFW_WOOT_CMD_GET_GLOBAL_LEDBAR_META:
    case CFW_WOOT_CMD_GET_HEARTBEAT_STATUS:
    case CFW_WOOT_CMD_INIT_STATUS_79:
    case CFW_WOOT_CMD_GET_LINKED_PROFILE_ID:
    case CFW_WOOT_CMD_GET_LINKED_APP_PROFILES: {
        /* 合法空回傳（Protobuf3 預設或無客製化項目 / 無連結設定檔） */
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_SENSOR_CONFIG_PROFILE: {
        /* profiles.SensorConfigProfile:
         *   field 2 (base = profiles.Switch { oneof generic(1) = 0 (WootingLekkerV1V2) })
         *   field 3 (switchPropertiesVersion = 1) */
        const uint8_t sc_pb[6] = {0x12U, 0x02U, 0x08U, 0x00U, 0x18U, 0x01U};
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, sc_pb, sizeof(sc_pb), resp, resp_cap,
                            resp_len);
    }

    case CFW_WOOT_CMD_GET_SUPPORTED_SWITCHES: {
        /* profiles.SupportedSwitches:
         *   field 1 (repeated SwitchProperties):
         *     - WootingLekkerV1V2 (type=0, stepsPerMM=20, min=2[0.1mm], max=80[4.0mm], sort=0)
         *     - GateronJade       (type=2, stepsPerMM=20, min=2[0.1mm], max=66[3.3mm], sort=1)
         *     - GeonRawHE         (type=3, stepsPerMM=20, min=2[0.1mm], max=68[3.4mm], sort=2)
         *   field 2 (totalItems = 3) */
        static const uint8_t sw_table[3][5] = {
            {0U, 20U, 2U, 80U, 0U},
            {2U, 20U, 2U, 66U, 1U},
            {3U, 20U, 2U, 68U, 2U},
        };
        uint8_t pb[48];
        size_t pos = 0U;
        for (uint32_t i = 0U; i < 3U; ++i) {
            uint8_t item[12];
            size_t ipos = 0U;
            ipos = pb_write_u32_field(item, ipos, sizeof(item), 1U, sw_table[i][0]);
            ipos = pb_write_u32_field(item, ipos, sizeof(item), 2U, sw_table[i][1]);
            ipos = pb_write_u32_field(item, ipos, sizeof(item), 3U, sw_table[i][2]);
            ipos = pb_write_u32_field(item, ipos, sizeof(item), 4U, sw_table[i][3]);
            ipos = pb_write_u32_field(item, ipos, sizeof(item), 5U, sw_table[i][4]);
            pos = pb_write_bytes_field(pb, pos, sizeof(pb), 1U, item, ipos);
        }
        pos = pb_write_u32_field(pb, pos, sizeof(pb), 2U, 3U);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_FLASH_CONNECTED: {
        const uint8_t connected = 1U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &connected, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_PROFILE_COUNT: {
        /* a0=namespace：Default(0) 回 4 組 Profile；Linked(1) 回 0 組 */
        uint8_t cnt = (a0 == 0U) ? CFW_MAX_PROFILES : 0U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &cnt, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_LINKED_APP_COUNT: {
        const uint8_t zero = 0U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &zero, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_HS: {
        /* 1 byte High-Speed / Handshake 狀態 */
        const uint8_t hs = 0x01U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &hs, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_RGB_PROFILE_CORE: {
        /* RgbProfileCore: field 1 = Base { 1=brightness, 2..5=0xFFFF }, field 4 = RgbEffects {} */
        cfw_user_profile_t *prof = select_user_profile(ctx, a0);
        uint32_t bright = (prof != NULL) ? (uint32_t)prof->rgb.brightness : 180U;
        uint8_t base_pb[24];
        size_t bpos = 0U;
        bpos = pb_write_u32_field(base_pb, bpos, sizeof(base_pb), 1U, bright);
        bpos = pb_write_u32_field(base_pb, bpos, sizeof(base_pb), 2U, 0xFFFFU);
        bpos = pb_write_u32_field(base_pb, bpos, sizeof(base_pb), 3U, 0xFFFFU);
        bpos = pb_write_u32_field(base_pb, bpos, sizeof(base_pb), 4U, 0xFFFFU);
        bpos = pb_write_u32_field(base_pb, bpos, sizeof(base_pb), 5U, 0xFFFFU);
        uint8_t pb[40];
        size_t pos = 0U;
        pos = pb_write_bytes_field(pb, pos, sizeof(pb), 1U, base_pb, bpos);
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_GLOBAL_SETTINGS: {
        /* GlobalSettings: field 1 = RgbSleepTimeout { dim=5, off=10 }, field 2 = invertNumLock(0) */
        const uint8_t gs[8] = {0x0AU, 0x04U, 0x08U, 0x05U, 0x10U, 0x0AU, 0x10U, 0x00U};
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, gs, sizeof(gs), resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_AKC_PROFILE: {
        /* PartialAKCProfile: startPoint=0, totalItems=0 */
        const uint8_t empty_akc[4] = {0x10U, 0x00U, 0x18U, 0x00U};
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, empty_akc, sizeof(empty_akc), resp,
                            resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_PROFILE_METADATA: {
        /* ProfileMetadata: field 1 = name ("Profile 1".."Profile 4") */
        uint8_t idx = (a0 < CFW_MAX_PROFILES) ? a0 : 0U;
        uint8_t name[9] = {'P', 'r', 'o', 'f', 'i', 'l', 'e', ' ', (uint8_t)('1' + idx)};
        uint8_t pb[16];
        size_t pos = pb_write_bytes_field(pb, 0U, sizeof(pb), 1U, name, sizeof(name));
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, pb, pos, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_SAVE_TRACKER: {
        uint8_t tracker[4];
        write_u32_le(tracker, (ctx->save_tracker == 0UL) ? 1UL : ctx->save_tracker);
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
        ctx->config_dirty = true;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &a0, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SAVE_CONFIG: {
        ctx->save_requested = true;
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
        cfw_user_profile_t *prof = active_user_profile(ctx);
        if (prof == NULL || a0 >= CFW_MATRIX_KEY_COUNT) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        cfw_hall_config_t *h = &prof->hall[a0];
        uint16_t act = (uint16_t)((uint16_t)a2 | ((uint16_t)a3 << 8));
        if (act >= 10U && act <= h->full_travel_cmm) {
            h->actuation_cmm = act;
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
        ctx->config_dirty = true;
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
        ctx->config_dirty = true;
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
        ctx->config_dirty = true;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_SOCD_PAIR: {
        cfw_user_profile_t *prof = active_user_profile(ctx);
        if (prof == NULL || a0 >= CFW_MAX_SOCD_PAIRS || a1 >= CFW_MATRIX_KEY_COUNT ||
            a2 >= CFW_MATRIX_KEY_COUNT || a3 > (uint8_t)CFW_SOCD_PRIORITY_B) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        prof->keymap.socd_pairs[a0].key_a = a1;
        prof->keymap.socd_pairs[a0].key_b = a2;
        prof->keymap.socd_pairs[a0].mode = (cfw_socd_mode_t)a3;
        if (a0 >= prof->keymap.socd_pair_count) {
            prof->keymap.socd_pair_count = (uint8_t)(a0 + 1U);
        }
        ctx->config_dirty = true;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &a0, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_GET_TACHYON: {
        uint8_t en = (ctx->config != NULL && ctx->config->tachyon_mode != 0U) ? 1U : 0U;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &en, 1U, resp, resp_cap, resp_len);
    }

    case CFW_WOOT_CMD_SET_TACHYON: {
        if (ctx->config == NULL) {
            return encode_reply(cmd, CFW_WOOT_WIRE_ERROR, NULL, 0U, resp, resp_cap, resp_len);
        }
        ctx->config->tachyon_mode = (a0 != 0U) ? 1U : 0U;
        ctx->config_dirty = true;
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, &ctx->config->tachyon_mode, 1U, resp,
                            resp_cap, resp_len);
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
        if (a2 <= 3U) {
            ctx->config->adc_filter_shift = a2;
        }
        ctx->config_dirty = true;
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
        if (a0 >= prof->keymap.rappy_pair_count) {
            prof->keymap.rappy_pair_count = (uint8_t)(a0 + 1U);
        }
        ctx->config_dirty = true;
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
        }
        ctx->config_dirty = true;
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
        out[22] = (ctx->config != NULL) ? ctx->config->tachyon_mode : 0U;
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
    uint8_t flags = pkt[3];
    uint16_t body_len = read_u16_le(&pkt[4]);
    const uint8_t *body = &pkt[6];
    if ((size_t)body_len > (pkt_len - 6U)) {
        body_len = (uint16_t)(pkt_len - 6U);
    }

    bool save_bit = ((flags & 0x01U) != 0U);
    uint8_t prof_idx = (uint8_t)((flags >> 1) & 0x03U);
    cfw_user_profile_t *prof = select_user_profile(ctx, prof_idx);

    if (ctx->cmd_log_count < CFW_WOOT_CMD_LOG_CAP) {
        ctx->cmd_log[ctx->cmd_log_count++] =
            (cfw_woot_cmd_log_entry_t){(uint8_t)(out_cmd | 0x80U), flags, (uint8_t)body_len, 0x88U};
    }

    switch (out_cmd) {
    case 0x07U: { /* Output 0x07: saveDeviceConfig (raw 7 bytes: pkt[3..9]) */
        if (ctx->config != NULL && pkt_len >= 10U) {
            const uint8_t *cfg_bytes = &pkt[3];
            ctx->config->usb_nkro_enable = ((cfg_bytes[0] & (1U << 4)) == 0U) ? 1U : 0U;
            uint8_t usb_mode = (uint8_t)((cfg_bytes[6] >> 1) & 0x03U);
            ctx->config->gamepad_mode = (usb_mode == 2U) ? 0U : (uint8_t)(usb_mode + 1U);
            uint8_t gp_poll = (uint8_t)((cfg_bytes[6] >> 3) & 0x03U);
            ctx->config->polling_rate_hz = (gp_poll >= 2U) ? 8000U : 1000U;
            ctx->config_dirty = true;
            ctx->save_requested = true;
        }
        return encode_reply(out_cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case 0x0EU:
    case 0x0FU: { /* Output 0x0E/0x0F: saveRgbColors P1(rows 0..2) / P2(rows 3..5) */
        if (prof != NULL && body_len > 0U) {
            uint8_t start_row = (out_cmd == 0x0EU) ? 0U : 3U;
            pb_decode_rgb_half(prof, start_row, body, body_len);
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
                ctx->save_tracker++;
            }
        }
        return encode_reply(out_cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case 0x11U: { /* Output 0x11: profiles.KeyboardProfile { KBase base = 1; } 寫入 */
        if (prof != NULL) {
            const uint8_t *kbuf = body;
            size_t klen = (size_t)body_len;
            /* 若外層為 KeyboardProfile (tag 0x0A = field 1 length-delimited)，自動解包進入 KBase */
            if (klen >= 2U && kbuf[0] == 0x0AU) {
                size_t outer_pos = 1U;
                uint32_t sub_len = 0U;
                if (pb_read_varint(kbuf, klen, &outer_pos, &sub_len) &&
                    outer_pos + sub_len <= klen) {
                    kbuf = &kbuf[outer_pos];
                    klen = (size_t)sub_len;
                }
            }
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
                        uint16_t cmm = woot_raw_to_cmm(val);
                        for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                            prof->hall[k].actuation_cmm = cmm;
                        }
                    } else if (fnum == 3U) {
                        for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                            prof->hall[k].rapid_trigger_enable = (val != 0U);
                        }
                    } else if (fnum == 4U) {
                        uint16_t cmm = woot_raw_to_cmm(val);
                        for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                            prof->hall[k].rt_press_cmm = cmm;
                            prof->hall[k].rt_release_cmm = cmm;
                        }
                    } else if (fnum == 5U || fnum == 9U) {
                        if (ctx->config != NULL) {
                            ctx->config->tachyon_mode = (val != 0U) ? 1U : 0U;
                        }
                    } else if (fnum == 8U) {
                        uint16_t cmm = woot_raw_to_cmm(val);
                        for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                            prof->hall[k].rt_release_cmm = cmm;
                        }
                    }
                } else if (!pb_skip_field(kbuf, klen, &pos, wtype)) {
                    break;
                }
            }
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
                ctx->save_tracker++;
            }
        }
        return encode_reply(out_cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case 0x14U: { /* Output 0x14: saveKeymapLayer (profileExtended: flags, param1=layer, add, len16, pb) */
        if (prof != NULL && pkt_len >= 8U) {
            uint8_t layer = pkt[4];
            uint16_t km_len = read_u16_le(&pkt[6]);
            const uint8_t *km_pb = &pkt[8];
            if ((size_t)km_len > (pkt_len - 8U)) {
                km_len = (uint16_t)(pkt_len - 8U);
            }
            if (layer < 4U && km_len > 0U) {
                uint8_t mat[6][14];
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
                        if (!pb_read_varint(km_pb, km_len, &pos, &row_len) ||
                            pos + row_len > km_len) {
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
                                if (!pb_read_varint(km_pb, rend, &rpos, &vlen) ||
                                    rpos + vlen > rend) {
                                    break;
                                }
                                size_t copy_n = (vlen < 14U) ? (size_t)vlen : 14U;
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
                for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                    uint8_t r = (uint8_t)(CFW_BOARD_WOOTING_ROW[k] + 1U);
                    uint8_t c = CFW_BOARD_WOOTING_COL[k];
                    if (r < 6U && c < 14U) {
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
            if (save_bit) {
                ctx->save_requested = true;
                ctx->save_tracker++;
            }
        }
        return encode_reply(out_cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    case 0x16U: { /* Output 0x16: RgbProfileCore 寫入 */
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
                    uint32_t sub_len = 0U;
                    if (!pb_read_varint(body, body_len, &pos, &sub_len) ||
                        pos + sub_len > body_len) {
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
                            if ((stag >> 3) == 1U && sval <= 255U) {
                                prof->rgb.brightness = (uint8_t)sval;
                            }
                        } else if (!pb_skip_field(body, send, &spos, (uint8_t)(stag & 0x07U))) {
                            break;
                        }
                    }
                    pos = send;
                } else if (!pb_skip_field(body, body_len, &pos, wtype)) {
                    break;
                }
            }
            ctx->config_dirty = true;
            if (save_bit) {
                ctx->save_requested = true;
            }
        }
        return encode_reply(out_cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }

    default:
        /* 其餘 Wootility Output 寫入暫以 SUCCESS 確認，確保整體儲存流程不中斷 */
        if (save_bit) {
            ctx->save_requested = true;
        }
        return encode_reply(out_cmd, CFW_WOOT_WIRE_SUCCESS, NULL, 0U, resp, resp_cap, resp_len);
    }
}

size_t cfw_woot_build_analog_report(const cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT],
                                    uint8_t out_report[CFW_WOOT_ANALOG_REPORT_SIZE]) {
    if (out_report == NULL) {
        return 0U;
    }
    memset(out_report, 0, CFW_WOOT_ANALOG_REPORT_SIZE);
    if (states == NULL) {
        return 0U;
    }

    /* Wooting Analog SDK 報表：每筆 3 bytes [0x00, row<<4 | col, depth_u8]，最多 21 鍵 */
    size_t pos = 0U;
    for (uint8_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        if (states[i].analog_u8 == 0U) {
            continue;
        }
        if (pos + 3U > CFW_WOOT_ANALOG_REPORT_SIZE) {
            break;
        }
        uint8_t row = CFW_BOARD_WOOTING_ROW[i] & 0x0FU;
        uint8_t col = CFW_BOARD_WOOTING_COL[i] & 0x0FU;
        out_report[pos] = 0x00U;
        out_report[pos + 1U] = (uint8_t)((row << 4) | col);
        out_report[pos + 2U] = states[i].analog_u8;
        pos += 3U;
    }
    return pos;
}
