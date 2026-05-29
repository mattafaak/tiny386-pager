# tiny386-pager Plans.md

作成日: 2026-05-29

Spec SSOT: `docs/spec/00-project-spec.md`
Source: https://github.com/hchunhui/tiny386
Target: LilyGO T-LoRa Pager (ESP32-S3, 480×222 ST7796U, TCA8418 keyboard, ES8311 audio)

---

## Phase 0: Project Scaffolding & CI

| Task | 内容 | DoD | Depends | Status |
|------|------|-----|---------|--------|
| 0.1 | **Directory structure**: create `esp/`, `core/`, `tests/unit/`, `tests/integration/`, `tools/`, `docs/spec/`; add `.gitignore`, `CLAUDE.md`, top-level `Makefile` with `host`, `flash`, `test` targets [tdd:skip:scaffolding-only] | `make host` and `make test` targets exist and print usage without error | - | cc:完了 [d2503f6] |
| 0.2 | **Vendor tiny386 core**: git-subtree-add (or shallow copy) of tiny386 source into `core/`; preserve LICENSE; add a `core/README.md` noting upstream commit SHA and patch policy | `core/i386.c` present; `git log core/` shows subtree history | 0.1 | cc:完了 [5f0f642] |
| 0.3 | **Host build (Linux/SDL)**: `esp/host/` with `Makefile` that compiles `core/` + a minimal SDL 1.2 frontend; links against `libsdl`, `libslirp` (optional); produces runnable `tiny386-host` binary | `make host` succeeds; `tiny386-host --help` exits 0 | 0.2 | cc:完了 [9096ec4] |
| 0.4 | **Unit test harness**: `tests/unit/` with a C99 test runner (no external framework); `Makefile` target `make test-unit` compiles and runs CPU instruction tests for ADD, SUB, MOV, JMP, CALL, RET, INT, PUSH, POP covering 16/32-bit; all pass | `make test-unit` exits 0; coverage ≥ 40 distinct opcodes tested | 0.2 | cc:完了 [b5027e7] |
| 0.5 | **GitHub Actions CI**: `.github/workflows/ci.yml`; jobs: `build-host` (Ubuntu, make host), `test-unit` (make test-unit), `lint` (cppcheck on core/ + esp/); all required on PR; cache `~/.cache/esp-idf` | All three jobs green on a clean push to main | 0.3, 0.4 | cc:完了 [62af355] |
| 0.6 | **Disk image toolchain**: `tools/make_disk.sh` that takes a raw sector image and produces a padded FAT32 image mountable by tiny386; `tools/make_win95_ini.sh` generates `tiny386.ini` for 480×222, win95.img hda, win95.iso cda, win98boot.img fda | `tools/make_disk.sh test.img 64` produces a valid FAT32 image that `file` identifies as FAT; INI script produces valid INI | 0.1 | cc:完了 [877d506] |

---

## Phase 1: Board Support Package

