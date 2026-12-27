# TinyUSB 0.21.0 host stack (copied from the bmds project's thirdparty/tinyusb, with its
# BMDS hcd_dwc2.c fixes). Host on the ESP32-P4 high-speed controller (rhport 1): unlike
# espressif/usb, TinyUSB's DWC2 driver does split transactions, so Low/Full-Speed
# keyboards and mice work behind the Olimex ESP32-P4-PC's onboard High-Speed hub.
set(TUSB_DIR ${CMAKE_CURRENT_LIST_DIR}/tinyusb/src)

idf_component_register(SRCS ${TUSB_DIR}/tusb.c
                            ${TUSB_DIR}/common/tusb_fifo.c
                            ${TUSB_DIR}/host/usbh.c
                            ${TUSB_DIR}/host/hub.c
                            ${TUSB_DIR}/class/hid/hid_host.c
                            ${TUSB_DIR}/class/midi/midi_host.c
                            ${TUSB_DIR}/portable/synopsys/dwc2/dwc2_common.c
                            ${TUSB_DIR}/portable/synopsys/dwc2/hcd_dwc2.c
                       INCLUDE_DIRS include ${TUSB_DIR}
                       REQUIRES freertos
                       PRIV_REQUIRES esp_hw_support esp_mm)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-error -Wno-unused-function)
