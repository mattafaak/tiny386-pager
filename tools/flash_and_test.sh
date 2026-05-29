#!/usr/bin/env bash
# flash_and_test.sh — flash tiny386-pager firmware and wait for boot markers
#
# Usage: bash tools/flash_and_test.sh [PORT]
# Default port: /dev/ttyUSB0
#
# Exits 0 if the device boots and emits the expected UART markers within 120s.
# Exits 1 on flash failure or timeout.
#
# Requires: ESP-IDF at /tmp/esp-idf, device connected via USB-UART adapter.

set -euo pipefail

PORT="${1:-/dev/ttyUSB0}"
TIMEOUT=120
MARKER="tiny386-pager: init complete"
BAUD=115200
IDF_PATH="${IDF_PATH:-/tmp/esp-idf}"

if [ ! -f "$IDF_PATH/export.sh" ]; then
    echo "ERROR: ESP-IDF not found at $IDF_PATH" >&2
    exit 1
fi

if [ ! -c "$PORT" ]; then
    echo "ERROR: serial port $PORT not found" >&2
    exit 1
fi

echo "=== tiny386-pager Hardware-in-Loop Test ==="
echo "Port: $PORT | Timeout: ${TIMEOUT}s | Marker: '$MARKER'"
echo

# Flash the firmware
echo "[1/2] Flashing firmware..."
# shellcheck disable=SC1091
source "$IDF_PATH/export.sh" > /dev/null 2>&1
idf.py -C esp -p "$PORT" flash 2>&1 | tail -5

echo
echo "[2/2] Waiting for boot marker (${TIMEOUT}s timeout)..."

# Read UART and wait for the marker
TMPLOG=$(mktemp /tmp/tiny386-uart-XXXXXX.log)
timeout "$TIMEOUT" bash -c "
    stty -F '$PORT' $BAUD cs8 -cstopb -parenb raw
    cat '$PORT'
" | tee "$TMPLOG" | while IFS= read -r line; do
    echo "  UART: $line"
    if echo "$line" | grep -qF "$MARKER"; then
        echo
        echo "=== BOOT MARKER DETECTED ==="
        echo "tiny386-pager booted successfully."
        echo "Log saved to: $TMPLOG"
        # Signal success via a sentinel file
        touch /tmp/tiny386-boot-ok
        break
    fi
done &

READER_PID=$!
ELAPSED=0
while [ $ELAPSED -lt $TIMEOUT ]; do
    if [ -f /tmp/tiny386-boot-ok ]; then
        rm -f /tmp/tiny386-boot-ok
        kill "$READER_PID" 2>/dev/null || true
        echo "=== PASS: device booted within ${ELAPSED}s ==="
        exit 0
    fi
    sleep 1
    ELAPSED=$((ELAPSED + 1))
done

kill "$READER_PID" 2>/dev/null || true
rm -f /tmp/tiny386-boot-ok
echo
echo "=== FAIL: boot marker not seen within ${TIMEOUT}s ===" >&2
echo "Last 20 UART lines:" >&2
tail -20 "$TMPLOG" >&2
exit 1
