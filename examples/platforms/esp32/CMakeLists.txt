# A Modbus TCP server (and, if wanted, a Modbus RTU server on the USB port) for ESP32 boards, as an ESP-IDF project:
#
#   idf.py set-target esp32s3
#   idf.py menuconfig          # "Modbus example": the Wi-Fi network
#   idf.py build flash monitor
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(super_modbus_esp32)
