# P4-DOS BIOS + API (flash firmware) for the Olimex ESP32-P4-PC, ESP-IDF 6.1.1
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# third-party code (USB HID parser) is not -Werror clean
idf_build_set_property(COMPILE_OPTIONS "-Wno-error" APPEND)

project(p4dos_bios)
