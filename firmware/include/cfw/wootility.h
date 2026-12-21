#ifndef CFW_WOOTILITY_H
#define CFW_WOOTILITY_H

#include "cfw/hall.h"
#include "cfw/keymap.h"
#include "cfw/rgb.h"
#include "cfw/storage.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Wootility（Wooting 60HE+ V2/V4）USB HID 協定相容層（100% 硬體無關）
 *
 * 線路格式（對齊公開 Wooting V2/V4 與 MIT 授權 openwoot 規格）：
 *   - Feature Request（7 bytes，Report ID 1）：[0xD1, 0xDA, cmd, arg0, arg1, arg2, arg3]
 *   - Input Reply（Report ID 1..6）：[report_id, 0xD1, 0xDA, cmd, status, len_lo, len_hi, payload...]
 */

#define CFW_WOOT_MAGIC_0 0xD1U
#define CFW_WOOT_MAGIC_1 0xDAU
#define CFW_WOOT_FEATURE_REPORT_ID 1U
#define CFW_WOOT_FEATURE_REQ_LEN 7U
#define CFW_WOOT_REPLY_HDR_LEN 6U
#define CFW_WOOT_REPORT_SIZE 64U
#define CFW_WOOT_ANALOG_REPORT_SIZE 64U

#define CFW_WOOT_FIRST_CURRENT_CMD 38U
#define CFW_WOOT_COMMAND_COUNT 89U

/* Wootility 原廠回應狀態碼 */
typedef enum {
    CFW_WOOT_WIRE_UNKNOWN = 0x66U,
    CFW_WOOT_WIRE_BUSY = 0x77U,
    CFW_WOOT_WIRE_SUCCESS = 0x88U,
    CFW_WOOT_WIRE_OVERFLOW = 0x99U,
    CFW_WOOT_WIRE_UNSUPPORTED = 0xAAU,
    CFW_WOOT_WIRE_ERROR = 0xFFU,
} cfw_woot_wire_status_t;

/* Wootility 標準指令集 + 自定義韌體擴充調參指令 */
typedef enum {
    CFW_WOOT_CMD_PING = 0U,
    CFW_WOOT_CMD_GET_VERSION = 1U,
    CFW_WOOT_CMD_ENTER_UPDATE_MODE = 2U,
    CFW_WOOT_CMD_GET_SERIAL = 3U,
    CFW_WOOT_CMD_GET_DEVICE_SETTINGS = 19U,
    CFW_WOOT_CMD_DISABLE_KEY_REPORTS = 21U,
    CFW_WOOT_CMD_ENABLE_KEY_REPORTS = 22U,
    CFW_WOOT_CMD_SET_KEY_COLOR = 30U,
    CFW_WOOT_CMD_RESET_KEY_COLOR = 31U,
    CFW_WOOT_CMD_LEAVE_HOST_CONTROL = 32U,
    CFW_WOOT_CMD_ENTER_HOST_CONTROL = 33U,
    CFW_WOOT_CMD_START_GAMEPAD_DETECTION = 45U,
    CFW_WOOT_CMD_STOP_GAMEPAD_DETECTION = 46U,

    /* 擴充即時設定檔／磁軸／鍵位／RGB／SOCD 指令（與持久化設定檔連動） */
    CFW_WOOT_CMD_GET_ACTIVE_PROFILE = 0x30U,
    CFW_WOOT_CMD_ACTIVATE_PROFILE = 0x31U,
    CFW_WOOT_CMD_SAVE_CONFIG = 0x32U,
    CFW_WOOT_CMD_GET_KEY_HALL = 0x33U,
    CFW_WOOT_CMD_SET_KEY_HALL = 0x34U,
    CFW_WOOT_CMD_GET_KEY_BINDING = 0x35U,
    CFW_WOOT_CMD_SET_KEY_BINDING = 0x36U,
    CFW_WOOT_CMD_SET_RGB_PROFILE = 0x37U,
    CFW_WOOT_CMD_SET_SOCD_PAIR = 0x38U,
} cfw_woot_cmd_t;

typedef enum {
    CFW_WOOT_OK = 0,
    CFW_WOOT_ERR_INVALID_ARG = -1,
    CFW_WOOT_ERR_BAD_MAGIC = -2,
    CFW_WOOT_ERR_SHORT_PACKET = -3,
    CFW_WOOT_ERR_BUF_TOO_SMALL = -4,
} cfw_woot_status_t;

typedef struct {
    uint16_t vid;
    uint16_t pid;
    uint8_t mcu_uid[12];
    cfw_config_blob_t *config;
    cfw_keymap_runtime_t *keymap_rt;
    cfw_rgb_state_t *rgb_state;
    bool config_dirty;
    bool save_requested;
    bool enter_bootloader_requested;
    bool host_confirmed_alive; /* 主機發送任意有效封包即標記已連線，用於解除開機自動回退保護 */
} cfw_woot_ctx_t;

/* 初始化 Wootility 協定上下文並綁定核心設定、鍵位與 RGB 狀態 */
void cfw_woot_init(cfw_woot_ctx_t *ctx, uint16_t vid, uint16_t pid, cfw_config_blob_t *config,
                   cfw_keymap_runtime_t *keymap_rt, cfw_rgb_state_t *rgb_state);

/* 設定 12-byte MCU 唯一識別碼（由 AT32F405 UID 暫存器填入） */
void cfw_woot_set_mcu_uid(cfw_woot_ctx_t *ctx, const uint8_t uid[12]);

/* 透過 Wooting 60HE+ (row, col) 反查 FUN60 Pro 邏輯鍵索引（無對應時回傳 0xFF） */
uint8_t cfw_woot_matrix_to_key(uint8_t row, uint8_t col);

/* 處理來自 Wootility 的 Feature / Output 請求並組裝帶 Report ID 的回應報表 */
cfw_woot_status_t cfw_woot_handle_packet(cfw_woot_ctx_t *ctx, const uint8_t *req, size_t req_len,
                                         uint8_t *resp, size_t resp_cap, size_t *resp_len);

/* 建構 Wooting Analog SDK 64-byte 按鍵類比深度報表（Interface 4） */
size_t cfw_woot_build_analog_report(const cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT],
                                    uint8_t out_report[CFW_WOOT_ANALOG_REPORT_SIZE]);

#ifdef __cplusplus
}
#endif

#endif /* CFW_WOOTILITY_H */
