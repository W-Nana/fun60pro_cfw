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
 * Wootility（Wooting 60HE v2 相容）USB HID 協定層與即時效能遙測（100% 硬體無關）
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

/* Wootility 標準與 V5 ARM 官方指令集 + 本韌體自定義擴充指令 */
typedef enum {
    CFW_WOOT_CMD_PING = 0U,
    CFW_WOOT_CMD_GET_VERSION = 1U,
    CFW_WOOT_CMD_ENTER_UPDATE_MODE = 2U,
    CFW_WOOT_CMD_GET_SERIAL = 3U,
    CFW_WOOT_CMD_SAVE_RGB_PROFILE = 8U,
    CFW_WOOT_CMD_GET_CURRENT_PROFILE = 11U,
    CFW_WOOT_CMD_GET_DEVICE_SETTINGS = 19U,
    CFW_WOOT_CMD_GET_ANALOG_VALUES = 20U,
    CFW_WOOT_CMD_DISABLE_KEY_REPORTS = 21U,
    CFW_WOOT_CMD_ENABLE_KEY_REPORTS = 22U,
    CFW_WOOT_CMD_ACTIVATE_PROFILE_WOOT = 23U,
    CFW_WOOT_CMD_SOFT_RESET = 25U,
    CFW_WOOT_CMD_SET_KEY_COLOR = 30U,
    CFW_WOOT_CMD_RESET_KEY_COLOR = 31U,
    CFW_WOOT_CMD_LEAVE_HOST_CONTROL = 32U,
    CFW_WOOT_CMD_ENTER_HOST_CONTROL = 33U,
    CFW_WOOT_CMD_GET_RGB_COLORS_P1 = 35U,
    CFW_WOOT_CMD_GET_RGB_COLORS_P2 = 36U,
    CFW_WOOT_CMD_RELOAD_PROFILE = 38U,
    CFW_WOOT_CMD_GET_KB_PROFILE_BASE = 39U,
    CFW_WOOT_CMD_GET_GAMEPAD_MAPPING = 40U,
    CFW_WOOT_CMD_GET_GAMEPAD_PROFILE = 41U,
    CFW_WOOT_CMD_SAVE_KB_PROFILE = 42U,
    CFW_WOOT_CMD_RESET_SETTINGS = 43U,
    CFW_WOOT_CMD_SET_RAW_SCANNING = 44U,
    CFW_WOOT_CMD_START_GAMEPAD_DETECTION = 45U,
    CFW_WOOT_CMD_STOP_GAMEPAD_DETECTION = 46U,
    CFW_WOOT_CMD_GET_KEYMAP_LAYER = 48U,
    CFW_WOOT_CMD_GET_PER_KEY_ACTUATION = 49U,
    CFW_WOOT_CMD_GET_RGB_PROFILE_CORE = 50U,
    CFW_WOOT_CMD_GET_GLOBAL_SETTINGS = 51U,
    CFW_WOOT_CMD_GET_AKC_PROFILE = 52U,
    CFW_WOOT_CMD_SAVE_AKC_PROFILE = 53U,
    CFW_WOOT_CMD_GET_LEGACY_RT_PROFILE = 54U,
    CFW_WOOT_CMD_GET_PROFILE_METADATA = 55U,
    CFW_WOOT_CMD_GET_FLASH_CONNECTED = 56U,
    CFW_WOOT_CMD_GET_RGB_LAYER = 57U,
    CFW_WOOT_CMD_GET_RGB_BINS = 59U,
    CFW_WOOT_CMD_GET_FULL_RT_PROFILE = 61U,
    CFW_WOOT_CMD_GET_PROFILE_COUNT = 62U,
    CFW_WOOT_CMD_DELETE_PROFILE = 63U,
    CFW_WOOT_CMD_CREATE_PROFILE = 64U,
    CFW_WOOT_CMD_GET_LEDBAR_PROFILE = 66U,
    CFW_WOOT_CMD_GET_GLOBAL_LEDBAR = 67U,
    CFW_WOOT_CMD_GET_LEDBAR_COLORS = 68U,
    CFW_WOOT_CMD_GET_LEDBAR_META = 70U,
    CFW_WOOT_CMD_GET_GLOBAL_LEDBAR_META = 71U,
    CFW_WOOT_CMD_GET_SAVE_TRACKER = 72U,
    CFW_WOOT_CMD_GET_HEARTBEAT_STATUS = 73U,
    CFW_WOOT_CMD_GET_KEYBOARD_COLORS = 74U,
    CFW_WOOT_CMD_EVENT_SUBSCRIPTION = 76U,
    CFW_WOOT_CMD_INIT_STATUS_79 = 79U,
    CFW_WOOT_CMD_GET_HS = 81U,
    CFW_WOOT_CMD_GET_SENSOR_CONFIG_PROFILE = 82U,
    CFW_WOOT_CMD_GET_SUPPORTED_SWITCHES = 83U,
    CFW_WOOT_CMD_SET_LINKED_PROFILE = 84U,
    CFW_WOOT_CMD_GET_LINKED_PROFILE_ID = 85U,
    CFW_WOOT_CMD_GET_LINKED_APP_COUNT = 86U,
    CFW_WOOT_CMD_GET_LINKED_APP_PROFILES = 87U,

    /* 本韌體自定義擴充指令區（0xA0..0xB7，完全避開 Wootility 官方指令區 0..88） */
    CFW_WOOT_CMD_GET_ACTIVE_PROFILE = 0xA0U,
    CFW_WOOT_CMD_ACTIVATE_PROFILE = 0xA1U,
    CFW_WOOT_CMD_SAVE_CONFIG = 0xA2U,
    CFW_WOOT_CMD_GET_KEY_HALL = 0xA3U,
    CFW_WOOT_CMD_SET_KEY_HALL = 0xA4U,
    CFW_WOOT_CMD_GET_KEY_BINDING = 0xA5U,
    CFW_WOOT_CMD_SET_KEY_BINDING = 0xA6U,
    CFW_WOOT_CMD_SET_RGB_PROFILE = 0xA7U,
    CFW_WOOT_CMD_SET_SOCD_PAIR = 0xA8U,
    CFW_WOOT_CMD_GET_TACHYON = 0xA9U,
    CFW_WOOT_CMD_SET_TACHYON = 0xAAU,
    CFW_WOOT_CMD_GET_POLLING_RATE = 0xABU,
    CFW_WOOT_CMD_SET_POLLING_RATE = 0xACU,
    CFW_WOOT_CMD_SET_RAPPY_PAIR = 0xADU,
    CFW_WOOT_CMD_SET_DKS_SLOT = 0xAEU,
    CFW_WOOT_CMD_GET_PERF_STATS = 0xAFU,
    CFW_WOOT_CMD_SET_ANALOG_CURVE = 0xB0U,
    CFW_WOOT_CMD_SET_KEY_LAYERS = 0xB1U,
    CFW_WOOT_CMD_GET_KEY_RAW_ADC = 0xB2U,
    CFW_WOOT_CMD_GET_CMD_LOG = 0xB3U,
    CFW_WOOT_CMD_GET_BENCH_STATS = 0xB4U,
    CFW_WOOT_CMD_GET_ALL_RAW_ADC = 0xB5U,
    CFW_WOOT_CMD_SCAN_TIMING = 0xB6U,
    CFW_WOOT_CMD_GET_THERMAL_INFO = 0xB7U,
} cfw_woot_cmd_t;

