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
        /* 回報相容 Wooting 60HE v2 韌體版本 v2.11.0 */
        const uint8_t ver[3] = {2U, 11U, 0U};
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, ver, sizeof(ver), resp, resp_cap, resp_len);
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
        /* 回傳最近收到的非查詢指令紀錄：[count, (cmd, a0, a1, status) * count]（最多 14 筆 = 57B） */
        uint8_t out[1U + CFW_WOOT_CMD_LOG_CAP * 4U];
        uint8_t cnt = ctx->cmd_log_count;
        if (cnt > CFW_WOOT_CMD_LOG_CAP) {
            cnt = CFW_WOOT_CMD_LOG_CAP;
        }
        out[0] = cnt;
        for (uint8_t i = 0U; i < cnt; ++i) {
            out[1U + i * 4U] = ctx->cmd_log[i].cmd;
            out[2U + i * 4U] = ctx->cmd_log[i].a0;
            out[3U + i * 4U] = ctx->cmd_log[i].a1;
            out[4U + i * 4U] = ctx->cmd_log[i].status;
        }
        if (a0 == 1U) {
            ctx->cmd_log_count = 0U; /* a0=1 時順便清除紀錄 */
        }
        return encode_reply(cmd, CFW_WOOT_WIRE_SUCCESS, out, (size_t)(1U + cnt * 4U), resp,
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
