#!/usr/bin/env sh
set -eu
task_root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
lvgl_source=${LVGL_DIR:-"$task_root/managed_components/lvgl__lvgl"}
if [ ! -f "$lvgl_source/lvgl.h" ]; then
    echo 'LVGL missing. Resolve firmware dependencies or set LVGL_DIR to an LVGL v9.3.0 checkout.' >&2
    exit 1
fi
cmake -S "$task_root/tests" -B "$task_root/build-host/ui" \
    -DLVGL_DIR="$lvgl_source" -DCMAKE_BUILD_TYPE=Debug
cmake --build "$task_root/build-host/ui" --parallel 4
mkdir -p "$task_root/build-host/screens"
python3 - "$task_root/build-host/screens" <<'PY'
import pathlib
import sys
# Only derived images in this script-owned output directory are removed.
# This prevents older layouts from entering a newer release's previews.
folder = pathlib.Path(sys.argv[1])
for pattern in ("*.ppm", "*.png"):
    for image in folder.glob(pattern):
        image.unlink()
PY
"$task_root/build-host/ui/render_ui" "$task_root/build-host/screens"
python3 "$task_root/tools/capture_png.py" "$task_root/build-host/screens"
