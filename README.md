# RD5340 Emulator

An emulator for the LG RD5340, a CDMA feature phone built on the Qualcomm MSM6025. It runs the phone's original firmware one instruction at a time, so the boot screens, menus and built-in game come from the firmware itself. A simulation layer takes the place of the radio, the battery and the sound chip: you can call the phone, text it, drain its battery and hear its ringtones.

**No firmware is included.** You need your own `RD534F11.bin`, a 4 MB flash image from an RD5340.

## Quick start

### Windows
1. Put `RD534F11.bin` in the same folder as `RD5340.exe`.
2. Run `RD5340.exe`. Booting takes about 6 seconds.
3. Contacts and settings are saved to `rd5340_flash.bin` in that folder. Delete that file to go back to a factory-fresh phone.

### Browser
Open `RD5340.html` and choose your `RD534F11.bin`. The file stays on your computer. Use **Download phone memory** to keep your data, then open that file next time.

### Controls

| Phone | Keyboard |
|---|---|
| Left / right soft key | Enter or F1 / F2 |
| Navigation | Arrow keys |
| Send / End | F3 / Esc |
| C (clear) | Backspace |
| OK/R World | F6 |
| Digits, `*`, `#` | Same keys |

Hold End to power the phone off. Click the phone after typing in the side panel to give it the keyboard again.

### Simulation panel

| Control | What it does |
|---|---|
| Battery level, charger | The firmware draws the bars, warns when low, animates the charging icon and switches itself off when empty |
| Battery use | Off, real time (about 200 h on standby, 3 h of talk), or 60 and 600 times faster |
| In service area, signal | Signal bars, or no service. Losing service drops the call |
| Call the phone | Incoming call from the number you type. Answer with Send |
| When dialling | What happens when the phone calls out: answered, not answered or busy |
| Send message to the phone | Text message of up to 160 characters |
| Messages sent by the phone | Text messages written on the phone |

Missed, received and dialled calls appear in the phone's own call history. There is no voice: calls connect but are silent.

### Sound and lights

- **Key beeps and call tones** are generated at the frequencies and lengths the firmware asks for. Level differences are reduced, so quiet in-call tones stay audible.
- **Ringtones** are the MIDI files inside the firmware. On Windows they play on the system's MIDI synthesizer (normally Microsoft GS Wavetable Synth). In the browser they play on a small built-in synthesizer, or on the computer's one where the browser supports Web MIDI. Neither sounds exactly like the phone's own chip.
- **Rhythmic lighting:** the keys flash to the notes of the ringtone. The firmware has this feature (Settings) and waits for a beat signal from the audio DSP. The emulator sends that signal on the notes of the tune, at most ten times a second. The original chip's exact choice of beats is unknown.

## Status

| Area | State |
|---|---|
| ARM7TDMI CPU, RAM, interrupts, system tick | Working |
| NOR flash, including the phone's own file system (EFS) | Working, data survives a restart |
| 128×128 LCD, keypad, power key | Working |
| SBI bus and PMIC interrupts | Working |
| Key beeps, call tones, MIDI ringtones | Working through the simulation layer |
| Sampled sounds and voice prompts (QCELP) | Missing. The QDSP4000 is not emulated |
| Keypad light, LCD backlight, vibration | Working |
| Calls, text messages, signal, clock | Simulated. The CDMA modem itself is not emulated |
| Battery and charger | Simulated. The voltage readings are chosen from the firmware's thresholds |
| USB, serial, R-UIM, data connections | Missing |
| BREW applications | Untested |

The simulation layer works only with the `RD534F11` build, because it relies on addresses in that code. It checks the image first; any other image runs without it.

Two values are assumptions:
- **CPU clock:** 27 MHz (`CPU_HZ` in `src/msm6025.h`). It sets the overall speed.
- **Chip revision:** register `0x0300075C` returns `0x50F1`, inferred from the firmware's own checks.

## Building

```sh
pip install ziglang
sh build.sh
```

This needs a Unix-like shell with `python3`, `make` and a C compiler. It produces:
- `RD5340.exe`: Windows x64
- `RD5340.html`: single-file WebAssembly version
- `rd5340`: command-line version for debugging

Command-line example, which holds the power key during boot and saves the screen as an image:

```sh
./rd5340 --run 120000000 --power 0 40000000 --ppm screen.ppm RD534F11.bin
```

Add `--sim` to turn the simulation layer on, or `--trace` to list every hardware register the firmware touches. This is the main tool for working out missing hardware.

## Tests

```sh
pip install unicorn capstone mido
make tests

# Compare the CPU with Unicorn, one random instruction at a time
python3 tests/fuzz_cpu.py ./cpulib.so 100000 1

# Compare the MIDI reader with mido on every tune in the firmware
python3 tests/check_midi.py ./libmidi.so RD534F11.bin

# Press random keys while calls, messages, signal and battery change: firmware, seed, number of keys
./monkey RD534F11.bin 1 400

# Scripted run: take a call, answer, hang up, save the screen. Steps are listed in the source file
./scenario RD534F11.bin ring:5551234 60 key:50 60 shot:call.ppm hangup: 100
```

## Source layout

| File | Contents |
|---|---|
| `src/arm7.c` | ARM7TDMI interpreter (ARM and Thumb) |
| `src/msm6025.c` | Memory map, interrupts, GPIO, SBI, PMIC, flash, LCD, keypad |
| `src/hle.c` | Simulation layer: modem, calls, messages, battery, tones, lights |
| `src/midi.c` | MIDI file reader |
| `src/win32.c`, `src/win_audio.c` | Windows front end and sound |
| `src/wasm.c`, `web/page.html` | Browser front end |
| `src/main.c` | Command-line front end |

## Memory map

Worked out by analysing and running the firmware.

| Address | Function |
|---|---|
| `0x00000000` | NOR flash, S71PL064, 8 MB |
| `0x00400000–0x006FFFFF` | EFS, 48 blocks of 64 KB |
| `0x03000600` | Clock control |
| `0x030006D0` | Watchdog |
| `0x0300075C` | Chip revision |
| `0x03000A00–0x03000A14` | SBI. PMIC at `0x38`, other chips at `0x17`, `0x18`, `0x22` |
| `0x03000A80 / A84` | Interrupt status and clear |
| `0x03000A94 / A98` | Interrupt masks |
| `0x03000B0C–0x03000B44` | UART1 |
| `0x08000000`, `0x08200000`, `0x08800000` | DSP memories |
| `0x09000008` bit 2 and `0x030006E8` bit 4 | Keypad light |
| `0x09000008` bit 3 | PS_HOLD (keeps the phone powered) |
| `0x09000008` bit 13 | LCD backlight |
| `0x09000060` bit 4 | Charger detection, active low |
| `0x09000070` bits 0–3 | Keypad rows |
| `0x14000000` | RAM, 4 MB |
| `0x1C000000 / 0x1C000002` | LCD command / data, RGB565 |
| `0x0024BAA8` (in flash) | Key code table, 4 rows × 6 columns |

## License

Copyright (C) 2026 EduardoVibe

This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later version. It comes with no warranty. See [LICENSE](LICENSE) for the full text.

The license covers the emulator only. It gives no rights over the phone's firmware.

## Disclaimer

This is an unofficial project, not affiliated with or endorsed by LG, Qualcomm or Reliance. Product names and trademarks belong to their owners.
