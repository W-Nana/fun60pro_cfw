#include "cfw/rgb.h"

#include "cfw/board_tables.h"

#include <stddef.h>
#include <string.h>

static uint8_t scale_u8(uint8_t val, uint8_t factor) {
    /* 零除法精確近似：(val * factor + 255) >> 8（0 -> 0, 255*255 -> 255） */
    if (val == 0U || factor == 0U) {
        return 0U;
    }
    return (uint8_t)(((uint32_t)val * (uint32_t)factor + 255U) >> 8);
}

/* 4-bit Nibble -> 4 bytes WS2812 SPI 位元樣式查表（零分支極速編碼） */
static const uint8_t k_ws2812_nibble_lut[16][4] = {
    {CFW_WS2812_BIT0, CFW_WS2812_BIT0, CFW_WS2812_BIT0, CFW_WS2812_BIT0},
    {CFW_WS2812_BIT0, CFW_WS2812_BIT0, CFW_WS2812_BIT0, CFW_WS2812_BIT1},
    {CFW_WS2812_BIT0, CFW_WS2812_BIT0, CFW_WS2812_BIT1, CFW_WS2812_BIT0},
    {CFW_WS2812_BIT0, CFW_WS2812_BIT0, CFW_WS2812_BIT1, CFW_WS2812_BIT1},
    {CFW_WS2812_BIT0, CFW_WS2812_BIT1, CFW_WS2812_BIT0, CFW_WS2812_BIT0},
    {CFW_WS2812_BIT0, CFW_WS2812_BIT1, CFW_WS2812_BIT0, CFW_WS2812_BIT1},
    {CFW_WS2812_BIT0, CFW_WS2812_BIT1, CFW_WS2812_BIT1, CFW_WS2812_BIT0},
    {CFW_WS2812_BIT0, CFW_WS2812_BIT1, CFW_WS2812_BIT1, CFW_WS2812_BIT1},
    {CFW_WS2812_BIT1, CFW_WS2812_BIT0, CFW_WS2812_BIT0, CFW_WS2812_BIT0},
    {CFW_WS2812_BIT1, CFW_WS2812_BIT0, CFW_WS2812_BIT0, CFW_WS2812_BIT1},
    {CFW_WS2812_BIT1, CFW_WS2812_BIT0, CFW_WS2812_BIT1, CFW_WS2812_BIT0},
    {CFW_WS2812_BIT1, CFW_WS2812_BIT0, CFW_WS2812_BIT1, CFW_WS2812_BIT1},
    {CFW_WS2812_BIT1, CFW_WS2812_BIT1, CFW_WS2812_BIT0, CFW_WS2812_BIT0},
    {CFW_WS2812_BIT1, CFW_WS2812_BIT1, CFW_WS2812_BIT0, CFW_WS2812_BIT1},
    {CFW_WS2812_BIT1, CFW_WS2812_BIT1, CFW_WS2812_BIT1, CFW_WS2812_BIT0},
    {CFW_WS2812_BIT1, CFW_WS2812_BIT1, CFW_WS2812_BIT1, CFW_WS2812_BIT1},
};

static cfw_rgb_color_t color_wheel(uint8_t pos) {
    cfw_rgb_color_t c;
    if (pos < 85U) {
        c.r = (uint8_t)(255U - pos * 3U);
        c.g = (uint8_t)(pos * 3U);
        c.b = 0U;
    } else if (pos < 170U) {
        uint8_t p = (uint8_t)(pos - 85U);
        c.r = 0U;
        c.g = (uint8_t)(255U - p * 3U);
        c.b = (uint8_t)(p * 3U);
    } else {
        uint8_t p = (uint8_t)(pos - 170U);
        c.r = (uint8_t)(p * 3U);
        c.g = 0U;
        c.b = (uint8_t)(255U - p * 3U);
    }
    return c;
}

