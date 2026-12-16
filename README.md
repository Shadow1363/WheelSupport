# WheelSupport: G29 on a jailbroken PS5 (13.60)

## WheelPad: the G29 as a DualSense

`wheelpad.elf` reads the wheel over USB and feeds a **virtual DualSense**, so the home screen and games see a normal controller. It doesn't touch games, system processes or `libScePad`. **Not tried on a console yet**: the mapping is tested on the Mac, and the virtual controller interface (`/dev/hid`) is the one AnyController reports working on 13.60.

1. Set the G29 to **PS4**, connect power and USB, and let it finish its calibration spin. Stay on the home screen.
2. Send the payload:
   ```bash
   nc -q0 <ps5-ip> 9021 < payload/wheelpad.elf
   ```
3. Wait for the "G29 connected" toast, press Cross on the wheel, and pick your user if the console asks.
4. Try the menus first, then a game. **If a game ignores the wheel, turn off the real DualSense**: the game may be following that one.
5. To stop it, create `/data/wheelprobe/stop` over FTP. That removes the virtual controller and hands the wheel back. Sending the payload again replaces the running copy. It doesn't survive a restart, and probably not rest mode.

| Wheel | DualSense |
| --- | --- |
| Steering | Left stick, left/right |
| Gas / brake | R2 / L2 (analog) |
| Paddles | L1 / R1 |
| L2 / R2 buttons | L2 / R2 fully pressed |
| Face buttons, D-pad, L3, R3, Options, PS | The same |
| Share | Create (this button bit is unconfirmed) |
| Red dial press | Touchpad click |
| Red dial turn | D-pad left / right, one press per click |
| Minus / Plus | Right stick left / right (look around) |
| Clutch | Not used |

**Settings** are in `/data/wheelprobe/wheelpad.conf`, created on the first run. Changes apply within a second, even mid-game:

| Setting | Default | Change it when |
| --- | --- | --- |
| `steer_range` | 360 | Steering is too slow (lower it) or too twitchy (raise it). Degrees, lock to lock. |
| `steer_dead` | 2 | The car drifts with the wheel centred. Degrees each side. |
| `min_stick` | 0 | The game ignores small turns. Try 10 to 25. Percent. |
| `gas_full`, `brake_full` | 100 | You don't want to floor the pedal for full power. Percent of travel. |

There is no force feedback. If something goes wrong, the log is `/data/wheelprobe/wheelpad.txt`.

## Wheel probes

These found out exactly what the wheel sends on the console ([the plan](G29-ALL-GAMES-PLAN.md), step 1).

| Payload | How it reads the wheel | Risk |
| --- | --- | --- |
| `wheelprobe-usb.elf` (**run this first**) | Raw HID reports straight off the wheel's USB interrupt endpoint, through FreeBSD usbfs. This is the same USB route VIVR uses on 13.60. On-screen prompts walk you through every control and it builds a byte/bit map. | Low. It never touches Sony's controller library. |
| `wheelprobe-pad.elf` (experimental) | The way a game reads it: `libScePad` special port (type 2), device class 6, `scePadDeviceClassParseData`. | VIVR saw `libScePad` hang or kill a standalone payload on 13.60. Every step is logged before it runs, so a freeze shows where it stopped. If it hangs, reboot. |

## Build

You need Docker (Colima works). The build uses ps5-payload-sdk v0.50 with LLVM 19.

```bash
./build.sh
```

This writes the payloads to `payload/*.elf`.

## Run (wheel test)

1. Set the G29's switch to **PS4**. Connect power and USB, and let it finish its calibration spin.
2. Jailbreak, load kstuff, and make sure the ELF loader is listening on port 9021. Then send the probe:
   ```bash
   nc -q0 <ps5-ip> 9021 < payload/wheelprobe-usb.elf
   ```
3. Turn the wheel a little when the toast asks you to.
4. **Checklist:** press every button, turn the wheel to both ends, and floor each pedal, in any order. Each control gets an "OK …" toast the first time it's seen. A control the layout doesn't know gets a "NEW: unknown control" toast. The test ends when all 27 are seen, after 5 minutes, or when you create `/data/wheelprobe/stop`.
5. Fetch `/data/wheelprobe/` over FTP:
   - `summary.txt`: OK or MISSING for each control
   - `usb.txt`: the log
   - `raw.txt`: every report, decoded

**Exclusive access:** while the test runs, the probe detaches the console's driver from the wheel. Your presses reach only the probe, and the home screen ignores them. At the end it re-enumerates the wheel so the console takes it back. **If the wheel doesn't work in the menus afterwards, unplug it and plug it back in.** To test without detaching, create `/data/wheelprobe/shared` before you start.

