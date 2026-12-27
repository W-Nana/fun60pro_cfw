#ifndef CFW_KEYMAP_H
#define CFW_KEYMAP_H

#include "cfw/board_config.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Wooting 60HE (v2) 全功能進階按鍵引擎（100% 硬體無關）
 *
 * 支援：
 *   - 4 組 Profile × 4 層鍵位（Base / Fn1 / Fn2 / Fn3，支援 Hold 與 Toggle 切層）
 *   - Rappy Snappy（雙鍵物理深度優先仲裁，最多 8 組配對）
 *   - SOCD / Snappy Tappy（4 模式：Last Input / Neutral / First Input / Absolute Priority A/B）
 *   - DKS（Dynamic Keystroke，4 觸發點動態鍵程，最多 8 組槽位，每槽位最多 4 動作）
 *   - Mod-Tap（短按釋放脈衝 + Permissive Hold + 超時切換 Hold）
 *   - Toggle Key（切換鎖存 + 長按放開自動解除防誤觸）
 *   - Boot 6KRO / NKRO / Consumer Control (IF3) 三報表同步輸出
 */

#define CFW_MAX_PROFILES 4U
#define CFW_MAX_LAYERS 4U /* Layer 0 = Base, Layer 1..3 = Fn1..Fn3 */
#define CFW_MAX_SOCD_PAIRS 8U
#define CFW_MAX_RAPPY_PAIRS 8U
#define CFW_MAX_DKS_SLOTS 8U
#define CFW_DKS_ACTIONS_PER_SLOT 4U
#define CFW_MODTAP_PULSE_MS 20U

/* 特殊保留鍵碼（0xC0..0xD5 多媒體/系統/滑鼠、0xE8..0xFE Profile/Fn，不與標準 HID 鍵重疊） */
#define CFW_KEYCODE_TRANSPARENT 0x00U
#define CFW_KEYCODE_MEDIA_STOP 0xC0U
#define CFW_KEYCODE_MEDIA_CALC 0xC1U
#define CFW_KEYCODE_MEDIA_EMAIL 0xC2U
#define CFW_KEYCODE_MEDIA_BROWSER 0xC3U
#define CFW_KEYCODE_MEDIA_SEARCH 0xC4U
#define CFW_KEYCODE_MEDIA_HOME 0xC5U
#define CFW_KEYCODE_MEDIA_BACK 0xC6U
#define CFW_KEYCODE_MEDIA_FORWARD 0xC7U
#define CFW_KEYCODE_MEDIA_REFRESH 0xC8U
#define CFW_KEYCODE_DISP_BRIGHT_DOWN 0xC9U
#define CFW_KEYCODE_DISP_BRIGHT_UP 0xCAU
#define CFW_KEYCODE_MEDIA_CTRL_PANEL 0xCBU
#define CFW_KEYCODE_MEDIA_BOOKMARKS 0xCCU
#define CFW_KEYCODE_MEDIA_MISSION_CTRL 0xCDU
#define CFW_KEYCODE_MEDIA_LAUNCHPAD 0xCEU
#define CFW_KEYCODE_SYS_POWER 0xCFU
#define CFW_KEYCODE_SYS_SLEEP 0xD0U
#define CFW_KEYCODE_MOUSE_1 0xD1U
#define CFW_KEYCODE_MOUSE_2 0xD2U
#define CFW_KEYCODE_MOUSE_3 0xD3U
#define CFW_KEYCODE_MOUSE_4 0xD4U
#define CFW_KEYCODE_MOUSE_5 0xD5U
#define CFW_KEYCODE_PROFILE_0 0xE8U
#define CFW_KEYCODE_PROFILE_1 0xE9U
#define CFW_KEYCODE_PROFILE_2 0xEAU
#define CFW_KEYCODE_PROFILE_3 0xEBU
#define CFW_KEYCODE_BRIGHTNESS_UP 0xECU
#define CFW_KEYCODE_BRIGHTNESS_DOWN 0xEDU
#define CFW_KEYCODE_MODE_TOGGLE 0xEEU
#define CFW_KEYCODE_FN1_HOLD 0xF0U
#define CFW_KEYCODE_FN_HOLD CFW_KEYCODE_FN1_HOLD /* 向後相容別名 */
#define CFW_KEYCODE_FN2_HOLD 0xF1U
#define CFW_KEYCODE_FN3_HOLD 0xF2U
#define CFW_KEYCODE_FN1_TOGGLE 0xF3U
#define CFW_KEYCODE_FN2_TOGGLE 0xF4U
#define CFW_KEYCODE_FN3_TOGGLE 0xF5U
#define CFW_KEYCODE_PROFILE_NEXT 0xF6U
#define CFW_KEYCODE_TACHYON_TOGGLE 0xF7U
#define CFW_KEYCODE_MEDIA_MUTE 0xF8U
#define CFW_KEYCODE_MEDIA_VOL_UP 0xF9U
#define CFW_KEYCODE_MEDIA_VOL_DOWN 0xFAU
#define CFW_KEYCODE_MEDIA_PLAY_PAUSE 0xFBU
#define CFW_KEYCODE_MEDIA_NEXT 0xFCU
#define CFW_KEYCODE_MEDIA_PREV 0xFDU
#define CFW_KEYCODE_DISABLED 0xFEU

