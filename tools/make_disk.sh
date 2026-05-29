#!/usr/bin/env bash
# make_disk.sh — Create a zero-filled FAT32 disk image
# Usage: make_disk.sh <output.img> <size_mb>

set -euo pipefail

if [ $# -ne 2 ]; then
    echo "Usage: $0 <output.img> <size_mb>" >&2
    exit 1
fi

OUTPUT="$1"
SIZE_MB="$2"

# Validate that size_mb is a positive integer
if ! [[ "$SIZE_MB" =~ ^[1-9][0-9]*$ ]]; then
    echo "Error: size_mb must be a positive integer, got: $SIZE_MB" >&2
    exit 1
fi

# Create a zero-filled file of <size_mb> MiB
if command -v fallocate >/dev/null 2>&1; then
    fallocate -l "${SIZE_MB}MiB" "$OUTPUT"
else
    dd if=/dev/zero of="$OUTPUT" bs=1M count="$SIZE_MB" status=none
fi

# Format as FAT32
if ! /usr/bin/mkfs.fat -F 32 "$OUTPUT"; then
    echo "Error: mkfs.fat failed" >&2
    rm -f "$OUTPUT"
    exit 1
fi

echo "Created FAT32 image: $OUTPUT ($SIZE_MB MiB)"
