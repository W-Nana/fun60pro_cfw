#ifndef CFW_BSP_H
#define CFW_BSP_H

#include "cfw/board_config.h"
#include "cfw/keymap.h"
#include "cfw/rgb.h"
#include "cfw/storage.h"
#include "cfw/wootility.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 系統時脈（12 MHz HEXT -> 216 MHz）與 1 kHz SysTick 初始化 */
void bsp_system_init(void);

/* 取得開機後累計毫秒數、毫秒延遲與 Auto-Fallback 看門狗解除 */
uint32_t bsp_millis(void);
void bsp_delay_ms(uint32_t ms);
void bsp_disarm_auto_fallback(void);

/* 讀取 AT32F405 內建 96-bit 唯一晶片 ID */
void bsp_read_mcu_uid(uint8_t out_uid[12]);

/* 無條件安全退回原廠 3151:502A Bootloader（僅寫入 0x08004800=0x55AA55AA，絕不擦除使用者設定區） */
void bsp_enter_ry_bootloader(void);

/* 取得具硬體紅線保護的 AT32F405 EFC Flash 操作介面 */
const cfw_flash_ops_t *bsp_flash_ops(void);

/* 類比磁軸矩陣（ADC1 CH2 + 欄計數器 + 列多工器）初始化與單次全矩陣掃描 */
void bsp_keyscan_init(void);
void bsp_keyscan_scan(uint16_t out_raw[CFW_MATRIX_SITES]);

/* WS2812 RGB（SPI2 + DMA1 CH1）初始化與非阻塞幀送出 */
void bsp_rgb_init(void);
bool bsp_rgb_is_busy(void);
void bsp_rgb_send_frame(const uint8_t spi_buf[CFW_WS2812_FRAME_BYTES]);

/* USB OTGHS（Wooting 60HE+ 5 介面複合裝置）初始化與狀態/報表傳送 */
void bsp_usb_init(cfw_woot_ctx_t *woot_ctx);
bool bsp_usb_is_configured(void);
bool bsp_usb_send_keyboard(const uint8_t *report, size_t len);
bool bsp_usb_send_analog(const uint8_t report[CFW_WOOT_ANALOG_REPORT_SIZE]);
void bsp_usb_poll_channel(void);

#ifdef __cplusplus
}
#endif

#endif /* CFW_BSP_H */
