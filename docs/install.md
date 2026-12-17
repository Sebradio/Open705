# Installing Open705 on the radio

[中文](install.zh.md)

Read all of this before you start. You install it at your own risk.

## What changes on the radio

Only the **bootstrap**, the first 64 KiB of the radio's main flash. The
hook (`hook/`) goes in there, installed by the radio's own firmware
updater as part of a patched official package. Everything else stays as
it is:

- the stock firmware stays in flash and starts as before when you hold
  POWER, or when no card with `BOOT.BIN` is in the slot;
- Open705's programs (`BOOT.BIN`, `APP.BIN`, `DSPPROG.BIN`, `FPGA.BIN`)
  live only on the SD card;
- Open705 never writes the radio's flash or EEPROMs. It reads the EEPROM,
  and keeps its own settings in `\IC-705\SETTINGS.BIN` on the card.

The risky moment is the install itself. The updater rewrites the
bootstrap, and nothing on the radio can recover a damaged bootstrap.
If the power fails while it is written, or the hook faults before it can
hand over, the radio does not start at all. Then the only fix is a flash
programmer on the opened radio (see "If the radio does not start"). That
is why the backup comes first.

## 1. Back up the radio

Back up before you install anything. These are the radio's own data, and
some of it you cannot get anywhere else:

| What | Chip | Why you need it |
|---|---|---|
| Main flash, 16 MiB (`IC704_ARM.bin`) | IS25LP128 | the bootstrap and the firmware: what a programmer writes back to a radio that does not start |
| EEPROM, 2 × 128 KiB (`IC705_EEPROM.bin`, `IC706_EEPROM.bin`) | I²C EEPROMs | this radio's calibration (RF, touch screen) and its settings. No Icom package has them |
| DSP/FPGA flash, 2 MiB (`IC553_DSP_FPGA.bin`) | IS25LP016D | for completeness |
| WLAN flash, 4 MiB (`WLAN_FLASH.bin`) | Macronix SPI NOR | for completeness; may hold Wi-Fi settings and the MAC address |

