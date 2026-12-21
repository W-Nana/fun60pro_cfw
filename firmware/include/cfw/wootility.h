#ifndef CFW_WOOTILITY_H
#define CFW_WOOTILITY_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Wootility USB HID 設定協定處理層（硬體無關）
 *
 * 設計目標：
 *   - 封裝 Wooting / Wootility 裝置識別、Feature Report 與設定指令派發
 *   - 與底層 USB OTG 驅動完全解耦，可直接在主機端以單元測試驗證封包編解碼
 */

#define CFW_WOOT_MAGIC_0 0xD0U
#define CFW_WOOT_MAGIC_1 0xDAU
#define CFW_WOOT_REPORT_SIZE 64U

typedef enum {
    CFW_WOOT_CMD_PING = 0x00U,
    CFW_WOOT_CMD_GET_VERSION = 0x01U,
    CFW_WOOT_CMD_GET_SERIAL = 0x03U,
    CFW_WOOT_CMD_GET_DEVICE_CONFIG = 0x13U,
} cfw_woot_cmd_t;

typedef enum {
    CFW_WOOT_OK = 0,
    CFW_WOOT_ERR_INVALID_ARG = -1,
    CFW_WOOT_ERR_BAD_MAGIC = -2,
    CFW_WOOT_ERR_SHORT_PACKET = -3,
    CFW_WOOT_ERR_UNSUPPORTED_CMD = -4,
} cfw_woot_status_t;

typedef struct {
    uint8_t active_profile;
    uint16_t vid;
    uint16_t pid;
} cfw_woot_ctx_t;

/* 初始化 Wootility 協定上下文 */
void cfw_woot_init(cfw_woot_ctx_t *ctx, uint16_t vid, uint16_t pid);

/* 處理來自 Wootility 的原始 HID 指令封包並填入回應緩衝區 */
cfw_woot_status_t cfw_woot_handle_packet(cfw_woot_ctx_t *ctx, const uint8_t *req, size_t req_len,
                                         uint8_t *resp, size_t resp_cap, size_t *resp_len);

#ifdef __cplusplus
}
#endif

#endif /* CFW_WOOTILITY_H */
