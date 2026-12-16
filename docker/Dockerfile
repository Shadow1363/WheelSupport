# Build environment for PS5 payloads: Debian + LLVM 19 + ps5-payload-sdk v0.50
# (the SDK version VIVR builds its 13.60 payloads with).
FROM debian:trixie-slim

RUN apt-get update && apt-get install -y --no-install-recommends \
        clang-19 lld-19 llvm-19 make bash curl unzip ca-certificates netcat-openbsd \
    && rm -rf /var/lib/apt/lists/*

ARG SDK_VERSION=v0.50
RUN curl -fsSL -o /tmp/sdk.zip \
        https://github.com/ps5-payload-dev/sdk/releases/download/${SDK_VERSION}/ps5-payload-sdk.zip \
    && unzip -q /tmp/sdk.zip -d /opt \
    && rm /tmp/sdk.zip

ENV PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
ENV LLVM_CONFIG=/usr/bin/llvm-config-19
WORKDIR /src
