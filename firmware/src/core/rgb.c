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

static cfw_rgb_color_t lerp_color(cfw_rgb_color_t a, cfw_rgb_color_t b, uint8_t t) {
    uint8_t inv = (uint8_t)(255U - t);
    cfw_rgb_color_t out;
    out.r = (uint8_t)(scale_u8(a.r, inv) + scale_u8(b.r, t));
    out.g = (uint8_t)(scale_u8(a.g, inv) + scale_u8(b.g, t));
    out.b = (uint8_t)(scale_u8(a.b, inv) + scale_u8(b.b, t));
    return out;
}

static cfw_rgb_color_t palette_color(uint8_t palette, uint8_t pos) {
    switch (palette) {
    case 1U: { /* Navy: 深藍 -> 靛紫 -> 青藍 */
        const cfw_rgb_color_t c0 = {10U, 25U, 140U};
        const cfw_rgb_color_t c1 = {75U, 0U, 180U};
        const cfw_rgb_color_t c2 = {0U, 175U, 255U};
        if (pos < 85U) {
            return lerp_color(c0, c1, (uint8_t)(pos * 3U));
        }
        if (pos < 170U) {
            return lerp_color(c1, c2, (uint8_t)((pos - 85U) * 3U));
        }
        return lerp_color(c2, c0, (uint8_t)((pos - 170U) * 3U));
    }
    case 2U: { /* Fire: 深紅 -> 橘 -> 金黃 */
        const cfw_rgb_color_t c0 = {200U, 10U, 0U};
        const cfw_rgb_color_t c1 = {255U, 95U, 0U};
        const cfw_rgb_color_t c2 = {255U, 235U, 40U};
        if (pos < 85U) {
            return lerp_color(c0, c1, (uint8_t)(pos * 3U));
        }
        if (pos < 170U) {
            return lerp_color(c1, c2, (uint8_t)((pos - 85U) * 3U));
        }
        return lerp_color(c2, c0, (uint8_t)((pos - 170U) * 3U));
    }
    case 3U: { /* Summer: 青綠 -> 暖黃 -> 珊瑚粉 */
        const cfw_rgb_color_t c0 = {0U, 220U, 160U};
        const cfw_rgb_color_t c1 = {255U, 220U, 40U};
        const cfw_rgb_color_t c2 = {255U, 90U, 110U};
        if (pos < 85U) {
            return lerp_color(c0, c1, (uint8_t)(pos * 3U));
        }
        if (pos < 170U) {
            return lerp_color(c1, c2, (uint8_t)((pos - 85U) * 3U));
        }
        return lerp_color(c2, c0, (uint8_t)((pos - 170U) * 3U));
    }
    case 4U: { /* Hot: 桃紅 -> 紫紅 -> 橘紅 */
        const cfw_rgb_color_t c0 = {255U, 20U, 140U};
        const cfw_rgb_color_t c1 = {160U, 20U, 255U};
        const cfw_rgb_color_t c2 = {255U, 120U, 20U};
        if (pos < 85U) {
            return lerp_color(c0, c1, (uint8_t)(pos * 3U));
        }
        if (pos < 170U) {
            return lerp_color(c1, c2, (uint8_t)((pos - 85U) * 3U));
        }
        return lerp_color(c2, c0, (uint8_t)((pos - 170U) * 3U));
    }
    case 5U: { /* BlueSpectrum: 冰白 -> 天藍 -> 深海藍 */
        const cfw_rgb_color_t c0 = {140U, 230U, 255U};
        const cfw_rgb_color_t c1 = {0U, 140U, 255U};
        const cfw_rgb_color_t c2 = {20U, 40U, 200U};
        if (pos < 85U) {
            return lerp_color(c0, c1, (uint8_t)(pos * 3U));
        }
        if (pos < 170U) {
            return lerp_color(c1, c2, (uint8_t)((pos - 85U) * 3U));
        }
        return lerp_color(c2, c0, (uint8_t)((pos - 170U) * 3U));
    }
    default: /* 0: Rainbow */
        return color_wheel(pos);
    }
}

static uint8_t abs_diff_u8(uint8_t a, uint8_t b) {
    return (a > b) ? (uint8_t)(a - b) : (uint8_t)(b - a);
}

