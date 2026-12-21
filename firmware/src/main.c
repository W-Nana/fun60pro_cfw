/*
 * MonsGeek FUN60 Pro 自定義韌體進入點骨架
 */

#include "cfw/board_config.h"
#include "cfw/hall.h"
#include "cfw/wootility.h"

int main(void) {
    cfw_woot_ctx_t woot_ctx;
    cfw_woot_init(&woot_ctx, CFW_USB_VID, CFW_USB_PID);

    cfw_hall_key_state_t keys[CFW_MATRIX_KEY_COUNT];
    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        cfw_hall_state_init(&keys[i]);
    }

    /* TODO：初始化 AT32F405 時脈、USB OTG（Wootility 介面）、ADC 掃描與 WS2812 SPI2/DMA */
    for (;;) {
        __asm__ volatile("nop");
    }

    return 0;
}
