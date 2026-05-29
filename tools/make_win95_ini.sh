#!/usr/bin/env bash
# make_win95_ini.sh — Generate tiny386.ini for Windows 95 on the T-LoRa Pager
# Usage: make_win95_ini.sh [output_file]
#   With no arguments, prints to stdout.
#   With an output filename argument, writes to that file.

set -euo pipefail

INI_CONTENT='[esp]
; WiFi config (optional)
ssid =
pass =

[pc]
bios = /sdcard/bios.bin
vga_bios = /sdcard/vgabios.bin
mem_size = 7168K
vga_mem_size = 256K
hda = /sdcard/win95.img
cda = /sdcard/win95.iso
fda = /sdcard/win98boot.img
fill_cmos = 1

[display]
width = 480
height = 222

[cpu]
gen = 4
fpu = 0
'

if [ $# -ge 1 ]; then
    printf '%s' "$INI_CONTENT" > "$1"
    echo "Written to: $1" >&2
else
    printf '%s' "$INI_CONTENT"
fi
