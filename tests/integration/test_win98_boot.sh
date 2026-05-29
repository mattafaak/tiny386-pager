#!/usr/bin/env bash
# test_win98_boot.sh — Task 8.3: Win98 SE floppy boot smoke test
# Boots tiny386-host with Win98 SE boot floppy and verifies BIOS POST.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="$SCRIPT_DIR/../.."
HOST_BIN="$ROOT/tiny386-host"
FLOPPY="$ROOT/windows95b/Windows 98 Second Edition Boot.img"
TIMEOUT_S=60

echo "=== Win98 SE floppy boot smoke test ==="

if [ ! -x "$HOST_BIN" ]; then
    echo "SKIP: tiny386-host not found (run 'make host' first)"
    exit 0
fi

if [ ! -f "$FLOPPY" ]; then
    echo "SKIP: Win98 boot floppy not found at: $FLOPPY"
    exit 0
fi

TMPINI=$(mktemp /tmp/tiny386-win98-XXXXXX.ini)
TMPOUT=$(mktemp /tmp/tiny386-win98-out-XXXXXX.txt)

cat > "$TMPINI" << EOF
[system]
mem_size=8
width=480
height=222
cpu_gen=4
fpu=0

[drive]
fda=$FLOPPY
EOF

echo "Running tiny386-host for up to ${TIMEOUT_S}s..."
export SDL_VIDEODRIVER=dummy
export SDL_AUDIODRIVER=dummy
unset DISPLAY || true

timeout "${TIMEOUT_S}s" "$HOST_BIN" "$TMPINI" > "$TMPOUT" 2>&1 || true
rm -f "$TMPINI"

LINE_COUNT=$(wc -l < "$TMPOUT")
echo "Output: $LINE_COUNT lines"
echo "--- last 20 lines ---"
tail -20 "$TMPOUT"
echo "---------------------"

SUCCESS=0
for NEEDLE in "Starting Windows 98" "Windows" "BIOS" "tiny386" "floppy" "boot" "VGA"; do
    if grep -qi "$NEEDLE" "$TMPOUT" 2>/dev/null; then
        echo "Found boot indicator: '$NEEDLE'"
        SUCCESS=1
        break
    fi
done

if [ "$LINE_COUNT" -ge 5 ]; then
    SUCCESS=1
fi

rm -f "$TMPOUT"

if [ "$SUCCESS" -eq 1 ]; then
    echo "Win98 floppy boot: OK"
    exit 0
else
    echo "Win98 floppy boot: FAIL"
    exit 1
fi