| Task | 内容 | DoD | Depends | Status |
|------|------|-----|---------|--------|
| 1.1 | **Board header** `esp/main/board_lora_pager.h`: define all pin constants (SD_CLK, SD_CMD, SD_D0, I2S_MCLK, I2S_BCLK, I2S_WS, I2S_DOUT, I2S_DOUT, ES8311_I2C_SDA/SCL, TCA8418_INT, ROTARY_A/B/C, LCD_CS/DC/RST/SCLK/MOSI, LCD_BL; confirm GPIO numbers from LilyGoLib schematic); define `LCD_WIDTH 480`, `LCD_HEIGHT 222`, `BPP 16`, `SWAP_BYTEORDER_BPP16`, `USE_ES8311`, `USE_LCD_ST7796` [tdd:skip:header-only] | Header compiles without error when included by a minimal `#include` only C file; no GPIO conflicts | 0.1 | cc:完了 [6cfa37f] |
| 1.2 | **sdkconfig**: `esp/sdkconfig.lora_pager` derived from `sdkconfig.jc3248w535`; set `CONFIG_ESPTOOLPY_FLASHSIZE_16MB`, `CONFIG_SPIRAM_SIZE_8MB`, `CONFIG_SPIRAM_MODE_OCT`, SPI SD on correct bus, disable hosted WiFi (no external WiFi chip), enable `CONFIG_ESP_MAIN_TASK_STACK_SIZE=8192` [tdd:skip:config-only] | `idf.py --config sdkconfig.lora_pager menuconfig` opens without error; flash size shows 16MB | 0.1 | cc:完了 [6cfa37f] |
| 1.3 | **Partition table** `esp/partitions_lora_pager.csv`: `nvs 24K`, `phy_init 4K`, `factory 2MB`, `bios.bin 128K`, `vgabios.bin 64K`, `storage 14MB FAT` (total ≤ 16MB) [tdd:skip:config-only] | `gen_esp32part.py partitions_lora_pager.csv` produces valid binary with no overlap; total ≤ 16777216 bytes | 0.1 | cc:完了 [6cfa37f] |
| 1.4 | **CMakeLists.txt** for `esp/` project: include `core/` sources, set component list, define `BUILD_ESP32`, `USE_LCD_ST7796`, `USE_ES8311`; add `idf_component_manager` deps for `esp-idf-lib` (ES8311 codec) [tdd:skip:build-only] | `idf.py build` completes without error for target `esp32s3` | 0.2, 1.1, 1.2, 1.3 | cc:完了 [e315bff] |
| 1.5 | **Storage driver** `esp/main/storage.c`: adapt from tiny386 `storage.c`; use SPI SD (not SDMMC) on T-LoRa Pager pins; mount at `/sdcard`; fallback to `/spiflash` partition; log card size on boot | UART shows "SD mounted at /sdcard, size: NNN MB" within 2s of boot when SD present | 1.4 | cc:完了 [c58a630] |

---

## Phase 2: VGA Display Pipeline

| Task | 内容 | DoD | Depends | Status |
|------|------|-----|---------|--------|
| 2.1 | **ST7796U LCD driver** `esp/main/lcd_st7796.c`: init sequence (using `esp_lcd_panel_io_spi_config_t` + `esp_lcd_st7796` from LilyGoLib `bsp_lcd/`), configure 480×222 window, implement `lcd_draw(x1, y1, x2, y2, data)` using `esp_lcd_panel_draw_bitmap`; backlight PWM via LEDC on LCD_BL pin [tdd:required] | `lcd_draw(0,0,479,221,buf)` with a solid red buffer fills the screen red (verify visually on device + UART marker "lcd_draw OK") | 1.4 | cc:完了 [feat/2.1] |
| 2.2 | **Frame buffer allocation**: in `console_init()`, allocate 480×222×2 = 213,120 bytes from `heap_caps_malloc(MALLOC_CAP_DMA\|MALLOC_CAP_INTERNAL)` for the DMA-accessible fb; allocate `fb1` (strip copy buffer) from DMA heap; if unavailable, abort with clear error | UART shows allocated DMA address; `esp_get_free_heap_size()` after alloc remains > 50KB | 2.1 | cc:完了 [feat/2.2] |
| 2.3 | **redraw callback + vga_task**: adapt `redraw()` to chunked stripe DMA: divide 222 rows into NN=22 stripes of 10 rows each (480×10×2=9,600 bytes/stripe, fits DMA); `vga_task` calls `vga_step()` + `lcd_draw()` per stripe; verify `SWAP_BYTEORDER_BPP16` produces correct colors | VGA text mode "Hello from SeaBIOS" renders on display with correct white-on-black colors | 2.2 | cc:完了 [feat/2.3] |
| 2.4 | **VBE 480×222 mode config**: `tiny386.ini` uses `width=480`, `height=222`; verify that SeaBIOS VGA BIOS honours VBE mode set to 480×222; add note to spec if Windows 95 requires driver config | `pc_main()` accepts `conf.width=480`, `conf.height=222` without override; SeaBIOS VESA mode list includes 480×222 in UART log | 2.3 | cc:完了 [feat/2.4] |
| 2.5 | **Display integration test (host)**: add `tests/integration/test_display.sh` that runs `tiny386-host` with a test disk image, captures 10 frames via SDL screenshot, checks frame 0 (BIOS POST) is non-black using ImageMagick `identify` | `make test-integration` exits 0 with "display: OK" | Phase 0, 2.4 | cc:完了 [feat/2.5] |