#define CFW_HID_BOOT_REPORT_SIZE 8U
#define CFW_HID_NKRO_REPORT_SIZE 28U /* 1 byte modifiers + 27 bytes bitmap (0x00..0xD7) */

/* DKS 4 觸發點位元旗標 */
#define CFW_DKS_FLAG_PRESS_ACT1 (1U << 0)   /* 下行跨過 act1_cmm 觸發 */
#define CFW_DKS_FLAG_PRESS_ACT2 (1U << 1)   /* 下行跨過 act2_cmm（壓底）觸發 */
#define CFW_DKS_FLAG_RELEASE_REL1 (1U << 2) /* 上行離開 rel1_cmm 觸發 */
#define CFW_DKS_FLAG_RELEASE_REL2 (1U << 3) /* 上行離開 rel2_cmm 觸發 */
#define CFW_DKS_FLAG_HOLD (1U << 4)         /* 1=區間持續按住，0=於勾選邊緣送出 Tap 脈衝 */
#define CFW_DKS_FLAG_RAW_POINTS (1U << 5)   /* 1=使用 raw_points 4 點 2-bit 原生 Wootility 狀態機 */

typedef enum {
    CFW_KEY_MODE_NORMAL = 0,
    CFW_KEY_MODE_RAPID_TRIGGER = 1,
    CFW_KEY_MODE_MOD_TAP = 2,
    CFW_KEY_MODE_TOGGLE = 3,
    CFW_KEY_MODE_DKS = 4,
} cfw_key_mode_t;

typedef enum {
    CFW_SOCD_OFF = 0,
    CFW_SOCD_LAST_INPUT = 1, /* 後按覆蓋前按（Snap Tap） */
    CFW_SOCD_NEUTRAL = 2,    /* 同時按下時雙方皆釋放 */
    CFW_SOCD_FIRST_INPUT = 3,
    CFW_SOCD_PRIORITY_A = 4, /* 絕對優先 A */
    CFW_SOCD_PRIORITY_B = 5, /* 絕對優先 B */
} cfw_socd_mode_t;

typedef struct {
    uint8_t key_a;              /* 邏輯鍵索引 A (0..KEY_COUNT-1) */
    uint8_t key_b;              /* 邏輯鍵索引 B (0..KEY_COUNT-1) */
    cfw_socd_mode_t mode;       /* SOCD 仲裁模式 */
    uint8_t layer;              /* 生效 Fn 層 (0=Base, 1..3=Fn1..Fn3) */
    bool input_both_bottom_out; /* true: 雙鍵皆壓底時解除互斥同時輸出 */
    uint16_t bottom_out_cmm;    /* 壓底判定門檻（0 表示預設 370 cmm） */
} cfw_socd_pair_t;

