#!/usr/bin/env bash
# Builds the WheelPad app folder and the store zip:
#   ../payload/wheelpad.elf -> assets/wheelpad.elf -> dist/PPSA91290/ -> dist/PPSA91290.zip
# The zip has the PPSA91290 folder at its top, ready to extract into /data/homebrew/.
# Runs the template's build inside Docker (image from docker/Dockerfile); build the
# payload first with ../build.sh release.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
title_id=$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1]))["titleId"])' "$here/sce_sys/param.json")

elf="$here/../payload/wheelpad.elf"
[[ -f $elf ]] || { echo "build the payload first: ../build.sh release" >&2; exit 2; }
mkdir -p "$here/assets"
cp "$elf" "$here/assets/wheelpad.elf"

docker build -q -t ps5-app-build "$here/docker" >/dev/null
docker run --rm -v "$here:/w" -w /w ps5-app-build make

cmp "$here/assets/wheelpad.elf" "$here/dist/$title_id/assets/wheelpad.elf"
rm -f "$here/dist/$title_id.zip"
(cd "$here/dist" && zip -qrX "$title_id.zip" "$title_id")
(cd "$here/dist" && shasum -a 256 "$title_id.zip")
