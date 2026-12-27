#ifndef CFW_USB_DESC_H
#define CFW_USB_DESC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Wooting 60HE+ 相容 5 介面複合 USB HID 描述子（100% 硬體無關）
 *
 * 介面配置：
 *   IF0: Standard HID Gamepad       (EP 0x81 IN,  Usage Page 0x01/0x05, 12B 類比手把)
 *   IF1: Keyboard (NKRO / Boot)     (EP 0x82 IN,  Usage Page 0x01/0x07)
 *   IF2: Wootility Config Channel   (EP 0x03 OUT / 0x83 IN, Usage Page 0xFF55)
 *   IF3: System / Consumer Controls (EP 0x84 IN,  Usage Page 0x0C/0x01)
 *   IF4: Wooting Analog Key States  (EP 0x85 IN,  Usage Page 0xFF53, V2 10-bit)
 */

#define CFW_USB_IF_PLACEHOLDER 0U
#define CFW_USB_IF_GAMEPAD 0U
#define CFW_USB_IF_KEYBOARD 1U
#define CFW_USB_IF_CHANNEL 2U
#define CFW_USB_IF_CONTROLS 3U
#define CFW_USB_IF_ANALOG 4U
#define CFW_USB_INTERFACE_COUNT 5U

#define CFW_USB_EP_PLACEHOLDER_IN 0x81U
#define CFW_USB_EP_GAMEPAD_IN 0x81U
#define CFW_USB_EP_KEYBOARD_IN 0x82U
#define CFW_USB_EP_CHANNEL_OUT 0x03U
#define CFW_USB_EP_CHANNEL_IN 0x83U
#define CFW_USB_EP_CONTROLS_IN 0x84U
#define CFW_USB_EP_ANALOG_IN 0x85U

#define CFW_USB_GAMEPAD_REPORT_SIZE 12U
#define CFW_USB_CONFIG_DESC_LEN 141U

/* 將目標 USB 回報率（1000/2000/4000/8000 Hz）換算為 USB 2.0 HS bInterval（4/3/2/1） */
uint8_t cfw_usb_polling_to_hs_binterval(uint16_t polling_rate_hz);

/* 依 gamepad_mode (0=NoGamepad, 1=Xbox, 2=Classic) 計算對應之 Wooting USB PID */
uint16_t cfw_usb_pid_for_gamepad_mode(uint8_t gamepad_mode);

/* 取得標準 Device Descriptor（18 bytes，使用板級預設 PID） */
const uint8_t *cfw_usb_get_device_desc(size_t *out_len);

/* 依 gamepad_mode 動態更新 idProduct 並回傳標準 Device Descriptor（18 bytes） */
const uint8_t *cfw_usb_get_device_desc_for_mode(uint8_t gamepad_mode, size_t *out_len);

/* 取得標準 5 介面 Configuration Descriptor（141 bytes，預設使用板級回報率） */
const uint8_t *cfw_usb_get_config_desc(size_t *out_len);

/* 依指定回報率動態更新並回傳 5 介面 Configuration Descriptor */
const uint8_t *cfw_usb_get_config_desc_for_rate(uint16_t polling_rate_hz, size_t *out_len);

/* 依指定回報率與 gamepad_mode 動態更新並回傳 5 介面 Configuration Descriptor */
const uint8_t *cfw_usb_get_config_desc_ex(uint16_t polling_rate_hz, uint8_t gamepad_mode,
                                          size_t *out_len);

/* 依介面編號（0..4）取得對應之 HID Report Descriptor */
const uint8_t *cfw_usb_get_hid_report_desc(uint8_t iface_num, size_t *out_len);

/* 依介面編號（0..4）與 gamepad_mode 取得對應之 HID Report Descriptor（NoGamepad 時 IF0 改 Vendor 佔位） */
const uint8_t *cfw_usb_get_hid_report_desc_for_mode(uint8_t iface_num, uint8_t gamepad_mode,
                                                    size_t *out_len);

/* 依介面編號（0..4）取得對應之 9-byte HID Class Descriptor */
const uint8_t *cfw_usb_get_hid_class_desc(uint8_t iface_num, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* CFW_USB_DESC_H */
