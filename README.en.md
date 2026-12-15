# Open705

[中文](README.md) · **[Installation guide](docs/install.md)** · [Support Open705](#support-open705)

Open-source firmware for the Icom IC-705: the ARM application, its own
SHARC DSP program, its own FPGA design, and the analog and digital voice
modes. It starts from
the SD card; the radio's stock firmware stays in place and starts as usual
without the card.

This is an independent project. It is not made, supported or endorsed by
Icom. Using it on your radio is at your own risk.

<p align="center">
  <img src="docs/images/screen-wfm.png" width="320" alt="FM broadcast with the band scope">
  <img src="docs/images/screen-mode.png" width="320" alt="Choosing the mode">
  <img src="docs/images/screen-menu.png" width="320" alt="The menu">
</p>

## What stock does not have

- **WFM RDS**: the station's name and its scrolling text (song titles ...)
  on the top line
- **A 0..32 MHz band scope**: all of HF on one screen, any width set in the
  SPAN popup (stock's: ±500 kHz at most)
- **Receive 200..400 MHz** (receive only)
- **More digital voice modes**: DMR, YSF, P25, NXDN (4800/9600) and M17,
  receive and transmit (stock: D-STAR only)
- **The radio's own web page**: the screen, the receive audio, touch,
  keys, dials and the console in a browser, nothing to install; and a
  command line on TCP port 7050
- **A SET > Battery page**: the charger's state, the battery's voltage,
  the charge and discharge current, the external supply's voltage,
  current and kind
- **REF Adjust calibrates the reference by itself** against WWV or CHU
- **A command line over USB**: new programs without taking the card out,
  screenshots, the log, keys and touches
- **All of it open**: the ARM program, the SHARC DSP program and the FPGA
  design, to change and build yourself

RDS and the wide scope need our own FPGA (`FPGATEST.BIN` on the card, see
below).

## What it does

- Receive: SSB, CW, RTTY, AM, FM, WFM broadcast, with filters, AGC, NB, NR,
  notch, preamp/ATT and band scope; also 200..400 MHz (closed on stock),
  receive only
- WFM RDS: the station's name and its scrolling text (song titles ...) on
  the top line, off at SET > Function > RDS; it needs our own FPGA (stock's
  does not pass the 57 kHz RDS signal)
- A meter as stock's: one comb bar, the S scale over it, under it a scale a
  touch switches (Po, SWR, ALC, COMP, VD, ID); with the scope enlarged, a
  small meter as stock's (S/Po ...)
- Digital voice, receive and transmit: D-STAR, DMR, YSF, P25, NXDN
  (4800/9600) and M17, with their vocoders running on the ARM
- Transmit: FM, SSB, AM and the digital modes, HF to 50 MHz and 144/430
  MHz (into a dummy load at low power while testing; SSB and AM: see Not
  yet)
- **Our own FPGA** (`fpga/`, in testing): HF receive, WFM (a 192 kHz
  composite to the SHARC, where RDS comes from), the band scope and
  transmit (HF, 50 MHz and V/UHF, at stock's power) all run on the radio.
  The scope shows up to all of 0..32 MHz at once (stock's: ±500 kHz at
  most), any width set in the SPAN popup.
  With `FPGATEST.BIN` on the card the radio starts on it; when it does not
  start, stock's `FPGA.BIN` is loaded at once, so the radio always comes
  up
- Bluetooth headset audio and PTT
- Wi-Fi: the radio's own web page (port 80): the screen, the receive
  audio, touch, keys, dials and the console in a browser; and the command
  line on TCP port 7050. The network is set in `WIFI.TXT` on the card, or
  at SET > WLAN Set (see `docs/card.md`)
- GPS: the receiver, its page (sky plot, locator, position), and the
  status bar's clock from its time, with a UTC offset (SET > Time Set)
- Charging while switched on, as stock; the RX/TX and CHARGE LEDs; a SET >
  Battery page with the charger's state, the battery's voltage, the charge
  and discharge current, and the external supply's voltage, current and
  kind
- Reference calibration (SET > Function > REF Adjust, against WWV or CHU);
  the receiver's calibration read from the EEPROM
- Touch UI (LVGL), main dial, keys and knobs

## How it starts

1. `hook/` patches the loader inside your own copy of the
   official firmware package (`705E140.dat`), which you install with the
   radio's own updater. Installing the official package again removes it.
2. With the patch, a short press of POWER starts `\IC-705\BOOT.BIN` from
   the SD card when it is there (`src/boot`); holding POWER starts the
   stock firmware. See `docs/card.md`.
3. `BOOT.BIN` starts `\IC-705\APP.BIN` (`src/app`), or with a
   computer on USB stays in remote mode, where `tools/ic705_update.py`
   sends new programs over the USB serial port.
4. `APP.BIN` loads the FPGA: `FPGATEST.BIN` (our design) when it is on
   the card, else or when it fails `FPGA.BIN` (stock's); then the SHARC
   from `DSPPROG.BIN`.

## Not yet

What is still missing; the menus and keys say "not yet" for these:

- **Bluetooth pairing**: a new device cannot be paired from Open705 yet. A
  headset paired before under the stock firmware works as it is: it
  connects by itself after start-up, with audio and PTT.
- **Wi-Fi**: the web page cannot transmit yet (microphone, PTT) or hold
  a key down; no CI-V over LAN, so the stock RS-BA1 and Icom's apps do not
  connect.
- **Transmit**: FM and the digital modes work; HF, 28, 50 MHz and V/UHF
  have been tried into a dummy load at low power (1.0..1.2 W at 10 %).
  SSB (USB/LSB) and AM transmit; still
  missing: power control and ALC (whether the power follows RF POWER
  above 10 % is not checked), a calibrated
  microphone gain, COMP (speech compression), TBW (transmit bandwidth,
  fixed at 300..2700 Hz) and AM over-modulation protection. CW and RTTY
  only send a carrier while PTT is held: no key or keyer, no FSK for
  RTTY.
- **SET menu**: Function (REF Adjust only), Time Set, WLAN Set and our
  own Battery; the other groups not yet.
- **Menu functions**: AUDIO, VOICE, METER, SWR, MEMORY, SCAN, MPAD, RECORD,
  DV MEMORY, CS, DV A-RPLY, DV GW, PICTURE, DTMF, PRESET.
- **Keys**: SPEECH, CALL, MPAD, SCAN, TWIN PBT push, the microphone's V/M.
- **CI-V control**, **USB audio for a computer**: none yet. USB is used
  only to update the programs and for the command line.
- **WFM stereo**: needs our FPGA's composite; the SHARC side is not
  written yet (RDS is there).
- **Bold text**: the text is in Atkinson Hyperlegible, Regular only for
  now, so the bold places are Regular too.

## Plans

Larger work than what is under Not yet:

- **Our FPGA as the default** (`docs/fpga/PLAN.md`, steps 10..13): it is
  used now only with `FPGATEST.BIN` on the card. Still to do: the receive
  checks on every band, transmit harmonics and spurs against stock's;
  then `FPGA.BIN` becomes ours, stock's one key away. After that: WFM
  stereo, a continuous wide band scope, a second receiver.
- **Our own sub-CPU firmware** (STM32L051: the PLL, the keys, the
  backlight): the stock program's spec and its update protocol are
  written down (`docs/ic705/SUBCPU.md`, `SUBCPU_UPDATE.md`); `src/sub/`
  holds the frame of our program, which leaves Icom's 8 KB loader alone,
  so it can always be flashed again. Not on the radio yet.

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
