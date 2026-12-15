# Our own FPGA: development plan

Draft, 2026-12-13.

We write a new design for IC521 (Intel Cyclone 10 LP 10CL025) from
scratch. First we get the tools, then we start with a design that does
almost nothing, and then we add one function at a time. After each step
the design is loaded on the radio and tested before the next step starts.
Stock's bitstream is never read or reused.

## 1. Tools

| What | Tool | Use | To do |
|---|---|---|---|
| Synthesis, place and route | **Quartus Prime Lite** (free; Cyclone 10 LP is supported) | compile Verilog to a bitstream; timing analysis; `quartus_cpf` makes the `.rbf` | install the Linux version in WSL; check that the 10CL025 device files are included |
| Device data | Intel's 10CL025 pin-out file, the Cyclone 10 LP handbook and datasheet | ball list, bank voltages, PLLs, passive serial configuration | download; read the package and speed grade off the chip |
| Board data | the IC-705 service manual (main unit, IC521 and its neighbours) | which net is on which ball | make the pin table (step 1) |
| Language | **SystemVerilog**, the synthesizable part that Quartus Lite takes (`logic`, `always_ff`, `always_comb`, `enum`, `struct`, `package`; no `interface`, no classes) | | |
| Simulation | **Verilator**, with **cocotb** (Python testbenches); `verilator --lint-only -Wall` on every top module | test each block before it goes on the radio | install in WSL |
| Models | Python + numpy | bit-true models of the filters, NCO and so on, to check the simulation | |
| Loading | our loader (`dsp_start()` in `src/drivers/dsp.c`) and `tools/ic705_update.py FPGA.BIN` | put a new image on the card over USB, then restart | none: it already works (stock's FPGA.BIN is loaded from the card) |
| Debug | our own SHARC program: it already copies SPORT streams to the ARM (`scope raw`, `scope dv`) | see what the FPGA sends | add a debug mux in the FPGA (step 5) |
| Debug, if possible | USB-Blaster + SignalTap (needs JTAG) | look at internal signals live | look for JTAG pads on the board; optional |

The build runs from the command line (`fpga/build.py` calls `quartus_sh`)
and turns the `.rbf` into FPGA.BIN in the bit order our loader sends (each
byte MSB first). `build.py` will call it.

Repo layout:

```
fpga/
  rtl/        SystemVerilog sources (.sv), one file per block
  sim/        cocotb testbenches
  model/      numpy models
  quartus/    project, .sdc timing constraints, pin assignments (from pins.csv)
  pins.csv    the pin table
  build.py
docs/fpga/    this plan, the pin table explained, the register map (REGS.md)
```

## 2. Rules

- **No pin is driven until we know what it is.** A pin driving against
  another output can damage the board. Every output is checked against
  the pin table first. Unused pins: input, weak pull-up.
- **There is always a way back to stock.** Stock's bitstream stays in the
  image flash. The loader already falls back to it if ours does not
  configure. Step 2 adds a key held at power-on that loads stock's.
- **Simulate first, then the radio.** Every block passes its testbench
  before it is compiled for the radio.
- **Compare with stock.** For each function, stock's FPGA on the same
  signal is the reference.
- The ARM, the SHARC and the FPGA are all ours. So the words between them
  (the register map) are ours to define. Early on, the SPORT formats stay
  as stock's, so the current SHARC code runs without changes.

## 3. Steps

Each step lists what is added and when it counts as done.

### Step 0: Tools working (a few days)

- Install Quartus Lite, Verilator and cocotb in WSL.
- An empty project for the 10CL025 (right package) compiles to an `.rbf`.
- A small block (a counter) passes a cocotb testbench.
- `fpga/build.py` produces FPGA.BIN.

**Done when:** one command goes from Verilog to FPGA.BIN.

### Step 1: The pin table (1–2 weeks, no hardware)

- From the service manual: for every IC521 ball, the net, the chip at the
  other end, the direction, and the bank voltage.
- From the datasheets of the chips around it: the ADC, the DAC, the
  codecs, and the clock sources.
- Result: `fpga/pins.csv` and `docs/fpga/PINS.md`. The Quartus pin
  assignments are generated from them.

**Done when:** every ball is listed, and you have reviewed the table.

### Step 2: A design that only listens (days)

- `fpga/rtl/listen.sv`: it counts the edges on the 27 hidden pins (and on
  three front-unit lines, as a check) and drives only FRM, to answer the
  ARM. That answers open questions 1 and 2 of PINS.md without a probe.
- Our image is tried by hand, not at power-on: the radio starts with
  stock's FPGA as always. Then the command line (`fpga`, in
  `remote/dsp_cmd.c`):
  - `fpga try` stops the receiver, holds the SHARC in reset and
    configures `\IC-705\FPGATEST.BIN`;
  - `fpga read` reads the counts twice by GPIO (DSPCS, DSPR and DSPCK:
    select, load and clock; the bits come back on FRM, P2_9) and prints
    each pin's rate and level;
  - `fpga stock` configures stock's FPGA from the image flash and boots
    the SHARC again. Switching off and on does the same.
