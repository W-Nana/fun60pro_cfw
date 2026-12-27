#ifndef CFW_STORAGE_H
#define CFW_STORAGE_H

#include "cfw/board_config.h"
#include "cfw/hall.h"
#include "cfw/keymap.h"
#include "cfw/rgb.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Flash 持久化設定檔引擎（依賴注入設計，100% 硬體無關可測試）
 *
 * 記憶體保護紅線：
 *   - 嚴禁寫入 Bootloader 與 Chip-ID 區（< 0x08005200）
 *   - 嚴禁寫入出廠磁軸校準區（0x08032000..0x080337FF）
 */

#define CFW_STORAGE_MAGIC 0x43303646UL /* "F60C" */
#define CFW_STORAGE_SCHEMA_VERSION                                                                 \
    8U /* v8: Per-Profile 持久化 save_tracker、264B LinkedApp/256B SensorCfg/160B RGB 零截斷 */
#define CFW_STORAGE_SECTOR_SIZE 2048U
#define CFW_STORAGE_CAL_PROTECT_START 0x08032000UL
#if CFW_MATRIX_KEY_COUNT > 64U
#define CFW_STORAGE_CAL_PROTECT_END 0x08037800UL
#define CFW_MAX_LINKED_PROFILES 3U
#else
#define CFW_STORAGE_CAL_PROTECT_END 0x08033800UL
#define CFW_MAX_LINKED_PROFILES 5U
#endif
#define CFW_TOTAL_PROFILES (CFW_MAX_PROFILES + CFW_MAX_LINKED_PROFILES)
#define CFW_MAX_LINKED_APPS_PER_PROFILE 4U
#define CFW_LINKED_APP_PB_MAX 264U

typedef struct {
    int (*read)(uint32_t addr, uint8_t *buf, size_t len, void *user_ctx);
    int (*erase_sector)(uint32_t addr, void *user_ctx);
    int (*write_words)(uint32_t addr, const uint32_t *words, size_t word_count, void *user_ctx);
    void *user_ctx;
} cfw_flash_ops_t;

#define CFW_PROFILE_META_MAX 96U
#define CFW_GLOBAL_SETTINGS_MAX 96U
#define CFW_SENSOR_CFG_MAX 256U

/* 單組 Profile 之手把類比映射與曲線設定 */
typedef struct {
    uint8_t map[CFW_MATRIX_KEY_COUNT]; /* Wootility Gamepad byte (0=未映射, 0x78..0x9B) */
    bool override_keyboard;            /* true: 有手把映射的鍵不送出普通鍵盤字元 */
    bool fortnite_strafe_angle;        /* AnalogAngles.fortniteStrafeAngle */
    uint8_t joystick_shape;            /* 0=Circle, 1=Square */
    bool snappy_joystick;              /* AnalogAngles.snappyJoystick */
    uint8_t angle_adjustment;          /* AnalogAngles.joystickAngleAdjustment */
    cfw_analog_curve_t main_curve;     /* 手把類比響應曲線 */
} cfw_gamepad_profile_t;

typedef struct {
    cfw_hall_config_t hall[CFW_MATRIX_KEY_COUNT];
    cfw_analog_curve_t curves[CFW_MAX_ANALOG_CURVES];
    cfw_keymap_profile_t keymap;
    cfw_rgb_profile_t rgb;
    cfw_gamepad_profile_t gamepad;
    bool digital_enabled;  /* KBase.isDigitalOn：關閉時僅輸出類比/手把 */
    uint8_t tachyon_mode;  /* 每組 Profile 獨立 Tachyon 極速低延遲模式 (0/1) */
    uint8_t dks_tick_rate; /* KBase.dksTickRate: 0=NoTick(5ms), 1=Tick60(17ms), 2=Tick30(34ms) */
    uint8_t meta_len;
    uint8_t meta_pb[CFW_PROFILE_META_MAX]; /* ProfileMetadata Protobuf（名稱/圖示/顏色） */
    uint32_t save_tracker;                 /* Per-Profile 持久化存檔版本計數器（供 cmd=72） */
} cfw_user_profile_t;