---

## Phase 3: Keyboard Input

| Task | 内容 | DoD | Depends | Status |
|------|------|-----|---------|--------|
| 3.1 | **TCA8418 task** `esp/main/keyboard.c`: init TCA8418 via I2C (ESP-IDF `i2c_master`); configure interrupt on GPIO6; `kbd_task` blocks on interrupt semaphore, reads key event FIFO, converts to `(key_row, key_col, pressed)` triples | UART prints `key row=R col=C pressed=P` for every physical keypress during test mode | 1.4 | cc:完了 [928c298] |
| 3.2 | **Scancode mapping table**: `esp/main/keymap.h` — full table mapping TCA8418 `(row, col)` to XT set-1 scancodes for all keys present on the T-LoRa Pager physical keypad; include Shift, Alt, Ctrl, Fn modifier rows; document any keys with no direct XT equivalent and their chosen mapping | Every key on the physical keyboard maps to a scancode; table reviewed against TCA8418 matrix from LilyGoLib schematic; no unmapped entries | 3.1 | cc:完了 [fed51b6] |
| 3.3 | **PS/2 scancode injection**: call `i8042_kbd_event(pc->kbd, scancode, pressed)` from kbd_task; handle make/break codes (break = scancode \| 0x80 for set-1); handle extended scancodes (0xE0 prefix); handle modifier combinations | Pressing 'A' in Windows 95 types 'a'; Shift+A types 'A'; Ctrl+C sends correct interrupt signal | 3.2, Phase 2 | cc:完了 [d535d73] |
| 3.4 | **Rotary encoder input**: rotary rotation → mouse wheel events via i8042 mouse port (PS/2 wheel mouse protocol); center button → Enter scancode; detect long-press (>500ms) → enter OSD menu instead of injecting Enter | Rotating encoder scrolls a text document in Windows 95 WordPad; center click activates focused button | 3.1 | cc:完了 [3c4e98c] |
| 3.5 | **Special combo injection**: GPIO0 boot button → inject Ctrl+Alt+Del make/break sequence; Fn+R → same; Fn+V → set OSD_MODE=VOLUME flag; Fn+B → OSD_MODE=BRIGHTNESS; Fn+S → trigger state checkpoint; Fn+P → power menu | Pressing GPIO0 causes Windows 95 to show the shutdown dialog | 3.3 | cc:完了 [2eec4f0] |
| 3.6 | **Keyboard unit tests**: `tests/unit/test_keyboard.c` — call scancode mapping function for 30 known keys, assert expected XT scancode; test make/break generation; test modifier bitmask state transitions | `make test-unit` includes keyboard tests; all 30 assertions pass | 3.2 | cc:完了 [c46a4d5] |

---

## Phase 4: Audio