typedef struct {
    uint8_t key_a;             /* 邏輯鍵索引 A */
    uint8_t key_b;             /* 邏輯鍵索引 B */
    uint8_t hysteresis_cmm;    /* 深度比較遲滯（cmm，避免抖動鬼畜切換） */
    bool enabled;              /* 是否啟用此 Rappy Snappy 配對 */
    cfw_socd_mode_t socd_mode; /* 附帶 SOCD 模式（深度相等或雙鍵壓底時仲裁） */
    uint8_t layer;             /* 生效 Fn 層 (0=Base, 1..3=Fn1..Fn3) */
} cfw_rappy_pair_t;

typedef struct {
    uint8_t keycode;    /* 觸發時輸出的 USB HID 鍵碼 */
    uint8_t flags;      /* CFW_DKS_FLAG_* 組合 */
    uint8_t raw_points; /* 4×2-bit Wootility 動作點（0=HOLD, 1=DOWN, 2=UP, 3=SINGLE） */
} cfw_dks_action_t;

typedef struct {
    uint16_t act1_cmm;       /* 下行第 1 點（例如 150 = 1.50 mm） */
    uint16_t act2_cmm;       /* 下行第 2 點（例如 360 = 3.60 mm） */
    uint16_t rel1_cmm;       /* 上行第 3 點（例如 320 = 3.20 mm） */
    uint16_t rel2_cmm;       /* 上行第 4 點（例如 100 = 1.00 mm） */
    uint8_t tap_duration_ms; /* Tap 脈衝持續時間（毫秒，預設 20） */
    uint8_t reserved;
    cfw_dks_action_t actions[CFW_DKS_ACTIONS_PER_SLOT];
} cfw_dks_slot_t;

typedef struct {
    uint8_t base_keycode;   /* Layer 0 USB HID Usage ID（或 CFW_KEYCODE_* 特殊鍵碼） */
    uint8_t fn_keycode;     /* Layer 1 (Fn1) 鍵碼（0x00 表示透明穿透） */
    uint8_t fn2_keycode;    /* Layer 2 (Fn2) 鍵碼（0x00 表示透明穿透） */
    uint8_t fn3_keycode;    /* Layer 3 (Fn3) 鍵碼（0x00 表示透明穿透） */
    uint8_t hold_keycode;   /* Mod-Tap 長按鍵碼（通常為修飾鍵 0xE0..0xE7） */
    uint8_t dks_slot;       /* DKS 槽位索引（0..CFW_MAX_DKS_SLOTS-1） */
    uint8_t akc_layer;      /* AKC（DKS/Mod-Tap/Toggle）生效層（0=Base, 1..3=Fn1..Fn3） */
    uint16_t hold_delay_ms; /* Mod-Tap 長按判定時間 / Toggle 長按取消時間（毫秒） */
    cfw_key_mode_t mode;    /* 按鍵行為模式 */
} cfw_key_binding_t;

typedef struct {
    cfw_key_binding_t keys[CFW_MATRIX_KEY_COUNT];
    cfw_socd_pair_t socd_pairs[CFW_MAX_SOCD_PAIRS];
    uint8_t socd_pair_count;
    cfw_rappy_pair_t rappy_pairs[CFW_MAX_RAPPY_PAIRS];
    uint8_t rappy_pair_count;
    cfw_dks_slot_t dks_slots[CFW_MAX_DKS_SLOTS];
} cfw_keymap_profile_t;