typedef enum {
    CFW_WOOT_OK = 0,
    CFW_WOOT_ERR_INVALID_ARG = -1,
    CFW_WOOT_ERR_BAD_MAGIC = -2,
    CFW_WOOT_ERR_SHORT_PACKET = -3,
    CFW_WOOT_ERR_BUF_TOO_SMALL = -4,
} cfw_woot_status_t;

/* 實機掃描與低延遲效能遙測（由主迴圈透過 DWT 週期計數器即時更新） */
#define CFW_PERF_HIST_BUCKETS 8U

typedef struct {
    uint32_t last_scan_us;  /* 最近一次全鍵掃描 + 核心運算耗時（µs） */
    uint32_t peak_scan_us;  /* 歷史峰值掃描耗時（µs） */
    uint32_t avg_scan_us;   /* 指數平滑平均掃描耗時（µs） */
    uint32_t scan_frames;   /* 累計完成全鍵掃描幀數 */
    uint32_t usb_kb_tx_cnt; /* 累計送出鍵盤報表數 */
    /* Phase 0 基準診斷視窗遙測（可透過 GET_BENCH_STATS 重置視窗，零影響既有 0xAF 格式） */
    uint32_t min_scan_us;        /* 視窗內最小整幀耗時（µs，無樣本時為 0xFFFFFFFF） */
    uint32_t window_max_scan_us; /* 視窗內最大整幀耗時（µs） */
    uint32_t hw_scan_avg_us;     /* 純硬體掃描 + 欄回呼平均耗時（µs） */
    uint32_t sw_post_avg_us;     /* 後段鍵位/手把/USB 報表建構平均耗時（µs） */
    uint32_t window_frames;      /* 視窗內累計幀數 */
    /* 8 區間耗時直方圖：<100, 100..124, 125..149, 150..174, 175..199, 200..249, 250..299, >=300 */
    uint32_t hist_buckets[CFW_PERF_HIST_BUCKETS];
} cfw_perf_stats_t;

