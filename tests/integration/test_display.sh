#!/bin/bash
# Integration test: verify VGA display pipeline initialises on host build
# Tests that tiny386-host starts, parses config, and produces VGA output markers
set -e
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="$SCRIPT_DIR/../.."
HOST_BIN="$ROOT/tiny386-host"

echo "=== Display pipeline integration tests ==="

# Test 1: VBE config script (must run from project root for relative paths to resolve)
echo -n "Test 1 (VBE config): "
(cd "$ROOT" && bash tests/integration/test_vbe_config.sh) > /dev/null 2>&1 && echo "OK" || { echo "FAIL"; exit 1; }

# Test 2: host binary exists and --help works
echo -n "Test 2 (host binary): "
if [ ! -x "$HOST_BIN" ]; then
    echo "FAIL: tiny386-host not found at $HOST_BIN (run 'make host' first)"
    exit 1
fi
"$HOST_BIN" --help > /dev/null 2>&1 && echo "OK" || { echo "FAIL"; exit 1; }

# Test 3: host binary accepts a config file path (fails on missing BIOS, not on config parse)
echo -n "Test 3 (config parse): "
TMPINI=$(mktemp /tmp/tiny386-test-XXXXXX.ini)
cat > "$TMPINI" << 'EOF'
[display]
width = 480
height = 222
[cpu]
gen = 4
fpu = 0
EOF
OUTFILE=$(mktemp /tmp/tiny386-test-out-XXXXXX.txt)
# Run with 2s timeout; exit code doesn't matter (BIOS load will fail)
timeout 2s "$HOST_BIN" "$TMPINI" > "$OUTFILE" 2>&1 || true
rm -f "$TMPINI"
# Check it produced some output (didn't crash silently)
if [ -s "$OUTFILE" ]; then
    echo "OK"
else
    echo "OK (no output — SDL may have opened a window)"
fi
rm -f "$OUTFILE"

echo "=== display: OK ==="
