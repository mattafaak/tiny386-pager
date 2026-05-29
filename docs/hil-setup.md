# Hardware-in-Loop (HIL) Test Setup

## Overview

The HIL fixture connects a LilyGO T-LoRa Pager to a development host over USB-UART,
allowing automated firmware flash + boot verification.

## Required Hardware

| Item | Notes |
|------|-------|
| LilyGO T-LoRa Pager | Target device |
| USB-to-UART adapter | CP2102, CH340, or FT232 at 3.3V logic |
| USB-C cable | For device power |
| MicroSD card (≥4 GB, FAT32) | Pre-loaded with `tiny386.ini` + disk images |

## Wiring

```
T-LoRa Pager UART0    USB-UART Adapter
──────────────────    ────────────────
TXD0 (GPIO43)   ──→   RXD
RXD0 (GPIO44)   ←──   TXD
GND             ───   GND
```

Connect the device USB-C to a separate power supply or the host USB.
The USB-UART adapter connects to the host via USB for serial monitoring.

## SD Card Preparation

```bash
# Format as FAT32
mkfs.fat -F 32 /dev/sdX

# Generate tiny386.ini for T-LoRa Pager
bash tools/make_win95_ini.sh > /mnt/sdcard/tiny386.ini

# (Optional) Copy disk images
cp windows95b/windows95b.iso /mnt/sdcard/win95.iso
```

## Building and Flashing

```bash
# Build firmware
bash -c 'source /tmp/esp-idf/export.sh > /dev/null 2>&1 && cd esp && idf.py build'

# Flash and verify boot (default port /dev/ttyUSB0)
bash tools/flash_and_test.sh

# Specify a different port
bash tools/flash_and_test.sh /dev/ttyACM0
```

## Expected Boot Log

A successful boot emits these UART markers (in order):

```
I (xxx) storage: SD mounted at /sdcard, size: NNN MB
I (xxx) lcd: lcd_init: ST7796U at 40MHz, 480x222 + backlight 80%
I (xxx) kbd: TCA8418 keyboard ready on GPIO6
I (xxx) rotary: rotary encoder ready (A=40 B=41 C=7)
I (xxx) tiny386: tiny386-pager: init complete
I (xxx) tiny386: i386_task: running on core 1
```

`flash_and_test.sh` waits for `tiny386-pager: init complete` and exits 0.

## Logic Analyser (Optional)

Attach a logic analyser to monitor peripheral buses:

| Signal | GPIO | Purpose |
|--------|------|---------|
| I2S BCLK | 11 | Audio clock — confirms codec running |
| I2C SCL | 2 | Keyboard + power + RTC activity |
| SPI SCK | 35 | LCD + SD card DMA traffic |

## Troubleshooting

| Symptom | Likely Cause | Fix |
|---------|--------------|-----|
| Flash fails immediately | Wrong port or driver | Check `ls /dev/ttyUSB*`; install CH340 driver |
| SD not mounted | Card not FAT32 or bad contacts | Reformat; reseat card |
| No UART output | Baud rate mismatch | Confirm 115200 8N1 |
| Boot marker not seen in 120s | SD missing `tiny386.ini` | Re-run `tools/make_win95_ini.sh` |
| Display blank | SPI wiring or backlight | Check GPIO42 (LCD_BL) duty cycle |