| Task | 内容 | DoD | Depends | Status |
|------|------|-----|---------|--------|
| 4.1 | **ES8311 init** in `esp/main/i2s.c`: adapt from tiny386 `i2s.c` using `USE_ES8311`; set `ES8311_I2C_NUM`, `ES8311_I2C_SDA`, `ES8311_I2C_SCL`, `ES8311_PA` to T-LoRa Pager values from board header; I2S pins from board header; open at 44100 Hz stereo 16-bit; set initial volume 70 | UART prints "ES8311 codec opened" during boot; no `ESP_CODEC_DEV_*` error codes logged | 1.4 | cc:完了 [944aa75] |
| 4.2 | **Mixer wiring**: verify `mixer_callback(globals.pc, buf, len)` is called from `i2s_task` at correct rate (44100 Hz, 128 samples = ~2.9ms period); confirm SB16 + OPL2 + PC speaker all contribute to mix | Windows 95 startup sound plays through speaker (audible); PC speaker POST beep is audible | 4.1, Phase 2 | cc:完了 [3c4e98c] |
| 4.3 | **Volume OSD**: when OSD_MODE=VOLUME, rotary rotation adjusts `vol_divider` in `i2s_task` (range 1–32); current level rendered as a volume bar in the OSD overlay; exits OSD after 3s of no input | Volume bar appears on screen when Fn+V pressed; audio level changes with rotation; bar disappears after 3s | 4.2, Phase 3 | cc:完了 [ca82329] |
| 4.4 | **Audio integration test (host)**: `tests/integration/test_audio.py` — run `tiny386-host` with a disk image that auto-runs a PC speaker beep program; capture stdout/stderr for `mixer_callback` call count; assert ≥ 100 mixer callbacks within 5s | `make test-integration` includes audio test; exits 0 | Phase 0, 4.2 | cc:完了 [a10bcd7] |

---

## Phase 5: Power Management

| Task | 内容 | DoD | Depends | Status |
|------|------|-----|---------|--------|
| 5.1 | **BQ25896 + BQ27220 init**: `esp/main/power.c`; init I2C (shared bus); read BQ27220 `StateOfCharge`, `Voltage`, `AverageCurrent` registers; read BQ25896 `CHRG_STAT` bits; log to UART every 30s; expose `pwr_battery_pct()`, `pwr_is_charging()` | UART shows "BAT: 87% 3.85V -120mA CHG:yes" within 5s of boot | 1.4 | cc:完了 [b35cae3] |
| 5.2 | **OSD status bar**: `esp/main/osd.c`; reserve bottom 12 rows (480×12×2=11,520 bytes) of frame buffer for OSD; `osd_update()` called by `pwr_task` every 5s; renders: battery icon + %, charging bolt icon if charging, LoRa signal bars (4 levels), clock from RTC; overwrites only OSD region (not PC framebuffer) | Status bar visible at bottom of display with correct battery % (visually verified on device) | 5.1, Phase 2 | cc:完了 [4616eeb] |
| 5.3 | **Low-battery actions**: at 10% → OSD warning flash (3 blinks); at 5% → inject ACPI power-button scancode (simulates user pressing power in Windows); at 3% → call `esp_deep_sleep_start()` immediately; recovery: charge to 15% before re-enabling PC emulator | On battery drain test fixture (resistive load): 10%, 5%, 3% thresholds trigger correct actions (verified via UART log) | 5.1, 5.2 | cc:完了 [ca82329] |
| 5.4 | **State checkpoint** (`Fn+S`): serialize PC RAM to SD as `state.bin` (7MB raw write); write CPU register state as `state_cpu.json`; display "Saving..." in OSD during write; verify write by reading back CRC32 | Save + restore cycle: after restore, Windows 95 desktop is visible in same state as before save (visual check + UART "restore OK") | Phase 3, 5.2 | cc:完了 [ea2c859] |
| 5.5 | **Sleep/wake**: long-press rotary center (>2s) → flush audio, checkpoint state, `esp_sleep_enable_ext1_wakeup()` on rotary button GPIO, `esp_deep_sleep_start()`; on wake → restore state, resume PC main loop | Device wakes in <3s on rotary press; UART shows "wake from deep sleep, state restored" | 5.4 | cc:完了 [ea2c859] |

---

## Phase 6: LoRa Remote Keyboard

