# Open705

[中文](README.md) · **[Installation guide](docs/install.md)** · [Support Open705](#support-open705)

Open-source firmware for the Icom IC-705: the ARM application, its own
SHARC DSP program, and the analog and digital voice modes. It starts from
the SD card; the radio's stock firmware stays in place and starts as usual
without the card.

This is an independent project. It is not made, supported or endorsed by
Icom. Using it on your radio is at your own risk.

<p align="center">
  <img src="docs/images/screen-wfm.png" width="320" alt="FM broadcast with the band scope">
  <img src="docs/images/screen-mode.png" width="320" alt="Choosing the mode">
  <img src="docs/images/screen-menu.png" width="320" alt="The menu">
</p>

## What it does

- Receive: SSB, CW, RTTY, AM, FM, WFM broadcast, with filters, AGC, NB, NR,
  notch, preamp/ATT, band scope and S-meter
- Digital voice, receive and transmit: D-STAR, DMR, YSF, P25, NXDN
  (4800/9600) and M17, with their vocoders running on the ARM
- Transmit: FM, SSB, AM and the digital modes (into a dummy load at low
  power while testing; SSB and AM: see Not yet)
- Bluetooth headset audio and PTT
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
4. `APP.BIN` loads the FPGA from `FPGA.BIN` and the SHARC from
   `DSPPROG.BIN` on the card.

## Not yet

What is still missing; the menus and keys say "not yet" for these:

- **Bluetooth pairing**: a new device cannot be paired from Open705 yet. A
  headset paired before under the stock firmware works as it is: it
  connects by itself after start-up, with audio and PTT.
- **Wi-Fi (WLAN)**: none, network remote control included.
- **Transmit**: FM and the digital modes work. SSB (USB/LSB) and AM
  transmit, but have only been tried on V/UHF at low power; still
  missing: power control and ALC (whether the power follows RF POWER
  above 10 % is not checked), transmitting on HF, a calibrated
  microphone gain, COMP (speech compression), TBW (transmit bandwidth,
  fixed at 300..2700 Hz) and AM over-modulation protection. CW and RTTY
  only send a carrier while PTT is held: no key or keyer, no FSK for
  RTTY.
- **SET menu**: none of its groups yet.
- **Menu functions**: AUDIO, VOICE, METER, SWR, MEMORY, SCAN, MPAD, RECORD,
  DV MEMORY, CS, DV A-RPLY, DV GW, PICTURE, GPS, DTMF, PRESET.
- **Keys**: SPEECH, CALL, MPAD, SCAN, TWIN PBT push, the microphone's V/M.
- **GPS**, **CI-V control**, **USB audio for a computer**: none yet. USB is
  used only to update the programs.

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
| `src/dsp/` | the SHARC program, `DSPPROG.BIN` |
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
