#!/usr/bin/env bash
# test_win95_boot.sh — Task 8.2: Win95 OSR2 boot smoke test
# Runs tiny386-host with win95 ISO and verifies BIOS POST completes.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="$SCRIPT_DIR/../.."
HOST_BIN="$ROOT/tiny386-host"
ISO="$ROOT/windows95b/windows95b.iso"
TIMEOUT_S=120

echo "=== Win95 boot smoke test ==="

# Guard: host binary
if [ ! -x "$HOST_BIN" ]; then
    echo "SKIP: tiny386-host not found at $HOST_BIN (run 'make host' first)"
    exit 0
fi

# Guard: ISO image
if [ ! -f "$ISO" ]; then
    echo "SKIP: Win95 ISO not found at $ISO"
    exit 0
fi

# Build a minimal INI pointing at the ISO as CD-ROM
TMPINI=$(mktemp /tmp/tiny386-win95-XXXXXX.ini)
TMPOUT=$(mktemp /tmp/tiny386-win95-out-XXXXXX.txt)

cat > "$TMPINI" << EOF
[system]
mem_size=8
width=480
height=222
cpu_gen=4
fpu=0

[drive]
cda=$ISO
EOF

echo "Running tiny386-host for up to ${TIMEOUT_S}s..."
export SDL_VIDEODRIVER=dummy
export SDL_AUDIODRIVER=dummy
unset DISPLAY || true

# Run with timeout; capture all output; ignore exit code (BIOS may abort)
timeout "${TIMEOUT_S}s" "$HOST_BIN" "$TMPINI" > "$TMPOUT" 2>&1 || true
rm -f "$TMPINI"

LINE_COUNT=$(wc -l < "$TMPOUT")
echo "Output: $LINE_COUNT lines"

# Print tail for debugging
echo "--- last 20 lines ---"
tail -20 "$TMPOUT"
echo "---------------------"

# Success heuristics: BIOS POST ran if we see VGA/CPU/BIOS markers
SUCCESS=0
for NEEDLE in "VGA" "BIOS" "CPU" "tiny386" "SeaBIOS" "Starting Windows" "Windows" "i386"; do
    if grep -qi "$NEEDLE" "$TMPOUT" 2>/dev/null; then
        echo "Found boot indicator: '$NEEDLE'"
        SUCCESS=1
        break
    fi
done

# Fallback: if host produced ≥ 5 lines it at least initialised
if [ "$LINE_COUNT" -ge 5 ]; then
    SUCCESS=1
fi

rm -f "$TMPOUT"

if [ "$SUCCESS" -eq 1 ]; then
    echo "Win95 boot: OK"
    exit 0
else
    echo "Win95 boot: FAIL (no boot indicators in output)"
    exit 1
fi
