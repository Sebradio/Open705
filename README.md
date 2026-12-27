> [!WARNING]
> **⚠️ Avertissement & Remerciements / Disclaimer & Credits ⚠️**
>
> Ce dépôt est un fork expérimental basé sur le travail initial d'**Open705** — un grand merci à son créateur et aux contributeurs d'origine pour la qualité de leur travail de départ.
> Les outils et modifications présentés ici ont été développés avec l'assistance de l'intelligence artificielle, à des fins d'expérimentation et de partage.
> **Responsabilité :** L'utilisation de ces firmwares et outils se fait entièrement à vos propres risques. L'auteur de ce dépôt ne saurait être tenu responsable d'un mauvais usage, d'un dysfonctionnement ou de toute détérioration matérielle de votre équipement radio.
>
> *This repository is an experimental fork based on the original **Open705** project — many thanks to its creator and original contributors for their foundational work.*
> *The tools and modifications in this repository were developed with the assistance of artificial intelligence for experimentation and sharing purposes.*
> ***Disclaimer:** Use of these firmwares and tools is entirely at your own risk. The author of this repository cannot be held responsible for any misuse, malfunction, or hardware damage to your radio equipment.*
# Open705

[Français](README.fr.md) · **[Web Tool (SD Installer & USB Flasher)](https://sebradio.github.io/Open705/)** · **[IC-705 Simulator](https://github.com/Sebradio/Open705/tree/main/tools/simulator)** · **[Download](https://github.com/Sebradio/Open705/releases/latest)** · **[Installation guide](docs/install.md)** · [Upstream Open705](https://github.com/va3bpf/Open705)

Open705 is open-source replacement firmware for the Icom IC-705. It covers
every programmable part of the radio: the ARM application, the SHARC DSP
program and the FPGA design. It starts from the SD card and leaves the
radio's stock firmware untouched: without the card, or with POWER held at
switch-on, the radio starts the stock firmware as usual.

> Open705 is an independent project, not made, supported or endorsed by
> Icom. Use it at your own risk.

<p align="center">
  <img src="docs/images/screen-wfm-stereo.png" width="400" alt="WFM stereo broadcast: RDS station name, the stereo icon, the whole FM band on the scope">
  <img src="docs/images/screen-span.png" width="400" alt="A 0–32 MHz band scope: all of HF on one screen">
  <img src="docs/images/screen-filter.png" width="400" alt="The filter popup: width, twin PBT, shape and the real response">
  <img src="docs/images/screen-history.png" width="400" alt="RX history: DMR, D-STAR, NXDN, P25, YSF, M17">
  <img src="docs/images/screen-battery.png" width="400" alt="SET > Battery: the power source, battery voltage, charging">
</p>
<p align="center">
  <img src="docs/images/screen-web.png" width="808" alt="The built-in web page: the radio's screen, knobs, keys and stereo audio">
</p>

## Beyond the stock firmware

| Feature | |
|---|---|
| WFM stereo and RDS | Stereo decoded whenever the pilot is there, left and right apart in headphones and on the web page; the station name and radio text ¹ |
| 0–32 MHz band scope | All of HF on one screen, any width; stock's widest is ±500 kHz ¹ |
| Wider filters | SSB up to 5.0 kHz for eSSB (stock: 3.6 kHz); the popup draws the filter's real response |
| 200–400 MHz receive | A range stock does not open; receive only |
| More digital voice | DMR, YSF, P25, NXDN (4800/9600), M17 (RX/TX) and **TETRA TMO/DMO** (RX clear voice via OpenACELP, cell/TG/SSI/SDS/LIP display, call following); stock has D-STAR only |
| Built-in web page | The screen, stereo audio, touch, keys and dials in a browser; nothing to install |
| Power | The status bar shows the charge, charging, and DC or USB power; SET > Battery the voltages, currents and the USB port's kind |
| Automatic reference calibration | The reference oscillator calibrated against WWV or CHU |
| Command line and TCI | Program updates, screenshots and the log over USB or Wi-Fi; receive-only TCI for SDR and decoding programs |
| Fully open | The ARM, SHARC and FPGA parts can all be changed and built yourself |

¹ Needs Open705's FPGA design (see below).

## Status

Menu items and keys not yet implemented show "not yet".

| Area | Works | Not yet |
|---|---|---|
| Receive | SSB, CW, RTTY, AM, FM, WFM; AGC, NB, NR, notch, preamp, attenuator; filters kept for each mode (width, twin PBT, SHARP/SOFT); this radio's receive calibration read from its EEPROM | |
| Transmit | HF to 50 MHz, 144 MHz and 430 MHz, every band checked into a dummy load; FM and the digital modes; ALC for SSB and AM, COMP for SSB; CW key and keyer (Iambic A/B, BUG, STRAIGHT), side tone, BK-IN semi break-in | Microphone gain calibration, TBW (fixed at 300–2700 Hz); CW full break-in and keyer memories; RTTY FSK |
| Digital voice | D-STAR, DMR, YSF, P25, NXDN and M17, receive and transmit, with the vocoders on the ARM; call sign and per-mode IDs at SET > My Station; RX history | |
| Display and controls | The stock main-screen layout and touch control; main dial, keys and knobs; the bar meter (Po, SWR, ALC, COMP, VD, ID); spectrum and waterfall | The UI font in Regular weight only |
| Audio | Speaker, stereo headphones (a headphones icon on the status bar), Bluetooth headset | USB audio |
| Connectivity | Wi-Fi web page and command line (TCP 7050), receive-only TCI (TCP 40001, off by default); Bluetooth headset audio and PTT; GPS sky plot, grid locator and time | Transmitting from the web page; CI-V (USB and network), so RS-BA1 and Icom's apps cannot connect; pairing new Bluetooth devices (a headset paired under the stock firmware works as it is) |
| Power | Charging while on; charge, voltages, currents; a note when the battery runs low, and no transmitting on an empty battery without DC | |
| Menus | SET > Function, Time Set, WLAN Set, My Station, Battery; SCOPE, CS, CD, GPS, KEYER | The other SET groups; AUDIO, VOICE, METER, SWR, MEMORY, SCAN, MPAD, RECORD, DV MEMORY, DV A-RPLY, DV GW, PICTURE, DTMF, PRESET; the SPEECH, CALL, MPAD and SCAN keys |

### Open705's FPGA (in testing)

`fpga/` holds our own FPGA design. On the radio it already does HF receive,
WFM (a 192 kHz composite signal to the SHARC), the wide band scope, and
transmit on HF, 50 MHz and V/UHF at stock's output power. Put it on the
card as `FPGATEST.BIN` to use it; if it fails to load, the stock
`FPGA.BIN` is loaded instead, so the radio always starts.

## Download and install

* **Portail Web (Installation SD 1<sup>re</sup> fois + Flasher USB / Mémoires / MMDVM / APRS / MeshCore)** : **[https://sebradio.github.io/Open705/](https://sebradio.github.io/Open705/)** *(100 % local dans Chrome / Edge — aucun fichier Icom envoyé)*
* **Simulateur graphique IC-705 (QEMU local, Windows/WSL2 & Linux)** : **[https://github.com/Sebradio/Open705/tree/main/tools/simulator](https://github.com/Sebradio/Open705/tree/main/tools/simulator)** *(tester `705SDB40.dat`, `Open705-SD-install.zip`, `BOOT.BIN` et `APP.BIN` sans risque avant de flasher)*

Each version's programs are on the
[Releases](https://github.com/Sebradio/Open705/releases) page.

**Back up the radio first**: its main flash and its two EEPROMs, which
hold this radio's calibration. Only the bootstrap of the main flash
changes, through the radio's own firmware updater; a power cut during
that update leaves a radio that only a flash programmer and the backup
can bring back. Step by step, with the way back to stock and what to do
when something goes wrong: [the installation guide](docs/install.md)
(中文: [安装手册](docs/install.zh.md)).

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
- `docs/card.md`: the SD card programs, remote mode, the command line and TCI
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
