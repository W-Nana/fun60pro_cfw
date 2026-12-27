#include "cfw/board_config.h"
#include "cfw/usb_desc.h"
#include "cfw/wootility.h"
#include "test_harness.h"

#include <string.h>

static void test_woot_handshake_serial_and_update_mode(void) {
    cfw_config_blob_t cfg;
    cfw_keymap_runtime_t km_rt;
    cfw_rgb_state_t rgb_st;
    cfw_woot_ctx_t ctx;

    cfw_config_load_defaults(&cfg);
    cfw_keymap_runtime_init(&km_rt);
    cfw_rgb_state_init(&rgb_st);
    cfw_woot_init(&ctx, CFW_USB_VID, CFW_USB_PID, &cfg, &km_rt, &rgb_st);

    const uint8_t uid[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    cfw_woot_set_mcu_uid(&ctx, uid);

    uint8_t resp[64];
    size_t resp_len = 0U;

    /* Ping (cmd=0, arg0=0x5A) 應回傳 ~0x5A = 0xA5，Report ID=1（總長 33B） */
    const uint8_t ping_req[8] = {
        1U, CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_PING, 0x5AU, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, ping_req, sizeof(ping_req), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(ctx.host_confirmed_alive);
    CFW_ASSERT_EQ_UINT(33U, resp_len);
    CFW_ASSERT_EQ_UINT(1U, resp[0]);
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);
    CFW_ASSERT_EQ_UINT(1U, resp[5]);
    CFW_ASSERT_EQ_UINT(0xA5U, resp[7]);

    /* Version (cmd=1) -> 現行 v2.14.2（屏蔽官方更新提示） */
    const uint8_t ver_req[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_GET_VERSION, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, ver_req, sizeof(ver_req), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);
    CFW_ASSERT_EQ_UINT(3U, resp[5]);
    CFW_ASSERT_EQ_UINT(2U, resp[7]);
    CFW_ASSERT_EQ_UINT(14U, resp[8]);
    CFW_ASSERT_EQ_UINT(2U, resp[9]);

    /* Serial MCU UID (cmd=3, selector=1) */
    const uint8_t ser_req[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_GET_SERIAL, 1U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, ser_req, sizeof(ser_req), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(12U, resp[5]);
    CFW_ASSERT_EQ_UINT(1U, resp[7]);
    CFW_ASSERT_EQ_UINT(12U, resp[18]);

    /* Serial Protobuf (cmd=3, selector=2) 應為合法 Protobuf Varint 序列（開頭 0x08） */
    const uint8_t ser2_req[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_GET_SERIAL, 2U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, ser2_req, sizeof(ser2_req), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(20U, resp[5]);
    CFW_ASSERT_EQ_UINT(0x08U, resp[7]);

    /* DeviceSettings (cmd=19)：byte4=0x11(ReadUnprotected), byte6 含 ClassicGamepad+125us (0x12) */
    const uint8_t ds_req[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_GET_DEVICE_SETTINGS, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, ds_req, sizeof(ds_req), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(7U, resp[5]);
    CFW_ASSERT_EQ_UINT(0x11U, resp[11]);
    CFW_ASSERT_EQ_UINT(0x12U, resp[13]);

    /* EnterUpdateMode (cmd=2) 應觸發安全退回 Bootloader 旗標 */
    const uint8_t upd_req[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_ENTER_UPDATE_MODE, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, upd_req, sizeof(upd_req), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(ctx.enter_bootloader_requested);
}

static void test_woot_rgb_hall_config_and_analog_report(void) {
    cfw_config_blob_t cfg;
    cfw_keymap_runtime_t km_rt;
    cfw_rgb_state_t rgb_st;
    cfw_woot_ctx_t ctx;

    cfw_config_load_defaults(&cfg);
    cfw_keymap_runtime_init(&km_rt);
    cfw_rgb_state_init(&rgb_st);
    cfw_woot_init(&ctx, CFW_USB_VID, CFW_USB_PID, &cfg, &km_rt, &rgb_st);

    uint8_t resp[64];
    size_t resp_len = 0U;

    /* 進入主機 RGB 控制並設定 (row=0, col=0 -> Esc/key 0) 為純紅 0xF800 */
    const uint8_t enter_rgb[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_ENTER_HOST_CONTROL, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, enter_rgb, sizeof(enter_rgb), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(rgb_st.host_control_active);

    const uint8_t set_red[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_SET_KEY_COLOR, 0U, 0U, 0x00U, 0xF8U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, set_red, sizeof(set_red), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(rgb_st.host_override[0]);
    CFW_ASSERT_EQ_UINT(255U, rgb_st.host_colors[0].r);

    /* 透過協定設定按鍵 16 (W) 觸發點為 0.30mm + RT 0.10mm + 連續 RT */
    const uint8_t set_hall[15] = {
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        CFW_WOOT_CMD_SET_KEY_HALL,
        16U,
        0x03U,
        30U,
        0U,
        10U,
        0U,
        10U,
        0U,
        30U,
        0U,
        5U,
        20U,
    };
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, set_hall, sizeof(set_hall), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(30U, cfg.profiles[0].hall[16].actuation_cmm);
    CFW_ASSERT_EQ_UINT(10U, cfg.profiles[0].hall[16].rt_press_cmm);
    CFW_ASSERT_TRUE(cfg.profiles[0].hall[16].rapid_trigger_enable);
    CFW_ASSERT_TRUE(cfg.profiles[0].hall[16].continuous_rt);
    CFW_ASSERT_TRUE(ctx.config_dirty);

    /* 驗證 Wooting Analog Interface V2（0xFF53，4 bytes/key，10-bit 0..1023）報表建構 */
    cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT];
    memset(states, 0, sizeof(states));
    states[16].travel_cmm = 200U; /* W: rowNr=2, colNr=2 -> (2<<5)|2 = 0x42, val10=512 */
    states[16].pressed = true;

    uint8_t analog_rep[CFW_WOOT_ANALOG_REPORT_SIZE];
    size_t used = cfw_woot_build_analog_report(states, analog_rep);
    CFW_ASSERT_EQ_UINT(4U, used);
    CFW_ASSERT_EQ_UINT(0x42U, analog_rep[0]);
    CFW_ASSERT_EQ_UINT(0x1AU, analog_rep[1]); /* HID 'W' */
    uint16_t decoded_val10 =
        (uint16_t)(((uint16_t)analog_rep[3] << 2) | ((analog_rep[2] >> 6) & 3U));
    CFW_ASSERT_EQ_UINT(1U, analog_rep[2] & 0x01U); /* actuated */
    CFW_ASSERT_EQ_UINT(512U, decoded_val10);       /* 2.00 mm / 4.00 mm * 1023 = 512 */
}

static void test_woot_usb_descriptors_integrity(void) {
    size_t dev_len = 0U;
    const uint8_t *dev = cfw_usb_get_device_desc(&dev_len);
    CFW_ASSERT_EQ_UINT(18U, dev_len);
    CFW_ASSERT_EQ_UINT((uint8_t)(CFW_USB_VID & 0xFFU), dev[8]);
    CFW_ASSERT_EQ_UINT((uint8_t)((CFW_USB_VID >> 8) & 0xFFU), dev[9]);
    CFW_ASSERT_EQ_UINT((uint8_t)(CFW_USB_PID & 0xFFU), dev[10]);
    CFW_ASSERT_EQ_UINT((uint8_t)((CFW_USB_PID >> 8) & 0xFFU), dev[11]);

    size_t cfg_len = 0U;
    const uint8_t *cfg = cfw_usb_get_config_desc(&cfg_len);
    CFW_ASSERT_EQ_UINT(CFW_USB_CONFIG_DESC_LEN, cfg_len);
    uint16_t wTotalLength = (uint16_t)((uint16_t)cfg[2] | ((uint16_t)cfg[3] << 8));
    CFW_ASSERT_EQ_UINT(cfg_len, wTotalLength);
    CFW_ASSERT_EQ_UINT(CFW_USB_INTERFACE_COUNT, cfg[4]);

    /* 確認 5 個介面的 HID Class Descriptor 長度欄位皆與 Report Descriptor 實際長度一致 */
    for (uint8_t i = 0U; i < CFW_USB_INTERFACE_COUNT; ++i) {
        size_t rlen = 0U;
        size_t hlen = 0U;
        const uint8_t *rdesc = cfw_usb_get_hid_report_desc(i, &rlen);
        const uint8_t *hdesc = cfw_usb_get_hid_class_desc(i, &hlen);
        CFW_ASSERT_TRUE(rdesc != NULL && rlen > 0U);
        CFW_ASSERT_TRUE(hdesc != NULL && hlen == 9U);
        uint16_t declared = (uint16_t)((uint16_t)hdesc[7] | ((uint16_t)hdesc[8] << 8));
        CFW_ASSERT_EQ_UINT(rlen, declared);
    }
}

static void test_woot_rejects_invalid_and_unsupported(void) {
    cfw_woot_ctx_t ctx;
    cfw_woot_init(&ctx, CFW_USB_VID, CFW_USB_PID, NULL, NULL, NULL);

    uint8_t resp[64];
    size_t resp_len = 0U;

    const uint8_t bad_magic[3] = {0x00U, 0x00U, CFW_WOOT_CMD_PING};
    CFW_ASSERT_EQ_INT(
        CFW_WOOT_ERR_BAD_MAGIC,
        cfw_woot_handle_packet(&ctx, bad_magic, sizeof(bad_magic), resp, sizeof(resp), &resp_len));

    /* 指令 88 落在現行 Wootility 指令區間 (38..88) 且尚未定義，應乾淨回覆 0xAA Unsupported */
    const uint8_t unsup_cmd[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 88U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, unsup_cmd, sizeof(unsup_cmd), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_UNSUPPORTED, resp[4]);

    /* 指令 0xFE 落在區間外應回覆 0x66 Unknown */
    const uint8_t unk_cmd[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 0xFEU, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, unk_cmd, sizeof(unk_cmd), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_UNKNOWN, resp[4]);
}

static void test_woot_60he_v2_tachyon_polling_rappy_dks_and_perf(void) {
    cfw_config_blob_t cfg;
    cfw_keymap_runtime_t km_rt;
    cfw_rgb_state_t rgb_st;
    cfw_woot_ctx_t ctx;

    cfw_config_load_defaults(&cfg);
    cfw_keymap_runtime_init(&km_rt);
    cfw_rgb_state_init(&rgb_st);
    cfw_woot_init(&ctx, CFW_USB_VID, CFW_USB_PID, &cfg, &km_rt, &rgb_st);

    uint8_t resp[64];
    size_t resp_len = 0U;

    /* 開啟 Tachyon Mode */
    const uint8_t set_tach[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_SET_TACHYON, 1U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, set_tach, sizeof(set_tach), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(1U, cfg.profiles[0].tachyon_mode);

    /* 設定 8000 Hz + filter_shift=0（完全零延遲直通） */
    const uint8_t set_poll[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_SET_POLLING_RATE, 0x40U, 0x1FU, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, set_poll, sizeof(set_poll), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(8000U, cfg.polling_rate_hz);
    CFW_ASSERT_EQ_UINT(0U, cfg.adc_filter_shift);
    CFW_ASSERT_EQ_UINT(1U, cfw_usb_polling_to_hs_binterval(8000U));
    CFW_ASSERT_EQ_UINT(4U, cfw_usb_polling_to_hs_binterval(1000U));

    /* 設定 Rappy Snappy 配對 0：A(29) 與 D(31)，啟用 + 遲滯 12 cmm */
    const uint8_t set_rappy[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_SET_RAPPY_PAIR, 0U, 29U, 31U, 0x8CU};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, set_rappy, sizeof(set_rappy), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(cfg.profiles[0].keymap.rappy_pairs[0].enabled);
    CFW_ASSERT_EQ_UINT(12U, cfg.profiles[0].keymap.rappy_pairs[0].hysteresis_cmm);

    /* 設定 DKS 槽位 0 */
    const uint8_t set_dks[21] = {
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        CFW_WOOT_CMD_SET_DKS_SLOT,
        0U,
        25U,
        150U,
        0U,
        104U,
        1U,
        44U,
        1U,
        100U,
        0U,
        0x1AU,
        0x11U,
        0x2CU,
        0x02U,
        0U,
        0U,
        0U,
        0U,
    };
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, set_dks, sizeof(set_dks), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(360U, cfg.profiles[0].keymap.dks_slots[0].act2_cmm);
    CFW_ASSERT_EQ_UINT(0x1AU, cfg.profiles[0].keymap.dks_slots[0].actions[0].keycode);

    /* 記錄與查詢 DWT 掃描微秒遙測 */
    cfw_woot_record_scan_us(&ctx, 78U);
    cfw_woot_record_scan_us(&ctx, 86U);
    const uint8_t get_perf[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_GET_PERF_STATS, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_perf, sizeof(get_perf), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(23U, resp[5]);
    CFW_ASSERT_EQ_UINT(86U, resp[7]);  /* last_scan_us */
    CFW_ASSERT_EQ_UINT(86U, resp[11]); /* peak_scan_us */
    CFW_ASSERT_EQ_UINT(2U, resp[19]);  /* scan_frames */
    CFW_ASSERT_EQ_UINT(1U, resp[29]);  /* tachyon_mode */

    /* Wootility 60HE+ V5 ARM 完整初始化讀取指令序列全數 SUCCESS */
    uint8_t big_resp[260];
    const uint8_t v5_cmds[] = {0x0BU, 0x13U, 0x14U, 0x27U, 0x28U, 0x29U, 0x30U, 0x31U, 0x32U, 0x33U,
                               0x34U, 0x36U, 0x37U, 0x38U, 0x39U, 0x3BU, 0x3DU, 0x3EU, 0x48U, 0x49U,
                               0x4AU, 0x4CU, 0x51U, 0x52U, 0x53U, 0x55U, 0x56U, 0x57U};
    for (size_t i = 0U; i < sizeof(v5_cmds); ++i) {
        const uint8_t q[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, v5_cmds[i], 0U, 0U, 0U, 0U};
        CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, q, sizeof(q), big_resp,
                                                              sizeof(big_resp), &resp_len));
        CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, big_resp[4]);
    }

    /* Profile Count: Default(0) -> 4, Linked(1) -> 0 */
    const uint8_t pc_def[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 62U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, pc_def, sizeof(pc_def), big_resp,
                                                          sizeof(big_resp), &resp_len));
    CFW_ASSERT_EQ_UINT(1U, big_resp[5]);
    CFW_ASSERT_EQ_UINT(CFW_MAX_PROFILES, big_resp[7]);

    const uint8_t pc_lnk[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 62U, 1U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, pc_lnk, sizeof(pc_lnk), big_resp,
                                                          sizeof(big_resp), &resp_len));
    CFW_ASSERT_EQ_UINT(1U, big_resp[5]);
    CFW_ASSERT_EQ_UINT(0U, big_resp[7]);

    /* Keymap Layer (cmd=48, a0=prof 0, a1=ns 0, a2=layer 0/1) */
    const uint8_t km_req[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 48U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, km_req, sizeof(km_req), big_resp,
                                                          sizeof(big_resp), &resp_len));
    CFW_ASSERT_EQ_UINT(3U, big_resp[0]); /* Report ID 3 (255 bytes) */
    CFW_ASSERT_EQ_UINT(108U, big_resp[5]);
    /* row 0 佔 18 bytes (offset 7..24)，row 1 標頭 4 bytes (0x0A 0x10 0x0A 0x0E) 後第一個值即 Esc */
    CFW_ASSERT_EQ_UINT(0x26U, big_resp[7U + 18U + 4U]);

    /* Layer 1 (a2=1): W (row=2, col=2) 應為 Up Arrow (HID 0x52 -> Woot 0x4F) */
    const uint8_t km_l1[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 48U, 0U, 0U, 1U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, km_l1, sizeof(km_l1), big_resp,
                                                          sizeof(big_resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0x4FU, big_resp[7U + 2U * 18U + 4U + 2U]);

    /* Keyboard Colors (cmd=74) 應回傳 6x14x2 = 168 bytes RGB565 */
    const uint8_t kc_req[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 74U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, kc_req, sizeof(kc_req), big_resp,
                                                          sizeof(big_resp), &resp_len));
    CFW_ASSERT_EQ_UINT(168U, big_resp[5]);

    /* RGB Colors P1 (cmd=35) 與 P2 (cmd=36) 須回傳非空 3-row PartialColors Protobuf */
    const uint8_t cp1_req[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 35U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, cp1_req, sizeof(cp1_req), big_resp,
                                                          sizeof(big_resp), &resp_len));
    CFW_ASSERT_TRUE(big_resp[5] > 20U);
    CFW_ASSERT_EQ_UINT(0x0AU, big_resp[7]);

    const uint8_t cp2_req[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 36U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, cp2_req, sizeof(cp2_req), big_resp,
                                                          sizeof(big_resp), &resp_len));
    CFW_ASSERT_TRUE(big_resp[5] > 20U);
    CFW_ASSERT_EQ_UINT(0x0AU, big_resp[7]);

    /* SensorConfig (cmd=82) 與 SupportedSwitches (cmd=83) 必須回傳非空合法 Protobuf */
    const uint8_t sc_req[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 82U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, sc_req, sizeof(sc_req), big_resp,
                                                          sizeof(big_resp), &resp_len));
    CFW_ASSERT_EQ_UINT(6U, big_resp[5]);
    CFW_ASSERT_EQ_UINT(0x12U, big_resp[7]);

    const uint8_t sw_req[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 83U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, sw_req, sizeof(sw_req), big_resp,
                                                          sizeof(big_resp), &resp_len));
    CFW_ASSERT_EQ_UINT(218U, big_resp[5]);
    CFW_ASSERT_EQ_UINT(0x0AU, big_resp[7]);

    /* Output Report 0x14 寫入 Keymap Layer 0（profileExtended 標頭：flags, layer, add_u16, len_u16） */
    uint8_t out_km[1U + 9U + 108U];
    out_km[0] = 3U;
    out_km[1] = CFW_WOOT_MAGIC_0;
    out_km[2] = CFW_WOOT_MAGIC_1;
    out_km[3] = 0x14U;
    out_km[4] = 0x01U; /* save=1, profile=0 */
    out_km[5] = 0x00U; /* layer=0 */
    out_km[6] = 0x00U; /* additional lo */
    out_km[7] = 0x00U; /* additional hi */
    out_km[8] = 108U;
    out_km[9] = 0U;
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, km_req, sizeof(km_req), big_resp,
                                                          sizeof(big_resp), &resp_len));
    memcpy(&out_km[10], &big_resp[7], 108U);
    out_km[10U + 18U + 4U] = 0x01U; /* Wootility 'A' -> HID 0x04 */
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_km, sizeof(out_km), resp,
                                                                 sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0x04U, cfg.profiles[0].keymap.keys[0].base_keycode);

    /* KeyboardProfile (cmd=39) 外層必須是 field 1 (0x0A) Length-Delimited KBase */
    const uint8_t kp_req[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 39U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, kp_req, sizeof(kp_req), big_resp,
                                                          sizeof(big_resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0x0AU, big_resp[7]);
    CFW_ASSERT_EQ_UINT((uint8_t)(big_resp[5] - 2U), big_resp[8]);

    /* 驗證 Fn1 鍵（key 58: row=5, col=11）透過 Keymap 讀寫仍保留 CFW_KEYCODE_FN1_HOLD */
    CFW_ASSERT_EQ_UINT(0xE7U, out_km[10U + 5U * 18U + 4U + 11U]);
    CFW_ASSERT_EQ_UINT(CFW_KEYCODE_FN1_HOLD, cfg.profiles[0].keymap.keys[58].base_keycode);

    /* 測試 OUT 0x15 每鍵觸發點：W 鍵 (row=2, col=2 -> keyIndex=0x42) 設 0.20mm (raw=17203=0x4333)
     * entry = (0x4333 << 16) | 0x42 = 0x43330042 */
    const uint8_t out_act[] = {
        1U,
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        0x15U,
        0x01U, /* save=1, profile=0 */
        0x08U,
        0x00U,
        0x22U,
        0x06U, /* field 4 (partialEncoded), len=6 */
        0x08U,
        0xC2U,
        0x80U,
        0xCCU,
        0x99U,
        0x04U, /* field 1 varint = 0x43330042 */
    };
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_act, sizeof(out_act),
                                                                 resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(20U, cfg.profiles[0].hall[16].actuation_cmm);
    CFW_ASSERT_EQ_UINT(5U, cfg.profiles[0].hall[16].release_cmm);

    /* 測試 OUT 0x1D 每鍵 Rapid Trigger：W 鍵 (0x42) 啟用 RT press=0.15mm(16998) + continuous=1 */
    const uint8_t out_rt[] = {
        1U,
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        0x1DU,
        0x01U, /* save=1, profile=0 */
        0x0CU,
        0x00U,
        0x0AU,
        0x0AU, /* groups[0] len=10 */
        0x08U,
        0x42U, /* keys = [0x42 (W)] */
        0x12U,
        0x06U, /* config len=6 */
        0x08U,
        0xE6U,
        0x84U,
        0x01U, /* primarySensitivity = 16998 (0.15mm) */
        0x18U,
        0x01U, /* continuousMode = true */
    };
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_rt, sizeof(out_rt), resp,
                                                                 sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(cfg.profiles[0].hall[16].rapid_trigger_enable);
    CFW_ASSERT_EQ_UINT(15U, cfg.profiles[0].hall[16].rt_press_cmm);
    CFW_ASSERT_TRUE(cfg.profiles[0].hall[16].continuous_rt);

    /* 隨後 OUT 0x11 寫入全域 KBase（0.30mm、全域 RT=off）絕不可洗掉 W 鍵的每鍵觸發點與 RT！ */
    const uint8_t out_kbase[] = {
        1U,
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        0x11U,
        0x01U,
        0x0AU,
        0x00U,
        0x0AU,
        0x08U, /* KeyboardProfile.base (field 1, len=8) */
        0x08U,
        0xCDU,
        0x89U,
        0x01U, /* field 1: 17613 (0.30mm) */
        0x18U,
        0x00U, /* field 3: global rt_enable = 0 */
        0x28U,
        0x01U, /* field 5: tachyon = 1 */
    };
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_kbase, sizeof(out_kbase),
                                                                 resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(30U, cfg.profiles[0].hall[0].actuation_cmm);
    CFW_ASSERT_EQ_UINT(20U, cfg.profiles[0].hall[16].actuation_cmm); /* W 鍵保留 0.20mm */
    CFW_ASSERT_TRUE(cfg.profiles[0].hall[16].rapid_trigger_enable);  /* W 鍵保留 RT=on */
    CFW_ASSERT_EQ_UINT(1U, cfg.profiles[0].tachyon_mode);
    CFW_ASSERT_TRUE(ctx.save_requested);

    /* 驗證 cmd=49 與 cmd=61 皆可讀回剛設好的每鍵觸發點與 RT */
    const uint8_t get_act[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 49U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_act, sizeof(get_act), big_resp,
                                                          sizeof(big_resp), &resp_len));
    CFW_ASSERT_TRUE(big_resp[5] > 0U);

    const uint8_t get_rt[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 61U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_rt, sizeof(get_rt), big_resp,
                                                          sizeof(big_resp), &resp_len));
    CFW_ASSERT_TRUE(big_resp[5] > 0U);

    /* 測試 OUT 0x18 寫入 AKC：A(key 29, idx=0x61) 與 D(key 31, idx=0x63) 設為 SOCD LastInput(4)
     * 以及 Caps(key 28, idx=0x60) 設為 Mod-Tap (Tap=Esc 0x26, Hold=Fn1 0xE7, 180ms) */
    const uint8_t out_akc[] = {
        2U,
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        0x18U,
        0x01U, /* save=1, profile=0 */
        0x1CU,
        0x00U,
        /* item 0: SOCD (field 5) keyIndex=0x61(A), secondaryKey=0x63(D), socd=4(LastInput) */
        0x0AU,
        0x08U,
        0x2AU,
        0x04U,
        0x08U,
        0x63U,
        0x10U,
        0x04U,
        0x40U,
        0x61U,
        /* item 1: ModTap (field 2) keyIndex=0x60(Caps), tap=0x26(Esc), hold=0xE7(Fn1), dur=180 */
        0x0AU,
        0x0CU,
        0x12U,
        0x08U,
        0x08U,
        0x26U,
        0x10U,
        0xE7U,
        0x01U,
        0x18U,
        0xB4U,
        0x01U,
        0x40U,
        0x60U,
        /* startPoint=0, totalItems=2 */
        0x10U,
        0x00U,
        0x18U,
        0x02U,
    };
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_akc, sizeof(out_akc),
                                                                 resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(1U, cfg.profiles[0].keymap.socd_pair_count);
    CFW_ASSERT_EQ_UINT(29U, cfg.profiles[0].keymap.socd_pairs[0].key_a);
    CFW_ASSERT_EQ_UINT(31U, cfg.profiles[0].keymap.socd_pairs[0].key_b);
    CFW_ASSERT_EQ_INT(CFW_SOCD_LAST_INPUT, cfg.profiles[0].keymap.socd_pairs[0].mode);
    CFW_ASSERT_EQ_INT(CFW_KEY_MODE_MOD_TAP, cfg.profiles[0].keymap.keys[28].mode);
    CFW_ASSERT_EQ_UINT(0x29U, cfg.profiles[0].keymap.keys[28].base_keycode);
    CFW_ASSERT_EQ_UINT(CFW_KEYCODE_FN1_HOLD, cfg.profiles[0].keymap.keys[28].hold_keycode);
    CFW_ASSERT_EQ_UINT(180U, cfg.profiles[0].keymap.keys[28].hold_delay_ms);

    /* 驗證 cmd=52 (getAKCProfile) 讀回 2 筆 AKC 項目 */
    const uint8_t get_akc[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 52U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_akc, sizeof(get_akc), big_resp,
                                                          sizeof(big_resp), &resp_len));
    CFW_ASSERT_TRUE(big_resp[5] > 10U);

    /* 驗證 61 鍵全鍵不同觸發點 & 全鍵 RT 透過 packed varint 編碼絕不截斷且可完整來回解碼 */
    for (uint8_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        cfg.profiles[0].hall[k].actuation_cmm = (uint16_t)(40U + (k % 10U) * 10U);
        cfg.profiles[0].hall[k].rapid_trigger_enable = true;
        cfg.profiles[0].hall[k].rt_press_cmm = 25U;
        cfg.profiles[0].hall[k].rt_release_cmm = 30U;
        cfg.profiles[0].hall[k].continuous_rt = true;
    }
    ctx.global_act_cmm[0] = 200U;
    ctx.global_rt_enable[0] = false;
    uint8_t full_resp[512];
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_act, sizeof(get_act), full_resp,
                                                          sizeof(full_resp), &resp_len));
    uint16_t act_plen = (uint16_t)(full_resp[5] | ((uint16_t)full_resp[6] << 8));
    CFW_ASSERT_TRUE(act_plen > 200U && act_plen <= 360U);

    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_rt, sizeof(get_rt), full_resp,
                                                          sizeof(full_resp), &resp_len));
    uint16_t rt_plen = (uint16_t)(full_resp[5] | ((uint16_t)full_resp[6] << 8));
    CFW_ASSERT_TRUE(rt_plen > 80U && rt_plen <= 140U);

    /* 驗證全鍵跟隨全域 RT 時，cmd=61 回傳空覆寫（0 bytes）且 OUT 0x11 field 7 同步 Continuous RT */
    const uint8_t out_kbase_cont[] = {
        1U,
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        0x11U,
        0x01U,
        0x0EU,
        0x00U,
        0x0AU,
        0x0CU,
        0x18U,
        0x01U, /* enableRapidTrigger = 1 */
        0x20U,
        0xE6U,
        0x8CU,
        0x01U, /* 0.40 mm */
        0x38U,
        0x00U, /* strict = 0 => Continuous RT ON */
        0x08U,
        0xE6U,
        0x8CU,
        0x01U, /* actuation = 0.40 mm */
    };
    cfw_keymask_clear(&ctx.per_key_act_mask[0]);
    cfw_keymask_clear(&ctx.per_key_rt_mask[0]);
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_kbase_cont, sizeof(out_kbase_cont),
                                                    resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(40U, cfg.profiles[0].hall[16].actuation_cmm);
    CFW_ASSERT_TRUE(cfg.profiles[0].hall[16].rapid_trigger_enable);
    CFW_ASSERT_TRUE(cfg.profiles[0].hall[16].continuous_rt);
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_rt, sizeof(get_rt), full_resp,
                                                          sizeof(full_resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, full_resp[5]);

    /* 驗證 OUT 0x16 切換動態燈效（Wave Fire Right）與 cmd=50 完整回讀 */
    const uint8_t out_rgb_wave[] = {
        1U,
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        0x16U,
        0x01U, /* save=1, profile=0 */
        0x0FU,
        0x00U,
        /* field 1: Base { brightness=200 } */
        0x0AU,
        0x03U,
        0x08U,
        0xC8U,
        0x01U,
        /* field 4: effectsV2 { layers[0] = wave(1) { color=2(Fire), speed=80, dir=1(Right) } } */
        0x22U,
        0x08U,
        0x0AU,
        0x06U,
        0x0AU,
        0x04U,
        0x08U,
        0x02U,
        0x10U,
        0x50U,
    };
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_rgb_wave, sizeof(out_rgb_wave), resp,
                                                    sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(200U, cfg.profiles[0].rgb.brightness);
    CFW_ASSERT_EQ_INT(CFW_RGB_EFFECT_WAVE, cfg.profiles[0].rgb.effect);
    CFW_ASSERT_EQ_UINT(2U, cfg.profiles[0].rgb.palette);
    CFW_ASSERT_TRUE(cfg.profiles[0].rgb.woot_effects_len > 0U);

    const uint8_t get_rgb_core[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 50U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_rgb_core, sizeof(get_rgb_core),
                                                          full_resp, sizeof(full_resp), &resp_len));
    CFW_ASSERT_TRUE(full_resp[5] > 21U);

    /* 驗證 OUT 0x12 (GamepadMapping) + cmd=40 回讀 + 12-byte HID Gamepad 報表合成 */
    /* W (key 16, idx=0x42) -> LS_Up(0x85): entry = (0x85<<8)|0x42 = 0x8542 = varint C2 8A 02 */
    /* Space (key 56, idx=0xA6) -> BtnA(0x78): entry = (0x78<<8)|0xA6 = 0x78A6 = varint A6 F1 01 */
    const uint8_t out_gp_map[] = {
        2U,
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        0x12U,
        0x01U, /* save=1, profile=0 */
        0x0EU,
        0x00U,
        0x0AU,
        0x0AU,
        0x12U,
        0x08U,
        0x0AU,
        0x06U,
        0xC2U,
        0x8AU,
        0x02U,
        0xA6U,
        0xF1U,
        0x01U,
        0x10U,
        0x01U, /* gamepadMappingOverride = true */
    };
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_gp_map, sizeof(out_gp_map), resp,
                                                    sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(cfg.profiles[0].gamepad.override_keyboard);
    CFW_ASSERT_EQ_UINT(0x85U, cfg.profiles[0].gamepad.map[16]);
    CFW_ASSERT_EQ_UINT(0x78U, cfg.profiles[0].gamepad.map[56]);

    const uint8_t get_gp_map[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 40U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_gp_map, sizeof(get_gp_map),
                                                          full_resp, sizeof(full_resp), &resp_len));
    CFW_ASSERT_TRUE(full_resp[5] > 6U);

    cfw_hall_key_state_t gp_states[CFW_MATRIX_KEY_COUNT];
    bool gp_pressed[CFW_MATRIX_KEY_COUNT];
    memset(gp_states, 0, sizeof(gp_states));
    memset(gp_pressed, 0, sizeof(gp_pressed));
    gp_states[16].travel_cmm = 400U; /* W 按到底 -> Y 推到頂 (0) */
    gp_states[56].travel_cmm = 300U;
    gp_pressed[56] = true; /* Space -> Button 1 */
    uint8_t gp_rep[12];
    cfw_woot_build_gamepad_report(&cfg.profiles[0].gamepad, gp_states, gp_pressed, gp_rep);
    CFW_ASSERT_EQ_UINT(0x01U, gp_rep[0]); /* Button 1 按下 */
    CFW_ASSERT_EQ_UINT(128U, gp_rep[3]);  /* X 中立 */
    CFW_ASSERT_EQ_UINT(1U, gp_rep[4]);    /* Y = 128 - 255/2 = 1（滿推頂端） */

    /* 驗證 OUT 0x1A (ProfileMetadata) + cmd=55 讀回 */
    const uint8_t out_meta[] = {1U,
                                CFW_WOOT_MAGIC_0,
                                CFW_WOOT_MAGIC_1,
                                0x1AU,
                                0x01U,
                                0x08U,
                                0x00U,
                                0x0AU,
                                0x06U,
                                'G',
                                'a',
                                'm',
                                'i',
                                'n',
                                'g'};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_meta, sizeof(out_meta),
                                                                 resp, sizeof(resp), &resp_len));
    const uint8_t get_meta[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 55U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_meta, sizeof(get_meta), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(8U, resp[5]);
    CFW_ASSERT_EQ_UINT('G', resp[9]);

    /* 驗證 OUT 0x17 (GlobalSettings) + cmd=51 讀回（dim=3, off=15） */
    const uint8_t out_gs[] = {1U,
                              CFW_WOOT_MAGIC_0,
                              CFW_WOOT_MAGIC_1,
                              0x17U,
                              0x01U,
                              0x06U,
                              0x00U,
                              0x0AU,
                              0x04U,
                              0x08U,
                              0x03U,
                              0x10U,
                              0x0FU};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_gs, sizeof(out_gs), resp,
                                                                 sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(3U, cfg.rgb_dim_mins);
    CFW_ASSERT_EQ_UINT(15U, cfg.rgb_off_mins);
    const uint8_t get_gs[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 51U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_gs, sizeof(get_gs), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(6U, resp[5]);

    /* 驗證 OUT 0x28 (SensorConfigProfile: GateronJade type=2 -> 3.3mm) + cmd=82 讀回 */
    const uint8_t out_sc[] = {1U,
                              CFW_WOOT_MAGIC_0,
                              CFW_WOOT_MAGIC_1,
                              0x28U,
                              0x01U,
                              0x06U,
                              0x00U,
                              0x12U,
                              0x02U,
                              0x08U,
                              0x02U,
                              0x18U,
                              0x01U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_sc, sizeof(out_sc), resp,
                                                                 sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(2U, cfg.switch_type);
    CFW_ASSERT_EQ_UINT(330U, cfg.profiles[0].hall[0].full_travel_cmm);
    const uint8_t get_sc[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 82U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_sc, sizeof(get_sc), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(6U, resp[5]);
    CFW_ASSERT_EQ_UINT(2U, resp[10]);

    /* 驗證 OUT 0x27 (setHs=0 含 0x7A45465E 魔數 -> 1000Hz；錯誤魔數須忽略) + cmd=81 讀回 */
    const uint8_t out_hs_bad[] = {
        1U, CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 0x27U, 0x05U, 0x00U, 0x00U, 1U, 2U, 3U, 4U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_hs_bad, sizeof(out_hs_bad), resp,
                                                    sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(1U, cfg.hs_mode); /* 錯誤魔數絕不改寫 */
    const uint8_t out_hs[] = {
        1U,   CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 0x27U, 0x05U, 0x00U, 0x00U, 0x5EU, 0x46U, 0x45U,
        0x7AU};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_hs, sizeof(out_hs), resp,
                                                                 sizeof(resp), &resp_len));
#if defined(CFW_USB_FORCE_8K) && CFW_USB_FORCE_8K
    CFW_ASSERT_EQ_UINT(1U, cfg.hs_mode);
    CFW_ASSERT_EQ_UINT(8000U, cfg.polling_rate_hz);
    const uint8_t get_hs[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 81U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_hs, sizeof(get_hs), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(1U, resp[7]);
#else
    CFW_ASSERT_EQ_UINT(0U, cfg.hs_mode);
    CFW_ASSERT_EQ_UINT(1000U, cfg.polling_rate_hz);
    const uint8_t get_hs[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 81U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_hs, sizeof(get_hs), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, resp[7]);
#endif

    /* 驗證 OUT 0x0B (Live RGB 整幀 6×21 = 252B) 與 OUT 0x1B (Fn1 RGB Layer) + cmd=57 讀回 */
    uint8_t out_live[4U + 252U];
    memset(out_live, 0, sizeof(out_live));
    out_live[0] = 4U;
    out_live[1] = CFW_WOOT_MAGIC_0;
    out_live[2] = CFW_WOOT_MAGIC_1;
    out_live[3] = 0x0BU;
    /* Row 1 Col 0 = Esc (key 0) 設純紅 0xF800（步幅 21 欄） */
    out_live[4U + 21U * 2U] = 0x00U;
    out_live[4U + 21U * 2U + 1U] = 0xF8U;
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_live, sizeof(out_live),
                                                                 resp, sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(rgb_st.host_control_active);
    CFW_ASSERT_EQ_UINT(255U, rgb_st.host_colors[0].r);
    cfw_rgb_host_leave(&rgb_st);

    /* 驗證 OUT 0x1B (setRgbLayer 6×21 步幅 + 0xAE 魔數) + cmd=57 (getRgbLayer) */
    uint8_t out_layer[5U + 252U];
    memset(out_layer, 0xFF, sizeof(out_layer));
    out_layer[0] = 4U; /* Report ID 4 */
    out_layer[1] = CFW_WOOT_MAGIC_0;
    out_layer[2] = CFW_WOOT_MAGIC_1;
    out_layer[3] = 0x1BU;
    out_layer[4] = (uint8_t)(0x01U | (0U << 1) | (1U << 5)); /* enabled=1, prof=0, layer=1 */
    out_layer[5U + 21U * 2U] = 0x00U;
    out_layer[5U + 21U * 2U + 1U] = 0xF8U; /* Row 1 Col 0 = Esc -> 純紅 */
    out_layer[5U + 250U] = 0x00U;          /* namespace = 0 (Default) */
    out_layer[5U + 251U] = 0xAEU;          /* Wootility setRgbLayer 魔數 */
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_layer, sizeof(out_layer),
                                                                 resp, sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(cfg.profiles[0].rgb.layer_enabled[0]);
    CFW_ASSERT_EQ_UINT(0xF800U, cfg.profiles[0].rgb.layer_colors_565[0][0]);
    const uint8_t get_rl[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 57U, 0U, 1U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_rl, sizeof(get_rl), full_resp,
                                                          sizeof(full_resp), &resp_len));
    CFW_ASSERT_TRUE(full_resp[5] > 20U);

    /* 驗證 OUT 0x13 (AnalogAngles: fortnite=1, shape=1 Square, snappy=1, adj=15) + 3.3mm 軸體滿行程 */
    const uint8_t out_gp_prof[] = {1U,
                                   CFW_WOOT_MAGIC_0,
                                   CFW_WOOT_MAGIC_1,
                                   0x13U,
                                   0x01U,
                                   0x0AU,
                                   0x00U,
                                   0x12U,
                                   0x08U,
                                   0x08U,
                                   0x01U,
                                   0x10U,
                                   0x01U,
                                   0x18U,
                                   0x01U,
                                   0x20U,
                                   0x0FU};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_gp_prof, sizeof(out_gp_prof), resp,
                                                    sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(cfg.profiles[0].gamepad.snappy_joystick);
    CFW_ASSERT_EQ_UINT(1U, cfg.profiles[0].gamepad.joystick_shape);
    CFW_ASSERT_EQ_UINT(15U, cfg.profiles[0].gamepad.angle_adjustment);

    /* Gateron Jade 3.3mm 滿行程按到底 (330 cmm) 時，手把與 Analog V2 均須達滿行程 */
    cfg.profiles[0].gamepad.map[31] = 0x88U; /* D -> LS_Right */
    gp_states[16].travel_cmm = 330U;
    gp_states[31].travel_cmm = 330U;
    cfw_woot_build_gamepad_report_ex(&cfg.profiles[0].gamepad, cfg.profiles[0].hall, gp_states,
                                     gp_pressed, gp_rep);
    CFW_ASSERT_EQ_UINT(255U, gp_rep[3]);                 /* X 滿推右端 */
    CFW_ASSERT_TRUE(gp_rep[4] > 1U && gp_rep[4] < 128U); /* 斜向角度調整縮減前向分量 */

    uint8_t an_rep[CFW_WOOT_ANALOG_REPORT_SIZE];
    size_t an_used = cfw_woot_build_analog_report_profile(gp_states, &cfg.profiles[0], an_rep);
    CFW_ASSERT_TRUE(an_used >= 4U);
    uint16_t v10 = (uint16_t)(((uint16_t)an_rep[3] << 2) | (an_rep[2] >> 6));
    CFW_ASSERT_EQ_UINT(1023U, v10);

    /* 驗證每組 Profile 獨立 Tachyon Mode（寫入 Profile 1 不影響 Profile 0） */
    const uint8_t out_p1_tach[] = {1U,
                                   CFW_WOOT_MAGIC_0,
                                   CFW_WOOT_MAGIC_1,
                                   0x11U,
                                   (uint8_t)(0x01U | (1U << 1)),
                                   0x04U,
                                   0x00U,
                                   0x0AU,
                                   0x02U,
                                   0x28U,
                                   0x01U};
    cfg.profiles[0].tachyon_mode = 0U;
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_p1_tach, sizeof(out_p1_tach), resp,
                                                    sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, cfg.profiles[0].tachyon_mode);
    CFW_ASSERT_EQ_UINT(1U, cfg.profiles[1].tachyon_mode);

    /* 驗證 OUT 0x18 Rappy Snappy + SOCD 二合一：僅建立 1 筆帶 socd_mode 的 Rappy 配對 */
    /* A (key 29, idx=0x61), D (key 31, idx=0x63), rappy(f4) { sec=0x63, socd=4(Last) } */
    const uint8_t out_akc_rs[] = {1U,
                                  CFW_WOOT_MAGIC_0,
                                  CFW_WOOT_MAGIC_1,
                                  0x18U,
                                  0x01U,
                                  0x0CU,
                                  0x00U,
                                  0x0AU,
                                  0x0AU,
                                  0x22U,
                                  0x04U,
                                  0x08U,
                                  0x63U,
                                  0x10U,
                                  0x04U,
                                  0x40U,
                                  0x61U,
                                  0x48U,
                                  0x00U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_akc_rs, sizeof(out_akc_rs), resp,
                                                    sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(1U, cfg.profiles[0].keymap.rappy_pair_count);
    CFW_ASSERT_EQ_UINT(0U, cfg.profiles[0].keymap.socd_pair_count);
    CFW_ASSERT_EQ_UINT((uint32_t)CFW_SOCD_LAST_INPUT,
                       (uint32_t)cfg.profiles[0].keymap.rappy_pairs[0].socd_mode);

    /* 驗證 cmd=82 (a0=1 預設軸體) 與 cmd=83 (a0=3 分頁結尾) */
    const uint8_t get_def_sc[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 82U, 1U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_def_sc, sizeof(get_def_sc),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, resp[10]); /* 出廠預設 Lekker type=0 */
    const uint8_t get_sw_end[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 83U, 49U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_sw_end, sizeof(get_sw_end),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(2U, resp[5]); /* 僅含 field 2: totalItems=49 */

    /* 驗證 cmd=83 offset=0 分頁回傳（每頁 18 顆，放進 Report ID 3）與 Akko Astrolink(28 -> 3.40mm) */
    const uint8_t get_sw_p0[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 83U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_sw_p0, sizeof(get_sw_p0),
                                                          full_resp, sizeof(full_resp), &resp_len));
    CFW_ASSERT_EQ_UINT(3U, full_resp[0]); /* Report ID 3 (254B) */
    CFW_ASSERT_TRUE(full_resp[5] >= 200U);
    const uint8_t out_sc_akko[] = {1U,
                                   CFW_WOOT_MAGIC_0,
                                   CFW_WOOT_MAGIC_1,
                                   0x28U,
                                   0x01U,
                                   0x06U,
                                   0x00U,
                                   0x12U,
                                   0x04U,
                                   0x08U,
                                   28U,
                                   0x18U,
                                   2U}; /* Akko 星引力 + 0.10mm spacer */
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_sc_akko, sizeof(out_sc_akko), resp,
                                                    sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(330U, cfg.profiles[0].hall[0].full_travel_cmm); /* 3.40 - 0.10 = 3.30 mm */

    /* 驗證 Heartbeat (cmd=73) 回傳真實 Protobuf（含 active_profile 與 rgb_sleeping） */
    cfg.active_profile = 2U;
    ctx.rgb_sleeping = true;
    const uint8_t hb_req[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 73U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, hb_req, sizeof(hb_req), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(8U, resp[5]);
    CFW_ASSERT_EQ_UINT(2U, resp[8]);  /* f1: currentProfileIndex = 2 */
    CFW_ASSERT_EQ_UINT(1U, resp[12]); /* f3: isRgbSleeping = true */
    cfg.active_profile = 0U;
    ctx.rgb_sleeping = false;

    /* 驗證 OUT 0x17 debounceFilter=0 聯動關閉 adc_filter_shift */
    const uint8_t out_gs_df[] = {
        1U, CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 0x17U, 0x01U, 0x02U, 0x00U, 0x18U, 0x00U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_gs_df, sizeof(out_gs_df),
                                                                 resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, cfg.debounce_filter);
    CFW_ASSERT_EQ_UINT(0U, cfg.adc_filter_shift);

    /* 驗證 OUT 0x28 每鍵混軸：全鍵 Lekker(4.0mm) + W(idx=0x42) 換 GateronJade(3.3mm) */
    const uint8_t out_sc_mix[] = {
        1U,
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        0x28U,
        0x01U,
        0x0EU,
        0x00U,
        0x0AU,
        0x08U, /* f1: sensors (len 8) */
        0x0AU,
        0x06U, /*   switchGroup (len 6) */
        0x08U,
        0x42U, /*     keys: W (row2 col2 = 0x42) */
        0x12U,
        0x02U,
        0x08U,
        0x02U, /*     _switch: generic=2 (Jade) */
        0x12U,
        0x02U,
        0x08U,
        0x00U, /* f2: base: generic=0 (Lekker) */
    };
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_sc_mix, sizeof(out_sc_mix), resp,
                                                    sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(400U, cfg.profiles[0].hall[0].full_travel_cmm);
    CFW_ASSERT_EQ_UINT(330U, cfg.profiles[0].hall[16].full_travel_cmm);

    /* 驗證 OUT 0x18 Fn1 層 SOCD + inputBothOnBottomOut=1 */
    const uint8_t out_akc_fn1_socd[] = {1U,
                                        CFW_WOOT_MAGIC_0,
                                        CFW_WOOT_MAGIC_1,
                                        0x18U,
                                        0x01U,
                                        0x0EU,
                                        0x00U,
                                        0x0AU,
                                        0x0CU,
                                        0x2AU,
                                        0x06U,
                                        0x08U,
                                        0x63U,
                                        0x10U,
                                        0x04U,
                                        0x18U,
                                        0x01U,
                                        0x40U,
                                        0x61U,
                                        0x48U,
                                        0x01U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_akc_fn1_socd,
                                                                 sizeof(out_akc_fn1_socd), resp,
                                                                 sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(1U, cfg.profiles[0].keymap.socd_pair_count);
    CFW_ASSERT_EQ_UINT(1U, cfg.profiles[0].keymap.socd_pairs[0].layer);
    CFW_ASSERT_TRUE(cfg.profiles[0].keymap.socd_pairs[0].input_both_bottom_out);

    /* 驗證 OUT 0x16 多層 RGB 特效（Layer 1=Wave + Layer 2=AnalogTouch 疊加） */
    const uint8_t out_rgb_multi[] = {
        1U,
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        0x16U,
        0x01U,
        0x0EU,
        0x00U,
        0x22U,
        0x0CU, /* f4: effectsV2 (len 12) */
        0x0AU,
        0x04U,
        0x0AU,
        0x02U,
        0x08U,
        0x01U, /* layer 1: wave(Navy) */
        0x0AU,
        0x04U,
        0x3AU,
        0x02U,
        0x08U,
        0x0AU, /* layer 2: analog_touch(base=10) */
    };
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_rgb_multi, sizeof(out_rgb_multi),
                                                    resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT((uint32_t)CFW_RGB_EFFECT_WAVE, (uint32_t)cfg.profiles[0].rgb.effect);
    CFW_ASSERT_EQ_UINT((uint32_t)CFW_RGB_EFFECT_ANALOG_TOUCH,
                       (uint32_t)cfg.profiles[0].rgb.overlay_effect);

    /* 驗證 Gamepad Rudder(0x78+26) -> Slider(byte 9) 與 Z1/Z2 雙向軸 */
    cfg.profiles[0].gamepad.map[0] = (uint8_t)(0x78U + 26U); /* Rudder */
    cfg.profiles[0].gamepad.map[1] = (uint8_t)(0x78U + 29U); /* Z2 (+) */
    gp_states[0].travel_cmm = 400U;
    gp_states[1].travel_cmm = 400U;
    cfw_woot_build_gamepad_report(&cfg.profiles[0].gamepad, gp_states, gp_pressed, gp_rep);
    CFW_ASSERT_EQ_UINT(255U, gp_rep[9]); /* Slider = Rudder 255 */
    CFW_ASSERT_EQ_UINT(255U, gp_rep[5]); /* Z 軸正向滿推 255 */

    /* 驗證非 Default namespace (bits6..7 = 1) 或越界 profile index 絕不覆寫 Profile 0 */
    uint8_t saved_meta_len = cfg.profiles[0].meta_len;
    const uint8_t out_linked_meta[] = {1U,
                                       CFW_WOOT_MAGIC_0,
                                       CFW_WOOT_MAGIC_1,
                                       0x1AU,
                                       (uint8_t)(0x01U | (1U << 6)),
                                       0x04U,
                                       0x00U,
                                       0x0AU,
                                       0x02U,
                                       'X',
                                       'Y'};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_linked_meta, sizeof(out_linked_meta),
                                                    resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(saved_meta_len, cfg.profiles[0].meta_len);

    /* 驗證 cmd=38 (RELOAD_PROFILE / Discard) 應標記 reload_requested 並清除 save_requested/deferred */
    ctx.save_requested = true;
    ctx.deferred_event_mask = 0x10U;
    const uint8_t reload_req[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 38U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, reload_req, sizeof(reload_req),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(ctx.reload_requested);
    CFW_ASSERT_TRUE(!ctx.save_requested);
    CFW_ASSERT_EQ_UINT(0U, ctx.deferred_event_mask);

    /* 驗證惡意 32-bit 溢位長度 varint (0xFFFFFFFC) 不會導致 Protobuf 解析器回繞死鎖 */
    const uint8_t malformed_pb[] = {1U,
                                    CFW_WOOT_MAGIC_0,
                                    CFW_WOOT_MAGIC_1,
                                    0x17U,
                                    0x00U,
                                    0x06U,
                                    0x00U,
                                    0x0AU,
                                    0xFCU,
                                    0xFFU,
                                    0xFFU,
                                    0xFFU,
                                    0x0FU};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, malformed_pb, sizeof(malformed_pb), resp,
                                                    sizeof(resp), &resp_len));

    /* GetCmdLog (0xB3) 應穩定回傳 <= 63 bytes 且不溢位 */
    const uint8_t log_req[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_GET_CMD_LOG, 1U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, log_req, sizeof(log_req), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);
    CFW_ASSERT_TRUE(resp_len <= 63U);
    CFW_ASSERT_TRUE(resp[7] > 0U);
}

static void test_woot_linked_profiles_and_events(void) {
    cfw_config_blob_t cfg;
    cfw_config_load_defaults(&cfg);
    cfg.active_profile = 2U; /* 手動使用 Default Profile 2 */
    cfw_keymap_runtime_t km_rt;
    cfw_keymap_runtime_init(&km_rt);
    cfw_rgb_state_t rgb;
    cfw_rgb_state_init(&rgb);

    cfw_woot_ctx_t ctx;
    cfw_woot_init(&ctx, CFW_USB_VID, CFW_USB_PID, &cfg, &km_rt, &rgb);

    uint8_t resp[256];
    size_t resp_len = 0U;

    /* 1. 初始 Linked Profile 數應為 0，Default 應為 4 */
    const uint8_t get_cnt_linked[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 62U, 1U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_packet(&ctx, get_cnt_linked, sizeof(get_cnt_linked), resp,
                                             sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, resp[7]);

    /* 2. 驗證 cmd=76 按位訂閱過濾：僅訂閱 LinkedAppChanged (field 4) 不應彈出 ProfileChanged */
    const uint8_t sub_linked[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 76U, 4U, 1U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, sub_linked, sizeof(sub_linked),
                                                          resp, sizeof(resp), &resp_len));
    cfw_woot_notify_profile_changed(&ctx);
    uint8_t ev_pkt[64];
    size_t ev_len = 0U;
    CFW_ASSERT_TRUE(!cfw_woot_pop_event_packet(&ctx, ev_pkt, sizeof(ev_pkt), &ev_len));
    const uint8_t sub_prof[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 76U, 1U, 1U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, sub_prof, sizeof(sub_prof), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(cfw_woot_pop_event_packet(&ctx, ev_pkt, sizeof(ev_pkt), &ev_len));
    CFW_ASSERT_EQ_UINT(0x0AU, ev_pkt[4]); /* field 1: ProfileChangedEvent */

    /* 3. 建立 Linked Profile 0 (cmd=64, idx=0, ns=1) 並驗證觸發 LinkedAppChangedEvent */
    const uint8_t create_lp0[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 64U, 0U, 1U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, create_lp0, sizeof(create_lp0),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);
    CFW_ASSERT_EQ_UINT(1U, cfg.linked_profile_count);

    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_packet(&ctx, get_cnt_linked, sizeof(get_cnt_linked), resp,
                                             sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(1U, resp[7]);

    /* 落盤前事件應暫緩，完成批次落盤 flush 後才推送，避免背景服務撞上 Flash 寫入超時 */
    CFW_ASSERT_TRUE(!cfw_woot_pop_event_packet(&ctx, ev_pkt, sizeof(ev_pkt), &ev_len));
    cfw_woot_flush_deferred_events(&ctx);
    CFW_ASSERT_TRUE(cfw_woot_pop_event_packet(&ctx, ev_pkt, sizeof(ev_pkt), &ev_len));
    CFW_ASSERT_EQ_UINT(33U, ev_len);
    CFW_ASSERT_EQ_UINT(1U, ev_pkt[0]);
    CFW_ASSERT_EQ_UINT(0xEEU, ev_pkt[1]);
    CFW_ASSERT_EQ_UINT(2U, ev_pkt[2]);
    CFW_ASSERT_EQ_UINT(0x22U, ev_pkt[4]); /* field 4: LinkedAppChangedEvent */
    CFW_ASSERT_EQ_UINT(0x00U, ev_pkt[5]);

    /* 4. 寫入 Linked Profile 0 的 Tachyon Mode (OUT 0x11, ns=1) 不影響 Default Profile 0 */
    const uint8_t out_lp0_tach[] = {1U,
                                    CFW_WOOT_MAGIC_0,
                                    CFW_WOOT_MAGIC_1,
                                    0x11U,
                                    (uint8_t)(0x01U | (1U << 6)),
                                    0x04U,
                                    0x00U,
                                    0x0AU,
                                    0x02U,
                                    0x28U,
                                    0x01U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_lp0_tach, sizeof(out_lp0_tach), resp,
                                                    sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, cfg.profiles[0].tachyon_mode);
    CFW_ASSERT_EQ_UINT(1U, cfg.linked_profiles[0].tachyon_mode);

    /* 5. 透過 OUT 0x2C (profileExtended) 寫入 osu!.exe LinkedAppProfile 到 Linked Profile 0 */
    const uint8_t osu_pb[] = {0x0AU, 0x04U, 'o', 's', 'u', '!', 0x12U, 0x0AU, 0x0AU,
                              0x08U, 'o',   's', 'u', '!', '.', 'e',   'x',   'e'};
    uint8_t out_link_app[10U + sizeof(osu_pb)];
    out_link_app[0] = 1U;
    out_link_app[1] = CFW_WOOT_MAGIC_0;
    out_link_app[2] = CFW_WOOT_MAGIC_1;
    out_link_app[3] = 0x2CU;
    out_link_app[4] = (uint8_t)(0x01U | (1U << 6)); /* save=1, idx=0, ns=1 */
    out_link_app[5] = 0U;                           /* appIdx=0 */
    out_link_app[6] = 0U;                           /* additional_lo */
    out_link_app[7] = 0U;                           /* additional_hi */
    out_link_app[8] = (uint8_t)sizeof(osu_pb);
    out_link_app[9] = 0U;
    memcpy(&out_link_app[10], osu_pb, sizeof(osu_pb));
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_link_app, sizeof(out_link_app), resp,
                                                    sizeof(resp), &resp_len));
    cfw_woot_flush_deferred_events(&ctx);
    CFW_ASSERT_TRUE(cfw_woot_pop_event_packet(&ctx, ev_pkt, sizeof(ev_pkt), &ev_len));
    CFW_ASSERT_EQ_UINT(0x22U, ev_pkt[4]);

    /* 驗證 cmd=86 (getLinkedAppCount) 與 cmd=87 (getLinkedAppProfiles) 完整讀回 */
    const uint8_t get_app_cnt[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 86U, 0U, 1U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_app_cnt, sizeof(get_app_cnt),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(1U, resp[7]);

    const uint8_t get_app0[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 87U, 0U, 1U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_app0, sizeof(get_app0), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT((uint32_t)sizeof(osu_pb), resp[5]);
    CFW_ASSERT_EQ_INT(0, memcmp(&resp[7], osu_pb, sizeof(osu_pb)));

    /* 6. 背景服務切換至 Linked Profile 0 (cmd=84, idx=0, ns=1) */
    const uint8_t set_lp0[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 84U, 0U, 1U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, set_lp0, sizeof(set_lp0), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);

    /* 確認生效 Profile 為 Linked 0，但手動 Default active_profile 仍維持 2 */
    uint8_t eff_slot = 0U;
    const cfw_user_profile_t *eff = cfw_woot_get_effective_profile(&ctx, &eff_slot);
    CFW_ASSERT_TRUE(eff == &cfg.linked_profiles[0]);
    CFW_ASSERT_EQ_UINT(CFW_MAX_PROFILES, eff_slot);
    CFW_ASSERT_EQ_UINT(2U, cfg.active_profile);

    /* 確認 cmd=11 (getCurrentProfile) 回傳 2 bytes [0, 1]，cmd=85 回 [0, 1] 且 Heartbeat ns=1 */
    const uint8_t get_cur_p[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 11U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_cur_p, sizeof(get_cur_p), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(2U, resp[5]);
    CFW_ASSERT_EQ_UINT(0U, resp[7]);
    CFW_ASSERT_EQ_UINT(1U, resp[8]);

    const uint8_t get_lpid[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 85U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_lpid, sizeof(get_lpid), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(2U, resp[5]);
    CFW_ASSERT_EQ_UINT(0U, resp[7]);
    CFW_ASSERT_EQ_UINT(1U, resp[8]);

    /* 驗證 Per-Profile save_tracker (cmd=72)：存在回 4B 且不存在 Linked Profile 回空 body */
    const uint8_t get_st_lp0[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 72U, 0U, 1U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_st_lp0, sizeof(get_st_lp0),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(4U, resp[5]);
    CFW_ASSERT_TRUE(resp[7] >= 2U); /* 已透過 OUT 0x11 / 0x2C 遞增 */
    const uint8_t get_st_missing[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 72U, 3U, 1U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_packet(&ctx, get_st_missing, sizeof(get_st_missing), resp,
                                             sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, resp[5]);

    const uint8_t hb_req[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 73U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, hb_req, sizeof(hb_req), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, resp[8]);  /* f1: idx=0 */
    CFW_ASSERT_EQ_UINT(1U, resp[14]); /* f4: ns=1 (Linked) */

    /* 確認彈出 ProfileChangedEvent */
    CFW_ASSERT_TRUE(cfw_woot_pop_event_packet(&ctx, ev_pkt, sizeof(ev_pkt), &ev_len));
    CFW_ASSERT_EQ_UINT(0x0AU, ev_pkt[4]); /* field 1: ProfileChangedEvent */

    /* 7. 切出 osu!.exe：背景服務發送 cmd=84 (0xFF, 0xFF) 應立刻還原 Default Profile 2 */
    const uint8_t clear_lp[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 84U, 0xFFU, 0xFFU, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, clear_lp, sizeof(clear_lp), resp,
                                                          sizeof(resp), &resp_len));
    eff = cfw_woot_get_effective_profile(&ctx, &eff_slot);
    CFW_ASSERT_TRUE(eff == &cfg.profiles[2]);
    CFW_ASSERT_EQ_UINT(2U, eff_slot);
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_lpid, sizeof(get_lpid), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, resp[5]);

    /* 8. 驗證 OUT 0x2C 非尾端刪除（保留 index 1，刪 index 0 時 count 仍為 2）與 260B 長路徑零截斷 */
    uint8_t out_app1[10U + 260U];
    out_app1[0] = 4U;
    out_app1[1] = CFW_WOOT_MAGIC_0;
    out_app1[2] = CFW_WOOT_MAGIC_1;
    out_app1[3] = 0x2CU;
    out_app1[4] = (uint8_t)(0x01U | (1U << 6));
    out_app1[5] = 1U; /* appIdx = 1 */
    out_app1[6] = 0U;
    out_app1[7] = 0U;
    out_app1[8] = (uint8_t)(260U & 0xFFU);
    out_app1[9] = (uint8_t)(260U >> 8);
    memset(&out_app1[10], 'A', 260U);
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, out_app1, sizeof(out_app1),
                                                                 resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(2U, cfg.linked_apps[0].count);
    CFW_ASSERT_EQ_UINT(260U, cfg.linked_apps[0].lengths[1]);

    const uint8_t del_app0[10] = {
        1U, CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 0x2CU, (uint8_t)(0x01U | (1U << 6)), 0U, 0U, 0U, 0U,
        0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, del_app0, sizeof(del_app0),
                                                                 resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(2U, cfg.linked_apps[0].count); /* index 1 仍在，count 不得誤截為 0 */

    const uint8_t del_app1[10] = {
        1U, CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 0x2CU, (uint8_t)(0x01U | (1U << 6)), 1U, 0U, 0U, 0U,
        0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, del_app1, sizeof(del_app1),
                                                                 resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, get_app_cnt, sizeof(get_app_cnt),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, resp[7]);

    /* 9. 驗證刪除排在前面之 Linked Profile 時，正在啟用的 linked_profile_idx 正確左移 */
    const uint8_t create_lp1[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 64U, 1U, 1U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, create_lp1, sizeof(create_lp1),
                                                          resp, sizeof(resp), &resp_len));
    const uint8_t set_lp1[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 84U, 1U, 1U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, set_lp1, sizeof(set_lp1), resp,
                                                          sizeof(resp), &resp_len));
    const uint8_t del_lp0[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 63U, 0U, 1U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, del_lp0, sizeof(del_lp0), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(1U, cfg.linked_profile_count);
    CFW_ASSERT_TRUE(ctx.linked_profile_active);
    CFW_ASSERT_EQ_UINT(0U, ctx.linked_profile_idx); /* 原先 idx=1 正確左移至 0 */

    /* 刪除正啟用中的 Linked Profile 0 -> 應立即取消覆寫並還原 Default */
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, del_lp0, sizeof(del_lp0), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, cfg.linked_profile_count);
    CFW_ASSERT_TRUE(!ctx.linked_profile_active);

    /* 驗證退訂未知事件 (a0=8, a1=0) 不會誤清既有事件訂閱 */
    const uint8_t unsub_unknown[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 76U, 8U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_packet(&ctx, unsub_unknown, sizeof(unsub_unknown), resp,
                                             sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE((ctx.event_sub_mask & (1U << 4)) != 0U);

    /* 驗證 cmd=50 回讀 140B 大型 RGB effectsV2 不被舊 128B 緩衝區截斷 */
    cfg.profiles[0].rgb.woot_effects_len = 140U;
    memset(cfg.profiles[0].rgb.woot_effects_pb, 0x42U, 140U);
    const uint8_t get_rgb_core[7] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 50U, 0U, 0U, 0U, 0U};
    uint8_t big_rgb_resp[260];
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_packet(&ctx, get_rgb_core, sizeof(get_rgb_core), big_rgb_resp,
                                             sizeof(big_rgb_resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, big_rgb_resp[4]);
    CFW_ASSERT_TRUE(big_rgb_resp[5] > 150U);

    /* 10. 驗證 OUT 0x14 空 payload 清除 Fn2 層，以及 OUT 0x28 3.00mm(60 steps) 墊片 + 快取同步 */
    cfg.profiles[0].keymap.keys[0].fn2_keycode = 0x04U;
    const uint8_t clear_fn2[10] = {
        1U, CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 0x14U, 0x01U, 2U, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_output_packet(&ctx, clear_fn2, sizeof(clear_fn2),
                                                                 resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_KEYCODE_TRANSPARENT, cfg.profiles[0].keymap.keys[0].fn2_keycode);

    const uint8_t out_sc_spacer60[] = {
        1U,
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        0x28U,
        0x01U,
        0x06U,
        0x00U,
        0x12U,
        0x04U,
        0x08U,
        0U,
        0x18U,
        60U}; /* Lekker 4.00mm - 3.00mm(60 steps) = 1.00mm(100 cmm) */
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_sc_spacer60, sizeof(out_sc_spacer60),
                                                    resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(100U, cfg.profiles[0].hall[0].full_travel_cmm);
    CFW_ASSERT_EQ_UINT(100U, ctx.global_act_cmm[0]); /* 全域快取同步更新 */
}

static cfw_scan_timing_diag_t g_test_scan_diag = {
    .settle_col_cycles = CFW_MATRIX_SETTLE_COL_CYCLES,
    .settle_mux_cycles = CFW_MATRIX_SETTLE_MUX_CYCLES,
    .adc_sampletime = 1U,
    .adc_div = 8U,
    .col_settle_us = 70UL,
    .col_cb_us = 28UL,
    .mux_settle_us = 47UL,
    .adc_conv_us = 45UL,
};

static bool test_scan_timing_apply_cb(uint16_t col_cyc, uint16_t mux_cyc, uint8_t stime) {
    g_test_scan_diag.settle_col_cycles = col_cyc;
    g_test_scan_diag.settle_mux_cycles = mux_cyc;
    g_test_scan_diag.adc_sampletime = stime;
    return true;
}

static void test_woot_bench_stats_and_all_raw_adc(void) {
    cfw_config_blob_t cfg;
    cfw_keymap_runtime_t km_rt;
    cfw_rgb_state_t rgb_st;
    cfw_woot_ctx_t ctx;
    uint16_t raw_adc[CFW_MATRIX_SITES];
    cfw_hall_calibration_t cal[CFW_MATRIX_KEY_COUNT];
    cfw_hall_key_state_t hall[CFW_MATRIX_KEY_COUNT];

    cfw_config_load_defaults(&cfg);
    cfw_keymap_runtime_init(&km_rt);
    cfw_rgb_state_init(&rgb_st);
    cfw_woot_init(&ctx, CFW_USB_VID, CFW_USB_PID, &cfg, &km_rt, &rgb_st);

    memset(raw_adc, 0, sizeof(raw_adc));
    for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        cfw_hall_cal_init(&cal[k], true);
        cfw_hall_state_init(&hall[k]);
        cal[k].baseline_adc = (uint16_t)(2200U + k);
        cal[k].bottom_adc = (uint16_t)(1200U + k);
        hall[k].travel_cmm = (uint16_t)(k * 5U);
        raw_adc[k] = (uint16_t)(2100U + k);
    }
    cfw_woot_bind_diagnostics(&ctx, raw_adc, cal, hall);

    /* 餵入不同耗時樣本驗證拆解與 8 區間直方圖 */
    cfw_woot_record_scan_breakdown_us(&ctx, 95UL, 80UL, 15UL);
    cfw_woot_record_scan_breakdown_us(&ctx, 115UL, 95UL, 20UL);
    cfw_woot_record_scan_breakdown_us(&ctx, 180UL, 130UL, 50UL);
    cfw_woot_record_scan_breakdown_us(&ctx, 280UL, 175UL, 105UL);
    cfw_woot_record_scan_breakdown_us(&ctx, 320UL, 180UL, 140UL);

    uint8_t resp[260];
    size_t resp_len = 0U;
    const uint8_t req_bench[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_GET_BENCH_STATS, 1U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_bench, sizeof(req_bench), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);
    CFW_ASSERT_EQ_UINT(56U, resp[5]);
    /* min=95, max=320, window_frames=5 */
    uint32_t min_us = (uint32_t)resp[7] | ((uint32_t)resp[8] << 8) | ((uint32_t)resp[9] << 16) |
                      ((uint32_t)resp[10] << 24);
    uint32_t max_us = (uint32_t)resp[11] | ((uint32_t)resp[12] << 8) | ((uint32_t)resp[13] << 16) |
                      ((uint32_t)resp[14] << 24);
    uint32_t win_frames = (uint32_t)resp[27] | ((uint32_t)resp[28] << 8) |
                          ((uint32_t)resp[29] << 16) | ((uint32_t)resp[30] << 24);
    CFW_ASSERT_EQ_UINT(95UL, min_us);
    CFW_ASSERT_EQ_UINT(320UL, max_us);
    CFW_ASSERT_EQ_UINT(5UL, win_frames);
    /* a0=1 後視窗應已歸零 */
    CFW_ASSERT_EQ_UINT(0UL, ctx.perf.window_frames);
    CFW_ASSERT_EQ_UINT(0UL, ctx.perf.window_max_scan_us);

    /* 測試 GET_ALL_RAW_ADC (0xB5) 回傳 61*2 = 122 bytes：baseline(a0=1) 與 travel(a0=2) */
    const uint8_t req_base[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_GET_ALL_RAW_ADC, 1U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_base, sizeof(req_base), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);
    CFW_ASSERT_EQ_UINT(CFW_MATRIX_KEY_COUNT * 2U, resp[5]);
    uint16_t b0 = (uint16_t)resp[7] | (uint16_t)((uint16_t)resp[8] << 8);
    uint16_t b10 = (uint16_t)resp[7 + 20] | (uint16_t)((uint16_t)resp[8 + 20] << 8);
    CFW_ASSERT_EQ_UINT(2200U, b0);
    CFW_ASSERT_EQ_UINT(2210U, b10);

    const uint8_t req_trv[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_GET_ALL_RAW_ADC, 2U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_trv, sizeof(req_trv), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);
    uint16_t t5 = (uint16_t)resp[7 + 10] | (uint16_t)((uint16_t)resp[8 + 10] << 8);
    CFW_ASSERT_EQ_UINT(25U, t5);

    /* 驗證 cfw_woot_gamepad_has_mapping 快路徑偵測 */
    CFW_ASSERT_TRUE(!cfw_woot_gamepad_has_mapping(&cfg.profiles[0].gamepad));
    cfg.profiles[0].gamepad.map[16] = 0x85U; /* W -> LS_Up */
    CFW_ASSERT_TRUE(cfw_woot_gamepad_has_mapping(&cfg.profiles[0].gamepad));

    /* 驗證 SCAN_TIMING (0xB6) 讀取拆解、RAM-Only 套用、越界拒絕與歸零還原 */
    cfw_woot_bind_scan_timing(&ctx, &g_test_scan_diag, test_scan_timing_apply_cb);
    const uint8_t req_st_get[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_SCAN_TIMING, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_st_get, sizeof(req_st_get),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);
    CFW_ASSERT_EQ_UINT(24U, resp[5]);

    /* 套用 3.0 µs / 0.6 µs / 1.5 cyc (a1=30, a2=6, a3=0) */
    const uint8_t req_st_set[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_SCAN_TIMING, 1U, 30U, 6U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_st_set, sizeof(req_st_set),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);
    CFW_ASSERT_EQ_UINT(648U, g_test_scan_diag.settle_col_cycles);
    CFW_ASSERT_EQ_UINT(130U, g_test_scan_diag.settle_mux_cycles);
    CFW_ASSERT_EQ_UINT(0U, g_test_scan_diag.adc_sampletime);

    /* 越界參數 (col=0.5µs < 1.0µs) 必須拒絕 */
    const uint8_t req_st_bad[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_SCAN_TIMING, 1U, 5U, 6U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_st_bad, sizeof(req_st_bad),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_ERROR, resp[4]);

    /* a1=0, a2=0 恢復預設值 */
    const uint8_t req_st_rst[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_SCAN_TIMING, 1U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_st_rst, sizeof(req_st_rst),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);
    CFW_ASSERT_EQ_UINT(CFW_MATRIX_SETTLE_COL_CYCLES, g_test_scan_diag.settle_col_cycles);

    /* 驗證 GET_THERMAL_INFO (0xB7) 16B 溫壓遙測回應 */
    cfw_hall_thermal_ctx_t th;
    cfw_hall_thermal_init(&th);
    th.cur_temp_c_x10 = 385;
    th.ref_temp_c_x10 = 310;
    th.cur_vdda_mv = 3288U;
    th.ref_vdda_mv = 3300U;
    th.common_shift_lsb = -3;
    th.span_scale_permille = 988U;
    th.update_count = 42UL;
    cfw_woot_bind_thermal(&ctx, &th);
    const uint8_t req_th[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_GET_THERMAL_INFO, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_th, sizeof(req_th), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);
    CFW_ASSERT_EQ_UINT(16U, resp[5]);
    uint16_t cur_t_u16 = (uint16_t)resp[7] | (uint16_t)((uint16_t)resp[8] << 8);
    uint16_t scale_u16 = (uint16_t)resp[17] | (uint16_t)((uint16_t)resp[18] << 8);
    CFW_ASSERT_EQ_UINT(385U, cur_t_u16);
    CFW_ASSERT_EQ_UINT(988U, scale_u16);

    /* Round 1 審查回歸：0xB4 拒絕 a0=2、重置後首幀重播視窗 EMA、0xB6 拒絕無效 a3 */
    const uint8_t req_b4_bad[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_GET_BENCH_STATS, 2U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_b4_bad, sizeof(req_b4_bad),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_ERROR, resp[4]);

    cfw_woot_reset_bench_window(&ctx);
    cfw_woot_record_scan_breakdown_us(&ctx, 180UL, 179UL, 1UL);
    CFW_ASSERT_EQ_UINT(180UL, ctx.perf.avg_scan_us);
    CFW_ASSERT_EQ_UINT(179UL, ctx.perf.hw_scan_avg_us);
    CFW_ASSERT_EQ_UINT(1UL, ctx.perf.sw_post_avg_us);

    const uint8_t req_b6_bad_a3[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_SCAN_TIMING, 1U, 0U, 0U, 7U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_packet(&ctx, req_b6_bad_a3, sizeof(req_b6_bad_a3), resp,
                                             sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_ERROR, resp[4]);

    /* 驗證所有自定義修改類 Feature 指令均遞增 write_seq 與 save_tracker 並同步更新 release_cmm */
    uint32_t seq = ctx.write_seq;
    uint32_t st0 = cfg.profiles[0].save_tracker;
    const uint8_t req_set_hall[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_SET_KEY_HALL, 0U, 0x01U, 80U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_set_hall, sizeof(req_set_hall),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);
    CFW_ASSERT_TRUE(ctx.write_seq > seq);
    CFW_ASSERT_TRUE(cfg.profiles[0].save_tracker > st0);
    CFW_ASSERT_EQ_UINT(65U, cfg.profiles[0].hall[0].release_cmm);

    seq = ctx.write_seq;
    const uint8_t req_set_tach[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_SET_TACHYON, 1U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_set_tach, sizeof(req_set_tach),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(ctx.write_seq > seq);

    seq = ctx.write_seq;
    const uint8_t req_set_rappy[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_SET_RAPPY_PAIR, 0U, 29U, 31U, 0x85U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_packet(&ctx, req_set_rappy, sizeof(req_set_rappy), resp,
                                             sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(ctx.write_seq > seq);

    seq = ctx.write_seq;
    uint8_t req_set_curve[7U + 12U] = {CFW_WOOT_MAGIC_0,
                                       CFW_WOOT_MAGIC_1,
                                       CFW_WOOT_CMD_SET_ANALOG_CURVE,
                                       0U,
                                       0U,
                                       0U,
                                       0U,
                                       0U,
                                       0U,
                                       0U,
                                       100U,
                                       0U,
                                       128U,
                                       200U,
                                       0U,
                                       200U,
                                       144U,
                                       1U,
                                       255U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_packet(&ctx, req_set_curve, sizeof(req_set_curve), resp,
                                             sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(ctx.write_seq > seq);
}

static void test_woot_gamepad_disable_soft_reset_and_force_8k(void) {
    cfw_config_blob_t cfg;
    cfw_config_load_defaults(&cfg);
    cfg.gamepad_mode = 2U; /* Classic Gamepad */

    cfw_woot_ctx_t ctx;
    cfw_woot_init(&ctx, CFW_USB_VID, cfw_usb_pid_for_gamepad_mode(cfg.gamepad_mode), &cfg, NULL,
                  NULL);

    uint8_t resp[64];
    size_t resp_len = 0U;

    /* 模擬 Wootility 關閉 Gamepad Mode（usb_mode=2 NoGamepad）並帶 force_fs=1, gp_poll=0 */
    const uint8_t out_no_gp[] = {
        1U,
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        0x07U,
        0x08U, /* byte 0: bit3=ForceFS=1, bit4=0 (NKRO) */
        0x00U,
        0x00U,
        0x00U,
        0x11U,
        0x00U,
        (uint8_t)(2U << 1), /* byte 6: usb_mode=2 (NoGamepad), gp_poll=0 (4ms) */
    };
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_no_gp, sizeof(out_no_gp), resp,
                                                    sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, cfg.gamepad_mode);
    CFW_ASSERT_TRUE(ctx.save_requested);
    CFW_ASSERT_TRUE(ctx.soft_reset_requested);
    CFW_ASSERT_TRUE(!ctx.reload_requested);
#if defined(CFW_USB_FORCE_8K) && CFW_USB_FORCE_8K
    CFW_ASSERT_EQ_UINT(8000U, cfg.polling_rate_hz);
    CFW_ASSERT_EQ_UINT(1U, cfg.hs_mode);
    CFW_ASSERT_EQ_UINT(0U, cfg.usb_force_fs);
#else
    /* ForceFS=1 -> 1000 Hz (bInterval=4) */
    CFW_ASSERT_EQ_UINT(1U, cfg.usb_force_fs);
    CFW_ASSERT_EQ_UINT(1000U, cfg.polling_rate_hz);
    CFW_ASSERT_EQ_UINT(4U, cfw_usb_polling_to_hs_binterval(cfg.polling_rate_hz));

    /* 再由 Wootility Settings 切回 8000 Hz (ForceFS=0, 即使 Gamepad=NoGamepad & gp_poll=1) */
    ctx.soft_reset_requested = false;
    const uint8_t out_8k[] = {
        1U,
        CFW_WOOT_MAGIC_0,
        CFW_WOOT_MAGIC_1,
        0x07U,
        0x00U, /* byte 0: bit3=ForceFS=0 (8000 Hz), bit4=0 (NKRO) */
        0x00U,
        0x00U,
        0x00U,
        0x11U,
        0x00U,
        (uint8_t)((2U << 1) | (1U << 3)), /* byte 6: usb_mode=2 (NoGamepad), gp_poll=1 */
    };
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK,
                      cfw_woot_handle_output_packet(&ctx, out_8k, sizeof(out_8k), resp,
                                                    sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(0U, cfg.usb_force_fs);
    CFW_ASSERT_EQ_UINT(8000U, cfg.polling_rate_hz);
    CFW_ASSERT_EQ_UINT(1U, cfw_usb_polling_to_hs_binterval(cfg.polling_rate_hz));
    CFW_ASSERT_TRUE(ctx.soft_reset_requested);
#endif

    /* Wootility 緊接送出 SOFT_RESET (cmd 25)：絕不可清除 save_requested 或觸發 reload_requested */
    const uint8_t req_soft[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_SOFT_RESET, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_soft, sizeof(req_soft), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_WOOT_WIRE_SUCCESS, resp[4]);
    CFW_ASSERT_TRUE(ctx.save_requested);
    CFW_ASSERT_TRUE(ctx.soft_reset_requested);
    CFW_ASSERT_TRUE(!ctx.reload_requested);

    /* 讀回 DEVICE_SETTINGS (cmd 19)：確認 usb_mode == 2 (NoGamepad) */
    const uint8_t req_ds[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_GET_DEVICE_SETTINGS, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_ds, sizeof(req_ds), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(7U, resp[5]);
    CFW_ASSERT_EQ_UINT(2U, (uint8_t)((resp[7U + 6U] >> 1) & 0x03U));
#if defined(CFW_USB_FORCE_8K) && CFW_USB_FORCE_8K
    CFW_ASSERT_EQ_UINT(0U, (uint8_t)(resp[7U] & 0x08U));
    CFW_ASSERT_EQ_UINT(2U, (uint8_t)((resp[7U + 6U] >> 3) & 0x03U));
#endif

    /* 驗證 NoGamepad 動態 PID（base | 2）與 IF0 Vendor 0xFF00 描述子（不向 OS 註冊手把） */
    uint16_t expected_no_gp_pid = (uint16_t)((CFW_USB_PID & 0xFFF0U) | 0x0002U);
    CFW_ASSERT_EQ_UINT(expected_no_gp_pid, cfw_usb_pid_for_gamepad_mode(0U));
    size_t dlen = 0U;
    const uint8_t *ddesc = cfw_usb_get_device_desc_for_mode(0U, &dlen);
    CFW_ASSERT_EQ_UINT(18U, dlen);
    CFW_ASSERT_EQ_UINT(expected_no_gp_pid, (uint16_t)(ddesc[10] | ((uint16_t)ddesc[11] << 8)));

    size_t rlen = 0U;
    const uint8_t *if0_no_gp = cfw_usb_get_hid_report_desc_for_mode(0U, 0U, &rlen);
    CFW_ASSERT_TRUE(if0_no_gp != NULL && rlen >= 3U);
    CFW_ASSERT_EQ_UINT(0x06U, if0_no_gp[0]); /* Usage Page (Vendor) */
    CFW_ASSERT_EQ_UINT(0x00U, if0_no_gp[1]);
    CFW_ASSERT_EQ_UINT(0xFFU, if0_no_gp[2]);

    size_t clen = 0U;
    const uint8_t *cdesc = cfw_usb_get_config_desc_ex(8000U, 0U, &clen);
    CFW_ASSERT_TRUE(cdesc != NULL && clen >= 59U);
    CFW_ASSERT_EQ_UINT((uint16_t)rlen, (uint16_t)(cdesc[25] | ((uint16_t)cdesc[26] << 8)));
    CFW_ASSERT_EQ_UINT(1U, cdesc[58]); /* IF1 Keyboard bInterval = 1 (8000 Hz) */

    /* 驗證 RELOAD_PROFILE (cmd 38) 仍維持原本行為：清除 save_requested 並設定 reload_requested */
    const uint8_t req_reload[7] = {
        CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_RELOAD_PROFILE, 0U, 0U, 0U, 0U};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, req_reload, sizeof(req_reload),
                                                          resp, sizeof(resp), &resp_len));
    CFW_ASSERT_TRUE(ctx.reload_requested);
    CFW_ASSERT_TRUE(!ctx.save_requested);
}

int main(void) {
    printf("執行 Wootility 60HE (v2) 協定與 USB 描述子核心單元測試...\n");
    CFW_RUN_TEST(test_woot_handshake_serial_and_update_mode);
    CFW_RUN_TEST(test_woot_rgb_hall_config_and_analog_report);
    CFW_RUN_TEST(test_woot_usb_descriptors_integrity);
    CFW_RUN_TEST(test_woot_rejects_invalid_and_unsupported);
    CFW_RUN_TEST(test_woot_60he_v2_tachyon_polling_rappy_dks_and_perf);
    CFW_RUN_TEST(test_woot_linked_profiles_and_events);
    CFW_RUN_TEST(test_woot_bench_stats_and_all_raw_adc);
    CFW_RUN_TEST(test_woot_gamepad_disable_soft_reset_and_force_8k);
    CFW_TEST_SUMMARY();
}
