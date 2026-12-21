#ifndef CFW_RGB_H
#define CFW_RGB_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 單顆 LED RGB 顏色資料結構 */
typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} cfw_rgb_color_t;

/* 燈效模式列舉（後續對齊 Wootility 燈效參數） */
typedef enum {
    CFW_RGB_EFFECT_OFF = 0,
    CFW_RGB_EFFECT_STATIC = 1,
    CFW_RGB_EFFECT_BREATHING = 2,
    CFW_RGB_EFFECT_WAVE = 3,
    CFW_RGB_EFFECT_REACTIVE = 4,
} cfw_rgb_effect_t;

#ifdef __cplusplus
}
#endif

#endif /* CFW_RGB_H */
