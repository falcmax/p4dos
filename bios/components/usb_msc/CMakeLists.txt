# USB Mass Storage (Bulk-Only Transport, SCSI) on TinyUSB's host stack, exposed as a
# FAT filesystem through ESP-IDF's FatFs/VFS (fopen/fread/opendir on e.g. /usb).
idf_component_register(SRCS "usb_msc.c" "usb_msc_host.c"
                       INCLUDE_DIRS "include"
                       REQUIRES fatfs
                       PRIV_REQUIRES tinyusb_host esp_hw_support esp_driver_gpio)
