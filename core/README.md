# tiny386 Core (Vendored)

This directory contains vendored source files from the [tiny386](https://github.com/hchunhui/tiny386) project.

## Upstream

- **Repository:** https://github.com/hchunhui/tiny386
- **Commit SHA:** 5cad7585d7a9e3081e8c5f50e3865fdbf09f5ebb
- **Fetch method:** `gh repo clone hchunhui/tiny386 -- --depth 1`

## Contents

The following files were copied from the upstream repository root:

- `i386.c`, `i386.h` — x86 CPU core
- `fpu.c`, `fpu.h` — Floating-point unit
- `pc.c`, `pc.h` — PC platform glue
- `vga.c`, `vga.h` — VGA emulation
- `ide.c`, `ide.h` — IDE disk controller
- `ne2000.c`, `ne2000.h` — NE2000 network card
- `i8254.c`, `i8254.h` — Intel 8254 PIT
- `i8259.c`, `i8259.h` — Intel 8259 PIC
- `i8042.c`, `i8042.h` — Intel 8042 keyboard/mouse controller
- `i8257.c`, `i8257.h` — Intel 8257 DMA controller
- `sb16.c`, `sb16.h` — Sound Blaster 16
- `adlib.c`, `adlib.h` — AdLib/OPL FM synthesis
- `pcspk.c`, `pcspk.h` — PC speaker
- `pci.c`, `pci.h` — PCI bus
- `ini.c`, `ini.h` — INI config parser
- `LICENSE` — Upstream license

The `seabios/` subdirectory contains the SeaBIOS build configuration and patches from upstream.

## Patch Policy

Do not modify files in core/ directly. Apply patches via core/*.patch files and document in this README.

To apply a patch:
```
patch -p1 -d core/ < core/your-change.patch
```

Record each patch below with a brief description and the reason for the modification.

### Applied Patches

_(none yet)_

## License

The upstream tiny386 source is licensed under the BSD 2-Clause License (see `core/LICENSE`). Some components (e.g., SeaBIOS) may carry LGPL or other open-source licenses — refer to their respective source files for details.
