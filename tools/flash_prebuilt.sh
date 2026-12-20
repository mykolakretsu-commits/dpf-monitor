#!/usr/bin/env sh
set -eu
if [ "$#" -ne 1 ]; then
    echo "Usage: $0 SERIAL_PORT (e.g. /dev/cu.usbmodem...)" >&2
    exit 2
fi
task_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
package_dir="$task_root/firmware/field-v0.9.22"
python3 "$task_root/tools/package_firmware.py" --verify "$package_dir"
cd "$package_dir"
python3 -m esptool --chip esp32s3 --port "$1" --baud 460800 \
    --before default_reset --after hard_reset write_flash 0x10000 dpf_monitor.bin
