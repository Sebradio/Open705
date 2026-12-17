# Programs on the SD card

The radio's flash holds a small hook (`hook/`) in the stock
loader. Switched on with a short press of POWER, it loads `\IC-705\BOOT.BIN`
from the SD card; everything else starts the stock firmware. `BOOT.BIN` is
the boot stage in `src/boot`: it hands the radio to `\IC-705\APP.BIN`, or,
with a computer on the USB socket, stays in **remote mode**, where the
computer updates the programs on the card, looks at the screen and tries
code in RAM. `APP.BIN`, the radio program (`src/app`, LVGL 9.2), runs on
FreeRTOS and keeps remote access as one of its tasks, so a new version can be sent while
it runs.

![Remote mode](images/card-remote.png)

## Who gets the radio

| At power-on | Then |
|---|---|
| no USB cable | `APP.BIN`, at once |
| a cable, and a program opens the port in time | remote mode |
| a cable, nobody opens the port | `APP.BIN`, after the wait |
| `APP.BIN` missing or damaged | remote mode, with why on the screen |
| started again by `boot` | remote mode |

With a cable in, `BOOT.BIN` waits up to 5 s for the computer to set the
port up and then up to 2 s for a program to open it (`WAIT_CONFIGURED`,
`WAIT_OPEN` in `src/boot/main.c`). So: start the tool first, then switch the
radio on.

`APP.BIN` gets the radio to itself, always in the same state, however
`BOOT.BIN` got there:

- USB stopped (module clock off), the LCD and the POWER LED off;
- interrupts, MMU and caches off, the CPU in SVC mode;
- the SD card set up (`sd_adopt()` takes it as it is), the card's FAT not
  yet read;
- the PMU cycle counter running (`ticks()`, 6000 a millisecond).

It does not come back; it switches off itself (`src/drivers/power.c`), and
the next press of POWER goes through the hook again.

## APP.BIN on FreeRTOS

`src/app` runs on FreeRTOS V11.1.0 (port
`GCC/ARM_CA9`). `src/rtos` is what the kernel needs on this chip:

| File | |
|---|---|
| `start.S` | the exception vectors at the start of the image (VBAR), the stacks of each mode, `.bss` cleared |
| `irq.c` | the GIC (PL390, 32 priorities): `irq_attach(id, handler, priority, edge)`, and the kernel's IRQ dispatch |
| `tick.c` | the tick: OSTM0, 32 MHz, 1 kHz, IRQ 134 |
| `hooks.c` | assert, stack overflow, out of heap, aborts: back to `BOOT.BIN` (below) |
| `watchdog.c` | the watchdog, and the way back to `BOOT.BIN` |
| `remote_task.c` | the remote task, the same in every program |
| `app.ld` | the link script: at `0x20100000`, the vectors first |
| `FreeRTOSConfig.h` | 8 priorities, 512 KB heap (`heap_4`), the FPU for tasks that ask for it |

Its main tasks:

| Task | Priority | |
|---|---|---|
| `power` | 3 | POWER held for 1 s switches off |
| `gui` | 2 | LVGL: the screen, touch, keys and dials |
| `remote` | 1 | USB, the command line and the SD card (`src/remote`), the watchdog: `src/rtos/remote_task.c` |

The remote task owns USB and the card; the others hear from it only
through `remote_note()`. With the cable plugged in while the program runs,
the port comes up and the tool works as with `BOOT.BIN`, so

```sh
python3 tools/ic705_update.py src/build/app/APP.BIN --boot
python3 tools/ic705_update.py --run
```

puts the new program on the card, restarts `BOOT.BIN` in remote mode and
starts the new `APP.BIN`, without touching the radio.

The kernel is fetched by `make` into `src/third_party/FreeRTOS-Kernel` (a
git clone at the tag, not in this repository).

### When APP.BIN hangs or faults

