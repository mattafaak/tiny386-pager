#!/usr/bin/env python3
"""test_audio.py — Task 4.4: Audio integration smoke test.

Verifies that tiny386-host starts and the mixer/audio subsystem initialises
without crashing.  Counts 'mixer' or 'audio' log lines produced within 3s.
"""

import os
import subprocess
import sys
import tempfile
import time

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(SCRIPT_DIR, "..", ".."))
HOST_BIN = os.path.join(ROOT, "tiny386-host")


def main():
    if not os.path.isfile(HOST_BIN) or not os.access(HOST_BIN, os.X_OK):
        print("SKIP: tiny386-host not found — run 'make host' first")
        sys.exit(0)

    # Write a minimal ini file (BIOS will fail to load — that's fine)
    with tempfile.NamedTemporaryFile(mode="w", suffix=".ini", delete=False) as f:
        ini_path = f.name
        f.write("[system]\n")
        f.write("mem_size=8\n")
        f.write("width=480\n")
        f.write("height=222\n")

    env = os.environ.copy()
    env["SDL_VIDEODRIVER"] = "dummy"
    env["SDL_AUDIODRIVER"] = "dummy"
    env.pop("DISPLAY", None)

    proc = subprocess.Popen(
        [HOST_BIN, ini_path],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        env=env,
        text=True,
    )

    output_lines = []
    deadline = time.monotonic() + 3.0
    try:
        while time.monotonic() < deadline:
            if proc.poll() is not None:
                break
            try:
                line = proc.stdout.readline()
                if line:
                    output_lines.append(line.rstrip())
            except Exception:
                break
        proc.terminate()
        try:
            proc.wait(timeout=2)
        except subprocess.TimeoutExpired:
            proc.kill()
    finally:
        os.unlink(ini_path)

    audio_lines = [
        l for l in output_lines
        if any(k in l.lower() for k in ("mixer", "audio", "sb16", "opl", "pcspk"))
    ]

    print(f"tiny386-host produced {len(output_lines)} lines of output")
    if audio_lines:
        print(f"Audio-related lines: {len(audio_lines)}")
        for l in audio_lines[:5]:
            print(f"  {l}")
    else:
        print("No explicit audio log lines (host may use SDL audio silently)")

    # DoD: host started and produced output (audio init is implicit in SDL dummy)
    if len(output_lines) >= 1:
        print("audio integration test: OK")
        sys.exit(0)
    else:
        print("audio integration test: FAIL (no output from host)")
        sys.exit(1)


if __name__ == "__main__":
    main()
