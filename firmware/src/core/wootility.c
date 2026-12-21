#include "cfw/wootility.h"

#include "cfw/board_config.h"
#include "cfw/version.h"

#include <string.h>

void cfw_woot_init(cfw_woot_ctx_t *ctx, uint16_t vid, uint16_t pid) {
    if (ctx == NULL) {
        return;
    }
    ctx->active_profile = 0U;
    ctx->vid = vid;
    ctx->pid = pid;
}

cfw_woot_status_t cfw_woot_handle_packet(cfw_woot_ctx_t *ctx, const uint8_t *req, size_t req_len,
                                         uint8_t *resp, size_t resp_cap, size_t *resp_len) {
    if (ctx == NULL || req == NULL || resp == NULL || resp_len == NULL) {
        return CFW_WOOT_ERR_INVALID_ARG;
    }

    *resp_len = 0U;

    if (req_len < 3U) {
        return CFW_WOOT_ERR_SHORT_PACKET;
    }

    if (req[0] != CFW_WOOT_MAGIC_0 || req[1] != CFW_WOOT_MAGIC_1) {
        return CFW_WOOT_ERR_BAD_MAGIC;
    }

    if (resp_cap < 8U) {
        return CFW_WOOT_ERR_INVALID_ARG;
    }

    memset(resp, 0, resp_cap);
    resp[0] = CFW_WOOT_MAGIC_0;
    resp[1] = CFW_WOOT_MAGIC_1;
    resp[2] = req[2];

    switch (req[2]) {
    case CFW_WOOT_CMD_PING:
        resp[3] = 0x01U;
        *resp_len = 8U;
        return CFW_WOOT_OK;

    case CFW_WOOT_CMD_GET_VERSION:
        resp[3] = (uint8_t)CFW_VERSION_MAJOR;
        resp[4] = (uint8_t)CFW_VERSION_MINOR;
        resp[5] = (uint8_t)CFW_VERSION_PATCH;
        resp[6] = (uint8_t)CFW_MATRIX_KEY_COUNT;
        *resp_len = 8U;
        return CFW_WOOT_OK;

    default:
        return CFW_WOOT_ERR_UNSUPPORTED_CMD;
    }
}
