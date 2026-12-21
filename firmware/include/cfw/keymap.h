#ifndef CFW_KEYMAP_H
#define CFW_KEYMAP_H

#include "cfw/board_config.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 鍵位層數、SOCD 配對與 HID 報表定義（100% 硬體無關） */
#define CFW_MAX_PROFILES 4U
#define CFW_MAX_LAYERS 2U /* Layer 0 = Base, Layer 1 = Fn */
#define CFW_MAX_SOCD_PAIRS 8U

#define CFW_KEYCODE_TRANSPARENT 0x00U
#define CFW_KEYCODE_FN_HOLD 0xF0U /* 保留碼：按住時切換至 Fn 層 */

#define CFW_HID_BOOT_REPORT_SIZE 8U
#define CFW_HID_NKRO_REPORT_SIZE 28U /* 1 byte modifiers + 27 bytes bitmap (0x00..0xD7) */

typedef enum {
    CFW_KEY_MODE_NORMAL = 0,
    CFW_KEY_MODE_RAPID_TRIGGER = 1,
    CFW_KEY_MODE_MOD_TAP = 2,
    CFW_KEY_MODE_TOGGLE = 3,
} cfw_key_mode_t;

typedef enum {
    CFW_SOCD_OFF = 0,
    CFW_SOCD_LAST_INPUT = 1, /* 後按覆蓋前按（Snap Tap / Rappy Snappy 經典行為） */
    CFW_SOCD_NEUTRAL = 2,    /* 同時按下時雙方皆釋放 */
    CFW_SOCD_FIRST_INPUT = 3,
} cfw_socd_mode_t;

typedef struct {
    uint8_t key_a;        /* 邏輯鍵索引 A (0..KEY_COUNT-1) */
    uint8_t key_b;        /* 邏輯鍵索引 B (0..KEY_COUNT-1) */
    cfw_socd_mode_t mode; /* SOCD 仲裁模式 */
} cfw_socd_pair_t;

typedef struct {
    uint8_t base_keycode;   /* Layer 0 USB HID Usage ID（或 CFW_KEYCODE_FN_HOLD） */
    uint8_t fn_keycode;     /* Layer 1 Fn 鍵碼（0x00 表示透明穿透至 Layer 0） */
    uint8_t hold_keycode;   /* Mod-Tap 長按鍵碼（通常為修飾鍵 0xE0..0xE7） */
    uint16_t hold_delay_ms; /* Mod-Tap 長按判定時間（毫秒） */
    cfw_key_mode_t mode;    /* 按鍵行為模式 */
} cfw_key_binding_t;

typedef struct {
    cfw_key_binding_t keys[CFW_MATRIX_KEY_COUNT];
    cfw_socd_pair_t socd_pairs[CFW_MAX_SOCD_PAIRS];
    uint8_t socd_pair_count;
} cfw_keymap_profile_t;

typedef struct {
    bool prev_raw[CFW_MATRIX_KEY_COUNT];
    bool toggle_latched[CFW_MATRIX_KEY_COUNT];
    uint32_t press_timestamp_ms[CFW_MATRIX_KEY_COUNT];
    uint8_t socd_last_winner[CFW_MAX_SOCD_PAIRS]; /* 0=none, 1=A, 2=B */
    bool reports_disabled;
} cfw_keymap_runtime_t;

/* 載入板級預設 60% ANSI 鍵位（含 Fn 層 F1-F12 與方向鍵預設） */
void cfw_keymap_profile_load_default(cfw_keymap_profile_t *profile);

/* 初始化執行期狀態（SOCD / Mod-Tap / Toggle） */
void cfw_keymap_runtime_init(cfw_keymap_runtime_t *rt);

/* 依每鍵物理觸發陣列計算最終邏輯觸發並輸出 8-byte Boot 6KRO 報表與 28-byte NKRO 報表 */
void cfw_keymap_build_reports(cfw_keymap_runtime_t *rt, const cfw_keymap_profile_t *profile,
                              const bool *raw_pressed, uint32_t now_ms,
                              uint8_t boot_report[CFW_HID_BOOT_REPORT_SIZE],
                              uint8_t nkro_report[CFW_HID_NKRO_REPORT_SIZE]);

#ifdef __cplusplus
}
#endif

#endif /* CFW_KEYMAP_H */
