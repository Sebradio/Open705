# FPGA tools

Everything runs in WSL (Ubuntu-22.04) and installs into `~/fpga` with no
root. The installers live in the repo's `private/fpga/`. That folder goes
to gitea only, never to GitHub.

| Tool | Version | Use | File in private/fpga |
|---|---|---|---|
| OSS CAD Suite (YosysHQ) | 2026-03 build | Verilator 5.055 (simulation, lint); also Icarus, Yosys, GTKWave, unused | `oss-cad-suite.tgz` |
| cocotb | 2.1 | Python testbenches | from pip |
| Quartus Prime Lite for Linux | 25.1std | synthesis, fit, timing, `.rbf` | `QuartusLiteSetup-25.1std.0.1129-linux.run` (from `qinst-lite-linux-25.1std-1129.run`) |
| Cyclone 10 LP device files | same version as Quartus | the 10CL025 | `cyclone10lp-25.1std.0.1129.qdz` |

## Getting Quartus

Intel moved Quartus to Altera, and its old direct links now land on a
sign-in page. Download the two files by hand from Altera's "Quartus Prime
Lite Edition Design Software Version 25.1 for Linux" page:
- the Lite installer, `qinst-lite-linux-25.1std-1129.run` (126 MB);
- under Devices, `cyclone10lp-*.qdz`.

Put both in `private/fpga/`.

The page offers only `qinst`, a small online installer. `setup.sh` runs it
with `~/fpga/dl` as its download folder: it reuses the `.qdz` there and
downloads the full `QuartusLiteSetup-25.1std.0.1129-linux.run` (1.85 GB).
Copy that back to `private/fpga/` once: from then on `setup.sh` installs
from it with no network. All three files are kept in git LFS on gitea.

## Install

```
powershell -NoProfile -ExecutionPolicy Bypass -File fpga\setup.ps1
```

It copies `private\fpga\*` and `fpga\setup.sh` to `~/fpga` in WSL (never
through `/mnt/e`), then runs `setup.sh`:
- unpacks the OSS CAD Suite;
- installs cocotb;
- installs Quartus unattended into `~/fpga/quartus`.

It ends by printing the versions. In WSL, `. ~/fpga/env.sh` puts the
tools on PATH.

## Simulate

```
powershell -NoProfile -ExecutionPolicy Bypass -File fpga\sim.ps1 [test]
```

It mirrors `fpga\` to `~/fpga/src` in WSL and runs `make` in `sim/`:
first `verilator --lint-only -Wall` on every top module (`make lint`),
then each testbench on Verilator. cocotb is the system python3's (pip,
`~/.local`), not the suite's: the suite's is built for a newer glibc than
Ubuntu 22.04's, and Verilator models do not link against it, so
`~/fpga/env.sh` puts the suite last on PATH. Each block in `fpga/rtl` has a
`test_<block>.py` in `fpga/sim`.

The FPGA's hard blocks are Quartus's, not ours: `altpll` (the PLL) is
instantiated with parameters, and Quartus picks the counters. Verilator
does not know it, so `fpga/sim/altpll.sv` stands in: it passes its input
through, and a testbench drives the input at the output's frequency.
Quartus compiles only `fpga/rtl` and never sees it.

## Language

SystemVerilog (`.sv`), only the synthesizable part that Quartus Lite
takes. Quartus Lite is Quartus Standard, whose SystemVerilog is older than
Verilator's. Found so far:
- `for (genvar i = 0; ...)` outside a `generate` block is a syntax error
  in Quartus: declare `genvar i;` and loop inside `generate`.
- A register's power-up value goes in its declaration
  (`logic [7:0] n = '0;`). The FPGA sets it at configuration. Verilator's
  PROCASSINIT warning about it is switched off in `make lint`; an
  `initial` block instead trips its MULTIDRIVEN warning with `always_ff`.
- Comparisons with a constant: give the constant the counter's width
  (`localparam logic [W-1:0] LAST = W'(N - 1);`), or `-Wall` warns.

## Bitstream for our loader

Checked 2026-12-13 with Quartus 25.1 against stock's FPGA.BIN (cut from
705E140.dat by `tools/dsp_split.py`):

- Stock's FPGA.BIN is a `.rbf` with **each byte's bits reversed**. Both
  start with 32 bytes of FF. The first data bytes are `6A F7 F7 ...` in a
  `.rbf` and `56 EF EF ...` in FPGA.BIN, because our loader sends each
  byte MSB first and passive serial wants it LSB first. There is no other
  header.
- It must be **compressed**: `quartus_cpf -c -o bitstream_compression=on
  x.sof x.rbf`. The loader sends at most `FPGA_MAX` (0x80000, 512 KiB).
  A plain 10CL025 `.rbf` is 718,569 bytes. A compressed test design is
  205,824 bytes, and stock's is 348,812.
- Device: `10CL025ZU256I8G`. A test compile of `audio_clocks.sv` passes
  with no errors.

## Build

```
python fpga\build.py listen
```

It compiles the top module `fpga/rtl/<design>.sv` with Quartus in WSL
(`~/fpga/build/<design>`), and writes `fpga/build/<design>/FPGA.BIN` with
the fit and timing reports next to it. The top module's ports name the
pins: a net of `pins.csv` (`FRM`) or `X_<ball>` (`X_T8`) for a pin with no
net name. Timing constraints: `fpga/quartus/<design>.sdc`.

It checks the pins twice, and makes no FPGA.BIN if either check fails:
- before Quartus: an output only on a pin `pins.csv` has as `out`;
  nothing on power, unused, configuration or JTAG pins;
- after the fit, in Quartus's report: every pin that is driven is one of
  the design's outputs, on its ball; no configuration pin drives anything
  after configuration; unused pins are inputs with weak pull-ups.

The second check matters. Quartus's default for DCLK after configuration
is "as output driving ground", and DCLK (H1) is RBT_CK, which the ARM
drives as RSPI4's clock to the image flash. `build.py` sets it as a
regular pin, so unused, so an input.

To try it on the radio (step 2 of PLAN.md):

```
python tools\ic705_update.py fpga\build\listen\FPGA.BIN=FPGATEST.BIN
```

then on its command line `fpga try`, `fpga read`, `fpga stock`.

## Reading the schematic

`fpga/tools/sm` made the pin table (`docs/fpga/PINS.md`) from the
service manual's PDF, which is not in this repo. They run in WSL with
poppler-utils (`pdftotext`, `pdftocairo`, `pdftoppm`):

```
pdftocairo -svg -f 83 -l 83 sm705.pdf p83.svg
pdftotext -bbox -f 83 -l 83 sm705.pdf p83.html
python3 trace.py p83.svg p83.html > p83.trace   # every ball: its net and the words on it
python3 make_pins.py p83.trace p83.html > pins.csv
python3 words.py p83.html x0 x1 y0 y1           # the words in a box (PDF points)
python3 segs_near.py p83.svg x0 x1 y0 y1        # the wire segments in a box
bash crop.sh 83 x0 y0 x1 y1 name [dpi]          # a region as name.png, to check by eye
```