static void encode_byte_ws2812(uint8_t *dst, uint8_t val) {
    memcpy(&dst[0], k_ws2812_nibble_lut[val >> 4], 4U);
    memcpy(&dst[4], k_ws2812_nibble_lut[val & 0x0FU], 4U);
}

void cfw_rgb_profile_default(cfw_rgb_profile_t *profile) {
    if (profile == NULL) {
        return;
    }
    memset(profile, 0, sizeof(*profile));
    profile->effect = CFW_RGB_EFFECT_WAVE;
    profile->brightness = 180U;
    profile->speed = 5U;
    profile->primary_color.r = 74U;
    profile->primary_color.g = 144U;
    profile->primary_color.b = 226U;
    profile->use_per_key = false;
    for (uint32_t i = 0U; i < CFW_RGB_LED_COUNT; ++i) {
        profile->per_key_colors[i] = profile->primary_color;
    }
}

void cfw_rgb_state_init(cfw_rgb_state_t *state) {
    if (state == NULL) {
        return;
    }
    memset(state, 0, sizeof(*state));
}

cfw_rgb_color_t cfw_rgb_from_rgb565(uint16_t rgb565) {
    uint8_t r5 = (uint8_t)((rgb565 >> 11) & 0x1FU);
    uint8_t g6 = (uint8_t)((rgb565 >> 5) & 0x3FU);
    uint8_t b5 = (uint8_t)(rgb565 & 0x1FU);
    cfw_rgb_color_t out;
    out.r = (uint8_t)((r5 << 3) | (r5 >> 2));
    out.g = (uint8_t)((g6 << 2) | (g6 >> 4));
    out.b = (uint8_t)((b5 << 3) | (b5 >> 2));
    return out;
}

void cfw_rgb_host_enter(cfw_rgb_state_t *state) {
    if (state == NULL) {
        return;
    }
    state->host_control_active = true;
}

void cfw_rgb_host_leave(cfw_rgb_state_t *state) {
    if (state == NULL) {
        return;
    }
    state->host_control_active = false;
    memset(state->host_override, 0, sizeof(state->host_override));
}

void cfw_rgb_host_set_key(cfw_rgb_state_t *state, uint8_t key_idx, cfw_rgb_color_t color) {
    if (state == NULL || key_idx >= CFW_RGB_LED_COUNT) {
        return;
    }
    state->host_override[key_idx] = true;
    state->host_colors[key_idx] = color;
}

void cfw_rgb_host_reset_key(cfw_rgb_state_t *state, uint8_t key_idx) {
    if (state == NULL || key_idx >= CFW_RGB_LED_COUNT) {
        return;
    }
    state->host_override[key_idx] = false;
}

