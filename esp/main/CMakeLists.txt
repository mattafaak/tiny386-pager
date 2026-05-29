set(CORE_DIR "../../core")

# Collect core emulator sources
file(GLOB CORE_SRCS "${CORE_DIR}/*.c")

# Platform-specific sources (initially just placeholders)
set(PLATFORM_SRCS
    esp_main.c
    storage.c
    lcd_st7796.c # added by task 2.1
    i2s.c         # added by task 4.1
    keyboard.c  # added by task 3.1
    rotary.c    # added by task 3.4
    power.c     # added by task 5.1 (stub → real implementation)
    lora.c      # added by task 6.1 (stub → real implementation)
    rtc.c       # added by task 7.1 (stub → real implementation)
    haptic.c    # added by task 7.3 (stub → real implementation)
    osd.c       # added by tasks 4.3, 5.2 (stub → real implementation)
    gnss.c      # added by task 7.2 (GNSS NMEA → PCF85063A → CMOS)
    imu.c       # added by task 7.4 (BHI260AP significant-motion)
    nfc.c       # added by task 7.5 (ST25R3916 virtual floppy)
)

idf_component_register(
    SRCS ${CORE_SRCS} ${PLATFORM_SRCS}
    INCLUDE_DIRS "." "${CORE_DIR}"
    REQUIRES
        esp_psram
        esp_partition
        driver
        freertos
        esp_system
        fatfs
        sdmmc
        vfs
        nvs_flash
        esp_wifi
        esp_event
        esp_netif
        esp_timer
        esp_lcd
        espressif__esp_codec_dev
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    BUILD_ESP32
    USE_LCD_ST7796
    USE_ES8311
    SWAP_BYTEORDER_BPP16
    LCD_WIDTH=480
    LCD_HEIGHT=222
    BPP=16
    MIXER_BUF_LEN=256   # 128 stereo frames × 2 bytes/sample; needed for i2s_task 128-frame buffers
)

# Force-include the board header for all sources (provides IRAM_ATTR_CPU_EXEC1 etc.)
add_definitions(-include ${CMAKE_CURRENT_SOURCE_DIR}/board_lora_pager.h)

# Suppress warnings-as-errors for vendored core files (same approach as upstream tiny386)
foreach(CORE_SRC ${CORE_SRCS})
    set_source_files_properties("${CORE_SRC}" PROPERTIES COMPILE_FLAGS "-Wno-all -Wno-extra")
endforeach()

# Extra optimisation flags for hot paths (mirrors upstream)
set_source_files_properties("${CORE_DIR}/i386.c" PROPERTIES COMPILE_FLAGS "-Wno-all -Wno-extra -O3")
set_source_files_properties("${CORE_DIR}/vga.c"  PROPERTIES COMPILE_FLAGS "-Wno-all -Wno-extra -O3")
set_source_files_properties("${CORE_DIR}/pc.c"   PROPERTIES COMPILE_FLAGS "-Wno-all -Wno-extra -O3")
set_source_files_properties("${CORE_DIR}/fmopl.c" PROPERTIES COMPILE_FLAGS "-Wno-all -Wno-extra -fsingle-precision-constant")