- So no fallback key is needed yet. It moves to step 13, when ours
  becomes the one loaded at power-on.

**Done when:** our image configures, `fpga read` returns its ID, and the
hidden pins' rates are in PINS.md.

### Step 3: Clocks (days)

- PLL from the board's reference → MCLK, BCLK, FRM (48 kHz frames).
- The ARM counts FRM edges on P2_9.

**Done when:** the ARM measures FRM at 48 000 Hz.

**Done (2026-12-14):** `fpga/rtl/clocks.sv`. The TCXO's 64.512 MHz comes
in on T9, a PLL makes MCLK = × 4/21 = 12.288 MHz (Quartus chose M 8, N 1,
K 2, C0 42: VCO 1032 MHz), and `audio_clocks.sv` divides it. `fpga frm`
(interrupts off, edge to edge) reads 48 001.8 Hz by the ARM's clock, which
runs 31 to 37 ppm fast: 48 000 Hz by the TCXO.

### Step 4: The SHARC boots (1 week)

- An RSPI3 slave (selected by DSPCS) that takes the boot word.
- On that word, RSPI4 (the image flash) is passed through to the SHARC's
  boot SPI.
- The first registers: version and scratch (`docs/fpga/REGS.md`).

**Done when:** the radio boots with our FPGA, the SHARC runs our program,
the speaker plays a tone from the SHARC, and the ARM reads our version.

**Done in part (2026-12-14):** `fpga/rtl/boot.sv` = clocks.sv and
`sharc_boot.sv`, the boot switch. `fpga try` then `fpga sharc`: our SHARC
program (DSPPROG.BIN, 41 640 bytes) boots through it in 130 ms, runs (P7_7
high) and answers its versions, `DSP1` `0000`, as with stock's FPGA.
What was learned on the way:
- RSPI3 raises DSPCS after every byte (SPCMD0's SSLKP is 0): the switch
  keeps the last 32 bits across selects.
- The SHARC's pins at reset (the HRM's "DPI Default Routing"): DPI_P01
  MOSI = RBT_DO_IF, P02 MISO = RBT_DI_IF, P03 SPICLK = RBT_CK_IF, P04
  SPI_DS = RBT_CS_IF.
- Stock's SHARC program, booted from the flash (`dsp boot`), runs too but
  answers its versions with `F0000000`: it reads its tags from the flash
  once it runs, as the SPI master, and stock's FPGA must then pass the
  flash to it (its MISO driven from RBT_DI). We never run that program:
  not built.

Left for later:
- The tone: the SHARC's path to the codecs is not traced yet, and our
  SHARC program plays nothing by itself; with step 5's test patterns.
- "The ARM reads our version": no line from the FPGA reaches the ARM's
  RSPI3 (its MISO, DSPX, comes from the SHARC). It needs a line first;
  moved to step 5, with the debug path.

### Step 5: Debug path and test patterns (1 week)

- Counters and a sine on SPORT4A, SPORT4B and SPORT3A.
- A debug mux: any internal signal onto a spare SPORT slot.
- A snapshot buffer in block RAM: catch a burst, read it out slowly.
- Our version, from step 4: a way for the ARM to read the FPGA.

**Done when:** the SHARC receives the patterns bit for bit, and a
snapshot reaches the PC.