void cfw_rgb_render_ex(cfw_rgb_state_t *state, const cfw_rgb_profile_t *profile,
                       const bool *key_pressed, uint32_t now_ms, bool tachyon_mode) {
    if (state == NULL || profile == NULL) {
        return;
    }

    /* Wooting 60HE v2 Tachyon Mode：鎖定靜態底色（無動態特效與動畫刷幀），將 CPU 與電源雜訊降至最低 */
    if (tachyon_mode && !state->host_control_active) {
        uint8_t eff_bright = (profile->brightness > 96U) ? 96U : profile->brightness;
        for (uint32_t i = 0U; i < CFW_RGB_LED_COUNT; ++i) {
            if (profile->effect == CFW_RGB_EFFECT_OFF) {
                state->frame_keys[i] = (cfw_rgb_color_t){0U, 0U, 0U};
            } else {
                cfw_rgb_color_t c =
                    profile->use_per_key ? profile->per_key_colors[i] : profile->primary_color;
                state->frame_keys[i].r = scale_u8(c.r, eff_bright);
                state->frame_keys[i].g = scale_u8(c.g, eff_bright);
                state->frame_keys[i].b = scale_u8(c.b, eff_bright);
            }
        }
        return;
    }

    uint32_t speed = (profile->speed == 0U) ? 1U : (uint32_t)profile->speed;
    uint8_t phase = (uint8_t)((now_ms * speed) >> 5);

    /* 計算三角波呼吸亮度係數（0..255） */
    uint8_t breath = (phase < 128U) ? (uint8_t)(phase * 2U) : (uint8_t)((255U - phase) * 2U);

    for (uint32_t i = 0U; i < CFW_RGB_LED_COUNT; ++i) {
        if (key_pressed != NULL && key_pressed[i]) {
            state->reactive_heat[i] = 255U;
        } else if (state->reactive_heat[i] > 12U) {
            state->reactive_heat[i] = (uint8_t)(state->reactive_heat[i] - 12U);
        } else {
            state->reactive_heat[i] = 0U;
        }

        if (state->host_control_active && state->host_override[i]) {
            state->frame_keys[i] = state->host_colors[i];
            continue;
        }

        cfw_rgb_color_t c = {0U, 0U, 0U};
        switch (profile->effect) {
        case CFW_RGB_EFFECT_OFF:
            break;

        case CFW_RGB_EFFECT_STATIC:
            c = profile->use_per_key ? profile->per_key_colors[i] : profile->primary_color;
            break;

        case CFW_RGB_EFFECT_BREATHING: {
            cfw_rgb_color_t base =
                profile->use_per_key ? profile->per_key_colors[i] : profile->primary_color;
            c.r = scale_u8(base.r, breath);
            c.g = scale_u8(base.g, breath);
            c.b = scale_u8(base.b, breath);
            break;
        }

        case CFW_RGB_EFFECT_WAVE: {
            uint8_t col_offset = (uint8_t)(CFW_BOARD_WOOTING_COL[i] * 14U);
            c = color_wheel((uint8_t)(phase + col_offset));
            break;
        }

        case CFW_RGB_EFFECT_RAINBOW:
            c = color_wheel(phase);
            break;

        case CFW_RGB_EFFECT_REACTIVE: {
            cfw_rgb_color_t base =
                profile->use_per_key ? profile->per_key_colors[i] : profile->primary_color;
            uint8_t heat = state->reactive_heat[i];
            c.r = scale_u8(base.r, heat);
            c.g = scale_u8(base.g, heat);
            c.b = scale_u8(base.b, heat);
            break;
        }

        default:
            c = profile->primary_color;
            break;
        }

        state->frame_keys[i].r = scale_u8(c.r, profile->brightness);
        state->frame_keys[i].g = scale_u8(c.g, profile->brightness);
        state->frame_keys[i].b = scale_u8(c.b, profile->brightness);
    }
}

void cfw_rgb_render(cfw_rgb_state_t *state, const cfw_rgb_profile_t *profile,
                    const bool *key_pressed, uint32_t now_ms) {
    cfw_rgb_render_ex(state, profile, key_pressed, now_ms, false);
}

void cfw_rgb_encode_ws2812(const cfw_rgb_color_t key_colors[CFW_RGB_LED_COUNT],
                           uint8_t out_spi_buf[CFW_WS2812_FRAME_BYTES]) {
    if (key_colors == NULL || out_spi_buf == NULL) {
        return;
    }

    for (uint32_t chain_idx = 0U; chain_idx < CFW_RGB_LED_COUNT; ++chain_idx) {
        uint8_t key_idx = CFW_BOARD_LED_CHAIN_TO_KEY[chain_idx];
        cfw_rgb_color_t c = {0U, 0U, 0U};
        if (key_idx < CFW_RGB_LED_COUNT) {
            c = key_colors[key_idx];
        }
        uint8_t *slot = &out_spi_buf[chain_idx * CFW_WS2812_BYTES_PER_LED];
        /* WS2812 線路順序為 GRB */
        encode_byte_ws2812(&slot[0], c.g);
        encode_byte_ws2812(&slot[8], c.r);
        encode_byte_ws2812(&slot[16], c.b);
    }
}
