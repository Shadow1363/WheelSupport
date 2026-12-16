#!/usr/bin/env bash
# Leaves Clang 18's x86-64 builtins (libclang_rt.builtins-x86_64.a) in docker/ for the image:
# from Ubuntu 26.04's libclang-rt-18-dev for x86-64, the version the image's Clang has. On an
# ARM host (Apple Silicon) this runs an x86-64 container under emulation; it takes a minute once.
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
out="$here/libclang_rt.builtins-x86_64.a"
[[ -s $out ]] && exit 0
docker run --rm --platform linux/amd64 ubuntu:26.04 bash -c \
    'apt-get update -qq >/dev/null && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends libclang-rt-18-dev >/dev/null && cat /usr/lib/llvm-18/lib/clang/18/lib/linux/libclang_rt.builtins-x86_64.a' \
    >"$out.part"
mv "$out.part" "$out"
