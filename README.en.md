# Open705

[中文](README.md) · **[Installation guide](docs/install.md)** · [Support Open705](#support-open705)

Open705 is open-source replacement firmware for the Icom IC-705. It covers
every programmable part of the radio: the ARM application, the SHARC DSP
program and the FPGA design. It starts from the SD card and leaves the
radio's stock firmware untouched: without the card, or with POWER held at
switch-on, the radio starts the stock firmware as usual.

> Open705 is an independent project, not made, supported or endorsed by
> Icom. Use it at your own risk.

<p align="center">
  <img src="docs/images/screen-wfm.png" width="400" alt="WFM broadcast: RDS, meter and band scope">
  <img src="docs/images/screen-span.png" width="400" alt="SPAN: up to 0–32 MHz">
  <img src="docs/images/screen-mode.png" width="400" alt="Choosing the mode">
  <img src="docs/images/screen-menu.png" width="400" alt="The menu">
</p>

## Beyond the stock firmware

| Feature | |
|---|---|
| WFM RDS | The station name (PS) and radio text (RT); can be turned off at SET > Function ¹ |
| WFM stereo | Decoded whenever the stereo pilot is there: left and right apart in the headphones, stereo on the web page with a STEREO mark; without headphones the speaker plays both channels summed; the status bar shows headphones and stereo ¹ |
| 0–32 MHz band scope | All of HF on one screen, any width; stock's widest is ±500 kHz ¹ |
| Wider filters, real response | SSB up to 5.0 kHz for eSSB (stock: 3.6 kHz); the filter popup draws the filter's real response as you set width, twin PBT and shape |
| 200–400 MHz receive | A range stock does not open; receive only |
| More digital voice | DMR, YSF, P25, NXDN (4800/9600) and M17, receive and transmit; stock has D-STAR only |
| Built-in web page | The screen, receive audio, touch, keys and dials in a browser; nothing to install |
| Power | The status bar shows the battery's charge (a percentage or bars, as chosen), charging, and DC or USB power; SET > Battery the voltages, currents and the USB port's kind; a note when the battery runs low, and no transmitting on an empty battery without DC |
| Automatic reference calibration | The reference oscillator calibrated against WWV or CHU |
| Command line | Over USB or Wi-Fi (TCP 7050): program updates, screenshots, the log, simulated input |
| TCI, receive only | Frequency, mode, S-meter and receive audio over Wi-Fi (TCP 40001) for SDR and decoding programs that speak TCI; `TCI=ON` in `WIFI.TXT` or `wifi tci on`; off by default; transmit commands are refused, and so is tuning while transmitting |
| Fully open | The ARM, SHARC and FPGA parts can all be changed and built yourself |

¹ Needs Open705's FPGA design (see below).

## Features

**Receive**
- SSB, CW, RTTY, AM, FM, WFM; AGC, NB, NR, notch, preamp and attenuator
- Receive filters kept for each mode: any width (SSB 300 Hz – 5.0 kHz, CW 50 Hz – 3.6 kHz, AM to 10 kHz), twin PBT as stock, SHARP or SOFT shape, preset widths in one touch
- This radio's receive calibration read from its EEPROM (V/UHF tracking filters, per-band S-meter)

**Transmit**
- FM, SSB, AM and all digital modes; HF to 50 MHz, 144 MHz and 430 MHz
- Hand-microphone and Bluetooth headset PTT; power set by RF POWER

**Digital voice**
- D-STAR, DMR, YSF, P25, NXDN and M17, with the vocoders running on the ARM
- Call sign and per-mode IDs at SET > My Station

**Display and controls**
- The stock main-screen layout and touch control; main dial, keys and knobs
- A stock-style bar meter: the S scale above, a switchable Po, SWR, ALC, COMP, VD or ID scale below; a compact meter with the scope enlarged
- Spectrum and waterfall, CENTER / FIX, EXPD, SPAN

**Connectivity**
- Wi-Fi: the built-in web page and TCP command line; network set at SET > WLAN Set or in `WIFI.TXT` on the card
- Bluetooth headset: audio and PTT
- GPS: sky plot, grid locator, position; the status bar's clock from GPS time

**Power and calibration**
- Charging while switched on; RX/TX and CHARGE LEDs
- SET > Function > REF Adjust: reference oscillator calibration

### Open705's FPGA (in testing)

`fpga/` holds our own FPGA design. On the radio it already does HF receive,
WFM (a 192 kHz composite signal to the SHARC), the wide band scope, and
transmit on HF, 50 MHz and V/UHF at stock's output power. Put it on the
card as `FPGATEST.BIN` to use it; if it fails to load, the stock
`FPGA.BIN` is loaded instead, so the radio always starts.

## Start-up

1. `hook/` patches the loader in your own copy of the official firmware
   package (`705E140.dat`), installed with the radio's own firmware
   updater; installing the official package again removes it.
2. A short press of POWER starts `\IC-705\BOOT.BIN` from the SD card when it
   is there (`src/boot`); holding POWER starts the stock firmware. See
   `docs/card.md`.
3. `BOOT.BIN` starts `\IC-705\APP.BIN` (`src/app`); with a computer on USB
   it enters remote mode, where `tools/ic705_update.py` updates the
   programs over the USB serial port.
4. `APP.BIN` loads the FPGA (`FPGATEST.BIN` first, else `FPGA.BIN`), then
   the SHARC from `DSPPROG.BIN`.

## Current limitations

Menu items and keys not yet implemented show "not yet".

| Area | Status |
|---|---|
| Transmit | FM and the digital modes work; every band has been checked into a dummy load at low power. SSB and AM have an ALC (speech peaks reach RF POWER on every band; AM never over-modulates), and SSB has COMP, the speech compressor (switched in FUNCTION, its compression on the COMP meter); microphone gain calibration and TBW (fixed at 300–2700 Hz) are missing. CW has a key and keyer (ELEC-KEY Iambic A/B, BUG-KEY, STRAIGHT; MENU > KEYER), a side tone and BK-IN semi break-in (switched in FUNCTION, its delay in MULTI); no full break-in (F-BK-IN) or keyer memories yet. RTTY only sends a carrier while PTT is held: no FSK yet |
| Bluetooth | New devices cannot be paired; a headset paired under the stock firmware works as it is |
| Wi-Fi | The web page cannot transmit yet; no CI-V over LAN, so RS-BA1 and Icom's apps cannot connect |
| CI-V, USB audio | Not yet; USB is used only for program updates and the command line |
| SET menu | Function, Time Set, WLAN Set, My Station and Battery; the other groups not yet |
| Menu functions | AUDIO, VOICE, METER, SWR, MEMORY, SCAN, MPAD, RECORD, DV MEMORY, CS, DV A-RPLY, DV GW, PICTURE, DTMF, PRESET |
| Keys | SPEECH, CALL, MPAD, SCAN, TWIN PBT push, the microphone's V/M |
| Fonts | The UI font, Atkinson Hyperlegible, is Regular weight only for now |

## Roadmap

- **Open705's FPGA as the default** (`docs/fpga/PLAN.md`, steps 10–13):
  receive tests on every band and transmit harmonics and spurs compared
  with stock's; then our design replaces `FPGA.BIN`, with stock's kept one
  key away. After that: a continuous wide band scope and a second
  receiver.
- **Sub-CPU firmware** (STM32L051: the PLL, the keys and the backlight):
  the stock program's specification and its update protocol are in
  `docs/ic705/SUBCPU.md` and `SUBCPU_UPDATE.md`, the program's frame in
  `src/sub/`. It keeps Icom's 8 KB loader, so it can always be flashed
  again; not used on the radio yet.

## Building

One command, compilers included:

```sh
python3 build.py
```

- **Linux** (x86-64 or aarch64, a Raspberry Pi for example) first needs
  `sudo apt install build-essential gcc-multilib git curl python3`.
- **Windows**: `python build.py`, with WSL installed (`wsl --install`, and
  the packages above inside WSL). It does not build on the Windows drive:
  it copies the code onto WSL's own disk (`~/open705`), builds there and
  copies the results back.

The first run fetches and builds these. The compilers go into
`~/.cache/open705/`, once per machine, for every copy of the repository;
FreeRTOS and LVGL into `src/third_party/` (not in git):

- the ARM compiler: Arm's GNU Arm Embedded Toolchain 9-2020-q2-update
  (about 140 MB, checked by SHA-256), the version the radio is tested with.
  One of that version already on the PATH is used as it is;
- FreeRTOS and LVGL;
- the SHARC compiler,
  [va3bpf/sharc-toolchain](https://github.com/va3bpf/sharc-toolchain),
  cloned at a fixed commit and built (about half a minute).

The result is in `build/card/IC-705/`, to copy to the card's `\IC-705\`:

| File | |
|---|---|
| `BOOT.BIN`, `APP.BIN` | the ARM programs |
| `DSPPROG.BIN` | our SHARC program |
| `FPGA.BIN` | the FPGA, taken from Icom's official package |
| `Firmware/705SDB40.dat` | the patched package that installs the hook |

The last two are made from Icom's official package, only when
`705E140.dat` is in `firmware/` (see `docs/install.md`).
`python3 build.py --test` also runs the host tests.

Our FPGA builds on its own, on Windows only for now, with Intel's
Quartus Prime Lite (free) in WSL's Ubuntu-22.04: download its installer
from Intel into `private/fpga/`, then run `fpga/setup.ps1` (see
`docs/fpga/TOOLS.md`):

```sh
python fpga\build.py trx
```

The result, `fpga/build/trx/FPGA.BIN`, goes onto the card's `\IC-705\`
as `FPGATEST.BIN`.

## Installing

**Back up the radio first**: its main flash and its two EEPROMs, which
hold this radio's calibration. Only the bootstrap of the main flash
changes, through the radio's own firmware updater; a power cut during
that update leaves a radio that only a flash programmer and the backup
can bring back. Step by step, with the way back to stock and what to do
when something goes wrong: `docs/install.md`
(中文: `docs/install.zh.md`).

## Layout

| Path | |
|---|---|
| `hook/` | the patch for the stock loader that starts `BOOT.BIN` from the card |
| `src/boot/` | `BOOT.BIN`: starts `APP.BIN`, or remote mode over USB |
| `src/app/` | `APP.BIN`: the radio program |
| `src/ui/`, `src/gui/` | the screens; LVGL on the LCD |
| `src/board/` | what differs from one radio to another: the memory map, the LCD, where the images are linked (`ic705/`) |
| `src/drivers/`, `src/lib/`, `src/fs/`, `src/remote/`, `src/rtos/` | hardware, helpers, FAT, remote access, FreeRTOS on this chip |
| `src/modes/`, `src/vocoder/` | the digital voice modes and their vocoders |
| `src/wifi/` | the Wi-Fi module, the web page and the network command line |
| `src/dsp/` | the SHARC program, `DSPPROG.BIN` |
| `src/sub/` | our own sub-CPU program (a frame, not used yet) |
| `fpga/` | our FPGA design (SystemVerilog), the pin table, build and simulation |
| `src/tests/` | host tests |
| `decoder/` | reads Icom's `.dat` packages (from sq6emm) |
| `tools/` | update over USB, builds, the SHARC tools |
| `docs/` | the documentation |

## Documentation

- `docs/install.md` ([中文](docs/install.zh.md)): backing up, installing, going back, recovery
- `docs/card.md`: the SD card programs and remote mode
- `docs/ic705/BOARD.md`, `IO_MAP.md`: the hardware
- `docs/ic705/DSP_BOOT.md`, `DSP.md`: the DSP and FPGA, their start-up,
  the words between the ARM and the SHARC, and our SHARC program
- `docs/fpga/PLAN.md`, `PINS.md`, `TOOLS.md`: our FPGA: the steps with
  each one's measurements, the pins, the tools
- `docs/ic705/SUBCPU.md`, `SUBCPU_UPDATE.md`: the sub-CPU and its update
  protocol

## Support Open705

Open705 is a free project, made in spare time; the development and the
testing on the radio take many hours and AI tool costs. If it is useful
to you, a donation helps keep it maintained and growing.

<a href="https://ko-fi.com/opendmr"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="Support on Ko-fi"></a>

- **Ko-fi** (cards and more): <https://ko-fi.com/opendmr>
- **PayPal** (PayPal balance, no card needed): <https://paypal.me/va3bpf>
- **WeChat** (appreciation code below)

<p align="center">
  <img src="docs/donate/wechat.jpg" width="240" alt="WeChat appreciation code">
</p>

## Licence

MIT, except where a file's header says otherwise; see `NOTICE.md`. No
Icom code is included.
