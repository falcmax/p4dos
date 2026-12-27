/* TinyUSB configuration: host only, on the ESP32-P4 high-speed controller (TinyUSB
 * root port 1), behind the Olimex ESP32-P4-PC's onboard hub.
 * Mass storage is an application class driver (components/usb_msc), not a built-in one.
 * HID is kept enabled so the same config works in projects that also read keyboards. */
#ifndef USB_MSC_P4_TUSB_CONFIG_H
#define USB_MSC_P4_TUSB_CONFIG_H

#define CFG_TUSB_MCU OPT_MCU_ESP32P4
#define CFG_TUSB_OS OPT_OS_FREERTOS
#define CFG_TUSB_RHPORT1_MODE (OPT_MODE_HOST | OPT_MODE_HIGH_SPEED)
#define CFG_TUSB_DEBUG 0

#define CFG_TUH_ENABLED 1
#define CFG_TUH_MAX_SPEED OPT_MODE_HIGH_SPEED
#define CFG_TUH_DWC2_DMA_ENABLE 0   /* slave mode, as in bmds: buffers may be anywhere */

#define CFG_TUH_HUB 3
#define CFG_TUH_DEVICE_MAX 8
#define CFG_TUH_ENUMERATION_BUFSIZE 256
#define CFG_TUH_HID 8
#define CFG_TUH_HID_EPIN_BUFSIZE 64
#define CFG_TUH_HID_EPOUT_BUFSIZE 8
#define CFG_TUH_MIDI 4              /* P4-DOS: USB MIDI keyboards (midi.c) */

#endif
