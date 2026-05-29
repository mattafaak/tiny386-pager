/**
 * @file      board_lora_pager.h
 * @brief     GPIO pin definitions for the LilyGO T-LoRa Pager (ESP32-S3)
 *
 * Pin values sourced from:
 *   espressif/arduino-esp32: variants/lilygo_tlora_pager/pins_arduino.h
 *   Xinyuan-LilyGO/LilyGoLib: src/LilyGo_LoRa_Pager.h
 *   Schematic: T-Lora Pager V1.0 SCH 25-06-13
 *
 * Shared SPI bus: LCD, SD, LoRa, NFC all share MOSI=34, MISO=33, SCK=35.
 * Shared I2C bus: BHI260, PCF85063, BQ25896, DRV2605L, ES8311, TCA8418 on SDA=3, SCL=2.
 */

#pragma once

/* ------------------------------------------------------------------ */
/* Platform / build flags                                               */
/* ------------------------------------------------------------------ */
#define BUILD_ESP32
#define BPP                16
#define LCD_WIDTH          480
#define LCD_HEIGHT         222
#define SWAP_BYTEORDER_BPP16          /* ST7796U requires byte-swapped RGB565 */
#define USE_ES8311                    /* Audio codec present */
#define USE_LCD_ST7796                /* Display controller */

/* ------------------------------------------------------------------ */
/* Shared SPI bus (LCD, SD, LoRa, NFC)                                 */
/* ------------------------------------------------------------------ */
#define BOARD_SPI_MOSI     34
#define BOARD_SPI_MISO     33
#define BOARD_SPI_SCK      35

/* ------------------------------------------------------------------ */
/* LCD — ST7796U (480×222, SPI)                                        */
/* ------------------------------------------------------------------ */
#define LCD_CS             38
#define LCD_DC             37
#define LCD_RST            (-1)       /* No hardware reset pin; use software reset */
#define LCD_SCLK           BOARD_SPI_SCK   /* 35 */
#define LCD_MOSI           BOARD_SPI_MOSI  /* 34 */
#define LCD_BL             42         /* Backlight PWM (AW9364 LED driver) */

/* ------------------------------------------------------------------ */
/* SD card (SPI mode, shared bus)                                       */
/* ------------------------------------------------------------------ */
#define SD_CS              21
#define SD_CLK             BOARD_SPI_SCK   /* 35 */
#define SD_CMD             BOARD_SPI_MOSI  /* 34 — MOSI line used as CMD in SPI mode */
#define SD_D0              BOARD_SPI_MISO  /* 33 — MISO line used as D0 in SPI mode */

/* ------------------------------------------------------------------ */
/* I2S / ES8311 audio codec                                             */
/* ------------------------------------------------------------------ */
#define I2S_MCLK           10        /* Master clock */
#define I2S_BCLK           11        /* Bit clock (SCK) */
#define I2S_WS             18        /* Word select (LRCK) */
#define I2S_DOUT           45        /* Data out to codec (SDOUT) */
/* I2S_DIN (microphone) not wired to ES8311 on this board */

/* ES8311 I2C control — shared bus */
#define ES8311_I2C_NUM     0         /* I2C port 0 */
#define ES8311_I2C_SDA     3         /* Shared I2C SDA */
#define ES8311_I2C_SCL     2         /* Shared I2C SCL */
#define ES8311_PA          1         /* PA enable via XL9555 expander bit EXPANDS_AMP_EN=1 */ /* TODO: verify from schematic */

/* ------------------------------------------------------------------ */
/* TCA8418 keyboard controller (I2C + interrupt)                        */
/* ------------------------------------------------------------------ */
#define TCA8418_INT        6         /* KB_INT — keyboard interrupt */
#define TCA8418_SDA        3         /* Shared I2C SDA */
#define TCA8418_SCL        2         /* Shared I2C SCL */

/* ------------------------------------------------------------------ */
/* Rotary encoder                                                       */
/* ------------------------------------------------------------------ */
#define ROTARY_A           40        /* Encoder phase A */
#define ROTARY_B           41        /* Encoder phase B */
#define ROTARY_C           7         /* Center/push button */

/* ------------------------------------------------------------------ */
/* LoRa — SX1262 (SPI, shared bus)                                     */
/* ------------------------------------------------------------------ */
#define LORA_CS            36
#define LORA_IRQ           14        /* DIO1 interrupt */
#define LORA_RST           47
#define LORA_BUSY          48
#define LORA_SCK           BOARD_SPI_SCK   /* 35 */
#define LORA_MOSI          BOARD_SPI_MOSI  /* 34 */
#define LORA_MISO          BOARD_SPI_MISO  /* 33 */

/* ------------------------------------------------------------------ */
/* GNSS — UBlox MIA-M10Q (UART1)                                       */
/* ------------------------------------------------------------------ */
#define GNSS_UART_NUM      1
#define GNSS_RX_PIN        44
#define GNSS_TX_PIN        43

/* ------------------------------------------------------------------ */
/* IMU — BHI260AP (I2C, shared bus)                                    */
/* ------------------------------------------------------------------ */
#define IMU_I2C_ADDR       0x28       /* BHI260AP default address */
#define IMU_INT_PIN        9          /* BHI260AP interrupt output */

/* ------------------------------------------------------------------ */
/* NFC — ST25R3916 (SPI, shared bus)                                   */
/* ------------------------------------------------------------------ */
#define NFC_CS             15         /* SPI chip select */
#define NFC_IRQ            16         /* Interrupt output */

/* ------------------------------------------------------------------ */
/* IRAM placement attribute                                             */
/* ------------------------------------------------------------------ */
#define IRAM_ATTR_CPU_EXEC1  IRAM_ATTR