#define CFW_WOOT_CMD_LOG_CAP 48U
#define CFW_WOOT_CMD_LOG_PAGE_SIZE 13U

typedef struct {
    uint8_t cmd;
    uint8_t a0;
    uint8_t a1;
    uint8_t status;
} cfw_woot_cmd_log_entry_t;

/* 硬體矩陣掃描執行期時序參數（純 RAM、不寫 Flash，供 Phase 2 實測 RC 拐點）與微秒拆解 */
typedef struct {
    uint16_t settle_col_cycles; /* 欄供電穩壓週期（216 MHz 下 1080 = 5.0 µs） */
    uint16_t settle_mux_cycles; /* 列多工穩壓週期（216 MHz 下 216 = 1.0 µs） */
    uint8_t adc_sampletime;     /* 0=1.5 cyc, 1=7.5 cyc, 2=13.5 cyc */
    uint8_t adc_div;            /* 目前 ADC 分頻設定值（唯讀回報，嚴守 <= 28 MHz 規格） */
    uint16_t reserved;
    uint32_t col_settle_us; /* 單幀 14 欄穩壓總耗時（含等待，µs） */
    uint32_t col_cb_us; /* 單幀 61 鍵磁軸核心運算累計耗時（按鍵級管線重疊於 ADC/欄穩壓空檔，µs） */
    uint32_t mux_settle_us; /* 單幀 47 次列 MUX 穩壓總耗時（µs） */
    uint32_t adc_conv_us;   /* 單幀 61 次 ADC 轉換含並發運算等待總耗時（µs） */
} cfw_scan_timing_diag_t;

typedef bool (*cfw_scan_timing_apply_fn_t)(uint16_t settle_col_cycles, uint16_t settle_mux_cycles,
                                           uint8_t adc_sampletime);

typedef struct {
    uint64_t lo;
    uint64_t hi;
} cfw_keymask_t;

static inline void cfw_keymask_clear(cfw_keymask_t *m) {
    m->lo = 0ULL;
    m->hi = 0ULL;
}

static inline void cfw_keymask_set(cfw_keymask_t *m, uint32_t k) {
    if (k < 64U) {
        m->lo |= (1ULL << k);
    } else if (k < 128U) {
        m->hi |= (1ULL << (k - 64U));
    }
}

static inline bool cfw_keymask_test(cfw_keymask_t m, uint32_t k) {
    if (k < 64U) {
        return (m.lo & (1ULL << k)) != 0ULL;
    }
    if (k < 128U) {
        return (m.hi & (1ULL << (k - 64U))) != 0ULL;
    }
    return false;
}