Make the backup with
[ic705-backup-firmware](https://github.com/Curium-3391/ic705-backup-firmware):
it turns your official package into a firmware that reads all five chips
to the SD card, twice, checks both reads with SHA-256, and writes nothing.
At the time of writing it supports `705J140.dat` (Japanese radios); for
the export version (`705E140.dat`) it needs a port to that version's
addresses. Follow its README, check the files with its
`tools/verify_b5_backup.py`, then install your official package again.

Also save the settings the stock way: SET > SD Card > Save Setting.

Keep the backup off the card, in two places. It is private: the EEPROM
holds this radio's calibration and the WLAN flash may hold network
settings. Do not publish it.

## 2. Make the patched package, 705SDB40.dat

**The short way:** put `705E140.dat` in `firmware/` (point 2 below) and
run `python3 build.py` (`README.en.md`, Building). It does this step and
the next one, compilers included, and puts every file for the card in
`build/card/IC-705/`. What follows is what it does, step by step.

This repository holds no Icom firmware. You make the package that the
radio installs yourself, from Icom's official one, on your own computer.

You need Linux, macOS or WSL on Windows, with `arm-none-eabi-gcc`
(Debian and Ubuntu: `sudo apt install gcc-arm-none-eabi`) and
`python3`. Nothing else: the decoder in `decoder/` uses only Python's
standard library.

1. Download the official firmware for the IC-705 from Icom's website, and
   take `705E140.dat` out of the download. `E` is the export version (US,
   Europe and others), `J` the Japanese one; it must be the one your radio
   runs (SET > Others > Information > Version).
2. Put it in `firmware/` at the top of this repository. Git ignores that
   folder, so it never ends up in a commit:

   ```
   firmware/705E140.dat
   ```

3. Build the hook and the package:

   ```sh
   sh hook/build.sh firmware/705E140.dat
   ```

   This compiles the hook (`hook/hook.bin`, about 8 KB) and writes
   `hook/705SDB40.dat`, the same size as the official package. It ends
   with a line like

   ```
   705SDB40.dat: hook 8476 bytes, md5 45b0eccb..., sha256 f656f60a...
   ```

   (`SDB` for "SD boot", `40` for the firmware it was made from, 1.40.)

What `hook/make_dat.py`, which `build.sh` runs, does with your package:

- it checks the package's own MD5 and refuses a damaged one;
- it decodes the package and checks that its bootstrap is exactly the
  stock one of 1.40/1.41 (by MD5). Any other bootstrap, for example a
  package that is already patched, is refused;
- it changes the bootstrap in three places and puts the hook in its free
  space at `0x5000`. The firmware itself, the DSP/FPGA image and the rest
  of the package stay as they are;
- it encodes the package again with a new MD5, then decodes the result
  and checks that the bootstrap in it is the one it meant to write.

If it stops with an error, no package was written: do not install
anything. Only `705E140.dat` has been installed on a real radio this way.

## 3. Build the card's programs

See "Building" in the `README.en.md`. You end up with:

| File | From |
|---|---|
| `BOOT.BIN` | `src/build/BOOT.BIN` |
| `APP.BIN` | `src/build/app/APP.BIN` |
| `DSPPROG.BIN` | `src/build/dsp/DSPPROG.BIN` |
| `FPGA.BIN` | your official package, below |

### FPGA.BIN

The FPGA's bitstream is Icom's, and Open705 uses it as it is. It is not
in this repository; you take it from the same official package:

```sh
python3 decoder/ic705_decode.py firmware/705E140.dat /tmp/dec
python3 tools/dsp_split.py /tmp/dec/dsp.image.bin /tmp/card
```

1. `ic705_decode.py` decodes the whole package into `/tmp/dec`. Among
   its files is `dsp.image.bin`, 2 MiB: the image of the DSP/FPGA flash
   (IC553), as the updater writes it to the radio.
2. `dsp_split.py` cuts the two programs out of that image. It prints

   ```
   DSPPROG.BIN  tag 30601120, 144348 bytes
   FPGA.BIN     tag 30001010, 348812 bytes
   ```

   (the numbers for `705E140.dat`).

Copy only `/tmp/card/FPGA.BIN` to the card. The `DSPPROG.BIN` next to it
is Icom's own SHARC program, not Open705's: use
`src/build/dsp/DSPPROG.BIN` instead.

The `IC553_DSP_FPGA.bin` from your backup (step 1) is the same 2 MiB
image read from the radio itself, so `dsp_split.py` takes it as well.

Both files are Icom's code: keep them out of the repository and do not
pass them on. `/tmp/dec` can be deleted afterwards.

## 4. Prepare the card

On a FAT32 card:

```
\IC-705\BOOT.BIN
\IC-705\APP.BIN
\IC-705\DSPPROG.BIN
\IC-705\FPGA.BIN
\IC-705\Firmware\705SDB40.dat     the patched package, where the updater looks
\IC-705\Firmware\705E140.dat      the official package, to go back
```

## 5. Install the hook

1. Use a full battery or a steady DC supply. Do not touch the radio while
   it updates.
2. SET > SD Card > Firmware Update, choose `705SDB40.dat`, confirm. The
   radio writes the package and restarts into the stock firmware.
3. Switch off. Switch on with a short press of POWER: Open705 starts from
   the card.
4. Switch off. Switch on and keep holding POWER: the stock firmware
   starts. Check this once now, so you know your way back works.

From now on:

| At power-on | Starts |
|---|---|
| short press, card with a valid `BOOT.BIN` | Open705 |
| POWER held for 0.5 s | stock firmware |
| no card, or no valid `BOOT.BIN` | stock firmware |

**After the stock firmware, mind the cables.** If the stock firmware was
running and you switch off while a DC supply or a USB cable is plugged
in, the next switch-on starts the stock firmware again, even with a
short press. The stock firmware does not switch fully off while external
power is there, so that switch-on does not go through the hook. To start
Open705, unplug both the DC supply and the USB cable, then switch off
and on again with a short press.

If Open705 was running last time, this does not apply: it switches off
fully with or without cables, and the next short press starts it again.

## 6. Updating Open705

New versions only change files on the card. Copy them to `\IC-705`, or
send them over USB without taking the card out:

```sh
python3 tools/ic705_update.py src/build/app/APP.BIN --boot
python3 tools/ic705_update.py --run
```

(`docs/card.md`, remote mode.) The radio's flash is not touched again.

Once the radio is on Wi-Fi (MENU > SET > WLAN Set, or `wifi join SSID
PASSWORD` on the USB console), the same goes over the network, with no
cable: `--host` takes the radio's name, `ic705.local` (mDNS; `NAME` in
`WIFI.TXT`), or the address shown on the WLAN Set page, and `--restart`
starts the new `APP.BIN` at once.

