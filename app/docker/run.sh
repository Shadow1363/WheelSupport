#!/usr/bin/env bash
# Runs a command in the build container with the whole WheelSupport folder mounted
# (the app compiles WheelPad's preset code from ../payload): docker/run.sh make test-unit
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
repo=$(cd -- "$root/.." && pwd)
bash "$root/docker/x86-builtins.sh"
docker build -q -t wheelpad-app-build "$root/docker" >/dev/null
exec docker run --rm -v "$repo:/w" -w /w/app -e HOME=/w/app/.home \
    -e CCACHE_DIR=/w/app/.home/ccache wheelpad-app-build bash -lc "$*"
