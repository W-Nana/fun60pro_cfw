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

/* 系統時脈（12 MHz HEXT -> 216 MHz）、1 kHz SysTick 與 DWT 週期計數器初始化 */
void bsp_system_init(void);

/* 取得開機後累計毫秒數、CPU 週期計數、精準週期延遲與 Auto-Fallback 看門狗解除 */
uint32_t bsp_millis(void);
uint32_t bsp_cycles(void);
uint32_t bsp_cycles_to_us(uint32_t cycles);
void bsp_delay_ms(uint32_t ms);
void bsp_delay_cycles(uint32_t cycles);
void bsp_disarm_auto_fallback(void);

/* 讀取 AT32F405 內建 96-bit 唯一晶片 ID */
void bsp_read_mcu_uid(uint8_t out_uid[12]);

/* 唯讀讀取原廠 Flash 出廠磁軸校準區（0x08032000/0x08032800）每鍵滿行程跨度；無效時回傳 0 */
uint16_t bsp_read_factory_hall_span(uint8_t site);

/* 無條件安全退回原廠 3151:502A Bootloader（僅寫入 0x08004800=0x55AA55AA，絕不擦除使用者設定區） */
void bsp_enter_ry_bootloader(void);

/* 取得具硬體紅線保護的 AT32F405 EFC Flash 操作介面 */
const cfw_flash_ops_t *bsp_flash_ops(void);

/* 類比磁軸矩陣（ADC1 CH2 @ 27 MHz + 循序欄推進 + 按鍵級 ADC/CPU 管線重疊極速掃描） */
typedef void (*bsp_col_ready_cb_t)(uint8_t col, void *ctx);
typedef void (*bsp_key_ready_cb_t)(uint8_t key_idx, uint16_t raw_adc, void *ctx);
void bsp_keyscan_init(void);
void bsp_encoder_init(void);
int8_t bsp_encoder_poll(void);
bool bsp_encoder_poll_button(uint32_t now_ms);
void bsp_keyscan_scan(uint16_t out_raw[CFW_MATRIX_SITES]);
void bsp_keyscan_scan_pipelined(uint16_t out_raw[CFW_MATRIX_SITES], bsp_col_ready_cb_t on_col_ready,
                                void *ctx);
void bsp_keyscan_scan_perkey_pipelined(uint16_t out_raw[CFW_MATRIX_SITES],
                                       bsp_key_ready_cb_t on_key_ready, void *ctx);
const cfw_scan_timing_diag_t *bsp_keyscan_get_diag(void);
bool bsp_keyscan_set_timing(uint16_t settle_col_cycles, uint16_t settle_mux_cycles,
                            uint8_t adc_sampletime);
/* 低頻（建議每秒 1 次）讀取 AT32F405 內建晶片溫度（0.1 °C）與 VDDA 供電電壓（mV） */
bool bsp_keyscan_read_mcu_sensors(int16_t *out_temp_c_x10, uint16_t *out_vdda_mv);

/* WS2812 RGB（SPI2 + DMA1 CH1）初始化與非阻塞幀送出 */
void bsp_rgb_init(void);
bool bsp_rgb_is_busy(void);
void bsp_rgb_send_frame(const uint8_t spi_buf[CFW_WS2812_FRAME_BYTES]);

/* USB OTGHS（Wooting 5 介面 8000 Hz 複合裝置，支援動態 Gamepad/NoGamepad PID 切換） */
void bsp_usb_init(cfw_woot_ctx_t *woot_ctx);
void bsp_usb_soft_reconnect(void);
bool bsp_usb_is_configured(void);
bool bsp_usb_is_suspended(void);
bool bsp_usb_is_boot_protocol(void);
uint8_t bsp_usb_get_kb_leds(void);
bool bsp_usb_send_gamepad(const uint8_t report[12]);
bool bsp_usb_send_keyboard(const uint8_t *report, size_t len);
bool bsp_usb_send_controls(uint16_t consumer_usage);
bool bsp_usb_send_mouse(uint8_t buttons);
bool bsp_usb_send_system(uint8_t sys_bits);
bool bsp_usb_send_analog(const uint8_t report[CFW_WOOT_ANALOG_REPORT_SIZE]);
void bsp_usb_poll_channel(void);

#ifdef __cplusplus
}
#endif

#endif /* CFW_BSP_H */
