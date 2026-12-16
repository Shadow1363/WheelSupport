<p align="center"><img src="docs/logo.png" width="200" alt="WheelSupport logo: a racing wheel with PlayStation buttons"></p>

# WheelSupport: G29 on a jailbroken PS5 (13.60)

## WheelPad: the G29 as a DualSense

`wheelpad.elf` reads the wheel over USB and feeds a **virtual DualSense**, so the home screen and games see a normal controller. It doesn't touch games, system processes or `libScePad`. It only reads which game is running, to pick a preset. Since 3.0 it also answers the WheelPad app on `127.0.0.1:47329`: loopback only, so nothing on your network can reach it (`payload/wheelpad_ctl.h` has the protocol).

**As an app (PPSA91290):** extract `PPSA91290.zip` from the [releases](https://github.com/Shadow1363/WheelSupport/releases) into `/data/homebrew/` with ShadowMountPlus running, open **WheelPad** from the home screen and press X on **Start WheelPad**. The app then sets WheelPad up without FTP: pick the preset in use, give games their presets, make and edit presets with sliders and a live steering graph (changes apply at once, even mid-race), and test the wheel live. See [app/README.md](app/README.md).

**As a payload:**

1. Set the G29 to **PS4**, connect power and USB, and let it finish its calibration spin.
2. Send the payload:
   ```bash
   nc -q0 <ps5-ip> 9021 < payload/wheelpad.elf
   ```
3. Wait for the "G29 connected" toast, press Cross on the wheel, and pick your user if the console asks.
4. Start a game. A toast names the preset it picked, for example "gta6 preset for PPSA38500".
5. **If a game ignores the wheel, turn off the real DualSense**: the game may be following that one.
6. To stop it, create `/data/wheelprobe/stop` over FTP. That removes the virtual controller and hands the wheel back. Sending the payload again replaces the running copy. It doesn't survive a restart.

### Presets

The first run writes them to `/data/wheelprobe/presets/`. Edit them in the app, or over FTP; a saved file applies a second after the upload finishes, even mid-game. A file with a line WheelPad doesn't understand is not applied (a toast quotes the line) and the preset keeps its previous version.

| Preset | Picked for | Steering | Pedals | Paddles |
| --- | --- | --- | --- | --- |
| `default` | Any other game | 360 degrees lock to lock | Gas R2, brake L2 (analog) | L1 / R1 |
| `mariokart` | Prospero Eden (PPSA99016), so every Switch game in it | 40 degrees: full lock at 20 degrees each way, so a hand can stay on the drift paddle. steer_speed 25 | Gas = Circle (Switch A), brake = Cross (Switch B), pressed at 15 % | L1 item / R1 drift |
| `gta6` | GTA 6 (PPSA38500) | 240 degrees, min_stick 12 | Gas R2, brake L2, full brake at 85 % | **Guns**: L1 aim / R1 shoot from a car |

Every other control is the same as in `default`: the button with the same label. The red dial press is the touchpad, turning it is D-pad left/right, Minus/Plus are the right stick left/right, and the clutch does nothing. Other presets start from `default.conf`, so a change there applies to all of them.

- **Updating:** a preset file you never edited is replaced by the new version when WheelPad starts. One you edited stays as it is: change its values yourself, or delete it to get the new version.
- **Mario Kart:** the pedals are buttons because Mario Kart's accelerate and brake are. Eden is assumed to put Switch A on Circle and B on Cross. If the gas pedal brakes, swap the `gas` and `brake` lines in `mariokart.conf`.
- **GTA 6:** on foot GTA aims with L2 and shoots with R2: the brake and gas pedals, or the wheel's own L2 and R2 buttons.
- **New preset:** copy a file, rename it, and set `title =` to the game's ID (the toast shows it). Any wheel control can send any button, a stick direction, or several at once (`left_paddle = l1+r1`). The list of names is in `default.conf`.
- **Force a preset:** `preset = gta6` in `/data/wheelprobe/wheelpad.conf` (`auto` picks by game).

### Tuning, one value at a time

| Problem | Change |
| --- | --- |
| Small turns do nothing | Raise `min_stick` by 3 |
| Steering jumps near centre | Lower `min_stick` by 3 |
| Steering too slow / too twitchy | Lower / raise `steer_range` by 30 |
| More precision near centre, sharper at the edges | Raise `steer_curve` above 100; below 100 does the opposite |
| A fast turn of the wheel should turn harder | Raise `steer_speed` (0-100): extra stick while the wheel is moving, gone when it stops. Mario Kart uses 25 |
| Car wanders with the wheel centred | Raise `steer_dead` by 1 |
| Need to floor the pedal for full power | Lower `gas_full` / `brake_full` |

### Lag

WheelPad wakes the moment the wheel sends a report and updates the virtual DualSense at a steady rate (`send_hz = 125` in `wheelpad.conf`, 30 to 250), always with the newest wheel state. A quick tap is never dropped between two updates. Every 10 seconds the log `/data/wheelprobe/wheelpad.txt` gets a `timing:` line: wheel reports a second, pad updates a second, the average and worst wheel-to-pad delay, and how often an update was late. **If it still lags, drive for 30 seconds, stop WheelPad and send me that log.** It shows whether the delay is in WheelPad or in the game. Also try `send_hz = 60` and `send_hz = 250` and say which felt better.

There is no force feedback.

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
cc -Ipayload tests/test_wheelpad_map.c payload/wheelpad_map.c -lm -o /tmp/w && /tmp/w tests/raw.txt
cc -Ipayload tests/test_wheelpad_ctl.c payload/wheelpad_ctl.c payload/wheelpad_map.c -lm -o /tmp/c && /tmp/c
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
