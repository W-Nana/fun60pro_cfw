#ifndef CFW_RGB_H
#define CFW_RGB_H

#include "cfw/board_config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* WS2812 SPI 位元編碼常數（6.75 MHz SPI2，每 LED 24 bytes GRB） */
#define CFW_WS2812_BIT0 0xC0U
#define CFW_WS2812_BIT1 0xF0U
#define CFW_WS2812_BYTES_PER_LED 24U
#define CFW_WS2812_FRAME_BYTES (CFW_RGB_LED_COUNT * CFW_WS2812_BYTES_PER_LED)

/* 單顆 LED RGB 顏色資料結構 */
typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} cfw_rgb_color_t;

/* 燈效模式列舉（完整對應 Wootility RgbEffects 全部特效） */
typedef enum {
    CFW_RGB_EFFECT_OFF = 0,
    CFW_RGB_EFFECT_STATIC = 1,
    CFW_RGB_EFFECT_BREATHING = 2,
    CFW_RGB_EFFECT_WAVE = 3,
    CFW_RGB_EFFECT_RAINBOW = 4,
    CFW_RGB_EFFECT_REACTIVE = 5,
    CFW_RGB_EFFECT_SCAN = 6,
    CFW_RGB_EFFECT_RIPPLE = 7,
    CFW_RGB_EFFECT_ANALOG_TOUCH = 8,
    CFW_RGB_EFFECT_RAPID_TRIGGER = 9,
    CFW_RGB_EFFECT_SPIRAL = 10,
    CFW_RGB_EFFECT_NOISE = 11,
    CFW_RGB_EFFECT_HEATMAP = 12,
    CFW_RGB_EFFECT_ANALOG_JELLY = 13,
    CFW_RGB_EFFECT_ANALOG_BOMB = 14,
    CFW_RGB_EFFECT_ANALOG_MIXING = 15,
    CFW_RGB_EFFECT_SNAKE = 16,
} cfw_rgb_effect_t;

#define CFW_RGB_WOOT_EFFECTS_MAX 160U
#define CFW_RGB_MAX_RIPPLES 4U

typedef struct {
    cfw_rgb_effect_t effect;
    cfw_rgb_effect_t overlay_effect; /* 第 2+ 層疊加互動特效（OFF = 無疊加） */
    uint8_t brightness;              /* 0..255 */
    uint8_t speed;                   /* 1..20 */
    uint8_t direction;               /* 0=Left, 1=Right, 2=Up, 3=Down */
    uint8_t palette;         /* 0=Rainbow, 1=Navy, 2=Fire, 3=Summer, 4=Hot, 5=BlueSpectrum */
    uint8_t base_brightness; /* 互動特效底色亮度百分比 0..100 */
    uint16_t caps_color_565; /* CapsLock 指示燈色 (0xFFFF = 跟隨主燈效) */
    uint16_t fn_lock_color_565;
    uint16_t scroll_color_565;
    uint16_t num_color_565;
    cfw_rgb_color_t primary_color;
    cfw_rgb_color_t secondary_color; /* Spiral / Noise / AnalogMixing 次要色 */
    cfw_rgb_color_t per_key_colors[CFW_RGB_LED_COUNT];
    bool use_per_key;
    uint8_t woot_effects_len;
    uint8_t woot_effects_pb[CFW_RGB_WOOT_EFFECTS_MAX];
    bool layer_enabled[3];                           /* Fn1..Fn3 層專屬每鍵 RGB 覆寫開關 */
    uint16_t layer_colors_565[3][CFW_RGB_LED_COUNT]; /* 0xFFFF = 透明不覆寫 */
} cfw_rgb_profile_t;

typedef struct {
    uint8_t row;
    uint8_t col;
    uint32_t start_ms;
    bool active;
} cfw_rgb_ripple_t;

typedef struct {
    bool host_control_active;
    bool host_override[CFW_RGB_LED_COUNT];
    cfw_rgb_color_t host_colors[CFW_RGB_LED_COUNT];
    uint8_t reactive_heat[CFW_RGB_LED_COUNT];
    bool prev_pressed[CFW_RGB_LED_COUNT];
    cfw_rgb_ripple_t ripples[CFW_RGB_MAX_RIPPLES];
    uint8_t next_ripple;
    uint8_t kb_leds;           /* 主機 HID Keyboard LED 狀態（bit0=Num, bit1=Caps, bit2=Scroll） */
    bool fn_locked;            /* Fn1 Lock 狀態 */
    uint8_t active_layer_mask; /* 當前活躍 Fn 層（bit1=Fn1, bit2=Fn2, bit3=Fn3） */
    cfw_rgb_color_t frame_keys[CFW_RGB_LED_COUNT];
} cfw_rgb_state_t;

/* 載入預設 RGB 燈效設定 */
void cfw_rgb_profile_default(cfw_rgb_profile_t *profile);

/* 初始化 RGB 執行期狀態 */
void cfw_rgb_state_init(cfw_rgb_state_t *state);

/* 將 Wooting RGB565 格式轉為 24-bit RGB888 */
cfw_rgb_color_t cfw_rgb_from_rgb565(uint16_t rgb565);

/* 主機（Wootility / Wooting RGB SDK）直接覆寫單鍵顏色與重置控制 */
void cfw_rgb_host_enter(cfw_rgb_state_t *state);
void cfw_rgb_host_leave(cfw_rgb_state_t *state);
void cfw_rgb_host_set_key(cfw_rgb_state_t *state, uint8_t key_idx, cfw_rgb_color_t color);
void cfw_rgb_host_reset_key(cfw_rgb_state_t *state, uint8_t key_idx);

/* 依目前時間與按鍵觸發狀態計算本幀各鍵顏色（frame_keys） */
void cfw_rgb_render(cfw_rgb_state_t *state, const cfw_rgb_profile_t *profile,
                    const bool *key_pressed, uint32_t now_ms);

/* 支援 Tachyon Mode（鎖定低干擾靜態或熄燈，免除動畫運算與 PWM 雜訊）之渲染介面 */
void cfw_rgb_render_ex(cfw_rgb_state_t *state, const cfw_rgb_profile_t *profile,
                       const bool *key_pressed, uint32_t now_ms, bool tachyon_mode);

/* 完整磁軸類比連動燈效渲染（支援 Analog Touch / RT / Ripple / Scan / Spiral / Noise / Heatmap） */
void cfw_rgb_render_analog(cfw_rgb_state_t *state, const cfw_rgb_profile_t *profile,
                           const bool *key_pressed, const uint8_t *key_analog_u8, uint32_t now_ms,
                           bool tachyon_mode);

/* 將邏輯鍵顏色依板級蛇形順序編碼為 WS2812 SPI GRB 位元串流 */
void cfw_rgb_encode_ws2812(const cfw_rgb_color_t key_colors[CFW_RGB_LED_COUNT],
                           uint8_t out_spi_buf[CFW_WS2812_FRAME_BYTES]);

#ifdef __cplusplus
}
#endif

#endif /* CFW_RGB_H */