typedef struct {
    uint16_t vid;
    uint16_t pid;
    uint8_t mcu_uid[12];
    cfw_config_blob_t *config;
    cfw_keymap_runtime_t *keymap_rt;
    cfw_rgb_state_t *rgb_state;
    const uint16_t *diag_raw_adc;
    const cfw_hall_calibration_t *diag_cal;
    const cfw_hall_key_state_t *diag_hall;
    const cfw_scan_timing_diag_t *diag_scan_timing;
    cfw_scan_timing_apply_fn_t scan_timing_apply_fn;
    const cfw_hall_thermal_ctx_t *diag_thermal;
    cfw_perf_stats_t perf;
    cfw_woot_cmd_log_entry_t cmd_log[CFW_WOOT_CMD_LOG_CAP];
    uint8_t cmd_log_count;
    uint32_t save_tracker; /* Profile 存檔版本計數器（初始 1，避免誤觸首次開箱導覽） */
    /* 每組 Profile（含 Default 0..3 與 Linked 4..9）的全域基準與每鍵覆寫遮罩 */
    uint16_t global_act_cmm[CFW_TOTAL_PROFILES];
    uint16_t global_rt_press_cmm[CFW_TOTAL_PROFILES];
    uint16_t global_rt_release_cmm[CFW_TOTAL_PROFILES];
    bool global_rt_enable[CFW_TOTAL_PROFILES];
    bool global_cont_rt[CFW_TOTAL_PROFILES];
    cfw_keymask_t per_key_act_mask[CFW_TOTAL_PROFILES];
    cfw_keymask_t per_key_rt_mask[CFW_TOTAL_PROFILES];
    /* 執行期 App-Linked Profile 臨時覆寫（不覆寫 Flash 的 active_profile，切出遊戲即還原） */
    bool linked_profile_active;
    uint8_t linked_profile_idx;
    uint8_t linked_profile_ns;
    /* Wootility / Background Service 非同步事件訂閱與待推送佇列（0xEE Event Report） */
    uint8_t event_sub_mask;
    uint8_t pending_event_mask;
    uint8_t deferred_event_mask; /* 等待批次落盤完成後才推送，避免事件與 Flash 寫入撞車超時 */
    uint32_t write_seq;          /* 寫入序號：供主迴圈合併連續 OUT 寫入為單次批次落盤 */
    bool config_dirty;
    bool save_requested;
    bool reload_requested;
    bool soft_reset_requested; /* SOFT_RESET (cmd 25): 先落盤再軟重連 USB（不放棄未存設定） */
    bool enter_bootloader_requested;
    bool rgb_sleeping;         /* 主迴圈回報目前是否處於待機熄燈狀態（供 Heartbeat f3） */
    bool host_confirmed_alive; /* 主機發送任意有效封包即標記已連線，用於解除開機自動回退保護 */
} cfw_woot_ctx_t;

/* 初始化 Wootility 協定上下文並綁定核心設定、鍵位與 RGB 狀態 */
void cfw_woot_init(cfw_woot_ctx_t *ctx, uint16_t vid, uint16_t pid, cfw_config_blob_t *config,
                   cfw_keymap_runtime_t *keymap_rt, cfw_rgb_state_t *rgb_state);

/* 由 Flash 重載設定檔後同步內部全域觸發點／RT 快取 */
void cfw_woot_sync_cache(cfw_woot_ctx_t *ctx);

/* 取得目前實際生效的 Profile（優先採用 App-Linked 臨時覆寫，否則回傳手動 Default Profile） */
const cfw_user_profile_t *cfw_woot_get_effective_profile(const cfw_woot_ctx_t *ctx,
                                                         uint8_t *out_slot);

/* 取得目前實際生效的 Profile 可寫指標（供亮度/Tachyon 等熱鍵直接套用） */
cfw_user_profile_t *cfw_woot_get_effective_profile_mut(cfw_woot_ctx_t *ctx, uint8_t *out_slot);

/* 主迴圈透過鍵盤快捷鍵切換 Default Profile 時呼叫：清除 Linked 覆寫並排入 ProfileChanged 事件 */
void cfw_woot_notify_profile_changed(cfw_woot_ctx_t *ctx);

/* 主迴圈完成 Flash 批次落盤後呼叫：釋放延後推送的 LinkedAppChanged 等事件 */
void cfw_woot_flush_deferred_events(cfw_woot_ctx_t *ctx);

/* 若主機已訂閱事件且有待推送事件，產生 33-byte Wootility Event Input Report（0xEE） */
bool cfw_woot_pop_event_packet(cfw_woot_ctx_t *ctx, uint8_t *out_report, size_t cap,
                               size_t *out_len);

/* 設定 12-byte MCU 唯一識別碼（由 AT32F405 UID 暫存器填入） */
void cfw_woot_set_mcu_uid(cfw_woot_ctx_t *ctx, const uint8_t uid[12]);

/* 更新單幀掃描微秒耗時遙測（向後相容包裝） */
void cfw_woot_record_scan_us(cfw_woot_ctx_t *ctx, uint32_t scan_us);

/* 更新單幀完整拆解微秒耗時（總耗時、硬體掃描+欄回呼、後段軟體報表）與直方圖 */
void cfw_woot_record_scan_breakdown_us(cfw_woot_ctx_t *ctx, uint32_t total_us, uint32_t hw_us,
                                       uint32_t sw_us);

