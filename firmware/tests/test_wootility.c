#include "cfw/board_config.h"
#include "cfw/version.h"
#include "cfw/wootility.h"
#include "test_harness.h"

static void test_woot_ping_and_version(void) {
    cfw_woot_ctx_t ctx;
    cfw_woot_init(&ctx, CFW_USB_VID, CFW_USB_PID);

    uint8_t resp[CFW_WOOT_REPORT_SIZE];
    size_t resp_len = 0U;

    const uint8_t ping_req[3] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_PING};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, ping_req, sizeof(ping_req), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(8U, resp_len);
    CFW_ASSERT_EQ_UINT(CFW_WOOT_CMD_PING, resp[2]);
    CFW_ASSERT_EQ_UINT(0x01U, resp[3]);

    const uint8_t ver_req[3] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, CFW_WOOT_CMD_GET_VERSION};
    CFW_ASSERT_EQ_INT(CFW_WOOT_OK, cfw_woot_handle_packet(&ctx, ver_req, sizeof(ver_req), resp,
                                                          sizeof(resp), &resp_len));
    CFW_ASSERT_EQ_UINT(CFW_VERSION_MAJOR, resp[3]);
    CFW_ASSERT_EQ_UINT(CFW_VERSION_MINOR, resp[4]);
    CFW_ASSERT_EQ_UINT(CFW_VERSION_PATCH, resp[5]);
    CFW_ASSERT_EQ_UINT(CFW_MATRIX_KEY_COUNT, resp[6]);
}

static void test_woot_rejects_invalid_packets(void) {
    cfw_woot_ctx_t ctx;
    cfw_woot_init(&ctx, CFW_USB_VID, CFW_USB_PID);

    uint8_t resp[CFW_WOOT_REPORT_SIZE];
    size_t resp_len = 0U;

    const uint8_t bad_magic[3] = {0x00U, 0x00U, CFW_WOOT_CMD_PING};
    CFW_ASSERT_EQ_INT(
        CFW_WOOT_ERR_BAD_MAGIC,
        cfw_woot_handle_packet(&ctx, bad_magic, sizeof(bad_magic), resp, sizeof(resp), &resp_len));

    const uint8_t short_pkt[2] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1};
    CFW_ASSERT_EQ_INT(
        CFW_WOOT_ERR_SHORT_PACKET,
        cfw_woot_handle_packet(&ctx, short_pkt, sizeof(short_pkt), resp, sizeof(resp), &resp_len));

    const uint8_t unknown_cmd[3] = {CFW_WOOT_MAGIC_0, CFW_WOOT_MAGIC_1, 0xFEU};
    CFW_ASSERT_EQ_INT(CFW_WOOT_ERR_UNSUPPORTED_CMD,
                      cfw_woot_handle_packet(&ctx, unknown_cmd, sizeof(unknown_cmd), resp,
                                             sizeof(resp), &resp_len));
}

int main(void) {
    printf("執行 Wootility 協定核心單元測試...\n");
    CFW_RUN_TEST(test_woot_ping_and_version);
    CFW_RUN_TEST(test_woot_rejects_invalid_packets);
    CFW_TEST_SUMMARY();
}
