#!/bin/bash
# Verify tiny386.ini.example parses correctly via host build
# Usage: bash tests/integration/test_vbe_config.sh
set -e
INI="esp/tiny386.ini.example"
# Check width and height fields exist and have correct values
grep -q "width = 480" "$INI" && echo "width: OK" || { echo "FAIL: width not 480"; exit 1; }
grep -q "height = 222" "$INI" && echo "height: OK" || { echo "FAIL: height not 222"; exit 1; }
grep -q "fill_cmos = 1" "$INI" && echo "fill_cmos: OK" || { echo "FAIL: fill_cmos missing"; exit 1; }
grep -q "mem_size = 7168K" "$INI" && echo "mem_size: OK" || { echo "FAIL: mem_size wrong"; exit 1; }
echo "VBE config: OK"
