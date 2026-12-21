#include "cfw/rgb.h"
#include "test_harness.h"

#include <string.h>

static void test_rgb565_conversion_and_host_control(void) {
    cfw_rgb_color_t red = cfw_rgb_from_rgb565(0xF800U);
    CFW_ASSERT_EQ_UINT(255U, red.r);
    CFW_ASSERT_EQ_UINT(0U, red.g);
    CFW_ASSERT_EQ_UINT(0U, red.b);

    cfw_rgb_color_t green = cfw_rgb_from_rgb565(0x07E0U);
    CFW_ASSERT_EQ_UINT(0U, green.r);
    CFW_ASSERT_EQ_UINT(255U, green.g);
    CFW_ASSERT_EQ_UINT(0U, green.b);

    cfw_rgb_profile_t prof;
    cfw_rgb_state_t state;
    cfw_rgb_profile_default(&prof);
    cfw_rgb_state_init(&state);
    prof.effect = CFW_RGB_EFFECT_OFF;

    /* 主機控制接管單鍵顏色，即使燈效為 OFF 亦應覆寫 */
    cfw_rgb_host_enter(&state);
    cfw_rgb_host_set_key(&state, 0U, red);
    cfw_rgb_render(&state, &prof, NULL, 100U);
    CFW_ASSERT_EQ_UINT(255U, state.frame_keys[0].r);
    CFW_ASSERT_EQ_UINT(0U, state.frame_keys[1].r);

    cfw_rgb_host_reset_key(&state, 0U);
    cfw_rgb_render(&state, &prof, NULL, 120U);
    CFW_ASSERT_EQ_UINT(0U, state.frame_keys[0].r);

    /* Tachyon Mode 鎖定靜態且將最高亮度限幅於 96 以壓低雜訊與功耗 */
    cfw_rgb_host_leave(&state);
    prof.effect = CFW_RGB_EFFECT_WAVE;
    prof.brightness = 255U;
    prof.primary_color = (cfw_rgb_color_t){255U, 100U, 50U};
    cfw_rgb_render_ex(&state, &prof, NULL, 500U, true);
    CFW_ASSERT_TRUE(state.frame_keys[0].r <= 96U && state.frame_keys[0].r >= 94U);
    CFW_ASSERT_EQ_UINT(state.frame_keys[0].r, state.frame_keys[10].r);
}

static void test_ws2812_serpentine_encoding(void) {
    cfw_rgb_color_t keys[CFW_RGB_LED_COUNT];
    uint8_t spi_buf[CFW_WS2812_FRAME_BYTES];
    memset(keys, 0, sizeof(keys));

    /* key 0 位於 chain 0，設為純綠 (G=0xFF, R=0x00, B=0x00) */
    keys[0].r = 0x00U;
    keys[0].g = 0xFFU;
    keys[0].b = 0x00U;

    /* key 27 位於蛇形燈鏈 chain 14（第 2 列最右側起始），設為純紅 */
    keys[27].r = 0xFFU;
    keys[27].g = 0x00U;
    keys[27].b = 0x00U;

    cfw_rgb_encode_ws2812(keys, spi_buf);

    /* chain 0: GRB = FF 00 00 -> 前 8 bytes 為 0xF0，後 16 bytes 為 0xC0 */
    for (uint32_t i = 0U; i < 8U; ++i) {
        CFW_ASSERT_EQ_UINT(CFW_WS2812_BIT1, spi_buf[i]);
    }
    for (uint32_t i = 8U; i < 24U; ++i) {
        CFW_ASSERT_EQ_UINT(CFW_WS2812_BIT0, spi_buf[i]);
    }

    /* chain 14: GRB = 00 FF 00 -> 中間 8 bytes（Red）為 0xF0 */
    const uint8_t *slot14 = &spi_buf[14U * CFW_WS2812_BYTES_PER_LED];
    for (uint32_t i = 0U; i < 8U; ++i) {
        CFW_ASSERT_EQ_UINT(CFW_WS2812_BIT0, slot14[i]);
    }
    for (uint32_t i = 8U; i < 16U; ++i) {
        CFW_ASSERT_EQ_UINT(CFW_WS2812_BIT1, slot14[i]);
    }
}