| Task | 内容 | DoD | Depends | Status |
|------|------|-----|---------|--------|
| 6.1 | **SX1262 init** via RadioLib: `esp/main/lora.c`; init SX1262 at 915.0 MHz (US ISM band), SF7, BW125, CR4/5; implement `lora_task` that listens for packets; implement `lora_send_beacon()` for pairing | UART prints "LoRa ready, RSSI=-110dBm" on boot; no RadioLib error codes | 1.4 | cc:完了 [0f61f66] |
| 6.2 | **Remote keyboard protocol**: define packet struct `{magic[2], seq, scancode, state, crc8}`; magic = `{0x74, 0x38}` ("t8"); `lora_task` RX loop: validate magic + CRC; inject valid scancodes via `i8042_kbd_event()`; deduplicate using seq counter | Packet injection test: craft a valid LoRa packet on a second device, inject 'H','I',Enter; UART shows correct scancodes received | 6.1, Phase 3 | cc:完了 [ca82329] |
| 6.3 | **Pairing + signal display in OSD**: pair with first beacon source seen; store peer address; OSD shows 4-bar signal strength based on RSSI; unpair after 30s silence | OSD signal bars update correctly in range test (visually + UART RSSI log) | 6.2, 5.2 | cc:完了 [ea2c859] |

---

## Phase 7: Peripheral Integration