**Patterns done (2026-12-14):** `fpga/rtl/patterns.sv` = step 4's boot
switch and clocks, and `sport_out.sv` (I2S, our SHARC program's format)
on the three lines:
- SPORT4A (DFR_RXIF): slot 0 the frame count, slot 1 our ID `4C5305`.
  `fpga try`, `fpga sharc`, then `scope ssif 5` and `scope raw` (the
  SHARC's copy of SPORT4A to the ARM): `0e7a3600 4c530500 0e7a3700
  4c530500 ...`, the count one up a frame, the ID exact. So the ARM reads
  our FPGA through the SHARC: step 4's "the ARM reads our version".
  `fpga check 4` checks every word on that path for 4 s: 193 882 frames,
  the count one up every time, the ID right every time, no DMA restart.
- SPORT4B (DFR_WFM): a 1 kHz sine. In WFM our SHARC program plays it: the
  speaker gave a steady 1 kHz tone (heard by the user). Step 4's tone.
- SPORT3A (DFR_SCIF): the count and its complement; not looked at on the
  radio yet (the band scope's FFT eats it).

Still open in this step: the debug mux and the snapshot buffer. They are
needed once there is something inside worth looking at (step 7's raw ADC
samples), so they come with step 7.

### Step 6: C5517 boots (days)

- Pass the boot data through to the DV DSP's boot SPI.

**Done when:** the DV DSP answers its version request.

**Skipped (2026-12-14):** our firmware never uses the C5517. The digital
voice modes and their vocoders run on the ARM (docs/ic705/DSP.md, "Our
program"); nothing of ours boots or talks to the C5517, so this step
would show nothing. The SHARC already runs with our FPGA without it
(step 4). Back to it only if the C5517 is ever wanted.

### Step 7: Raw ADC samples (1–2 weeks)

- The ADC data interface, with timing constraints: the AD9266's eight
  DDR lines (bank 3) taken on both edges of its DCO (T8), 16-bit samples
  at 64.512 MSPS.
- Snapshots: a burst of samples into block RAM, sent out slowly on
  SPORT4A (step 5's path: the SHARC passes it on to the ARM's SSIF5),
  then the next burst. No command from the ARM is needed: each burst
  starts with a marker.
- `fpga snap` on the ARM; a script on the PC draws the spectrum,
  0–32.256 MHz (real samples at 64.512 MSPS).
- The bit order first: which ball carries which bits cannot be told from
  edge counts. The AD9266's own test patterns (register 0x0D, "user
  input") give known words; the SHARC writes the ADC (it is its SPI
  master), so our SHARC program gets a debug word for that.

**Done when:** known stations show up at the right frequencies, with a
clean noise floor.

**Done (2026-12-14):** `fpga/rtl/adc_snap.sv`: `pll_dco.sv` (a second
PLL, the DCO 90° later), `adc_in.sv` (both halves, unsorted), and
`snapshot.sv` (4096 samples in block RAM, then out on SPORT4A in about 43
ms, 23 a second). `fpga snap` and `tools/fpga_snap.py`: the bit order
(docs/fpga/PINS.md, "The bit order") and spectra. On 80, 40, 30, 15 and
10 m the passband of the band filter sits round the frequency tuned, the
floor outside is flat at about −105 dBFS (4096 points), and 10 MHz shows
the 19 m broadcast band at 15.1–15.8 MHz. Single stations are not told
apart at 15.75 kHz a bin; step 8's narrow receiver does that.
[step7_bands.png](step7_bands.png): the five bands.

Found on the way:
- Timing: the DCO is not on the dedicated input of the PLL Quartus gives
  it (Critical Warning: "not fully compensated"), but the analysis with
  the real routing still has 2.7 ns of setup and 0.28 ns of hold margin.
- The ADC's SPI does not reach the ADC through our FPGA (PINS.md); so
  its test patterns could not be used, and the bit order came from real
  signals instead. Open: what stock's FPGA does for it.

### Step 8: Receive on HF (3–4 weeks)

- NCO + mixer + CIC + FIR filters, down to 48 kHz IQ on SPORT4A, in
  stock's format.
- Tuning as stock's FPGA gets it: from the sub-CPU's front-unit serial
  (FP_*), in Hz (below).
- Our SSB, AM and FM code on the SHARC runs unchanged.

**Done when:** on every HF band, the noise floor, sensitivity and tuning
match stock's, and no new spurs show.

**Done in part (2026-12-14):** `fpga/rtl/hf_rx.sv`. At the ADC's clock:
`adc_sort.sv` (the samples' bits in order), `fp_freq.sv` (the frequency
from FP_*), `ddc_mix.sv` (NCO, a 4096 × 18-bit cosine table, and the
mixer), two `cic.sv` (5 stages, ÷336 to 192 kHz), `fir.sv` (128 taps, ÷4
to 48 kHz, flat to 18 kHz, 90 dB down from 30 kHz), then `to_frames.sv`
into the SPORT frames. `fpga/model/ddc.py` is the same chain in numpy
and makes the two tables (`rtl/*.hex`); every block's testbench matches
it bit for bit, and `test_hf_rx.py` puts a tone through the whole design
(3 kHz above comes out at −3 kHz, mirrored as stock's, with the gain
expected to 0.01 %). 2554 logic elements, 82 kbit of block RAM, 20
multipliers; the ADC's clock closes at 67.6 MHz (slow corner).

On the radio (`fpga try`, `fpga sharc`):
- **Tuning below 100 Hz.** Stock's FPGA tunes in 1 Hz steps that the
  SHARC never hears: 10.001500, .550 and .590 MHz send the same `13` word,
  and a carrier in stock's I/Q moved by 49.0 and 89.9 Hz. The rest of the
  frequency goes ARM → sub-CPU → FP_* → FPGA (docs/ic705/DSP.md). Ours
  takes it the same way, and moved the same: 90.2 Hz.
- **Sound.** On 5 and 10 MHz (WWV) and on medium wave (680, 685, 740
  kHz) by ear. At 740 kHz, our SHARC program on both, the USB sound card
  recorded −33.0 dBFS on ours and −32.9 dBFS on stock's FPGA.
- After `fpga sharc` and `fpga stock`, `radio_sub_resend()` makes the
  sub-CPU send the frequency again (1 Hz up, then back): it sends only
  on a change, and a freshly configured FPGA has not heard it.

Open:
- The levels in the I/Q against stock's on the same signal (the gain
  after the CIC), and the spurs, band by band.
- Medium wave is about 70 dB weaker in the I/Q with our SHARC program
  (either FPGA) than with stock's: stock's SHARC sets something there
  (a pad, the ADC) that ours does not. Not the FPGA.
- `fpga stock` often fails to load our SHARC program through stock's
  FPGA (RSPI transfer timed out) and falls back to the program in the
  flash; a normal start does not.

### Step 9: WFM mono (1 week)

- A wide DDC and an FM discriminator; mono audio on SPORT4B as stock.

**Done when:** broadcast FM sounds as it does with stock.

**Done (2026-12-14):** `fpga/rtl/wfm_rx.sv`: step 8's receiver, and from
the same mixer a second chain: two `cic.sv` (÷84 to 768 kHz), `fir.sv`
as the channel filter (64 taps, flat to 100 kHz, 88 dB down from 150
kHz), `fm_disc.sv` (each sample's angle by CORDIC, 24 steps, and its
change: ±2^31 = ±384 kHz), doubled and clipped (full scale ±192 kHz, as
stock's), then `fir.sv` as the audio filter (256 taps, ÷16 to 48 kHz,
flat to 15 kHz, 83 dB down from 33 kHz) onto SPORT4B slot 0; our SHARC
program does the de-emphasis and the 15 kHz low-pass, unchanged.
`fpga/model/wfm.py` is the chain in numpy; `test_fm_disc.py` matches it
bit for bit, `test_wfm_rx.py` demodulates a 1 kHz tone at 75 kHz
deviation (level as expected to 0.6 %, the rest 43 dB down). 4953 logic
elements, 112 kbit of block RAM, 32 multipliers; the ADC's clock closes
at 68 MHz.

On the radio (100.7 MHz, our SHARC program on both FPGAs): the USB sound
card recorded −16.8 / −16.9 dBFS on ours, −17.0 / −16.6 dBFS on stock's,
and by ear the same. The scale came from the 19 kHz pilot and the audio
in SPORT4B (the SHARC's probe word `7C 02 0001`, `PROBE_WFM`): at ±384
kHz ours was about 6 dB below stock's, so ±192 kHz. Our pilot is 3 dB
above stock's: stock's FPGA filters it more (our SHARC removes it).

**Step 8's level, set on the way:** on the same signal (a HackRF carrier
on 7.150 MHz, our SHARC program on both) step 8's I/Q was 8 dB below
stock's. The CIC drops one bit less (>>> 35) and the FIR has 2 dB of
gain (`ddc.py` `HF_GAIN`): now 0.6 dB above stock's carrier and 1 dB
above its floor, inside what two readings of ours differ by.

### Step 10: All bands (1–3 weeks)

- Whatever 50/70/144/430 MHz need (from the pin table and the frequency
  plan).

**Done when:** step 8's checks pass on every band.

**Seen on the way (2026-12-14):** 200–400 MHz, which stock does not
receive, is open in `radio.c` (band record 27, the 144 MHz path). With a
HackRF carrier (stock's FPGA, our SHARC program): heard to 215 MHz, the
gain falling about 8 dB every 5 MHz from 203 MHz (carrier and floor
together: 200 MHz −56 dBFS, 210 −70, 215 −78); from 220 MHz to 399 MHz
nothing, and the floor 20 dB lower, so the whole path stops there (the
front end's oscillator or the sub-CPU, not looked at yet); 430 MHz as
usual.

### Step 11: Band scope, any width (2–3 weeks)

Stock's scope goes to ±500 kHz (1 MHz), in bursts on SPORT3A (1024
samples every 33 ms, docs/ic705/DSP.md). The ADC sees 0–32.256 MHz all the
time, so ours shows any width the user asks for, up to all of it. The
front end's band filter is chosen as before (by the frequency tuned, the
ARM's algorithm unchanged); outside its passband the scope shows the
noise floor, as it is.

- A third NCO and mixer at the window's centre, a CIC whose decimation R
  (1 .. 16384: 64.512 MHz .. 3.9 kHz) is set while it runs, and the newest
  1024 samples every 1600 frames on SPORT3A in stock's format, so the
  SHARC's FFT stays as it is.
- The window keeps its width: in CENTER, when it would reach below 0 or
  above 32.256 MHz it is pushed back in, the station off its centre (the
  screen says so). From 25 MHz up the front end mixes the band down to
  about 25 MHz, and the window is pushed in in the ADC's terms; how wide
  the front end's IF lets through is seen on the screen.
- The ARM tells the FPGA and the SHARC with our own words on RSPI3, which
  the FPGA hears as well as the SHARC.
- The UI: the SPAN key steps on past ±500k to ±1M, ±2.5M, ±5M, ±10M and
  FULL (0–32.256 MHz); a long press opens a panel: the presets, any width
  by MULTI, FULL, CENTER/FIX, FIX edges by keypad.

**Done when:** any span shows the stations where they are, at stock's
level where stock's goes; FULL shows 0–32 MHz; the narrow spans and FIX
look as with stock.

**Done in part (2026-12-14):** `fpga/rtl/rx_scope.sv`: everything of step
9 and
- `rspi_word.sv` (RSPI3's words, heard in the ADC's clock) and
  `scope_set.sv`: our words `16`/`17` (the window's centre as the ADC sees
  it, Hz, 25 bits), `18 ss RRRR` (R and the bits the CIC drops), `19` (the
  span, 100 Hz, for the SHARC);
- a third `ddc_mix.sv`, two `cic_var.sv` (4 stages, R and shift at run
  time, 74-bit registers);
- `scope_burst.sv`: a RAM of 4096, the newest 1024 sent; up to 144 kHz the
  writer goes on meanwhile, faster it is held while a burst goes. Q's sign
  turned: the SHARC's scope draws them not mirrored.
- Wide FM's SPORT4B now carries the whole composite at 192 kHz, four 16-bit
  samples a frame, for stereo and RDS in the SHARC later (`fir.sv`, 64 taps,
  flat to 60 kHz); `src/dsp/wfm.c` brings it to 48 kHz (47 taps, flat to
  15 kHz).
- `1A 00 00 01` tells our SHARC program it runs on our FPGA (SPORT4B's
  composite, the scope's 18/19 words); `fpga sharc` sends it, `fpga stock`
  goes back.
`fpga/model/scope.py` and `wfm.py`; `test_cic_var.py` (bit for bit),
`test_rspi_word.py`, `test_scope_burst.py` (fast and slow), and
`test_tb_rx_scope.py` with `sim/tb_adc.sv`, an ADC in Verilog for the long
run: the scope's carrier in its FFT bin, the composite's 19 kHz tone at
its level, 70 dB clean. 8101 logic elements; the ADC's clock closes at
67.5 MHz.

On the radio: the SPAN key's spans to FULL; at ±2.5M on 7.1 MHz the 40 m
filter's passband (6–8 MHz) stands above the floor, at FULL the same
around 7 MHz, the window pushed in ("<CENTER", the corners 0.000 and
32.256). The user found nothing wrong with the scope or with WFM through
the composite.

Later the same day:
- The level: with a HackRF carrier on 7.150 MHz (our SHARC program on
  both FPGAs) stock draws the carrier 20 dB higher for a span ten times
  narrower (its G); ours does the same now, and sits on stock's: carrier
  135 / 170 at ±500k / ±50k against stock's 130 / 170, the floor within 4.
- The SPAN popup (`src/ui/span_popup.c`, holding SPAN): the presets, any
  width by MULTI (1-2-5, or fine), FULL, CENTER/FIX, and in FIX the
  window's edges by a keypad. Popups now stack (`src/ui/popup.c`): the
  keypad lies on top of the SPAN popup, which stays in sight under it.

Open: V/UHF's scope (from 25 MHz up: what the front end's IF lets through).

### Step 12: Transmit (2–4 weeks)

- SPORT2A IQ → interpolation → NCO up-conversion → the DAC.
- Transmit only when the ARM enables it; a watchdog ramps to zero if the
  IQ stops. Test at low power into the dummy load first.

**Done when:** power, harmonics and spurs on every band are as stock's.

**Done in part (2026-12-14):** the DAC is an AD9706; its bit order came
from `dac_bits.sv` and the radio's FORL (docs/fpga/PINS.md, "The TX
DAC"). `trx.sv` is `rx_scope.sv` with `tx.sv`: `sport_in.sv` (SPORT2A),
`cic_interp.sv` (x1344 to 64.512 MHz), `tx_mix.sv` (I cos + Q sin at the
sub-CPU's frequency), 12-bit offset binary to the DAC; only below 25 MHz,
gated by the 00 word's transmit bit, with a 1 ms watchdog. Simulated
(`test_sport_in`, `test_tx`).

On the radio, into a dummy load at drive 20 (DAC 1 channel 0, a few
hundred mW), against stock's FPGA with the same SHARC program, seen with
the user's SDR (an SDRplay RSP1 in SDR++, its recorder driven over
rigctl) next to the load:

| Test | Stock's FPGA | trx |
|---|---|---|
| 7.2 MHz FM carrier | -32.8 dBFS, FORL 40, IDL 75 | -33.0 dBFS, FORL 37, IDL 74 |
| 7.488 MHz (the carrier's 10th harmonic, aliased) | nothing | nothing |
| 2nd and 3rd harmonics | below the noise | below the noise |
| 14.2 MHz FM | -26.0 dBFS, IDL 84 | -26.5 dBFS, IDL 81 |
| 3.6 MHz FM | -39.2 dBFS, IDL 79 | -39.6 dBFS, IDL 78 |
| USB two tones (700, 1900 Hz), 7E 02 7FFF | -39.4, -39.5 dBFS | -38.2, -38.3 dBFS |
| their IMD3, IMD5 | below the noise | below the noise |

A SHARC test IF of +1 kHz (7E 03) came out 1.05 kHz above the carrier:
the sidebands are the right way round.

Open:
**HF_FILS (C16) was the missing line** (later the same day). Left
floating, a transmission came out at random: fine, no RF, or IDL 419
with little forward power. Driven, it selects the DAC's path: 1 for HF,
0 for the 38.85 MHz IF (manual p76: TX IF amp Q291, 38.35 MHz high-pass,
39.35 MHz low-pass, mixer IC352) used from 25 MHz up. trx.sv now drives
it from the sub-CPU's word; 16 transmissions alternating 433.5 and 7.2
MHz were all right (FORL 33 / 36, IDL 72 / 74). From 25 MHz up the
sub-CPU's word is exactly where the DAC must go (the sub-CPU's program
at 0x080024CE: 25 162 000 Hz + the frequency's part below 1 MHz, the
local oscillator at the MHz part + 39.35 MHz; the receiver gets 8 192 Hz
more), so following it is right there too, with our word 1B's bit 4 as
the test switch that lets it through:

| | Stock's FPGA | trx |
|---|---|---|
| 433.5 MHz FM, drive 20 | 433.50020 MHz, FORL 36..41, REFL 10, IDL 75 | 433.50020 MHz, FORL 31..33, REFL 8, IDL 72 |
| 145.5 MHz | 145.50007 MHz, FORL 34, IDL 115 | 145.50007 MHz, FORL 27, IDL 108 |
| 28.5 MHz | no RF (with our ARM program) | 28.50001 MHz, FORL 15, IDL 69 |
| 50.5 MHz | no RF (with our ARM program) | FORL 12..16, IDL 69; frequency not measured |

Open:
- 28 and 50 MHz: stock's FPGA gives no RF there with our ARM program, so
  something on the ARM's side (the 25..75 MHz path's switches?) is
  missing; trx's power there is low.
- V/UHF power a little under stock's (FORL 27..33 against 34..41).
- AMS and NASBS (C15, G16): stock's FPGA drives them, ours leaves them
  with weak pull-ups (both read high; manual p86: AMS switches the ALC
  amplifier's feedback and a 1 uF capacitor, NASBS a MOSFET on the ALC
  node). With the DAC working, every combination (NASBS never high:
  that once lost the USB link, or the hub died by chance) gave the same
  FM and AM power: they are not what is missing.

**"The TX DAC is locked after power-up" was the C5517 holding BCLK**
(2026-12-14 evening to 2026-12-15). From power-on with only our FPGA
there was no RF (or, at random, rubbish: the IDL 419 of earlier), and
once stock's FPGA had been configured, even only for a moment with the
SHARC held in reset (`fpga try FPGA.BIN`), ours worked until the power
went. The DAC was not the cause:
- With only our FPGA after power-up the SHARC gets **no frames at all**:
  every SPORT's DMA index stands still (DB000071/72), the PLL is right
  (DB000068), SPCTL4 is set. Its replies to the ARM stuck after the
  first (arm.c ended a reply only once a frame had passed), which hid
  this as "SHARC writes that do not take".
- **BCLK (ARM P2_8) is held low**, FRM still runs (sampled with `md
  FCFE3208`). After stock's FPGA has run, BCLK toggles.
- The holder is the **C5517**. Its reset DRESDD (ARM P4_8) was left an
  input: it reads low, but the C5517 is not held in reset. It boots as
  SPI master from RBT_*_DV, which only stock's FPGA connects (to the
  image flash): booted, it lets go of BCLK until power-off; with our
  FPGA its boot fails and it holds BCLK low. Shown on the radio: P4_8
  driven low, BCLK runs; high, held; after a stock moment (BCLK
  running) one reset pulse on P4_8 alone makes it held again.
- With P4_8 driven low from power-up and only our FPGA: the SHARC runs,
  the DAC answers a read (version register 0x0D = 0x0D), the ADC too.
  The DAC's PIN/SPI/RESET needs nothing from us.

So the ARM holds the C5517 in reset (we do not use it: the vocoders run
on the ARM). Found with `spi_probe.sv` (our words 20, 21) and the
SHARC's read-back word `6B d n iiii` (answered by DB000070), which also
found **the ADC's SPI** (docs/fpga/PINS.md): stock's FPGA passes it on
to bank 2, CS on P2, SCLK on P1, SDIO on N1; the only one of 85 routings
tried that read the AD9266's chip ID, 0x78 (register 0x14: 0x81). The
DAC's SPI is direct (SDIO on D9).

**The formal version** (2026-12-15): the ARM holds the C5517 in reset
(`dsp_pins()`, P4_8 low); `trx.sv` passes the ADC's SPI on through
`adc_spi.sv` (P2, P1, N1; N1 let go after a read's instruction, the answer
on C9), drives HF_FILS by the frequency and transmits from 25 MHz up too;
the test words (1B..1F, 20, 21) are gone; APP no longer starts stock's
FPGA first. From power-up (the rails off 2 s, then only our FPGA): BCLK
runs, the SHARC's frames count, the ADC reads 0x78 / 0x81, the DAC 0x0D,
and the first transmission already gives RF. FM carrier, drive 20, 2 s
into the dummy load, the user's SDR (SDR++, recorded and analysed by a
script), our SHARC program on both FPGAs:

| | trx | Stock's FPGA |
|---|---|---|
| 3.6 MHz | +1 Hz, -44.3 dBFS, FORL 35 | +2 Hz, -43.8 dBFS, FORL 39 |
| 7.2 MHz | +4 Hz, -27.6 dBFS, FORL 35 | +3 Hz, -27.2 dBFS, FORL 39 |
| 14.2 MHz | +7 Hz, -19.1 dBFS, FORL 34 | +7 Hz, -18.8 dBFS, FORL 38 |
| 28.5 MHz | +13 Hz, FORL 14 | no RF, FORL 4 |
| 50.5 MHz | FORL 14 (out of the SDR's range) | FORL 4 |
| 145.5 MHz | +68 Hz, -25.1 dBFS, FORL 26 | +41 Hz, -21.6 dBFS, FORL 33 |
| 433.5 MHz | +204 Hz, -25.4 dBFS, FORL 32 | +220 Hz, -18.1 dBFS, FORL 37 |

HF matches stock's (level within 0.5 dB, the same spectrum); IDL 68..108
everywhere. 9721 logic elements, 444 kbit of block RAM (73 %), 56
multipliers. Open: V/UHF power 3.5..7 dB under stock's; 28/50 MHz.

**28 and 50 MHz were the ARM's front end, not the FPGA** (2026-12-15).
The ARM program had three faults from 25 MHz up:
- On 28 MHz the 40-bit frame for transmit kept byte 4's receive bit,
  so the mixing path was never switched to transmit.
- Records 19..24 (30..74.8 MHz) were driven as V/UHF. Their real set-up
  had never been read: the emulator's stock firmware refused those
  frequencies while its sub-CPU reported the diode-matrix model code as
  `00 00 00`.
- The 02 word kept its HF bit up to 30 MHz, where stock drops it from
  25 MHz.

The fixes follow stock in the emulator (docs/ic705/DSP.md, "Every band
record"). FM carrier at RF POWER 10 % into the dummy load, the user's SDR:

| | trx (our FPGA) | Stock's FPGA (with the flash SHARC) |
|---|---|---|
| 7.2 MHz | FORL 234, 1.20 W | FORL 245 |
| 28.5 MHz | +8 Hz, FORL 236, 1.22 W | +2 Hz, FORL 247 |
| 29.6 MHz | +15 Hz, FORL 234 | -1 Hz, FORL 246 |
| 50.1 MHz | +10 Hz, FORL 226, 1.14 W | +24 Hz, FORL 238 |
| 50.5 / 52 MHz | FORL 227 / 225 | |
| 145.5 / 433.5 MHz | FORL 116, 1.03 W / FORL 202, 1.05 W | |

Receive on 30..74.8 MHz, a HackRF carrier picked up by a wire on the
antenna socket, S-meter after the sideband filter: 50.2 MHz about S9+30
(stock S9+35), 70.0 MHz about S9+13 (stock S9+10). The HackRF is about
16 ppm low (the carrier lands 0.85 kHz low on 50.2 MHz, 1.05 kHz on 70),
which first made 70 MHz look 30 dB deaf in USB: tune by the carrier, or
use FM or AM, with an uncalibrated generator.

At the power table's drive the V/UHF power is right too. The "3.5..7 dB
under stock's" was measured at a fixed drive of 20. A line 1.2 MHz above
each carrier (up to +11 dBc) was the SDR's own: it sat 900 kHz above the
SDR's centre with either FPGA, also on 7.2 MHz, and was gone with the
centre moved.

### Step 13: Our FPGA is the default

- FPGA.BIN is ours; stock stays one key away: APP reads a key held at
  power-on and then configures stock's FPGA from the image flash.
- The checks of steps 3–12 become a list rerun before each release.


**Done in part (2026-12-14):** the radio starts on our FPGA when
`\IC-705\FPGATEST.BIN` is on the card (`src/app/main.c`, `dsp_files.c`):
it is read with FPGA.BIN and DSPPROG.BIN, the SHARC boots through it, and
the ARM tells the SHARC (`1A`). If ours does not configure or the SHARC
does not start on it, stock's FPGA.BIN is tried at once: the radio always
comes up. `fpga stock` still goes back to stock's while running; without
FPGATEST.BIN on the card the radio starts on stock's as before.

## 4. Afterwards: what we gain

- WFM stereo and RDS: a wide stream (192–250 kHz) to the SHARC. The FPGA
  makes the SPORT clocks, so the rate is ours to choose.
- A continuous wide band scope: a streaming FFT in the FPGA, no gaps
  between sweeps (step 11's is in bursts).
- A second receiver.
- Better filters, higher audio rates.

## 5. Risks

| Risk | Answer |
|---|---|
| A pin driven the wrong way | The pin table first; step 2 drives nothing; outputs added one group at a time |
| The ADC is too fast for the chip's speed grade | Read the grade in step 1; pipeline; timing constraints |
| No JTAG | The debug mux and snapshots (step 5) |
| Our loader does not take a Quartus image | Settled in step 2 |
| Open-source DDC code (openHPSDR) is GPL, the repo is MIT | Read it for ideas, write our own |
