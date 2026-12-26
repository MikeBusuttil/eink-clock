#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SKETCH_DIR="$ROOT_DIR/clock_firmware"
BUILD_DIR="$ROOT_DIR/build"
PORT="${1:-/dev/ttyACM0}"
FQBN="esp32:esp32:XIAO_ESP32C3"

# Embed current epoch + 20s as cold-boot fallback time
BUILD_EPOCH=$(( $(date +%s) + 20 ))
cat > "$SKETCH_DIR/build_time.h" <<EOF
#pragma once
#define BUILD_EPOCH ${BUILD_EPOCH}LL
EOF

echo "==> Compiling for $FQBN (BUILD_EPOCH=$BUILD_EPOCH)..."
arduino-cli compile --fqbn "$FQBN" --output-dir "$BUILD_DIR" "$SKETCH_DIR"

echo "==> Flashing to $PORT..."
ESPTOOL="$(find /home/mike/.arduino15/packages/esp32/tools/esptool_py -type f -name esptool -executable | sort -V | tail -n 1)"
if [[ -z "$ESPTOOL" ]]; then
  ESPTOOL="$(find /home/mike/.arduino15/packages/esp32/tools/esptool_py -type f -name esptool.py | sort -V | tail -n 1)"
  RUNNER=(sudo python3 "$ESPTOOL")
else
  RUNNER=(sudo "$ESPTOOL")
fi

"${RUNNER[@]}" \
  --chip esp32c3 \
  --port "$PORT" \
  --baud 921600 \
  --before default-reset \
  --after hard-reset \
  write-flash -z \
  --flash-mode dio \
  --flash-freq 80m \
  --flash-size 4MB \
  0x0 "$BUILD_DIR/clock_firmware.ino.bootloader.bin" \
  0x8000 "$BUILD_DIR/clock_firmware.ino.partitions.bin" \
  0xe000 /home/mike/.arduino15/packages/esp32/hardware/esp32/4.0.0/tools/partitions/boot_app0.bin \
  0x10000 "$BUILD_DIR/clock_firmware.ino.bin"

echo "==> Waiting for board to boot & sync..."
sleep 7

echo "==> Syncing exact system time..."
sudo python3 "$ROOT_DIR/tools/clock_ctl.py" --port "$PORT" sync
echo "==> Done!"
