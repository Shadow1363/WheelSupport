#!/usr/bin/env bash
# Builds the payloads in Docker (ps5-payload-sdk v0.50 + LLVM 19).
# Usage: ./build.sh [make targets...]   e.g. ./build.sh release
set -euo pipefail
cd "$(dirname "$0")"
docker image inspect ps5-payload-build >/dev/null 2>&1 || docker build -t ps5-payload-build docker
docker run --rm -v "$PWD:/src" -w /src/payload ps5-payload-build make "${@:-release}"
ls -l payload/*.elf
