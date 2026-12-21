/* Artery AT32F402/AT32F405 標準周邊函式庫模組啟用設定 */

#ifndef AT32F402_405_CONF_H
#define AT32F402_405_CONF_H

#ifdef __cplusplus
extern "C" {
#endif

/* FUN60 Pro (RY5088) 使用 12 MHz 外部晶振（亦為 AT32F405 內建 USB HS PHY 固定基準） */
#ifndef HEXT_VALUE
#define HEXT_VALUE ((uint32_t)12000000UL)
#endif

#ifndef HEXT_STARTUP_TIMEOUT
#define HEXT_STARTUP_TIMEOUT ((uint16_t)0x3000U)
#endif

#ifndef HICK_VALUE
#define HICK_VALUE ((uint32_t)8000000UL)
#endif

#ifndef LEXT_VALUE
#define LEXT_VALUE ((uint32_t)32768UL)
#endif

#define ADC_MODULE_ENABLED
#define CRM_MODULE_ENABLED
#define DMA_MODULE_ENABLED
#define EXINT_MODULE_ENABLED
#define FLASH_MODULE_ENABLED
#define GPIO_MODULE_ENABLED
#define MISC_MODULE_ENABLED
#define PWC_MODULE_ENABLED
#define SPI_MODULE_ENABLED
#define USB_MODULE_ENABLED

#ifdef ADC_MODULE_ENABLED
#include "at32f402_405_adc.h"
#endif
#ifdef CRM_MODULE_ENABLED
#include "at32f402_405_crm.h"
#endif
#ifdef DMA_MODULE_ENABLED
#include "at32f402_405_dma.h"
#endif
#ifdef EXINT_MODULE_ENABLED
#include "at32f402_405_exint.h"
#endif
#ifdef FLASH_MODULE_ENABLED
#include "at32f402_405_flash.h"
#endif
#ifdef GPIO_MODULE_ENABLED
#include "at32f402_405_gpio.h"
#endif
#ifdef MISC_MODULE_ENABLED
#include "at32f402_405_misc.h"
#endif
#ifdef PWC_MODULE_ENABLED
#include "at32f402_405_pwc.h"
#endif
#ifdef SPI_MODULE_ENABLED
#include "at32f402_405_spi.h"
#endif
#ifdef USB_MODULE_ENABLED
#include "at32f402_405_usb.h"
#endif

#ifdef __cplusplus
}
#endif

#endif /* AT32F402_405_CONF_H */
