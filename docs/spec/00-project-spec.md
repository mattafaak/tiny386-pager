# tiny386-pager — Project Specification (SSOT)

**Project**: Port of [tiny386](https://github.com/hchunhui/tiny386) to the LilyGO T-LoRa Pager  
**Target**: Run Windows 95 OSR2 from a CD ISO and Windows 98 SE from a floppy boot image  
**Platform**: ESP32-S3, 16MB Flash, 8MB PSRAM, via ESP-IDF 5.2.x (later 6.0.x)  
**SDK layer**: LilyGoLib patterns (pin defs, driver usage) but ESP-IDF native project (not Arduino)

---

## Hardware — T-LoRa Pager

| Peripheral | Part | Interface | Notes |
|------------|------|-----------|-------|
| MCU | ESP32-S3 | — | Dual-core 240 MHz, 512KB SRAM |
| PSRAM | 8MB OPI | QSPI | All PC emulator RAM lives here |
| Flash | 16MB | QSPI | BIOS partitions + 10MB storage FAT |
| Display | 480×222 IPS ST7796U | SPI | 16bpp RGB565, chunked DMA |
| Keyboard | TCA8418 | I2C + INT on GPIO6 | Physical QWERTY-style pager keypad |
| Encoder | Rotary + center button | GPIO ROTARY_A/B/C | Scroll / enter / menu |
| Audio | ES8311 codec + NS4150B amp | I2S + I2C | 44100 Hz stereo |
| LoRa | SX1262 (or SX1280) | SPI via RadioLib | Remote keyboard channel |
| NFC | ST25R3916 | SPI/I2C | Virtual floppy file transfer |
| GNSS | UBlox MIA-M10Q | UART | RTC time sync source |
| RTC | PCF85063A | I2C | CMOS RTC source for PC |
| IMU | BHI260AP | I2C | Wake-on-motion, orientation |
| Haptic | DRV2605 | I2C | Keypress and event feedback |
| Fuel gauge | BQ27220 | I2C | Battery % and health |
| Charger | BQ25896 | I2C | USB-C charging control |
| GPIO exp. | XL9555 | I2C | Power gating: SD, keyboard, etc. |
| SD card | SPI, max 32GB FAT32 | SPI | Disk images, BIOS, INI config |
| Boot btn | GPIO0 | — | Download mode / hard reboot |
| Power btn | — | — | Wake-only, not programmable |

---

## Memory Map (PSRAM — 8MB)

| Region | Size | Purpose |
|--------|------|---------|
| PC RAM | 7 MB | i386 emulated system RAM |
| VGA VRAM | 256 KB | VGA frame buffer (emulated card side) |
| Frame buffer | ~207 KB | 480×222×2 bytes, DMA-capable internal DRAM |
| Stack/misc | remainder | FreeRTOS tasks, heap |

> Frame buffer is allocated from DMA-capable internal DRAM (not PSRAM) so SPI DMA can access it directly.

---

## Flash Partition Table (16MB)

| Name | Type | Size | Purpose |
|------|------|------|---------|
| nvs | data/nvs | 24 KB | WiFi/ESP config |
| phy_init | data/phy | 4 KB | PHY calibration |
| factory | app | 2 MB | Firmware |
| bios.bin | data | 128 KB | SeaBIOS (loaded into PC RAM at boot) |
| vgabios.bin | data | 64 KB | VGA BIOS |
| storage | data/fat | ~14 MB | SPIFFS fallback; SD card is primary |

---

## Display Pipeline

- VGA emulator renders into a 480×222×16bpp framebuffer in DRAM
- `redraw()` callback fires after VGA emulator writes; chunked SPI DMA pushes to ST7796U
- VBE custom mode 480×222 is used so Windows 95/98 can run at native resolution
- No scaling required (VBE allows arbitrary sizes; SeaBIOS VGA BIOS handles it)
- Byte order: `SWAP_BYTEORDER_BPP16` required for ST7796U (matches existing tiny386 flag)

---

## Task Architecture (FreeRTOS)

| Task | Core | Priority | Role |
|------|------|----------|------|
| `i386_main` | Core 1 | 3 | CPU emulation main loop |
| `vga_task` | Core 0 | 0 | VGA → LCD flush (chunked DMA) |
| `i2s_task` | Core 0 | 0 | Audio mixer → ES8311 via I2S |
| `kbd_task` | Core 0 | 2 | TCA8418 poll/interrupt handler |
| `pwr_task` | Core 0 | 1 | Battery gauge, sleep decisions |
| `lora_task` | Core 0 | 1 | LoRa remote keyboard RX |

---

## Input Mapping

### Physical Keyboard → PS/2 Scancodes
- TCA8418 scans a matrix keyboard and reports key events via I2C interrupt (GPIO6)
- `kbd_task` reads TCA8418 key events and translates to XT/AT scancodes → `i8042_kbd_event()`
- Modifier keys (Shift, Alt, Ctrl) tracked in a local bitmask
- Rotary encoder rotation → mouse wheel (INT 33h) or arrow keys (configurable)
- Rotary center button → Enter
- Long-press rotary → OSD menu (volume, brightness, power)
- GPIO0 boot button → Ctrl+Alt+Del inject

### Special Key Combos (handled at kbd_task level)
| Physical | Injected |
|----------|---------|
| Fn+R | Ctrl+Alt+Del |
| Fn+V | Volume OSD |
| Fn+B | Brightness OSD |
| Fn+S | Save state to SD |
| Fn+P | Power menu |

---

## Audio Pipeline

- `SoundBlaster 16` emulation + `OPL2` (Adlib) + `PC Speaker` all feed into `mixer_callback()`
- `i2s_task` calls `mixer_callback()` every 128 samples (MIXER_BUF_LEN=128), outputs 16-bit stereo PCM
- ES8311 codec initialized via `USE_ES8311` flag, I2C address 0x18, 44100 Hz stereo
- Volume control: maintained in software via divider in i2s_task (buf[i] / divider)

---

## Storage

- Primary: SD card (SPI), mounted at `/sdcard`, max 32GB FAT32
- Fallback: SPI flash `storage` partition mounted at `/spiflash`
- Config: `tiny386.ini` on SD root (or flash fallback)
- Disk images on SD:
  - `win95.img` — Windows 95 hard disk image (pre-installed)
  - `win95.iso` → `cda` — Windows 95 OSR2 CD-ROM
  - `win98boot.img` → `fda` — Windows 98 SE boot floppy
- BIOS loaded from named flash partition (`bios.bin`, `vgabios.bin`) or SD files

---

## Power Management

- BQ25896 (charger) + BQ27220 (fuel gauge) polled by `pwr_task` every 5s
- OSD status bar: bottom 12px of display shows battery%, charging icon, LoRa signal
- Low-battery action: warn at 10%, inject ACPI power-button event at 5%, force shutdown at 3%
- Sleep: deep-sleep triggered by long-press power path; PC state checkpointed to SD
- Wake sources: rotary button, USB connect

---

## LoRa Remote Keyboard Protocol

- Frequency: 915.0 MHz (SX1262, US 915 MHz ISM band)
- Packet: `[magic:2][seq:1][scancode:1][state:1][checksum:1]`
- Magic bytes identify the remote keyboard role (vs other LoRa traffic)
- Paired by proximity: first LoRa device broadcasting pairing beacons is accepted
- Security: none (local use only; not internet-facing)

---

## RTC / Time Sync

- On boot: PCF85063A time → CMOS RTC registers in PC emulator
- If GNSS fix available: UBlox → PCF85063A → CMOS
- Windows 95 reads CMOS at boot → correct system time

---

## NFC Virtual Floppy

- ST25R3916 can be used in card emulation mode to expose a FAT-formatted virtual disk
- An NFC-capable phone can write files to the virtual disk → tiny386 sees them as floppy sector reads
- Implementation: NFC interrupt → floppy disk image block handler

---

## Automated Testing Strategy

### Host (Linux) Tests — run in CI on every push
| Layer | Method | Tool |
|-------|--------|------|
| x86 CPU instructions | Unit tests: run each opcode, compare register state | Custom C harness, `make test` |
| PC peripheral state | Integration: boot minimal BIOS stub, verify port I/O | SDL host build |
| VGA rendering | Pixel-level screenshot diff | SDL host build + ImageMagick |
| Keyboard scancodes | Inject key sequence, assert UART log | SDL host build |

### Hardware-in-Loop Tests — on-demand via GitHub Actions self-hosted runner
| Test | Method | Pass Condition |
|------|--------|---------------|
| Win95 boot | Flash firmware + Win95 image, monitor UART | UART emits "Windows 95 started" marker within 120s |
| Win98 floppy boot | Boot floppy image, monitor UART | UART emits BIOS boot prompt within 30s |
| Audio POST beep | Monitor I2S GPIO with logic analyzer | Frequency matches PC speaker freq |
| Battery read | `pwr_task` UART output | Valid % + voltage within range |
| Sleep/wake | Trigger sleep, wake via rotary button | UART emits wake marker within 5s |
| LoRa keyboard | Two-device fixture, send keypress | Keypress appears in emulator stdin |

---

## Not In Scope (explicitly excluded)

- USB HID keyboard/mouse support (marked WIP in tiny386; skip)
- Networking (NE2000/slirp) — no Ethernet path on device; LoRa keyboard only
- Linux boot (linuxstart) — not needed for Windows 95/98 target
- KVM acceleration — ESP32-S3 has no hypervisor extension
- WebAssembly port — not relevant to embedded target
