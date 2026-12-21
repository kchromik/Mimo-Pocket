#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cli="${ARDUINO_CLI:-arduino-cli}"
build_dir="${MIMO_POCKET_BUILD_DIR:-$root/build/round}"
python3 "$root/scripts/embed_web.py"
sketch="$build_dir-source/MimoPocket"
mkdir -p "$sketch"
rsync -a "$root/firmware/MimoPocket/" "$sketch/"
"$cli" compile \
  --fqbn 'esp32:esp32:esp32s3:FlashSize=16M,FlashMode=qio,PSRAM=opi,CDCOnBoot=cdc' \
  --build-property "upload.maximum_size=2686976" \
  --build-property "compiler.c.extra_flags=-ffile-prefix-map=$HOME=." \
  --build-property "compiler.cpp.extra_flags=-DMIMO_POCKET_ROUND=1 -ffile-prefix-map=$HOME=." \
  --build-path "$build_dir" "$sketch"