static uint8_t find_indicator_key_idx(uint8_t base_hid) {
    for (uint8_t i = 0U; i < CFW_RGB_LED_COUNT && i < CFW_MATRIX_KEY_COUNT; ++i) {
        if (CFW_BOARD_DEFAULT_KEYCODES[i] == base_hid) {
            return i;
        }
    }
    return 0xFFU;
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
    profile->overlay_effect = CFW_RGB_EFFECT_OFF;
#if CFW_RGB_LED_COUNT > 64U
    /* 82-LED boards (M1 V5 TMR): vivid default brightness within USB power budget */
    profile->brightness = 180U;
#else
    profile->brightness = 180U;
#endif
    profile->speed = 5U;
    profile->direction = 0U;
    profile->palette = 0U;
    profile->base_brightness = 20U;
    profile->caps_color_565 = 0xFFFFU;
    profile->fn_lock_color_565 = 0xFFFFU;
    profile->scroll_color_565 = 0xFFFFU;
    profile->num_color_565 = 0xFFFFU;
    profile->primary_color.r = 74U;
    profile->primary_color.g = 144U;
    profile->primary_color.b = 226U;
    profile->secondary_color.r = 255U;
    profile->secondary_color.g = 90U;
    profile->secondary_color.b = 180U;
    profile->use_per_key = false;
    for (uint32_t i = 0U; i < CFW_RGB_LED_COUNT; ++i) {
        profile->per_key_colors[i] = profile->primary_color;
    }
    for (uint32_t l = 0U; l < 3U; ++l) {
        profile->layer_enabled[l] = false;
        for (uint32_t i = 0U; i < CFW_RGB_LED_COUNT; ++i) {
            profile->layer_colors_565[l][i] = 0xFFFFU;
        }
    }
    /* 預填 Wootility RgbEffects Wave(Rainbow, speed=50, Left) 確保首次連線同步 */
    static const uint8_t k_default_wave_pb[8] = {
        0x0AU, 0x06U, 0x0AU, 0x04U, 0x08U, 0x00U, 0x10U, 0x32U,
    };
    memcpy(profile->woot_effects_pb, k_default_wave_pb, sizeof(k_default_wave_pb));
    profile->woot_effects_len = (uint8_t)sizeof(k_default_wave_pb);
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

void cfw_rgb_render_analog(cfw_rgb_state_t *state, const cfw_rgb_profile_t *profile,
                           const bool *key_pressed, const uint8_t *key_analog_u8, uint32_t now_ms,
                           bool tachyon_mode) {
    if (state == NULL || profile == NULL) {
        return;
    }

    /* Wooting 60HE v2 Tachyon Mode：鎖定靜態底色（無動態特效與動畫刷幀），但仍保留 Fn 層與指示燈 */
    if (tachyon_mode && !state->host_control_active) {
        uint8_t eff_bright = (profile->brightness > 96U) ? 96U : profile->brightness;
        for (uint32_t i = 0U; i < CFW_RGB_LED_COUNT; ++i) {
            if (profile->effect == CFW_RGB_EFFECT_OFF || eff_bright == 0U) {
                state->frame_keys[i] = (cfw_rgb_color_t){0U, 0U, 0U};
            } else {
                cfw_rgb_color_t c =
                    profile->use_per_key ? profile->per_key_colors[i] : profile->primary_color;
                state->frame_keys[i].r = scale_u8(c.r, eff_bright);
                state->frame_keys[i].g = scale_u8(c.g, eff_bright);
                state->frame_keys[i].b = scale_u8(c.b, eff_bright);
            }
        }
        if (eff_bright > 0U && state->active_layer_mask != 0U) {
            int8_t layer_idx = -1;
            if ((state->active_layer_mask & (1U << 3)) != 0U && profile->layer_enabled[2]) {
                layer_idx = 2;
            } else if ((state->active_layer_mask & (1U << 2)) != 0U && profile->layer_enabled[1]) {
                layer_idx = 1;
            } else if ((state->active_layer_mask & (1U << 1)) != 0U && profile->layer_enabled[0]) {
                layer_idx = 0;
            }
            if (layer_idx >= 0) {
                for (uint32_t i = 0U; i < CFW_RGB_LED_COUNT; ++i) {
                    uint16_t raw565 = profile->layer_colors_565[layer_idx][i];
                    if (raw565 != 0xFFFFU) {
                        cfw_rgb_color_t lc = cfw_rgb_from_rgb565(raw565);
                        state->frame_keys[i].r = scale_u8(lc.r, eff_bright);
                        state->frame_keys[i].g = scale_u8(lc.g, eff_bright);
                        state->frame_keys[i].b = scale_u8(lc.b, eff_bright);
                    }
                }
            }
        }
        if (eff_bright > 0U) {
            uint8_t caps_idx = find_indicator_key_idx(0x39U);
            uint8_t fn_idx = find_indicator_key_idx(0x00U);
            if (((state->kb_leds & 0x02U) != 0U) && profile->caps_color_565 != 0xFFFFU &&
                caps_idx < CFW_RGB_LED_COUNT) {
                cfw_rgb_color_t ic = cfw_rgb_from_rgb565(profile->caps_color_565);
                state->frame_keys[caps_idx].r = scale_u8(ic.r, eff_bright);
                state->frame_keys[caps_idx].g = scale_u8(ic.g, eff_bright);
                state->frame_keys[caps_idx].b = scale_u8(ic.b, eff_bright);
            }
            if (state->fn_locked && profile->fn_lock_color_565 != 0xFFFFU &&
                fn_idx < CFW_RGB_LED_COUNT) {
                cfw_rgb_color_t fc = cfw_rgb_from_rgb565(profile->fn_lock_color_565);
                state->frame_keys[fn_idx].r = scale_u8(fc.r, eff_bright);
                state->frame_keys[fn_idx].g = scale_u8(fc.g, eff_bright);
                state->frame_keys[fn_idx].b = scale_u8(fc.b, eff_bright);
            }
        }
        return;
    }

    uint32_t speed = (profile->speed == 0U) ? 1U : (uint32_t)profile->speed;
    uint8_t phase = (uint8_t)((now_ms * speed) >> 5);
    uint8_t breath = (phase < 128U) ? (uint8_t)(phase * 2U) : (uint8_t)((255U - phase) * 2U);
    uint8_t base_dim = (uint8_t)(((uint32_t)profile->base_brightness * 255U) / 100U);
    uint8_t decay = (uint8_t)(4U + speed);

    /* 偵測新按下邊緣，為漣漪特效註冊波源 */
    if (key_pressed != NULL) {
        for (uint32_t i = 0U; i < CFW_RGB_LED_COUNT; ++i) {
            if (key_pressed[i] && !state->prev_pressed[i]) {
                uint8_t slot = state->next_ripple % CFW_RGB_MAX_RIPPLES;
                state->next_ripple = (uint8_t)((slot + 1U) % CFW_RGB_MAX_RIPPLES);
                state->ripples[slot].row = CFW_BOARD_WOOTING_ROW[i];
                state->ripples[slot].col = CFW_BOARD_WOOTING_COL[i];
                state->ripples[slot].start_ms = now_ms;
                state->ripples[slot].active = true;
            }
            state->prev_pressed[i] = key_pressed[i];
        }
    }

    /* 進入逐鍵著色前先統一淘汰過期漣漪，避免 32-bit 乘法 ~4.14 天溢位重播並省去 61 次重複算式 */
    uint32_t max_ripple_age = (19UL << 7) / (uint32_t)(speed + 2U);
    for (uint8_t s = 0U; s < CFW_RGB_MAX_RIPPLES; ++s) {
        if (state->ripples[s].active && (now_ms - state->ripples[s].start_ms) > max_ripple_age) {
            state->ripples[s].active = false;
        }
    }

    for (uint32_t i = 0U; i < CFW_RGB_LED_COUNT; ++i) {
        bool pressed = (key_pressed != NULL && key_pressed[i]);
        uint8_t analog = (key_analog_u8 != NULL) ? key_analog_u8[i] : (pressed ? 255U : 0U);

        if (pressed) {
            state->reactive_heat[i] = 255U;
        } else if (state->reactive_heat[i] > decay) {
            state->reactive_heat[i] = (uint8_t)(state->reactive_heat[i] - decay);
        } else {
            state->reactive_heat[i] = 0U;
        }

        if (state->host_control_active && state->host_override[i]) {
            state->frame_keys[i] = state->host_colors[i];
            continue;
        }

        uint8_t r_pos = CFW_BOARD_WOOTING_ROW[i];
        uint8_t c_pos = CFW_BOARD_WOOTING_COL[i];
        cfw_rgb_color_t base =
            profile->use_per_key ? profile->per_key_colors[i] : profile->primary_color;
        cfw_rgb_color_t c = {0U, 0U, 0U};

        switch (profile->effect) {
        case CFW_RGB_EFFECT_OFF:
            break;

        case CFW_RGB_EFFECT_STATIC:
            c = base;
            break;

        case CFW_RGB_EFFECT_BREATHING: {
            uint8_t factor =
                (uint8_t)(base_dim + (((uint32_t)(255U - base_dim) * (uint32_t)breath) >> 8));
            c.r = scale_u8(base.r, factor);
            c.g = scale_u8(base.g, factor);
            c.b = scale_u8(base.b, factor);
            break;
        }

        case CFW_RGB_EFFECT_WAVE: {
            uint8_t wave_pos = 0U;
            if (profile->direction == 1U) { /* Right */
                wave_pos = (uint8_t)(phase - (uint8_t)(c_pos * 16U));
            } else if (profile->direction == 2U) { /* Up */
                wave_pos = (uint8_t)(phase + (uint8_t)(r_pos * 44U));
            } else if (profile->direction == 3U) { /* Down */
                wave_pos = (uint8_t)(phase - (uint8_t)(r_pos * 44U));
            } else { /* 0: Left */
                wave_pos = (uint8_t)(phase + (uint8_t)(c_pos * 16U));
            }
            c = palette_color(profile->palette, wave_pos);
            break;
        }

        case CFW_RGB_EFFECT_RAINBOW:
            c = palette_color(profile->palette, phase);
            break;

        case CFW_RGB_EFFECT_REACTIVE: {
            uint8_t h = state->reactive_heat[i];
            uint8_t factor = (h > base_dim) ? h : base_dim;
            c.r = scale_u8(base.r, factor);
            c.g = scale_u8(base.g, factor);
            c.b = scale_u8(base.b, factor);
            break;
        }

        case CFW_RGB_EFFECT_SCAN: {
            uint8_t scan_idx = (uint8_t)((phase * 14U) >> 8);
            uint8_t target = (profile->direction == 1U) ? (uint8_t)(13U - scan_idx) : scan_idx;
            uint8_t dist = abs_diff_u8(c_pos, target);
            uint8_t level = (dist == 0U) ? 255U : ((dist == 1U) ? 140U : base_dim);
            c.r = scale_u8(base.r, level);
            c.g = scale_u8(base.g, level);
            c.b = scale_u8(base.b, level);
            break;
        }

        case CFW_RGB_EFFECT_RIPPLE: {
            uint8_t best = base_dim;
            for (uint8_t s = 0U; s < CFW_RGB_MAX_RIPPLES; ++s) {
                if (!state->ripples[s].active) {
                    continue;
                }
                uint32_t age = now_ms - state->ripples[s].start_ms;
                uint32_t radius = (age * (speed + 2U)) >> 7;
                if (radius > 18U) {
                    state->ripples[s].active = false;
                    continue;
                }
                uint8_t d = (uint8_t)(abs_diff_u8(r_pos, state->ripples[s].row) * 2U +
                                      abs_diff_u8(c_pos, state->ripples[s].col));
                uint8_t ring = abs_diff_u8(d, (uint8_t)radius);
                if (ring <= 2U) {
                    uint8_t val = (uint8_t)(255U - ring * 90U);
                    if (val > best) {
                        best = val;
                    }
                }
            }
            c.r = scale_u8(base.r, best);
            c.g = scale_u8(base.g, best);
            c.b = scale_u8(base.b, best);
            break;
        }

        case CFW_RGB_EFFECT_ANALOG_TOUCH: {
            uint8_t level =
                (uint8_t)(base_dim + (((uint32_t)(255U - base_dim) * (uint32_t)analog) >> 8));
            c.r = scale_u8(base.r, level);
            c.g = scale_u8(base.g, level);
            c.b = scale_u8(base.b, level);
            break;
        }

        case CFW_RGB_EFFECT_RAPID_TRIGGER: {
            const cfw_rgb_color_t active_col = {255U, 255U, 255U};
            if (pressed) {
                c = active_col;
            } else {
                uint8_t h = state->reactive_heat[i];
                uint8_t level = (h > base_dim) ? h : base_dim;
                c.r = scale_u8(base.r, level);
                c.g = scale_u8(base.g, level);
                c.b = scale_u8(base.b, level);
            }
            break;
        }

        case CFW_RGB_EFFECT_SPIRAL: {
            uint8_t dr = abs_diff_u8(r_pos, 2U);
            uint8_t dc = abs_diff_u8(c_pos, 6U);
            uint8_t angle_approx = (uint8_t)((c_pos * 18U) + (r_pos * 28U) + (dr + dc) * 12U);
            c = palette_color(profile->palette, (uint8_t)(phase + angle_approx));
            break;
        }

        case CFW_RGB_EFFECT_NOISE: {
            uint8_t n = (uint8_t)(phase + (uint8_t)(i * 37U));
            uint8_t tri = (n < 128U) ? (uint8_t)(n * 2U) : (uint8_t)((255U - n) * 2U);
            c = palette_color(profile->palette, (uint8_t)(tri + (uint8_t)(i * 11U)));
            c.r = scale_u8(c.r, tri);
            c.g = scale_u8(c.g, tri);
            c.b = scale_u8(c.b, tri);
            break;
        }

        case CFW_RGB_EFFECT_HEATMAP: {
            uint8_t h = state->reactive_heat[i];
            const cfw_rgb_color_t cold = {0U, 45U, 180U};
            const cfw_rgb_color_t warm = {255U, 60U, 0U};
            c = lerp_color(cold, warm, h);
            break;
        }

        case CFW_RGB_EFFECT_ANALOG_JELLY:
        case CFW_RGB_EFFECT_ANALOG_BOMB: {
            /* 依周圍各鍵類比按壓深度產生即時波紋／能量擴散（Jelly 柔和鄰鍵，Bomb 大半徑爆發） */
            uint8_t peak = base_dim;
            uint8_t max_dist = (profile->effect == CFW_RGB_EFFECT_ANALOG_BOMB) ? 6U : 3U;
            if (key_analog_u8 != NULL) {
                for (uint32_t j = 0U; j < CFW_RGB_LED_COUNT; ++j) {
                    if (key_analog_u8[j] == 0U) {
                        continue;
                    }
                    uint8_t d = (uint8_t)(abs_diff_u8(r_pos, CFW_BOARD_WOOTING_ROW[j]) +
                                          abs_diff_u8(c_pos, CFW_BOARD_WOOTING_COL[j]));
                    if (d <= max_dist) {
                        uint8_t falloff =
                            (uint8_t)(((uint32_t)key_analog_u8[j] * (uint32_t)(max_dist + 1U - d)) /
                                      (uint32_t)(max_dist + 1U));
                        if (falloff > peak) {
                            peak = falloff;
                        }
                    }
                }
            } else if (pressed) {
                peak = 255U;
            }
            c.r = scale_u8(base.r, peak);
            c.g = scale_u8(base.g, peak);
            c.b = scale_u8(base.b, peak);
            break;
        }

        case CFW_RGB_EFFECT_ANALOG_MIXING: {
            /* 按壓深度將主色平滑混合至次要色 */
            c = lerp_color(base, profile->secondary_color, analog);
            break;
        }

        case CFW_RGB_EFFECT_SNAKE: {
            /* 蛇形燈帶依實體走線順序流動（支援正反方向） */
            uint8_t head = (uint8_t)((phase * CFW_RGB_LED_COUNT) >> 8);
            if (profile->direction == 1U || profile->direction == 3U) {
                head = (uint8_t)(CFW_RGB_LED_COUNT - 1U - head);
            }
            uint8_t dist = (i >= head) ? (uint8_t)(i - head) : (uint8_t)(head - i);
            uint8_t level =
                (dist == 0U) ? 255U : ((dist <= 4U) ? (uint8_t)(220U - dist * 40U) : base_dim);
            c.r = scale_u8(base.r, level);
            c.g = scale_u8(base.g, level);
            c.b = scale_u8(base.b, level);
            break;
        }

        default:
            c = base;
            break;
        }

        /* 若設定多層 RGB 特效（overlay_effect != OFF），疊加上層互動亮點（飽和加色） */
        if (profile->overlay_effect != CFW_RGB_EFFECT_OFF) {
            uint8_t ov_lvl = 0U;
            if (profile->overlay_effect == CFW_RGB_EFFECT_REACTIVE ||
                profile->overlay_effect == CFW_RGB_EFFECT_HEATMAP) {
                ov_lvl = state->reactive_heat[i];
            } else if (profile->overlay_effect == CFW_RGB_EFFECT_ANALOG_TOUCH ||
                       profile->overlay_effect == CFW_RGB_EFFECT_ANALOG_MIXING) {
                ov_lvl = analog;
            } else if (profile->overlay_effect == CFW_RGB_EFFECT_RAPID_TRIGGER) {
                ov_lvl = pressed ? 255U : state->reactive_heat[i];
            } else if (profile->overlay_effect == CFW_RGB_EFFECT_RIPPLE ||
                       profile->overlay_effect == CFW_RGB_EFFECT_ANALOG_JELLY ||
                       profile->overlay_effect == CFW_RGB_EFFECT_ANALOG_BOMB) {
                for (uint8_t s = 0U; s < CFW_RGB_MAX_RIPPLES; ++s) {
                    if (!state->ripples[s].active) {
                        continue;
                    }
                    uint32_t age = now_ms - state->ripples[s].start_ms;
                    uint32_t radius = (age * (speed + 2U)) >> 7;
                    if (radius > 18U) {
                        state->ripples[s].active = false;
                        continue;
                    }
                    uint8_t d = (uint8_t)(abs_diff_u8(r_pos, state->ripples[s].row) * 2U +
                                          abs_diff_u8(c_pos, state->ripples[s].col));
                    uint8_t ring = abs_diff_u8(d, (uint8_t)radius);
                    if (ring <= 2U) {
                        uint8_t val = (uint8_t)(255U - ring * 90U);
                        if (val > ov_lvl) {
                            ov_lvl = val;
                        }
                    }
                }
            }
            if (ov_lvl > 0U) {
                uint16_t rr =
                    (uint16_t)c.r + (uint16_t)scale_u8(profile->secondary_color.r, ov_lvl);
                uint16_t gg =
                    (uint16_t)c.g + (uint16_t)scale_u8(profile->secondary_color.g, ov_lvl);
                uint16_t bb =
                    (uint16_t)c.b + (uint16_t)scale_u8(profile->secondary_color.b, ov_lvl);
                c.r = (rr > 255U) ? 255U : (uint8_t)rr;
                c.g = (gg > 255U) ? 255U : (uint8_t)gg;
                c.b = (bb > 255U) ? 255U : (uint8_t)bb;
            }
        }

        state->frame_keys[i].r = scale_u8(c.r, profile->brightness);
        state->frame_keys[i].g = scale_u8(c.g, profile->brightness);
        state->frame_keys[i].b = scale_u8(c.b, profile->brightness);
    }

    /* 套用活躍 Fn 層專屬 RGB 燈效覆寫（Fn3 > Fn2 > Fn1，0xFFFF 為透明不覆寫） */
    if (!state->host_control_active && profile->brightness > 0U && state->active_layer_mask != 0U) {
        int8_t layer_idx = -1;
        if ((state->active_layer_mask & (1U << 3)) != 0U && profile->layer_enabled[2]) {
            layer_idx = 2;
        } else if ((state->active_layer_mask & (1U << 2)) != 0U && profile->layer_enabled[1]) {
            layer_idx = 1;
        } else if ((state->active_layer_mask & (1U << 1)) != 0U && profile->layer_enabled[0]) {
            layer_idx = 0;
        }
        if (layer_idx >= 0) {
            for (uint32_t i = 0U; i < CFW_RGB_LED_COUNT; ++i) {
                uint16_t raw565 = profile->layer_colors_565[layer_idx][i];
                if (raw565 != 0xFFFFU) {
                    cfw_rgb_color_t lc = cfw_rgb_from_rgb565(raw565);
                    state->frame_keys[i].r = scale_u8(lc.r, profile->brightness);
                    state->frame_keys[i].g = scale_u8(lc.g, profile->brightness);
                    state->frame_keys[i].b = scale_u8(lc.b, profile->brightness);
                }
            }
        }
    }

    /* 套用 CapsLock 與 FnLock 指示燈高亮色（自動依板級鍵碼定位，支援 60% / 75% 等任意佈局） */
    if (!state->host_control_active && profile->brightness > 0U) {
        uint8_t caps_idx = find_indicator_key_idx(0x39U);
        uint8_t fn_idx = find_indicator_key_idx(0x00U);
        if (((state->kb_leds & 0x02U) != 0U) && profile->caps_color_565 != 0xFFFFU &&
            caps_idx < CFW_RGB_LED_COUNT) {
            cfw_rgb_color_t ic = cfw_rgb_from_rgb565(profile->caps_color_565);
            state->frame_keys[caps_idx].r = scale_u8(ic.r, profile->brightness);
            state->frame_keys[caps_idx].g = scale_u8(ic.g, profile->brightness);
            state->frame_keys[caps_idx].b = scale_u8(ic.b, profile->brightness);
        }
        if (state->fn_locked && profile->fn_lock_color_565 != 0xFFFFU &&
            fn_idx < CFW_RGB_LED_COUNT) {
            cfw_rgb_color_t fc = cfw_rgb_from_rgb565(profile->fn_lock_color_565);
            state->frame_keys[fn_idx].r = scale_u8(fc.r, profile->brightness);
            state->frame_keys[fn_idx].g = scale_u8(fc.g, profile->brightness);
            state->frame_keys[fn_idx].b = scale_u8(fc.b, profile->brightness);
        }
    }
}

void cfw_rgb_render_ex(cfw_rgb_state_t *state, const cfw_rgb_profile_t *profile,
                       const bool *key_pressed, uint32_t now_ms, bool tachyon_mode) {
    cfw_rgb_render_analog(state, profile, key_pressed, NULL, now_ms, tachyon_mode);
}

void cfw_rgb_render(cfw_rgb_state_t *state, const cfw_rgb_profile_t *profile,
                    const bool *key_pressed, uint32_t now_ms) {
    cfw_rgb_render_analog(state, profile, key_pressed, NULL, now_ms, false);
}

void cfw_rgb_encode_ws2812(const cfw_rgb_color_t key_colors[CFW_RGB_LED_COUNT],
                           uint8_t out_spi_buf[CFW_WS2812_FRAME_BYTES]) {
    if (key_colors == NULL || out_spi_buf == NULL) {
        return;
    }

#if CFW_RGB_LED_COUNT > 64U
    /*
     * 82-LED USB 5V power-budget limiter (28,000 channel-sum cap, ~45% of 82-LED full white
     * vs stock 2679's 48,708 cap): preserves vivid full-saturation colors and Tachyon LEDs
     * without crushing brightness while keeping USB 5V / analog VDDA rail rock-solid.
     */
    const uint32_t max_total_sum = 28000UL;
    uint32_t total_sum = 0UL;
    for (uint32_t i = 0U; i < CFW_RGB_LED_COUNT; ++i) {
        total_sum += (uint32_t)key_colors[i].r + (uint32_t)key_colors[i].g + (uint32_t)key_colors[i].b;
    }
    uint32_t scale_q8 = 256UL;
    if (total_sum > max_total_sum) {
        scale_q8 = (max_total_sum << 8) / total_sum;
    }
#endif

    for (uint32_t chain_idx = 0U; chain_idx < CFW_RGB_LED_COUNT; ++chain_idx) {
        uint8_t key_idx = CFW_BOARD_LED_CHAIN_TO_KEY[chain_idx];
        cfw_rgb_color_t c = {0U, 0U, 0U};
        if (key_idx < CFW_RGB_LED_COUNT) {
            c = key_colors[key_idx];
#if CFW_RGB_LED_COUNT > 64U
            if (scale_q8 < 256UL) {
                c.r = (uint8_t)(((uint32_t)c.r * scale_q8) >> 8);
                c.g = (uint8_t)(((uint32_t)c.g * scale_q8) >> 8);
                c.b = (uint8_t)(((uint32_t)c.b * scale_q8) >> 8);
            }
#endif
        }
        uint8_t *slot = &out_spi_buf[chain_idx * CFW_WS2812_BYTES_PER_LED];
        /* WS2812 線路順序為 GRB */
        encode_byte_ws2812(&slot[0], c.g);
        encode_byte_ws2812(&slot[8], c.r);
        encode_byte_ws2812(&slot[16], c.b);
    }
}
