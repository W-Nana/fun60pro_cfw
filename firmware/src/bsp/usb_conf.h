/* Artery AT32F405 OTGHS（USB 2.0 High-Speed 480 Mbps）裝置組態設定 */

#ifndef USB_CONF_H
#define USB_CONF_H

#ifdef __cplusplus
extern "C" {
#endif

#include "at32f402_405.h"
#include "at32f402_405_usb.h"

#include <stddef.h>

#ifndef USE_OTG_DEVICE_MODE
#define USE_OTG_DEVICE_MODE
#endif
#ifndef USB_OTG_HS
#define USB_OTG_HS
#endif
#define USB_VBUS_IGNORE

#define USB_ID USB_OTG2_ID
#define OTG_CLOCK CRM_OTGHS_PERIPH_CLOCK
#define OTG_IRQ OTGHS_IRQn
#define OTG_IRQ_HANDLER OTGHS_IRQHandler
#define USB_SPEED_CORE_ID USB_HIGH_SPEED_CORE_ID

#ifndef USB_EPT_MAX_NUM
#define USB_EPT_MAX_NUM 8
#endif

/* OTG1 FS FIFO（保留相容巨集） */
#define USBD_RX_SIZE 128
#define USBD_EP0_TX_SIZE 24
#define USBD_EP1_TX_SIZE 20
#define USBD_EP2_TX_SIZE 20
#define USBD_EP3_TX_SIZE 20
#define USBD_EP4_TX_SIZE 20
#define USBD_EP5_TX_SIZE 20
#define USBD_EP6_TX_SIZE 20
#define USBD_EP7_TX_SIZE 20

/* OTG2 HS 4096-byte 專用 FIFO（單位：32-bit words，總計 <= 1024 words） */
#define USBD2_RX_SIZE 256
#define USBD2_EP0_TX_SIZE 64
#define USBD2_EP1_TX_SIZE 32 /* IF0 Placeholder */
#define USBD2_EP2_TX_SIZE 64 /* IF1 Keyboard NKRO/Boot */
#define USBD2_EP3_TX_SIZE 64 /* IF2 Wootility Channel IN */
#define USBD2_EP4_TX_SIZE 32 /* IF3 Controls */
#define USBD2_EP5_TX_SIZE 64 /* IF4 Analog Key States */
#define USBD2_EP6_TX_SIZE 16
#define USBD2_EP7_TX_SIZE 16

void usb_delay_ms(uint32_t ms);
void usb_delay_us(uint32_t us);

#ifdef __cplusplus
}
#endif

#endif /* USB_CONF_H */