**Live view:** `nc <ps5-ip> 3232` shows the decoded state as you press things.

The G29's report layout is documented in [payload/g29_layout.h](payload/g29_layout.h).

`wheelprobe-pad.elf` (experimental, `libScePad`) logs to `pad.txt` for 90 s.

## padscan (milestone A): what does a game use to read controllers?

`padscan.elf` is **read-only**: it never writes to the game. It finds the running game and reports which `libScePad` functions it imports (`scePadRead`, `scePadReadState` and so on), where each import slot is, and whether the slot is already bound. That tells `wheelbridge` what to hook.

1. Start a game and get into **actual gameplay**, driving if possible, so the game has already read the controller.
2. Send padscan:
   ```bash
   nc -q0 <ps5-ip> 9021 < payload/padscan.elf
   ```
   If no game is running, it waits 2 minutes for one, then gives you 20 s to get into gameplay.
3. A toast lists the read functions it found. The full report is at `/data/wheelprobe/padscan-<TITLE>.txt` and the log at `padscan.txt`.
4. Repeat in 3 or 4 different games (ideally a racing game with no wheel support, an open-world game, and a game with native wheel support such as GT7), then copy the `padscan-*.txt` files into `tests/`.

It uses two methods. The first reads the game's import tables, using the loader layout PoorDS4 relies on; every pointer is sanity-checked, and the walk stops if the layout looks different on 13.60. The second scans the game's memory for pointers to `libScePad`'s functions. Create `/data/wheelprobe/nortld` to run only the memory scan.

## Tests

Replays a real console capture through the decoder:

```bash
cc -Ipayload tests/test_g29_layout.c payload/g29_layout.c -o /tmp/t && /tmp/t tests/raw.txt
cc -Ipayload tests/test_padscan_logic.c payload/padscan_logic.c -o /tmp/p && /tmp/p
cc -Ipayload tests/test_wheelpad_map.c payload/wheelpad_map.c payload/wheel_map.c -o /tmp/w && /tmp/w tests/raw.txt
```

### HookProbe standalone USB test

Build with `./build.sh hookprobe.elf`. With the powered G29 in PS4 mode and
the console at the home screen, load `payload/hookprobe.elf` once. This uses
the USB checklist's exclusive access and release path. Steer in both directions,
then press and release each pedal separately during the 30-second test.
Create `/data/wheelprobe/stop` to finish early. Replug if USB handback fails.

Fetch `/data/wheelprobe/hookprobe.txt` and `/data/wheelprobe/hookprobe-usb.txt`.
The first file logs elapsed milliseconds and simulated LX, L2 and R2 on a
neutral pad. LX is 128 at centre with a 512-count dead zone and nominal
360-degree lock-to-lock range. Brake and gas run from 0 to 255. The usb
row counts read attempts including timeouts, received reports and errors.
The handle is a USB file descriptor. No game or DualSense reads are observed.
The G29 sends changes only, so hold times may have gaps.

```bash
cc -Ipayload tests/test_wheel_map.c payload/wheel_map.c -o /tmp/wmap && /tmp/wmap
```

### HookProbe host tests

Use one `hookprobe` per polling thread. Call `hp_start`, record each read result
with `hp_record`, then call `hp_stop` and `hp_report(stdout, &probe)` on that thread.
Use monotonic milliseconds for both timestamps. The caller flushes or closes
the stream. Reporting does no I/O during polling.

Each row counts calls, samples and errors for one API and handle. A successful
state read counts as one sample. Queue reads contribute their returned sample
count. After 32 distinct pairs, calls for additional pairs count toward
`dropped_calls`. Rates are unavailable when elapsed time is nonpositive.
These tests use simulated reads and require no console.

```bash
cc -Ipayload tests/test_hookprobe.c -o /tmp/hp && /tmp/hp
cc -Ipayload tests/test_hookprobe_report.c payload/hookprobe_report.c -o /tmp/hpr && /tmp/hpr
```

## License and credits

GPL-3.0-or-later. Wheel offsets and the usbfs approach come from [VIVR](https://github.com/thenayr/vivr) (GPL-3.0). The `/dev/hid` virtual controller interface was found by [FGG-XSense](https://github.com/FGGstore/FGG-XSense) and is used as documented by [AnyController](https://github.com/BallerIsLeet/AnyController) (GPL-3.0). The notification layout comes from [PoorDS4](https://github.com/ItsBlurf/PoorDS4). Built with [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk).