The program comes back to `BOOT.BIN` in remote mode by itself, and its
screen says why in red ("APP.BIN stopped: data abort at 2014dc08, lr
2014dbf0, gui", "hung: no remote task for 5 s"); `info` says it too. An
abort or undefined instruction gives the address, the interrupted code's
`lr` (its caller, when a bad pointer was jumped to) and the task. A corrected `APP.BIN` then
goes over USB with `--run`, without touching the radio.

- **Faults:** an abort, an undefined instruction, a failed FreeRTOS or LVGL
  assert, a stack overflow, the heap full.
- **Hangs:** the watchdog is OSTM1, interrupting every 0.1 s at a GIC
  priority FreeRTOS never masks. The remote task feeds it; 5 s without
  (`WATCHDOG_SECONDS`) and the program is taken as hung. The chip's own
  watchdog is not used: it resets the chip, and after a reset the hook
  starts the stock firmware (it starts the card only after a press of
  POWER).
- **The way back:** `rtos_recover(why)` switches to a fresh stack,
  interrupts off, stops the timers and the GIC, reads `BOOT.BIN` from the
  card and starts it as `boot` does, with `why` at `0x209C0104`. If the card
  fails, it starts the `BOOT.BIN` still in RAM.
- **Not caught:** a hang with interrupts off. POWER held for 1 s does not
  work then either; the battery has to come off.

`crash` and `hang` try it.

## Build

```sh
make -C src          # src/build/BOOT.BIN, src/build/app/APP.BIN
```

`arm-none-eabi-gcc`, `make`, `git` (the first time, for FreeRTOS) and `python3` (for
`tools/mkboot.py`, which puts the header on both files). Copy
both to `\IC-705` on the card once; after that they go over USB.

## Tests

```sh
make -C src test     # the host's gcc; a line for each test, then "all: N checks, M failed"
```

Logic that needs no radio is tested on the PC: the same source files,
built with the host's `gcc`, the hardware replaced by stubs in
`src/tests/host/`. A test `#include`s the `.c` file it tests, so it can
reach the file's static functions.

| Test | What |
|---|---|
| `test_lib` | `vformat` (every conversion, width, the 0 flag, cut at the size), `crc32` against zlib's, `memmove` both ways |
| `test_fat` | `fat.c` on a card image in RAM, FAT16 and FAT32 made by `mkfs.vfat`: find, load, write a new file, replace one, a full directory; then `fsck.fat` on the image |
| `test_settings` | no files, then saves in turn, the higher count wins, a bad CRC or magic is passed over, shorter data keeps the defaults for the rest |
| `test_touch` | `touch_calibrate` from an EEPROM image (the tag, each value's range, all or none); `touch_pixel` at the four crosses, the clamps at the edges |
| `test_sublink` | `take_frame`: the `ff <nibble>` escape, bytes before `fc`, no `fe`, values past the block |
| `test_dials` | `dials_sample` over Gray sequences both ways, a bounce, a skipped state; the main dial's counter across its wrap |
| `test_keys` | `keys_event` from register bitmaps, the microphone windows and their two-reading rule |

The stubs:

- `board.h` on the host: `ticks()` is a counter that moves 10 us at each
  call, so wait loops end, and `delay_ms` moves it at once; the ARM code is
  only built for ARM (`__arm__`); for ARM the two headers give the same
  code as before, byte for byte.
- registers: on the host `REG8/16/32` (`regs.h`) point into an array, so a
  test can set a pin level and read what a driver wrote.
- `sd_read`/`sd_write` on a RAM image; `say`, `log_printf` collect text;
  FreeRTOS's critical sections do nothing.

Needs `gcc`, `make` and `dosfstools` (`mkfs.vfat`, `fsck.fat`), in WSL or
Linux. `make test` runs them all; a failed check prints its file, line and
the values.

### In the emulator

The emulator ([ic-705-emu](https://github.com/va3bpf/ic-705-emu)) runs
these programs too. The test runner is `tools/emu_test.py`; it needs a
checkout of the emulator with its QEMU built, given with `--emu` (or
`$IC705_EMU`; default `../ic-705-emu`):

```sh
python3 tools/emu_test.py --emu ~/ic-705-emu                   # every scenario
python3 tools/emu_test.py --emu ~/ic-705-emu update inputs     # some
python3 tools/emu_test.py --list
```

The programs as they are built, on the emulated radio with the stock
firmware's sub-CPU program, through the same paths as on the radio: the
hook loads BOOT.BIN from the card, BOOT.BIN starts APP.BIN, the update tool
talks to it over the emulated USB socket. `ic705_emu.py` and QEMU are used
as they are.

What it sets up, all under `src/build/emu/`, so the profile and card of
everyday emulator use are not touched:

- the flash from `705SDB40.dat` (the stock E 1.40 package
  with the hook, as `hook/build.sh` makes it), in a state directory
  of its own (`XDG_STATE_HOME`); its EEPROM is kept between runs, as a
  blank one makes the first start slow;
- a 64 MiB FAT32 card with `\IC-705\BOOT.BIN` and `APP.BIN` from
  `src/build` (the emulator repository's `sdcard.py`, which learns to put a file into
  a directory);
- `ic705_emu.py --vnc 99 --usb 4520 --sd`: QMP on TCP 4499 for the keys,
  pins and screenshots, the radio's USB serial port on TCP 4520 for
  `tools/ic705_update.py --port socket://127.0.0.1:4520`.

Scenarios, each from POWER on to off:

| Scenario | Steps | Passes when |
|---|---|---|
| `start` | POWER; wait; hold POWER | APP.BIN runs (its image at 0x20100000, the CPU in it); `info` names the LVGL program; the radio ends in deep standby |
| `update` | cable in while it runs; `info`; `put` APP.BIN, `--boot`; `--run` | each command answers; the new program runs |
| `settings` | start, `boot`, `run` twice; hold POWER | `info`'s start count goes up by one each time; the radio ends in deep standby |
| `inputs` | MENU and M.SCOPE on the sub-CPU's ADC, the main dial, TWIN PBT, a touch | `log` has each key down and up and the touch down and up; the program's dial totals (`turned` in RAM, by its symbol) moved |
| `recover` | an undefined instruction (`--load`, `--go`), `run`; `hang`, `run`; hold POWER | BOOT.BIN comes back each time (its banner on `info`), APP.BIN after each `run` |

Each scenario prints its steps and PASS or FAIL, and keeps its screenshots
in `src/build/emu/shots/`. Times are waited in the radio's time where it
matters: the emulator's tick runs about five times slower than the wall
clock. It runs in WSL or Linux, with the patched QEMU built
(`build-qemu.sh`); a full run takes several minutes.

The scripts in `~/sdtest` that this replaces were one-off probes; what
they did that is worth keeping (QMP, POWER, deep-standby detection, the
update tool over the socket) is in `emu_test.py`.

## The tool

`tools/ic705_update.py` (pyserial needed) finds the port by its USB ID
`1209:0001` ("IC-705 homebrew", "IC-705 SD boot"): a COM port on Windows 10
and 11 (no driver), `/dev/ttyACM0` on Linux, `/dev/cu.usbmodem*` on macOS.
It waits for the port (30 s, `--wait`), so it can be started before the
radio:

```sh
python3 tools/ic705_update.py --ls                               # \IC-705
python3 tools/ic705_update.py src/build/app/APP.BIN --run       # new APP.BIN, start it
python3 tools/ic705_update.py src/build/BOOT.BIN --boot          # new BOOT.BIN, restart
python3 tools/ic705_update.py --shot screen.png                  # what the LCD shows
python3 tools/ic705_update.py --load t.bin@20600000 --go 20600000
python3 tools/ic705_update.py --cmd "md fcff770c 1" --cmd info   # any command
```

A file reaches the card only if its CRC-32 is right, and `BOOT.BIN` and
`APP.BIN` only with a valid header. On the radio an 8 KB file takes 0.2 s,
the screen 0.7 s, and the port is back 4 s after `boot`. With
`--port socket://127.0.0.1:4520` the tool talks to the emulator
(`ic705_emu.py --usb 4520`).

## Commands

Any terminal program works too; `help` lists them:

| Command | |
|---|---|
| `help` | this list |
| `info` | version, USB counters, when the host came, the card |
| `echo TEXT` | print `TEXT` |
| `ls` | the files in `\IC-705` |
| `put NAME SIZE CRC [DATE TIME]` | `SIZE` bytes after `ready` to `\IC-705\NAME`, CRC-32 in hex; over 1.5 MB (the staging area) the file goes to the card a megabyte at a time as it arrives, to clusters that become the file only if the CRC is right (`fat_stream_*`) |
| `rm NAME` | delete `\IC-705\NAME` (`fat_delete`) |
| `run` | hand the radio over to `APP.BIN` (`BOOT.BIN` only) |
| `boot` | start `BOOT.BIN` again from the card; it stays in remote mode |
| `off` | switch off (so does POWER held for 1 s) |
| `shot` | the screen: `shot 480 272 RGB565 N`, then `N` raw bytes |
| `load ADDR SIZE CRC` | `SIZE` bytes after `ready` into RAM at `ADDR` |
| `go ADDR` | call the code at `ADDR`; print what it returns |
| `md ADDR [COUNT] [8\|16\|32]` | memory or registers, read at that width |
| `mw ADDR VALUE [8\|16\|32]` | one write to memory or a register |

`load` takes only RAM nobody uses: `0x20010200` – `0x206FFFFF` and
`0x20800000` – `0x209EFFFF` (the frame buffer included), but not the
program running now (under `APP.BIN`: `0x20100000` to the end of its heap). Code called by
`go` gets `struct boot_api` (`src/include/bootapi.h`): `poll()` to keep the
port served, `write()` to print.

While the radio transmits, or is about to (`tx on`, the PTT, a digital
mode's terminator still to go out), `boot`, `restart`, `load` and `go` are
refused: `error: no restart while transmitting` (`src/remote/guard.c`).
From the jump on nothing of the program runs, and that includes what ends
a transmission. They work again once the radio receives. `put` is not
refused: a new `APP.BIN` on the card starts with the next `restart`.
`ic705_update.py` exits with status 1 when the radio refuses `--restart`,
`--run` or `--boot`.

A new command is a function `int cmd_x(int argc, char **argv)` and one line
in a table (name, how its arguments are written, how many it needs at
least, what it does): the common table in `src/remote/console.c` for both
programs, or the program's own in its `struct remote_config` (`run` and
`off` in `src/boot/main.c`; `off`, `crash`, `hang` in `src/rtos/remote_task.c`). The
console checks the number of arguments, lists the command in `help`, and
prints its usage when the function returns `CMD_USAGE`. The same structure
gives the banner, what `info` adds, and a callback for what happened
(progress, done, error) to show on the screen.

## Settings

An APP.BIN's own settings live on the card, never in the radio's EEPROM:
the stock firmware's settings and factory data there stay as they are, and
going back to the stock firmware changes nothing (`ic705/BOARD.md`, Settings
EEPROM). Calibration that the radio already has, such as the touch panel's,
is read from the EEPROM.

Two files in `\IC-705`, the same layout, written in turn:

```
SETTINGS.BIN, SETTINGS.BAK
  0   "IC705SET"
  8   u16 version     of the layout; a new field goes at the end
  10  u16 size        of the data after the header
  12  u32 count       saves so far; the higher one wins
  16  u32 crc32       of the data
  20  data            struct settings
```

- **Loading.** Both files are read; of those with the right magic, size and
  CRC the higher count wins. Data shorter than `struct settings` (an older
  layout) fills the front, the rest keeps its defaults; longer data (a newer
  layout) is cut. No good file: defaults.
- **Saving, only when the program stops.** Not on every change, to spare
  the card: when it switches off (`app_switch_off`) and when `boot` starts
  BOOT.BIN. They go to the file with the lower count, so a good copy stays
  on the card while the other is written. `fat_write` writes the new
  clusters first and points the directory entry at them in one sector, so a
  power cut leaves a file whole, old or new. Pulling the battery, a crash or
  the watchdog loses the changes since the last save, not the file.
- **One owner of the card.** The remote task opens the card, so it also
  loads the settings; the other tasks read and change a copy in RAM
  (`settings_get`, `settings_set`), under a critical section. Until the card
  is read they see the defaults. Switching off saves with the other tasks
  stopped, but not while a transfer is under way (the card is mid-write).
- **No card.** The defaults, and nothing is saved; `info` says so.

The first field is a start counter, so the files can be tested over the
remote link: `info` shows `settings: SETTINGS.BIN, started N times, saved M`.

### APP.BIN's other files

| File | |
|---|---|
| `LAYOUT.JSN` | the main screen's layout, in place of the built-in one (`src/ui/layout/README.md`) |
| `IDS.BIN` | the DMR ID database: OpenDMR's ODID format, made with [OpenDMR](https://github.com/va3bpf/OpenDMR)'s `tools/ids/id_db.py build -o IDS.BIN` (RadioID's user list, about 3.2 MB). Read a few sectors at a time, never loaded whole (`src/app/ids.c`). DMR and P25 calls show the caller's callsign, name and place from it; `ids [ID]` on the console looks one up |
| `CALLLOG.BIN` | the RX HISTORY, the last 100 digital voice calls (`src/app/call_log.c`): `"IC705LOG"`, u16 version, u16 entries, u32 CRC-32, then the entries newest first. Written 10 s after a change |
| `WIFI.TXT` | the Wi-Fi switch and network (`src/wifi/wifi.c`): text lines `WLAN=ON` or `OFF`, `SSID=`, `PASSWORD=` (WPA/WPA2; empty for an open network), `CONSOLE=ON` or `OFF` (the command line on TCP port 7050, `src/wifi/netcon.c`, and the web page on port 80, `src/wifi/web.c`: the console, the screen as it changes, touch, keys and dials; ON if missing), `CONSOLE_PASSWORD=` (asked for first; empty: none), `NAME=` (the radio's name on the network, found as NAME.local by mDNS; IC705 if missing), `POWER_SAVE=ON` or `OFF` (802.11 power save: less current, but slower and NAME.local is not found; OFF if missing), `TCI=ON` or `OFF` (receive-only TCI on TCP port 40001 while the console is on, `src/wifi/tci_server.c`: frequency, mode, S-meter and receive audio for SDR programs and WSJT-X; transmitting commands refused; no password, so OFF if missing); `#` lines are comments. Edit it on a PC, or on the radio (MENU > SET > WLAN Set), which writes it again after a change. The password is stored in plain text. Nothing is written to the Wi-Fi module's own flash |

## Source

```
src/
  Makefile
  include/     regs.h, board.h (the board's own, below), bootapi.h, errors.h
  board/       rza1.h (clock), ic705/board.h (memory map, LCD), ic705/build.mk
               (link scripts, load addresses), api.h and config.c (what a radio has)
  lib/         lib.c (memcpy, vformat, crc32), draw.c (boxes, text), font.h
  drivers/     sd.c (SDHI0), usb.c (USB0, CDC serial), lcd.c (VDC5, backlight),
               power.c (POWER key and LED, switching off)
  fs/          fat.c (FAT16/32, reading and writing)
  remote/      remote access, for any program: console.c (command line),
               transfer.c (put, load, shot), debug.c (md, mw, go),
               card.c (\IC-705, headers), restart.c and tramp.S (boot),
               guard.c (none of these while transmitting)
  boot/        BOOT.BIN: main.c (who gets the radio, starting APP.BIN), screen.c
  rtos/        FreeRTOS on this chip: vectors, GIC, tick, hooks, config
  gui/         LVGL on the LCD: lv_conf.h, lv_port.c, tiles.c (what changed, for the web page)
  app/         APP.BIN, the radio program: FreeRTOS, LVGL, the gui and power tasks
  ui/          the screens and the layout (ui/layout)
  dsp/         the SHARC program (DSPPROG.BIN)
  modes/       the digital modes; vocoder/ their vocoders
  wifi/        the Wi-Fi module: nwp.c (pins, RSPI1), wifi.c (the task, WIFI.TXT),
               netcon.c (the command line on TCP port 7050), web.c and
               web_page.html (the web page on port 80: front panel, screen,
               receive audio, console), tci.c and tci_server.c (receive-only
               TCI on port 40001),
               port/ (TI's host driver's porting header)
  third_party/ FreeRTOS-Kernel, LVGL, TI SimpleLink host driver, fetched by make
tools/
  ic705_update.py
  tci_rxcap.py   the receive audio over TCI into a WAV file; frequency, mode, S-meter
```

A program is linked from its own directory and whatever it needs of
`lib`, `drivers`, `fs`, `remote` and `rtos` (see the `Makefile`).

## Memory

| Address | Use |
|---|---|
| `0x20010200` – `0x206FFFFF` | `APP.BIN` (linked at `0x20100000`; the program with its heap ends near `0x20191000`), code sent with `load` |
| `0x20700000` – `0x207FFFFF` | `BOOT.BIN` |
| `0x20800000` | the LCD frame buffer |
| `0x20840000` – `0x209BFFFF` | received files (at most 1.5 MB whole; a bigger `put` passes through a megabyte at a time) |
| `0x209C0000` | the copy loop for `boot`, and at `+0x100` the word that keeps the new `BOOT.BIN` in remote mode |
| `0x209F0000` – `0x209FFFFF` | the stack (top `0x20A00000`); under FreeRTOS the SVC stack at the top, IRQ below `0x209F4000`, abort and undefined below `0x209F2000` (tasks have theirs in the heap) |

`boot` cannot load the new `BOOT.BIN` over itself while it runs from there:
it checks the file in the staging area, stops USB, copies a few words of
copy loop (`src/remote/tramp.S`) to `0x209C0000` and jumps there; the loop
copies the image to `0x20700000` and starts it. Nothing is reset: a reset
(the watchdog) would bring up the stock firmware, as the hook starts the
card only after a press of POWER.

## The path to the socket

Service manual p87 (MAIN UNIT 8/8):

```
USB socket ─ MAX14656 ─ TUSB2046 hub ─┬─ port 2: main CPU USB0 (USB_0P/0M, VBUS0)
                                      └─ port 4: PCM2901 audio codec
```

- `P3_9` (VBUS) is the socket's VBUS: low with a cable in.
- `P7_13` (UPWS), output high, switches the hub and codec supply
  (USB3R3V, from the always-on H3R3V) through Q1191/Q1192. The stock
  firmware switches it on only while `P3_9` is low; so does this.
- The TUSB2046 is a USB 1.1 hub, so USB0 runs at full speed: 12 Mbit/s,
  64-byte bulk packets.
- USB0's VBUS0 pin gets power from the hub's port 2, once the computer has
  set the hub up. Only then is D+ pulled up.
- The MAX14656 (charger detection and the D+/D- switch, on RIIC1) needs no
  set-up: the stock firmware never addresses it.

## USB0

`src/drivers/usb.c` drives USB0 in function mode, polled, no interrupts or DMA. The
start-up is the stock firmware's, read in the emulator: STBCR7 bit 1
cleared, `BUSWAIT = 3`, `SUSPMODE = 0`, `SYSCFG0.UPLLE` (48 MHz from
USB_X1), 1 ms, `SUSPMODE.SUSM`, `SYSCFG0.USBE`. The hardware answers
SET_ADDRESS itself.

| Pipe | Endpoint | Use |
|---|---|---|
| DCP | 0 | control |
| 1 | 0x01 bulk OUT | data from the computer |
| 2 | 0x82 bulk IN | data to the computer |
| 6 | 0x83 interrupt IN | CDC notifications (never sent) |

What the chip wants, found on the radio (the first version enumerated in the
emulator but not on the radio: Windows reported "Code 43"). The stock
firmware's register writes, traced in the emulator, showed most of it:

- **The last bytes of a packet.** The CFIFO port is used in 32-bit mode
  (`CFIFOSEL.MBW`). A narrower write goes to the port's top end: two bytes as
  one 16-bit write at `CFIFO + 2`, one byte as an 8-bit write at
  `CFIFO + 3`. Bytes written at `CFIFO + 0` or `+ 1` arrive wrong. Three
  bytes as 16 then 8 bits are not taken either; for them the port is
  switched to 8-bit mode, the three bytes written at `CFIFO + 3`, and back.
  Which of four ways works for three bytes was found by trying them in turn
  on the radio while Windows asked again and again.
- **DATA1.** A control transfer's data stage starts with DATA1, and after a
  SETUP the hardware leaves the toggle to the driver: `DCPCTR.SQSET` with
  `PID = BUF` (`0x0081`), as the stock firmware and Linux's `renesas_usbhs`
  do it. Without it the host drops the first packet as a repeat.
- **One packet after another.** After a packet the driver waits for the
  pipe's BEMP (buffer empty, sent) or BRDY (data in), clears it, and
  selects the pipe in `CFIFOSEL` again before the next access. FRDY alone,
  without selecting again, does not come back; after selecting it takes a
  few microseconds.
- **BRDYENB, BEMPENB.** The status bits of a pipe are set only while it is
  enabled there (`INTENB0` stays 0, so nothing interrupts the CPU).
- **Buffers.** Buffers 0 to 3 are the DCP's; pipe 6 uses buffer 4, as in
  the stock firmware. No `SHTNAK` on the OUT pipe: it would set the pipe to
  NAK after every short packet.

`qemu/ic705/usbf.c` now holds the emulator to these rules (the toggle, the
byte lanes, the enables), and the stock firmware still enumerates through
it. `USBF_TRACE_FIFO=1` logs every USB0 register write and FIFO access.

## Tested

On a real IC-705 with Windows 11, version 0.5: switched on with the cable
in and the tool waiting, the host had the port set up after 1.07 s and the
tool opened it at 1.18 s: remote mode. `info`, `ls`, `put` of `APP.BIN` and
`BOOT.BIN`, `shot` (0.7 s), `help`, `md`, `boot` (port back after 1 s, in
remote mode) and `run` work, the "starting ..." line reaching the tool
before the port goes. Version 0.4 had `load` with `go` and `mw` working the
same way.

In the emulator: without a cable `APP.BIN` starts at once; with the cable
in remote mode comes up (the emulator's host opens the port as soon as it
has set it up); `put`, `load`, `go`, `md`, `mw`, `shot` and the usage
messages work; after `boot` it stays in remote mode; `run` hands over to
`APP.BIN`; POWER held switches off from both.

Version 0.6 with the FreeRTOS `APP.BIN`, in the emulator: the program
starts without a cable; with the cable plugged in while it runs, `info`,
`help`, `ls`, `shot`, `load` with `go`, and `put` of both files work from
the remote task, `load` into the program itself is refused; `--boot` brings
up `BOOT.BIN` in remote mode, `--run` the new `APP.BIN`; POWER held
switches off. The emulator's OSTM runs on QEMU's virtual clock, about 5
times slower than the wall clock, so there "held for 1 s" takes about 5 s
and the uptime runs slow; on the radio the tick is exact.

On the radio, version 0.7: `crash` and `hang` in the FreeRTOS
programs bring back `BOOT.BIN` with the reason on its screen, and `--run`
starts the program again. The LVGL program (414 KB, sent in 1.7 s) draws
its screen with the caches off; a round of `lv_timer_handler()` takes at
most 12 ms.
