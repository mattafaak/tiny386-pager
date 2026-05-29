cmake_minimum_required(VERSION 3.16)

# Set board-specific sdkconfig before including ESP-IDF
set(SDKCONFIG "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig.lora_pager")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(tiny386_pager)