static void test_rgb_wootility_effects_and_analog_touch(void) {
    cfw_rgb_profile_t prof;
    cfw_rgb_state_t state;
    cfw_rgb_profile_default(&prof);
    cfw_rgb_state_init(&state);

    /* Analog Touch：未按壓為底色亮度，按到底為滿亮度 */
    prof.effect = CFW_RGB_EFFECT_ANALOG_TOUCH;
    prof.brightness = 255U;
    prof.base_brightness = 0U;
    prof.primary_color = (cfw_rgb_color_t){0U, 200U, 255U};
    uint8_t analog[CFW_RGB_LED_COUNT];
    bool pressed[CFW_RGB_LED_COUNT];
    memset(analog, 0, sizeof(analog));
    memset(pressed, 0, sizeof(pressed));
    analog[16] = 255U;
    pressed[16] = true;
    cfw_rgb_render_analog(&state, &prof, pressed, analog, 100U, false);
    CFW_ASSERT_EQ_UINT(0U, state.frame_keys[0].b);
    CFW_ASSERT_TRUE(state.frame_keys[16].b >= 250U);

    /* Ripple：按鍵觸發後隨時間向外擴散 */
    prof.effect = CFW_RGB_EFFECT_RIPPLE;
    prof.speed = 10U;
    cfw_rgb_render_analog(&state, &prof, pressed, analog, 120U, false);
    pressed[16] = false;
    cfw_rgb_render_analog(&state, &prof, pressed, analog, 160U, false);
    CFW_ASSERT_TRUE(state.ripples[0].active);

    /* Wave 不同色盤（Fire）應輸出暖色系（R > B） */
    prof.effect = CFW_RGB_EFFECT_WAVE;
    prof.palette = 2U; /* Fire */
    prof.direction = 1U;
    cfw_rgb_render_analog(&state, &prof, pressed, analog, 200U, false);
    CFW_ASSERT_TRUE(state.frame_keys[0].r > state.frame_keys[0].b);

    /* Tachyon Mode 仍保留 CapsLock (key 28) 指示燈色與 Fn1 層覆寫 */
    prof.brightness = 200U;
    prof.primary_color = (cfw_rgb_color_t){0U, 0U, 200U};
    prof.caps_color_565 = 0xF800U; /* 純紅 */
    prof.layer_enabled[0] = true;
    prof.layer_colors_565[0][0] = 0x07E0U; /* Fn1 層 Esc 純綠 */
    state.kb_leds = 0x02U;
    state.active_layer_mask = (1U << 1);
    cfw_rgb_render_analog(&state, &prof, pressed, analog, 300U, true);
    CFW_ASSERT_TRUE(state.frame_keys[28].r > 80U && state.frame_keys[28].b == 0U);
    CFW_ASSERT_TRUE(state.frame_keys[0].g > 80U && state.frame_keys[0].r == 0U);

    /* Ripple 超過最大半徑後自動回收 active = false */
    prof.effect = CFW_RGB_EFFECT_RIPPLE;
    state.active_layer_mask = 0U;
    cfw_rgb_render_analog(&state, &prof, pressed, analog, 5000U, false);
    CFW_ASSERT_TRUE(!state.ripples[0].active);

    /* Analog Mixing（依類比深度由主色混合至次要色）與多層特效疊加 (Static + Analog Touch) */
    prof.effect = CFW_RGB_EFFECT_ANALOG_MIXING;
    prof.primary_color = (cfw_rgb_color_t){0U, 0U, 255U};
    prof.secondary_color = (cfw_rgb_color_t){255U, 0U, 0U};
    prof.brightness = 255U;
    analog[16] = 255U;
    cfw_rgb_render_analog(&state, &prof, pressed, analog, 5100U, false);
    CFW_ASSERT_TRUE(state.frame_keys[16].r >= 250U && state.frame_keys[0].b >= 250U);

    prof.effect = CFW_RGB_EFFECT_STATIC;
    prof.overlay_effect = CFW_RGB_EFFECT_ANALOG_TOUCH;
    prof.primary_color = (cfw_rgb_color_t){0U, 0U, 100U};
    prof.secondary_color = (cfw_rgb_color_t){200U, 0U, 0U};
    cfw_rgb_render_analog(&state, &prof, pressed, analog, 5200U, false);
    CFW_ASSERT_TRUE(state.frame_keys[16].r >= 190U && state.frame_keys[16].b >= 95U);
    CFW_ASSERT_EQ_UINT(0U, state.frame_keys[0].r);
}

int main(void) {
    printf("執行 RGB 燈效與 WS2812 編碼單元測試...\n");
    CFW_RUN_TEST(test_rgb565_conversion_and_host_control);
    CFW_RUN_TEST(test_ws2812_serpentine_encoding);
    CFW_RUN_TEST(test_rgb_wootility_effects_and_analog_touch);
    CFW_TEST_SUMMARY();
}
