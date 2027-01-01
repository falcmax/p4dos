# P4-DOS BIOS: POST, boot, and the API services programs call (sdk/include/p4dos.h).
idf_component_register(
    SRCS "main.c" "console.c" "kbd.c" "disk.c" "dosfs.c" "loader.c" "api.c" "monitor.c" "setup.c" "net.c"
         "usb_hid.c" "midi.c" "sdcard.c" "font_8x16.c" "font_8x8.c" "font_8x12.c"
         "gfx.c" "img.c" "snd.c" "snd_dec.c" "mouse.c" "netapi.c"
    INCLUDE_DIRS "." "../../sdk/include"
    PRIV_REQUIRES fatfs esp_timer esp_lcd esp_driver_ppa esp_driver_dma esp_driver_usb_serial_jtag
                  esp_driver_gpio esp_driver_jpeg esp_driver_sdmmc sdmmc nvs_flash esp_psram esp_mm
                  hid_ev tinyusb_host usb_msc esp_hw_support esp_system esp_rom spi_flash esp_eth esp_netif esp_event lwip wolfssh_server riscv)
# the third-party decoders are not warning-clean
set_source_files_properties(snd_dec.c PROPERTIES COMPILE_OPTIONS "-O2;-Wno-unused-function;-Wno-unused-variable;-Wno-unused-but-set-variable;-Wno-shadow;-Wno-maybe-uninitialized;-Wno-sign-compare;-Wno-implicit-fallthrough;-Wno-misleading-indentation;-Wno-strict-aliasing")
# program protection: exceptions go through loader.c first (see there)
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=xt_unhandled_exception" "-Wl,--wrap=panicHandler"
    # mutexes taken by programs inside BIOS calls (loader.c): given back if the program faults there
    "-Wl,--wrap=xQueueSemaphoreTake" "-Wl,--wrap=xQueueTakeMutexRecursive"
    "-Wl,--wrap=xQueueGenericSend" "-Wl,--wrap=xQueueGiveMutexRecursive")
