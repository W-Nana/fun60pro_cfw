#ifndef CFW_KEYMAP_H
#define CFW_KEYMAP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 鍵位層數與進階按鍵功能預留介面（供後續擴充 DKS / Mod-Tap / SOCD） */
#define CFW_MAX_PROFILES 4U
#define CFW_MAX_LAYERS 4U

typedef enum {
    CFW_KEY_MODE_NORMAL = 0,
    CFW_KEY_MODE_RAPID_TRIGGER = 1,
    CFW_KEY_MODE_DKS = 2,
    CFW_KEY_MODE_MOD_TAP = 3,
    CFW_KEY_MODE_SOCD = 4,
} cfw_key_mode_t;

typedef struct {
    uint16_t hid_keycode; /* USB HID Usage ID */
    cfw_key_mode_t mode;  /* 按鍵運作模式 */
} cfw_key_binding_t;

#ifdef __cplusplus
}
#endif

#endif /* CFW_KEYMAP_H */
