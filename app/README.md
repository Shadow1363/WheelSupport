# WheelPad app (PPSA91290)

A PS5 home-screen app that sets up WheelPad. WheelPad itself (`wheelpad.elf`) does the driving:
it runs on its own, with or without this app, and keeps running when the app closes. The app
talks to it on `127.0.0.1:47329` (loopback only; nothing listens on the network).

| Screen | What it does |
| --- | --- |
| **Status** | Whether WheelPad runs, the wheel, the game, the preset in use. Start, update or stop WheelPad. |
| **Test** | The wheel live: steering angle and speed, the three pedals, every button, and what the game's DualSense gets. |
| **Presets** | Pick the preset in use (auto by game, or one always). New, edit, duplicate, rename, delete. |
| **Games** | Which preset each game gets: the running game in one press, or any game by its title ID. |

L1 / R1 change screens. The wheel works as a controller in the app too, since WheelPad turns it
into a DualSense.

The preset editor has sliders for steering (full lock, dead zone, first bit of stick, curve, quick
turns) and the pedals, a DualSense target for every wheel control, and a graph of what the
steering does with the wheel's position on it. Changes are saved a moment after you make them
and WheelPad applies them at once, so you can tune a preset mid-race; **Undo changes** puts the
file back as it was when you opened it. Saving rewrites the preset file, so comments in it are
not kept.

## Install

1. Start ShadowMountPlus.
2. Extract `PPSA91290.zip` into `/data/homebrew/`, so you have `/data/homebrew/PPSA91290/eboot.bin`.
3. Open **WheelPad** from the home screen, and press X on **Start WheelPad**.

Starting needs an ELF loader on port 9021 (etaHEN, or any loader that runs an ELF sent to that
port). A WheelPad started from the app, by hand or by an autoloader stops any WheelPad that
already runs and takes over, so **Start** also updates an older one (WheelPad 2.x has no control
service, so the app sees it as not running until you start 3.0).

## Build

```bash
../build.sh release      # builds ../payload/wheelpad.elf
./package.sh             # builds dist/PPSA91290/ and dist/PPSA91290.zip in Docker
./package.sh test        # host unit tests, against a simulated WheelPad
./package.sh snapshots   # a picture of every screen in build/snapshots, no console needed
```

Everything runs in Docker (`docker/Dockerfile`, Ubuntu with LLVM 18 and Mesa). The first build
downloads the public PS5 payload SDK, zlib, ps5-opengl 1.0.2 and GoogleTest, and checks their
SHA-256. The app compiles WheelPad's own preset code from `../payload` (`src/wheelpad/shared_*.c`),
so the app and WheelPad read and check presets the same way, and the snapshots and tests run
WheelPad's real control service on an in-memory folder (`src/wheelpad/demo.cpp`).

The app is built on [Signal Companion](https://github.com/Marice/ps5-signal-companion)
v00.006.000 and the ps5-homebrew-ui kit it carries (GPL-3.0-or-later): `src/app`, `src/gfx`,
`src/ui`, `src/core`, `src/platform`, `tooling/`, `tools/`, `host/` and the fonts and sounds come
from it; see `NOTICE.md` and `THIRD_PARTY_NOTICES.md`. `src/concepts/` and `src/wheelpad/` are
WheelPad's.