```sh
python3 tools/ic705_update.py --host ic705.local src/build/app/APP.BIN --restart
```

With `CONSOLE_PASSWORD` set in `WIFI.TXT`, add `--password`.

A browser opened at `http://ic705.local/` shows the radio's own page: its
front panel laid out as the IC-705's: its screen as it changes, to be
touched and dragged with the mouse (the wheel turns the main dial), its keys
and knobs (drag or wheel to turn, click to push), the receive audio (AUDIO,
in the speaker grille), and below it the console (the log, then commands as
on USB).

With `TCI=ON` in `WIFI.TXT` (or `wifi tci on` on the console), programs that
speak TCI reach the radio at `ws://ic705.local:40001/`: they can read and
set the frequency and mode, read the S-meter and take the receive audio.
It is receive only: a command that would transmit is refused. TCI has no
password, so anyone on the network can tune the radio and listen; leave it
off on a network you do not trust. To check it from a PC:

```sh
python3 tools/tci_rxcap.py --host ic705.local --seconds 10 rx.wav
```

## Going back to stock

Install the official package (`705E140.dat`, or a newer one from Icom)
with SET > SD Card > Firmware Update. It writes the stock bootstrap back
and the hook is gone. Installing any later official update does the same.

## If something goes wrong

| What you see | What to do |
|---|---|
| Open705 crashes or hangs | It goes back to `BOOT.BIN` in remote mode by itself and shows why. Send a fixed `APP.BIN` with `--run`, or switch on holding POWER for the stock firmware |
| Open705 does not switch off | Hold POWER for 1 s; if that does not work either, take the battery off |
| A short press starts the stock firmware, though the card is in | The stock firmware ran last and was switched off with DC or USB plugged in. Unplug both, then switch on with a short press (step 5) |
| Open705 starts but you want stock now | Switch on holding POWER, or take the card out |
| The stock firmware behaves oddly | Install the official package again |
| Settings or calibration are wrong | Open705 does not write the EEPROM. Try SET > SD Card > Load Setting with your saved settings first. For the calibration, the only way back is to write `IC705_EEPROM.bin` and `IC706_EEPROM.bin` to the two EEPROM chips with a programmer (not tried yet) |
| The radio does not start at all, with or without card, with or without holding POWER | See below |

### If the radio does not start

The bootstrap is damaged: the install was cut off, or the hook faults
before it can start anything. No firmware runs, so no updater either.

1. Open the radio and find the main flash, IS25LP128 (SOIC-8) on the main
   unit.
2. Write `IC704_ARM.bin` from your backup to it with an SPI flash
   programmer (3.3 V). With a test clip in circuit, the CPU may need to
   be held in reset; otherwise take the chip off the board.
3. The radio starts as it was when you made the backup. Install the
   official package if you want stock.

JTAG, or the RZ/A1H's boot mode pins, are other ways in. None of these
has been needed or tried on a radio so far.

To see why the hook does not start the card, build the diagnostic hook
(`DIAG=1 sh hook/build.sh firmware/705E140.dat`, `705SDB4D.dat`): it
blinks the reason on the POWER LED, then starts the stock firmware
(`hook/README.md`).