typedef struct {
    bool prev_raw[CFW_MATRIX_KEY_COUNT];
    bool hotkey_consumed[CFW_MATRIX_KEY_COUNT]; /* 抑制 Fn 組合快捷鍵放開 Fn 時漏送底層鍵碼 */
    bool toggle_latched[CFW_MATRIX_KEY_COUNT];
    uint32_t press_timestamp_ms[CFW_MATRIX_KEY_COUNT];
    uint8_t modtap_state[CFW_MATRIX_KEY_COUNT]; /* 0=idle, 1=pending, 2=holding, 3=tap_pulse */
    uint32_t modtap_pulse_until_ms[CFW_MATRIX_KEY_COUNT];
    uint8_t dks_stage[CFW_MATRIX_KEY_COUNT];     /* 0=idle, 1=past_act1, 2=past_act2 */
    uint8_t dks_hold_mask[CFW_MATRIX_KEY_COUNT]; /* bit0..3: DKS 4 動作目前是否處於 DOWN 保持狀態 */
    uint32_t dks_pulse_until_ms[CFW_MATRIX_KEY_COUNT][CFW_DKS_ACTIONS_PER_SLOT];
    uint8_t socd_last_winner[CFW_MAX_SOCD_PAIRS];   /* 0=none, 1=A, 2=B */
    uint8_t rappy_last_winner[CFW_MAX_RAPPY_PAIRS]; /* 0=none, 1=A, 2=B */
    uint8_t toggled_layer_mask;                     /* bit1=Fn1, bit2=Fn2, bit3=Fn3 */
    uint8_t active_layer_mask;                      /* 本幀實際活躍層（Hold | Toggle） */
    uint16_t consumer_usage;                        /* 本幀多媒體 Consumer Usage（0=無） */
    uint8_t mouse_buttons;                          /* 本幀滑鼠按鈕位元（bit0..4 = Mouse 1..5） */
    uint8_t system_control;        /* 本幀系統電源控制位元（bit0=Power, bit1=Sleep） */
    int8_t profile_select_event;   /* -1=無事件, 0..3=直接切換指定 Profile */
    int8_t brightness_delta_event; /* 0=無事件, +1=亮度+, -1=亮度- */
    bool profile_next_event;       /* 單次邊緣事件：切換下一個 Profile */
    bool mode_toggle_event;        /* 單次邊緣事件：Wooting Mode 鍵 (P0 <-> Gaming) */
    bool tachyon_toggle_event;     /* 單次邊緣事件：切換 Tachyon Mode */
    bool reports_disabled;
    bool has_active_timers; /* 本幀仍有執行中之 Mod-Tap / DKS 計時狀態機，不可走跳過快路徑 */
} cfw_keymap_runtime_t;

/* 載入板級預設 60% ANSI 鍵位（含 4 層 Fn、多媒體與快捷控制鍵預設） */
void cfw_keymap_profile_load_default(cfw_keymap_profile_t *profile);

/* 初始化執行期狀態（DKS / Rappy Snappy / SOCD / Mod-Tap / Toggle / Layers） */
void cfw_keymap_runtime_init(cfw_keymap_runtime_t *rt);

/* 切換 Profile 時安全清空動態鎖存與狀態機（保留 prev_raw 與 reports_disabled 防幽靈鍵） */
void cfw_keymap_runtime_on_profile_change(cfw_keymap_runtime_t *rt);

/* 掃描 Profile 是否啟用 Rappy Snappy 或 DKS（供主迴圈 Dirty-Driven 快路徑安全判斷） */
void cfw_keymap_profile_scan_features(const cfw_keymap_profile_t *profile, bool *out_has_rappy,
                                      bool *out_has_dks);

/* 完整 60HE v2 報表建構（帶實體深度陣列供 Rappy Snappy 與 DKS，並更新 consumer_usage 與事件） */
void cfw_keymap_build_reports_ex(cfw_keymap_runtime_t *rt, const cfw_keymap_profile_t *profile,
                                 const bool *raw_pressed, const uint16_t *travel_cmm,
                                 uint32_t now_ms, uint8_t boot_report[CFW_HID_BOOT_REPORT_SIZE],
                                 uint8_t nkro_report[CFW_HID_NKRO_REPORT_SIZE]);

/* 向後相容簡化介面（無類比深度陣列時跳過 Rappy Snappy / DKS） */
void cfw_keymap_build_reports(cfw_keymap_runtime_t *rt, const cfw_keymap_profile_t *profile,
                              const bool *raw_pressed, uint32_t now_ms,
                              uint8_t boot_report[CFW_HID_BOOT_REPORT_SIZE],
                              uint8_t nkro_report[CFW_HID_NKRO_REPORT_SIZE]);

#ifdef __cplusplus
}
#endif

#endif /* CFW_KEYMAP_H */