| Task | 内容 | DoD | Depends | Status |
|------|------|-----|---------|--------|
| 7.1 | **RTC sync**: on boot, read PCF85063A time via I2C; write to CMOS registers `0x00`–`0x09` in PC emulator via `cmos_write()`; verify Windows 95 shows correct time at boot | After setting PCF85063A to 2026-05-29 10:00:00 and booting, Windows 95 clock shows correct time ± 5s | Phase 2 | cc:完了 [7cfbf0d] |
| 7.2 | **GNSS time sync**: `GPS.cpp` (from LilyGoLib); on valid NMEA `$GPRMC` fix, update PCF85063A; trigger `cmos_write()` resync; log "GPS fix: YYYY-MM-DD HH:MM:SS UTC" | UART shows GPS fix log within 90s of outdoor boot; Windows time matches GPS within 2s | 7.1 | cc:完了 [ea2c859] |
| 7.3 | **Haptic feedback**: init DRV2605 (LRA mode, library effect 1=click); call `drv2605_trigger()` from `kbd_task` on each keypress; use effect 47=alert on low battery | Keypress produces tactile click; low-battery triggers alert buzz (manual test on device) | Phase 3, 5.1 | cc:完了 [4616eeb] |
| 7.4 | **IMU wake-on-motion**: configure BHI260AP for significant-motion interrupt; on motion detect in deep sleep → wake ESP32-S3; on orientation change (portrait ↔ landscape) → toggle display rotation flag and call `lcd_set_rotation()` | Tapping device wakes it from deep sleep; rotating device 90° changes display orientation | 5.5 | cc:完了 [ea2c859] |
| 7.5 | **NFC virtual floppy**: configure ST25R3916 in card emulation mode exposing a 1.44MB FAT12 virtual disk; implement `nfc_floppy_read_sector()` / `nfc_floppy_write_sector()`; hook into floppy disk B (`fdb`) of PC emulator; write files via NFC-capable phone using any NFC Tools app | Writing a file via NFC on phone makes it appear in `B:\` from Windows 95 (manual device test) | Phase 2 | cc:完了 [ea2c859] |
| 7.6 | **Backlight auto-dim**: `pwr_task` uses BHI260AP ambient light sensor (if available) or inactivity timer; dim to 30% after 60s no input; restore on keypress or rotary | Display dims after 60s of no input; brightens on next keypress (manual test) | 5.2, Phase 3 | cc:完了 [ca82329] |

---

## Phase 8: Testing & Validation

| Task | 内容 | DoD | Depends | Status |
|------|------|-----|---------|--------|
| 8.1 | **Extended CPU unit tests**: expand `tests/unit/test_cpu.c` to cover all ALU ops (ADD/ADC/SUB/SBB/AND/OR/XOR/NOT/NEG/CMP/TEST), all shifts (SHL/SHR/SAR/ROL/ROR/RCL/RCR), MUL/IMUL/DIV/IDIV, string ops (MOVS/STOS/LODS/CMPS/SCAS with REP prefix), flag register correctness (CF/OF/SF/ZF/PF/AF) | `make test-unit` passes ≥ 120 distinct opcode/flag assertions; zero failures | 0.4, Phase 0 | cc:完了 [9bac05a] |
| 8.2 | **Host integration: Win95 boot smoke test**: `tests/integration/test_win95_boot.sh`; runs `tiny386-host` with win95.img + win95.iso; monitors stdout for string "Windows 95" or VGA text; times out after 180s; captures final SDL screenshot | Script exits 0 with "Win95 boot: OK" within 180s on CI runner with the ISO | Phase 2, Phase 3 | cc:完了 [a10bcd7] |
| 8.3 | **Host integration: Win98 floppy boot**: similar to 8.2 but uses `win98boot.img` as `fda`; monitors for "Starting Windows 98" boot message | Script exits 0 with "Win98 floppy boot: OK" within 60s | 8.2 | cc:完了 [a10bcd7] |
| 8.4 | **Keyboard E2E host test**: `tests/integration/test_keyboard_e2e.sh`; boots tiny386-host with a FreeDOS image; uses SDL event injection to send keystrokes "DIR\n"; captures VGA text output; asserts "Volume in drive A" appears | Test exits 0 with "keyboard E2E: OK" | Phase 3, 8.2 | cc:完了 [ca82329] |
| 8.5 | **Audio unit test (host)**: `tests/unit/test_audio.c`; call `mixer_callback()` directly with a PC speaker frequency set to 440 Hz; assert output buffer contains a sine wave at ~440 Hz (FFT peak check within ±5 Hz) | `make test-unit` includes audio test; exits 0 | 0.4 | cc:完了 [9bac05a] |
| 8.6 | **Power management unit test**: `tests/unit/test_power.c`; mock BQ27220 I2C responses; test `pwr_battery_pct()` returns correct values for raw register values; test threshold logic at 10%/5%/3% | 15 power test assertions pass | Phase 5 | cc:完了 [af5cf99] |
| 8.7 | **CI matrix expansion**: add `test-integration` job to `.github/workflows/ci.yml`; requires: Ubuntu 22.04, SDL 1.2, `libslirp`, ImageMagick; runs 8.2, 8.3, 8.4; artifacts: screenshots, UART logs | All integration jobs green on main; failure produces screenshot artifact for debugging | 0.5, Phase 8 | cc:完了 [53f730f] |
| 8.8 | **Hardware-in-loop fixture doc**: `docs/hil-setup.md`; documents wiring of UART-to-USB adapter, logic analyzer on I2S GPIO, SD card with pre-built images, SD image generation commands; includes `tools/flash_and_test.sh` that flashes and waits for UART markers | `tools/flash_and_test.sh` exits 0 when connected device boots and emits "PC emulator running" within 120s | Phase 1, Phase 2 | cc:完了 [92a376a] |

---

## Summary

| Phase | Tasks | Key Output |
|-------|-------|-----------|
| 0: Scaffolding | 6 | Build system, CI, test harness |
| 1: Board BSP | 5 | Working ESP-IDF project, SD mount |
| 2: Display | 5 | VGA renders at 480×222 on ST7796U |
| 3: Keyboard | 6 | Full PS/2 keyboard from TCA8418 |
| 4: Audio | 4 | ES8311 plays SB16 + PC speaker |
| 5: Power | 5 | Battery gauge, OSD, sleep/wake |
| 6: LoRa | 3 | Remote keyboard over LoRa |
| 7: Peripherals | 6 | RTC, GNSS, haptic, IMU, NFC, backlight |
| 8: Testing | 8 | ≥120 unit tests, Win95/98 boot CI |
| **Total** | **48** | |