/* 重置基準診斷視窗統計（min/max/window_frames/直方圖） */
void cfw_woot_reset_bench_window(cfw_woot_ctx_t *ctx);

/* 綁定唯讀硬體 ADC／校準／磁軸診斷指標（供 GetKeyRawAdc 即時回傳） */
void cfw_woot_bind_diagnostics(cfw_woot_ctx_t *ctx, const uint16_t *raw_adc,
                               const cfw_hall_calibration_t *cal, const cfw_hall_key_state_t *hall);

/* 綁定硬體掃描微秒拆解診斷與 RAM-Only 時序切換回呼（供 Phase 2 實測 RC 拐點） */
void cfw_woot_bind_scan_timing(cfw_woot_ctx_t *ctx, const cfw_scan_timing_diag_t *diag,
                               cfw_scan_timing_apply_fn_t apply_fn);

/* 綁定磁軸雙向溫壓補償唯讀診斷上下文（供 GET_THERMAL_INFO 0xB7 回報） */
void cfw_woot_bind_thermal(cfw_woot_ctx_t *ctx, const cfw_hall_thermal_ctx_t *thermal);

/* 透過 Wooting 60HE (v2) (row, col) 反查 FUN60 Pro 邏輯鍵索引（無對應時回傳 0xFF） */
uint8_t cfw_woot_matrix_to_key(uint8_t row, uint8_t col);

/* 處理來自 Wootility 的 Feature Report 請求並組裝帶 Report ID 的回應報表 */
cfw_woot_status_t cfw_woot_handle_packet(cfw_woot_ctx_t *ctx, const uint8_t *req, size_t req_len,
                                         uint8_t *resp, size_t resp_cap, size_t *resp_len);

/* 處理來自 Wootility 的 Output Report 寫入報表（獨立指令空間：0x11 Base / 0x15 Act / 0x16 RGB / 0x17 Global / 0x1D RT） */
cfw_woot_status_t cfw_woot_handle_output_packet(cfw_woot_ctx_t *ctx, const uint8_t *report,
                                                size_t report_len, uint8_t *resp, size_t resp_cap,
                                                size_t *resp_len);

/* 建構 Wooting Analog Interface V2（0xFF53，64B，依 Profile 各鍵滿行程正規化 10-bit 深度） */
size_t cfw_woot_build_analog_report_profile(const cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT],
                                            const cfw_user_profile_t *profile,
                                            uint8_t out_report[CFW_WOOT_ANALOG_REPORT_SIZE]);

/* 建構 Wooting Analog Interface V2（0xFF53，64B，每鍵 4 bytes 含 10-bit 深度與 actuated） */
size_t cfw_woot_build_analog_report_v2(const cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT],
                                       const cfw_keymap_profile_t *keymap,
                                       uint8_t out_report[CFW_WOOT_ANALOG_REPORT_SIZE]);

/* 相容包裝：建構 Analog V2 報表（使用板級預設鍵碼） */
size_t cfw_woot_build_analog_report(const cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT],
                                    uint8_t out_report[CFW_WOOT_ANALOG_REPORT_SIZE]);

/* 檢查手把設定是否包含至少一顆有效手把鍵映射（供主迴圈 O(1) 跳過無手把映射的 Profile） */
bool cfw_woot_gamepad_has_mapping(const cfw_gamepad_profile_t *gp);

/* 依手把映射、各鍵實際軸體行程與角度設定建構標準 12-byte USB HID Gamepad 報表（IF0） */
void cfw_woot_build_gamepad_report_ex(const cfw_gamepad_profile_t *gp,
                                      const cfw_hall_config_t hall_cfg[CFW_MATRIX_KEY_COUNT],
                                      const cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT],
                                      const bool pressed[CFW_MATRIX_KEY_COUNT],
                                      uint8_t out_report[12]);

/* 依目前 Profile 手把映射與磁軸深度建構標準 12-byte USB HID Gamepad 報表（IF0） */
void cfw_woot_build_gamepad_report(const cfw_gamepad_profile_t *gp,
                                   const cfw_hall_key_state_t states[CFW_MATRIX_KEY_COUNT],
                                   const bool pressed[CFW_MATRIX_KEY_COUNT],
                                   uint8_t out_report[12]);

#ifdef __cplusplus
}
#endif

#endif /* CFW_WOOTILITY_H */