/* 單組 Linked Profile 綁定的應用程式篩選器清單（profiles.LinkedAppProfile raw Protobuf） */
typedef struct {
    uint8_t count;
    uint16_t lengths[CFW_MAX_LINKED_APPS_PER_PROFILE];
    uint8_t entries[CFW_MAX_LINKED_APPS_PER_PROFILE][CFW_LINKED_APP_PB_MAX];
} cfw_linked_app_list_t;

typedef struct {
    uint32_t magic;
    uint16_t schema_version;
    uint8_t active_profile;
    uint8_t usb_nkro_enable;
    uint16_t polling_rate_hz; /* 1000 / 2000 / 4000 / 8000 */
    uint8_t adc_filter_shift; /* 0=完全直通, 1..3=自適應低延遲平滑 */
    uint8_t gamepad_mode;     /* 0=NoGamepad, 1=Xbox, 2=Classic */
    uint8_t hs_mode;          /* 1=High-Speed 8kHz, 0=1kHz */
    uint8_t usb_force_fs;     /* DeviceConfig bit3: 1=強制 USB Full-Speed 1000 Hz */
    uint8_t debounce_filter;  /* GlobalSettings f3: 1=啟用自適應去彈跳濾波 */
    uint8_t rgb_dim_mins;     /* 待機自動變暗分鐘數（0=停用） */
    uint8_t rgb_off_mins;     /* 待機自動關燈分鐘數（0=停用） */
    uint8_t rgb_sleep_turn_off;
    uint8_t switch_type; /* 0=Lekker(4.0mm), 2=Jade(3.3mm), 3=GeonRawHE(3.4mm) */
    uint8_t global_settings_len;
    uint8_t global_settings_pb[CFW_GLOBAL_SETTINGS_MAX];
    uint16_t sensor_cfg_len;
    uint8_t sensor_cfg_pb[CFW_SENSOR_CFG_MAX];
    cfw_user_profile_t profiles[CFW_MAX_PROFILES];
    uint8_t linked_profile_count;
    uint8_t linked_reserved[3];
    cfw_user_profile_t linked_profiles[CFW_MAX_LINKED_PROFILES];
    cfw_linked_app_list_t linked_apps[CFW_MAX_LINKED_PROFILES];
    uint32_t crc32;
} cfw_config_blob_t;

typedef enum {
    CFW_STORAGE_OK = 0,
    CFW_STORAGE_LOADED_DEFAULTS = 1,
    CFW_STORAGE_ERR_INVALID_ARG = -1,
    CFW_STORAGE_ERR_PROTECTED_ADDR = -2,
    CFW_STORAGE_ERR_IO = -3,
} cfw_storage_status_t;

/* 標準 IEEE 802.3 CRC32 計算 */
uint32_t cfw_crc32(const uint8_t *data, size_t len);

/* 檢查目標位址與長度是否違反硬體保護紅線（Bootloader / 出廠校準區） */
bool cfw_storage_range_is_safe(uint32_t addr, size_t len);

/* 將單組使用者設定檔初始化為板級安全預設值（供 Default 與新建 Linked Profile 共用） */
void cfw_user_profile_load_defaults(cfw_user_profile_t *prof, uint32_t profile_index,
                                    bool is_linked);

/* 將設定檔初始化為板級安全預設值（含 8000 Hz 與 60HE v2 預設類比曲線） */
void cfw_config_load_defaults(cfw_config_blob_t *cfg);

/* 由 Flash 載入並驗證 Magic / Schema / CRC32；若空白或損毀則自動填回預設值 */
cfw_storage_status_t cfw_storage_load(const cfw_flash_ops_t *ops, uint32_t base_addr,
                                      cfw_config_blob_t *out_cfg);

/* 計算 CRC32 並安全寫入 Flash（寫入前強制驗證安全位址區間） */
cfw_storage_status_t cfw_storage_save(const cfw_flash_ops_t *ops, uint32_t base_addr,
                                      cfw_config_blob_t *cfg);

#ifdef __cplusplus
}
#endif

#endif /* CFW_STORAGE_H */
