# G29 for every PS5 game: research notes and build plan

Working name: **PoorWheel**. It's a background payload that makes a Logitech G29 behave like a DualSense in games that don't support wheels.

## 1. How PS5 ELF payloads work

| Piece | What it is |
| --- | --- |
| Jailbreak + kernel patches | A userland/kernel exploit chain for your firmware, plus **kstuff** (or kstuff-lite). These give payloads kernel read/write, ptrace and debug syscalls. |
| ELF loader | Listens on TCP **9021**. You send it an `.elf` (`nc <ps5-ip> 9021 < x.elf`, or a sender app) and it runs the ELF as a process with elevated credentials. |
| [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) | Clang/LLD toolchain that targets `x86_64-sie-ps5`, with a FreeBSD-style libc, `prospero.mk`, and headers like `<ps5/kernel.h>`, `<ps5/mdbg.h>`, `<ps5/nid.h>`, `<ps5/klog.h>`. You link Sony libs by name (`-lSceUserService`, `-lkernel_web`, `-lSceLibcInternal`). Sony functions are resolved through **NIDs** (hashed symbol names). |
| Hello world | `#include <stdio.h>` → `int main(){ printf("hi\n"); }` → `make` using `include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk` → send to port 9021 → read output with klog (`nc <ps5-ip> 3232` on most loaders). |

**Build environment:** Linux or WSL is easiest. On this Mac, use a Linux Docker container or VM, because the SDK's scripts expect a Linux host. PoorDS4 pins SDK **v0.43** and LLVM **23.x**.

## 2. How PoorDS4 does it (the template)

PoorDS4 builds on Ghostcontrol. The source is about 12.9k lines of C, mostly `wireless_ds4.c` and `game_pad_bridge_main.c`.

1. **Supervisor loop** (`game_pad_bridge_main.c`) runs in the background. It watches for the foreground game process (`sceKernelGetAppInfo`, `kernel_get_proc`) and re-attaches whenever the app changes.
2. **Source reader:** the payload opens the real controller through `libScePad` in its own context, reads packets, and publishes per-controller snapshots.
3. **Injection into the game** (`wireless_ds4.c`):
   - Use `ptrace` to attach to the game.
   - Find the game's `libScePad` with `kernel_dynlib_handle` and `kernel_dynlib_mapbase_addr`.
   - Check the library's ABI and the firmware layout (profiles for 6.02, 8.60, 10.01, 11.60 and 12.40).
   - Copy self-contained stub code into the game. The stubs live in the `.text.ds4reader` and `.text.ds4gamebridge` sections, and the copy uses `pt_call`, `pt_io_write` and `kernel_set_vmem_protection`.
   - **Redirect the game's import slots** (PLT/GOT) for `scePadRead`, `scePadReadState`, `scePadReadExt`, `scePadReadStateExt`, `scePadGetDataInternal` and `scePadGetControllerInformation` to those stubs. Sony's library code itself is never patched.
4. When a stub sees a handle that belongs to the bridged controller, it returns a `ScePadData` filled from the shared snapshot (`pad_types.h`). Any other handle falls through to Sony's original function.
5. Separate `-status.elf` and `-stop.elf` payloads handle diagnostics and clean shutdown.

**Takeaway:** a game only ever sees `ScePadData` (buttons bitmask, 2 sticks as u8, L2/R2 as u8, motion, touch). If you can produce that struct from the wheel's data and hand it back from the hooked read calls, the game can't tell the difference.

## 3. Does "G29 in all games" already exist?

**Not as a general payload, as far as I could find.** The closest thing is:

- **[VIVR](https://github.com/thenayr/vivr)** is a GTA V PS VR2 mod for firmware 13.60 that includes **G29 support only inside GTA V**. Its notes (`TODO.md`, `native/m3b3/wheel.inc`, `hotas.inc`, `native/auto/wheel_usb.inc`) contain wheel facts measured on a real console, which saves you most of the reverse engineering:
  - Set the G29 switch to **PS4 mode** (USB `046d:c260`). It shows up on libScePad's **special port**: `scePadOpen(user, type=2, index=0, NULL)`, falling back to `scePadGetHandle(user, 2, 0)`.
  - `scePadGetControllerInformation` reports **device class 6** (steering wheel).
  - Read it with `scePadReadState(h, buf)`, then `scePadDeviceClassParseData(h, buf, out)` when `buf[0x4c]` (connected) is set:
    - `out+0x08` float = angle in degrees (left is negative; `(raw−32768)/32768 × 450`)
    - `out+0x0c` u16 raw position
    - `out+0x0e` / `+0x10` / `+0x12` / `+0x14` u16 accelerator / brake / clutch / handbrake (0 at rest, 65535 full; they read 65535 until the first valid report, so calibrate on connect)
    - `out+0x16` gear
  - `scePadDeviceClassGetExtendedInformation` (0x14 bytes): `+0x0a` u16 is the full rotation (900).
  - Wheel buttons arrive already in DualSense bit positions in `buttons`: Cross 0x4000, Circle 0x2000, Square 0x8000, Triangle 0x1000, L1 0x400, R1 0x800, L2 0x100, R2 0x200, L3 0x2, R3 0x4, D-pad 0x10–0x80. Mask out bit 31, which libScePad sets on reports after the PS button. The red dial and +/− are in byte `0x77` of the pad data.
  - **Force feedback:** a game process gets `0x80920101` from `scePadOutputReport` on the wheel. VIVR works around this by writing to the wheel directly over FreeBSD usbfs (`/dev/ugen*`, interrupt OUT endpoint, byte 0 = `0x30` + Logitech's classic 7-byte command, padded to 32 bytes).
- **Other bridges** are [Ghostcontrol](https://github.com/StonedModder/Ghostcontrol-PS5-USB-Controller-Patcher) (Switch Pro/Xbox/DS3 over USB), [Ghostpad](https://github.com/seregonwar/Ghostpad) (a virtual DualSense fed over TCP) and AnyPad (Bluetooth pads). None of them map a wheel.

## 4. Design: PoorWheel = PoorDS4's injection + VIVR's wheel reader + a mapping layer

```
G29 (USB, PS4 mode) → libScePad special port (type 2, class 6)
   → reader thread in payload: scePadReadState + DeviceClassParseData
   → mapper: angle→LX, accel→R2, brake→L2, buttons passthrough, config curve
   → shared snapshot
   → stubs injected into game's scePadRead*/ReadState* imports
   → game sees a normal DualSense (user's index 0 handle) with wheel input merged in
```

Decisions:

- **Merge, don't replace.** Do what VIVR does: overlay the wheel onto the user's existing DualSense handle. Every PS5 game already accepts that handle, so you don't need to fake a controller connection or device class. The DualSense stays usable for menus, and when its left stick moves past a threshold it takes priority over the wheel.
- **Skip games with native wheel support** (GT7, F1, WRC and so on). They open the type-2 port themselves. Detect `scePadOpen(…, 2, …)` in the game's imports, or keep a title-ID allowlist, and pass through untouched.
- **Mapping config** in a file such as `/data/poorwheel/config.ini`: steering range (default 360° lock-to-lock, which matches most games' stick sensitivity better than 900°), dead zone to get past the game's own stick dead zone, response curve, pedal curve, and whether the clutch goes to L1, the handbrake to Cross, and so on. Optionally add per-title profiles keyed by title ID.

## 5. Phased plan

| Phase | Goal | Done when |
| --- | --- | --- |
| 0. Toolchain | Get the SDK building in Docker/WSL. Build and send a hello-world ELF and see its klog output. Build PoorDS4 unmodified and run it. | PoorDS4 works on your console. |
| 1. Wheel probe | Write a standalone payload that opens `(user, 2, 0)`, logs the class, extended info, parsed angle, pedals and buttons to `/data/poorwheel/probe.txt`. | The logged numbers match VIVR's on your firmware. |
| 2. Mapper (host-testable) | Write a pure C function `wheel_to_pad(const wheel_snap*, ScePadData* inout, const cfg*)` and unit-test it on the Mac with plain clang, the way PoorDS4's `tests/` does. | Tests cover centre, full lock, dead zone, pedal calibration and stick override. |
| 3. Injection | Fork PoorDS4. Swap its DS4 source reader for the wheel reader, and change the stubs to merge into the DualSense handle's data instead of a DS4 handle. Keep PoorDS4's supervisor, app handoff, firmware profiles and stop/status payloads. | Wheel steers in one non-wheel game (pick a driving game that has **no** official wheel support, so the result is unambiguous). |
| 4. Native-wheel passthrough | Detect games that open the type-2 port and step aside. | GT7 behaves exactly as without the payload. |
| 5. Force feedback (optional) | Port VIVR's `wheel_usb.inc` usbfs writer: a fixed centring spring, then rumble translated from `scePadSetVibration` (hook it the way PoorDS4 hooks the read calls). | Adjustable spring; rumble buzz. |
| 6. Release polish | Config file, per-title profiles, notification on attach, firmware profile table. | Others can use it. |

## 5b. Status 2026-12-16 (13.60) and the updated design

**Proven on the console** with `wheelprobe-usb`:
- A payload can find the G29 on USB, **detach the console's HID driver**, read every input report exclusively, and hand the wheel back with a re-enumerate. No `libScePad` is involved.
- The full report layout is mapped and confirmed for all 27 controls (`payload/g29_layout.h`).

**Design change, later on 2026-12-16: virtual controller instead of game hooks.** `wheelpad` replaces `hookprobe` and `wheelbridge` (milestones B and C). It feeds the mapped wheel to a virtual DualSense through `/dev/hid`, so no game memory is touched and no per-game slots are needed. First console run: it worked but lagged and steered poorly. WheelPad 2 adds per-game presets (auto by title ID), button remapping, a steering curve, steady-rate updates with timing in the log, and takes the safer-reload and tuning ideas from a parallel Codex attempt. Open questions: whether games follow it while a real DualSense is on, and whether the Create bit is right. Rumble from games does not reach a virtual controller, so milestone E can only be effects we generate ourselves. The design below is kept for reference.

**Previous design.** The reader is now our own USB reader, not `libScePad`:

```
G29 --USB (exclusive)--> wheelbridge payload: reader thread, mapper, FFB writer
                              |  writes the mapped pad state into a page inside the game (kernel copyin)
                              v
game process: scePadRead/ReadState/ReadExt imports -> our stub -> original call,
              then merge the wheel into the user's DualSense data -> game
```

What this design gives us:
- It doesn't depend on libScePad's internal handle tables, which is the part of PoorDS4 that's tied to firmware. The stubs only post-process what the original call returned, for the foreground user's standard pad handle.
- Because we own the wheel, **force feedback is ours to drive** through the OUT endpoint 0x03 (VIVR's commands: centring spring, and game rumble turned into a wheel buzz). For rumble we'd hook `scePadSetVibration` the same way.
- Games with native wheel support (GT7, F1, …) need the wheel attached to the console. For those titles we don't detach, and we don't hook.

**Milestones**

| # | Payload | Done when |
| --- | --- | --- |
| A | `padscan`: read-only. It finds the foreground game and lists which `scePad*` functions it imports (from the game's dynamic symbol table, through mdbg/ptrace reads), plus the title ID. | We know which read functions to hook in 3 to 4 of your games. |
| B | `hookprobe`: hooks the game's read import with a passthrough stub that only counts calls and handles. | The game runs normally; the call counts and handles are logged; a stop payload restores the imports. |
| C | `wheelbridge` v0.1: reader, mapper and merge, so steering goes to the left stick X, gas to R2, brake to L2, and the buttons pass through. | You can drive in a game that has no wheel support. |
| D | Mapping config file, steering range and dead zone, native-wheel title list. | Comfortable to drive. |
| E | Force feedback: spring, then rumble from `scePadSetVibration`. | It feels like a wheel. |

### Milestone A results (padscan, 13.60, 2026-12-16)

| Title | What | Read imports | Slot (eboot base 0x400000) | Type |
| --- | --- | --- | --- | --- |
| PPSA38500 | GTA 6 | `scePadReadState` | `0xa7ea780` (matches VIVR's eboot+0xa3ea780) | JMP_SLOT (PLT) |
| PPSA99016 | Prospero Eden (Mario Kart 8 DX) | `scePadRead`, `scePadReadState` | `0x4856420`, `0x4856438` | GLOB_DAT |
| PPSA99303 | PS5SX3 (NASCAR 2011) | `scePadReadState` | `0x700d588` | GLOB_DAT |

- The rtld object walk (PoorDS4's layout, proc+0x3e8) **works on 13.60**, and the memory scan confirms it.
- None of these games import `scePadDeviceClass*` or open the special port, so none of them support wheels natively.
- There are two slot styles: PLT `JMP_SLOT` in a retail game, and `GLOB_DAT` in homebrew built with `-fno-plt`. Both are a single 8-byte pointer to swap. A GLOB_DAT slot can sit in RELRO (read-only after relocation), so hookprobe has to lift the page protection around the write.
- The "7 slots" for PPSA99303 were a scan artifact: stale buffer data on partial reads. That's fixed, and the scanner now reads page by page.
- **Hook set for wheelbridge:** `scePadReadState` and `scePadRead`, plus `ReadExt` and `ReadStateExt` for coverage. Hooking `scePadSetVibration` (imported by all three) later gives us rumble for force feedback.

## 6. Risks and open questions

- **Firmware:** PoorDS4 has layout profiles up to 12.40, and VIVR's wheel data was measured on 13.60. Your firmware decides which exploit, ELF loader and kstuff you use, and whether PoorDS4's table locator recognizes your libScePad. Check this first.
- **G29 PS5 switch position:** use PS4 mode. VIVR's measurements, and the usbfs FFB trick, are for PS4 mode only.
- **Licensing:** PoorDS4 is GPL-3.0-or-later. A fork has to stay GPL and keep the attribution in its NOTICE. Check VIVR's LICENSE before copying `wheel_usb.inc`.
- **Anti-cheat and online games:** injecting into online games risks a ban. Test offline.
- **Stick resolution:** the stick is u8, so 256 steps. That's coarse compared with the wheel's 16 bits, so expect some steering quantisation in non-wheel games. A response curve helps.

## Sources

- PoorDS4: https://github.com/ItsBlurf/PoorDS4 (docs/ARCHITECTURE.md, BUILD.md, FIRMWARE_SUPPORT.md, payload/)
- VIVR: https://github.com/thenayr/vivr (TODO.md "Driving wheel", native/m3b3/wheel.inc, hotas.inc, native/auto/wheel_usb.inc)
- ps5-payload-sdk: https://github.com/ps5-payload-dev/sdk
- Ghostcontrol: https://github.com/StonedModder/Ghostcontrol-PS5-USB-Controller-Patcher
- Ghostpad: https://github.com/seregonwar/Ghostpad
