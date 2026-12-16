# Toolchain for the WheelPad app (the ps5-native-app-boilerplate build): Clang/lld 18 on Ubuntu.
FROM ubuntu:24.04
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    bash make python3 python3-venv ca-certificates curl wget unzip tar git pkg-config xz-utils \
    clang-18 lld-18 llvm-18 clang-format-18 clang-tidy-18 zip && rm -rf /var/lib/apt/lists/* && \
    for t in clang clang++ ld.lld llvm-ar llvm-ranlib llvm-objcopy llvm-readelf llvm-nm clang-format clang-tidy; do \
      [ -e /usr/bin/$t-18 ] && ln -sf /usr/bin/$t-18 /usr/local/bin/$t; done; true
