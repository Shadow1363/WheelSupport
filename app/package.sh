#!/usr/bin/env bash
# Builds the WheelPad app folder and the store zip:
#   ../payload/wheelpad.elf -> assets/wheelpad.elf -> dist/PPSA91290/ -> dist/PPSA91290.zip
# The zip has the PPSA91290 folder at its top, ready to extract into /data/homebrew/.
# Everything runs in Docker (image from docker/Dockerfile). The whole WheelSupport folder is mounted at /w
# (no spaces, which zlib's build needs), because the app compiles WheelPad's own preset code from ../payload. Build the payload
# first with ../build.sh release.
#   ./package.sh            the app and its zip
#   ./package.sh test       the host unit tests (GoogleTest, against a simulated WheelPad)
#   ./package.sh snapshots  pictures of every screen in build/snapshots (Mesa, no console)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/.." && pwd)
title_id=$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1]))["titleId"])' "$here/sce_sys/param.json")

bash "$here/docker/x86-builtins.sh"
docker build -q -t wheelpad-app-build "$here/docker" >/dev/null
run() {
    docker run --rm -v "$repo:/w" -w /w/app -e HOME=/w/app/.home \
        -e CCACHE_DIR=/w/app/.home/ccache wheelpad-app-build bash -lc "$*"
}

case ${1:-app} in
test) run make test-unit; exit ;;
snapshots) run make host-snapshots; exit ;;
app) ;;
*) echo "usage: $0 [app|test|snapshots]" >&2; exit 2 ;;
esac

elf="$repo/payload/wheelpad.elf"
[[ -f $elf ]] || { echo "build the payload first: ../build.sh release" >&2; exit 2; }
mkdir -p "$here/assets"
cp "$elf" "$here/assets/wheelpad.elf"

run make app

cmp "$here/assets/wheelpad.elf" "$here/dist/$title_id/assets/wheelpad.elf"
(cd "$here/dist" && shasum -a 256 "$title_id.zip")
