# WheelPad app (PPSA91290)

A PS5 home-screen app for WheelPad. Opening it sends the bundled `wheelpad.elf` to the
console's ELF loader on `127.0.0.1:9021` and shows whether that worked. WheelPad then runs
as its own process: close the app and it keeps running. Opening the app again restarts it.

## Install

1. Start ShadowMountPlus.
2. Extract `PPSA91290.zip` into `/data/homebrew/`, so you have `/data/homebrew/PPSA91290/eboot.bin`.
3. Open **WheelPad** from the home screen.

It needs an ELF loader on port 9021 (etaHEN, or any loader that runs an ELF sent to that port).

## Build

```bash
../build.sh release   # builds ../payload/wheelpad.elf
./package.sh          # builds dist/PPSA91290/ and dist/PPSA91290.zip in Docker
```

The build is [ps5-native-app-boilerplate](https://github.com/drakmor/ps5-native-app-boilerplate)
at commit `470695e0c557f99ff2df0e36e4df713c5e636526` (GPL-3.0-or-later): `tooling/`, `tools/`,
`runtime/`, `Makefile` and `src/demo_renderer.*` come from it; see `NOTICE.md`. The first build
downloads the public PS5 payload SDK and zlib and checks their SHA-256. `src/main.cpp` and
`src/launcher.c` are WheelPad's.
