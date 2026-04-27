#!/usr/bin/env bash
# scripts/upload.sh
# Build and upload to the Pico W.
# Port is read from .vscode/arduino.json — change it there.
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
ARDUINO_JSON="$REPO_ROOT/.vscode/arduino.json"
BUILD_PATH="$REPO_ROOT/build"
FQBN="rp2040:rp2040:rpipicow"

PORT=$(python3 -c "import json; print(json.load(open('$ARDUINO_JSON'))['port'])")

echo "── Build ─────────────────────────────────────────"
arduino-cli compile --fqbn "$FQBN" --build-path "$BUILD_PATH" "$REPO_ROOT"

UF2=$(ls "$BUILD_PATH"/*.uf2 2>/dev/null | head -1)
if [ -z "$UF2" ]; then
    echo "ERROR: No .uf2 file found in $BUILD_PATH"
    exit 1
fi

echo "── Triggering bootloader on $PORT ────────────────"
# Open serial port at 1200 baud and close it — signals the firmware to reboot
# into BOOTSEL (USB mass-storage) mode. Uses only Python stdlib, no pyserial needed.
python3 - "$PORT" <<'PYEOF'
import sys, os, termios, time
port = sys.argv[1]
try:
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    attr = termios.tcgetattr(fd)
    attr[4] = termios.B1200   # ispeed
    attr[5] = termios.B1200   # ospeed
    termios.tcsetattr(fd, termios.TCSANOW, attr)
    time.sleep(0.5)
    os.close(fd)
except Exception as e:
    print(f"[warn] Could not open {port}: {e}")
PYEOF

echo "── Waiting for RPI-RP2 drive ─────────────────────"
DRIVE=""
for i in $(seq 1 60); do
    for base in "/run/media/$USER" "/var/run/media/$USER" "/media/$USER" "/media/RPI-RP2" "/Volumes/RPI-RP2"; do
        if [ -d "$base/RPI-RP2" ]; then
            DRIVE="$base/RPI-RP2"
            break 2
        fi
    done
    printf '.'
    sleep 0.5
done
echo

if [ -z "$DRIVE" ]; then
    echo "ERROR: RPI-RP2 drive did not appear after 30 s."
    echo "  → Hold BOOTSEL, plug in USB, then use 'Arduino: Build + Upload (BOOTSEL)' instead."
    exit 1
fi

echo "── Flashing $DRIVE ───────────────────────────────"
cp "$UF2" "$DRIVE/NEW.UF2"
echo "Done!"
