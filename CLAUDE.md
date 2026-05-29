# tiny386-pager

Port of [tiny386](https://github.com/hchunhui/tiny386) to the LilyGO T-LoRa Pager.

## Project Layout

- `core/` — vendored tiny386 C99 source (do not modify; apply patches via `core/*.patch`)
- `esp/` — ESP-IDF 5.2.x project (the firmware)
  - `esp/main/` — platform glue: board header, LCD, keyboard, audio, power, LoRa
  - `esp/partitions_lora_pager.csv` — 16MB flash layout
  - `esp/sdkconfig.lora_pager` — sdkconfig for T-LoRa Pager
- `tests/unit/` — host-side C99 unit tests (CPU opcodes, keyboard scancodes, power logic)
- `tests/integration/` — shell/Python integration tests (boot images, screenshot diff)
- `tools/` — disk image builder, flash-and-test script
- `docs/spec/00-project-spec.md` — authoritative spec SSOT (read this before implementing)
- `windows95b/` — Win95 OSR2 ISO + Win98 SE boot floppy (do not modify)

## Build Targets

```bash
make host        # build Linux/SDL host binary (tiny386-host)
make test-unit   # compile and run unit tests
make test-integration  # run integration tests (requires SDL + disk images)
make flash       # idf.py flash for T-LoRa Pager (requires device connected)
```

## ESP-IDF Toolchain

ESP-IDF v5.2.6 is at `/tmp/esp-idf`. The shell is fish but ESP-IDF requires bash sourcing.
Always invoke idf.py as:

```bash
bash -c 'source /tmp/esp-idf/export.sh > /dev/null 2>&1 && idf.py <command>'
```

Or for the esp/ project directory:

```bash
bash -c 'source /tmp/esp-idf/export.sh > /dev/null 2>&1 && cd esp && idf.py build'
```

Tools are in `~/.espressif/`. Python env: `~/.espressif/python_env/idf5.2_py3.14_env/`.

## Key Constraints

- Language: C99 for all emulator code; C++17 only for LilyGoLib Arduino-style wrappers (isolated to `esp/main/lora.cpp`, `esp/main/power.cpp` etc.)
- Target ESP-IDF version: 5.2.x (6.0.x patch exists in tiny386 upstream but not required initially)
- PSRAM: 8MB total; PC RAM ≤ 7MB; keep VGA VRAM ≤ 256KB; frame buffer from DMA DRAM
- Display: 480×222, ST7796U SPI, RGB565 with `SWAP_BYTEORDER_BPP16`
- No dynamic allocation after init (use pool allocators from tiny386 patterns)
- All platform-specific code lives in `esp/main/`; `core/` is not modified

## Testing Rules

- Every new function in `esp/main/` that contains business logic needs a unit test in `tests/unit/`
- Integration tests use pre-built disk images from `windows95b/` or `tools/make_disk.sh` output
- CI must stay green on every push; do not merge with failing tests

## Spec SSOT

Before implementing any task, re-read `docs/spec/00-project-spec.md`. That document is the source of truth for memory layout, task architecture, pin assignments, and protocol definitions. If implementation and spec conflict, fix the spec first and note the change.
