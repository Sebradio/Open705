# IC-705 main DSP start-up, step by step

How to bring up the main DSP (SHARC ADSP-21478, IC202) and the FPGA
(Cyclone 10 LP, IC521) from our own ARM firmware. Each step was first read
in the stock firmware, then rehearsed in the emulator, then done on the
real radio (2026-12-09). The driver is `src/drivers/dsp.c`; the console
command `dsp` (`src/remote/dsp_cmd.c`) runs each step by hand.

DSP.md has the wider picture: all the parts and nets, the words sent after
start-up, and the emulator trace. This document covers only start-up, in
the order the steps must run.

| Tag | Source |
|---|---|
| [FW] | the stock firmware's code (E1.40 main, loaded at `0x20005000`; not distributed with this project) |
| [VM] | the emulator running the stock firmware |
| [HW] | measured on the real radio with our driver |
| [SM] | the service manual |

## Summary

| # | Step | Link | Done when |
|---|---|---|---|
| 1 | Pins and RSPI3 | GPIO | — |
| 2 | Configure the FPGA from the image flash, `0x180008` | RSPI4, P2 | CONF_DONE (P2_7) high |
| 3 | Boot word `02000030` | RSPI3 | — |
| 4 | Load the SHARC from the image flash, `0x040008` | RSPI4, P7 | P7_7 goes low |
| 5 | Run word `020000A0` | RSPI3 | P7_7 goes high |
| 6 | Start-up words, then six version requests | RSPI3 | replies match the flash tags |

On the radio, steps 2 to 6 take well under a second. The SHARC load itself
takes 173 ms [HW].

## The signals

| ARM pin | Net [SM] | Direction | Use in start-up |
|---|---|---|---|
| P4_0 / P4_1 / P4_2 / P4_3 | RBT_CK / RBT_CS / RBT_DO / RBT_DI | RSPI4 | Image flash IC553 (IS25LP016D). The flash's output RBT_DI is also the FPGA's DATA0, and the FPGA's DCLK is RBT_CK |
| P2_2 | RBT_CFG | out | FPGA nCONFIG |
| P2_3 | RBT_ST | in | FPGA nSTATUS |
| P2_7 | RBT_BT | in | FPGA CONF_DONE (also drives an LED) |
| P3_0..P3_3 | DSPCK / DSPCS / DSPR / DSPX | RSPI3 | 32-bit words to and from the SHARC, through the FPGA |
| P7_5 | DRESD | out | SHARC RESET, low = in reset |
| P7_6 | HSK0 | in | During the load: high = send more, low = wait. Afterwards: high = the SHARC has words to read |
| P7_7 | HSK1 | in | During the load: high = still loading. After the run word: high = running |
| P7_3 | PSVS | out | High, as stock leaves it |
| P10_6 | RESL | out | High; latches of the RF, PA and DSP units |

The schematic draws the RBT_* lines straight between the ARM connector,
the flash and the FPGA's configuration pins [SM p83]. The ARM is master of
the flash. The FPGA, and later the SHARC, listen to the same clock and data
lines.

## Step 1: pins and RSPI3  [FW 0x20119304]

- RSPI3 clock on (STBCR10 bit 4 cleared).
- RESL (P10_6) high, nCONFIG (P2_2) high, PSVS (P7_3) high.
- P7_5 low: the SHARC stays in reset.
- P2_3, P2_7, P7_6, P7_7 as inputs.
- P3_0..P3_3 to **alternative function 8** (PFC, PFCE and PFCAE all set),
  then RSPI3:
  `SPCR = 0` then `08`, `SPPCR = 20`, `SPBR = 1`, `SPDCR = 20`,
  `SPCMD0 = E70C` (8-bit frames), `SPBFCR = F2` then `32`, `SSLP = 0`.

A 32-bit word goes out as four bytes written to SPDR3, with SPCR = `48`
(enabled, master). Then the four received bytes are read and SPCR goes back
to `08`. The stock firmware does the same with interrupts (SPCR = `E8`).

`dsp pins` runs this step. It puts the SHARC back into reset, so don't
run it once the SHARC is running.

## Step 2: FPGA configuration  [FW 0x2011D1D4] [HW]

The FPGA loads in passive serial mode. The ARM reads the bitstream out of
the flash, and the FPGA takes the same bits off DATA0.

1. nCONFIG high; wait for nSTATUS high.
2. nCONFIG low (`PSR2 = 0x00040000`); wait for nSTATUS low. The FPGA is now
   cleared.
3. RSPI4 on in byte mode, then send `03 18 00 08` (READ from `0x180008`,
   the bitstream after its 8-byte tag).
4. nCONFIG high; wait for nSTATUS high.
5. Clock bytes out (write `FF`, read one byte back) until CONF_DONE goes
   high. Then clock 64 more bytes so the FPGA can finish starting up.
   The stock firmware moves `0x80000` bytes with DMA channel 1 instead, and
   checks CONF_DONE at the end.
6. RSPI4 off and its pins back to GPIO; wait 100 ms. The stock time-out is
   3 s.

**RSPI4 setup** [FW 0x2011CDEC]:
- STBCR10 bit 3 cleared.
- `SPCR = 0`, `SSLP = 0`, `SPPCR = 20`.
- Byte mode: `SPBR = 0`, `SPDCR = 20`, `SPCMD0 = 0780`.
  Word mode (step 4): `SPBR = 1`, `SPDCR = 60`, `SPCMD0 = 0380`.
- `SPBFCR = F0` then `30`.
- Pins P4_0..P4_3 to **alternative function 7**: PFC clear, PFCE and
  PFCAE set, PIPC and PMC set.

> **Pitfall:** function 7 for RSPI4, function 8 for RSPI3. With RSPI4 on
> function 8, RSPI4 sends but its MISO is not the pin: every byte reads
> `00` and CONF_DONE never comes. The emulator does not check pin
> functions, so it passed there. Reading the flash's ID with GPIO
> bit-banging (`dsp bb 3 9F`) proved the wiring before the cause was
> found.

On the radio [HW]:
- The flash answers RDID `9F` with `9D 60 15` (ISSI, IS25LP016D).
- CONF_DONE went high after **348 928 bytes**.
- The bitstream starts after 32 `FF` bytes with
  `56 EF EF EF EF EF EF CF DF CF 9F 5F CF 8F 1F 9F`, the same as the
  emulator's copy of the flash.

`dsp fpga` runs this step. `dsp id`, `dsp rd ADDR` and `dsp fl N BYTE…`
read the flash, for diagnostics.

## Step 3: boot word `02000030`  [FW 0x2011D328] [VM]

`0x20119520(n, b)` sends the boot word `0x02000000 | b << 7 | n << 4` on
RSPI3. The FPGA receives it [inferred].

After the FPGA, the stock firmware sends n = 3, b = 0 (`02000030`) and
waits 1 ms. It then sets P7_14 (DSP_PD, the C5517 DV DSP's GP16/INT0) low
and waits for something with a time-out. The wait is probably the C5517's
start and is not done by our driver yet.

**P7_14 low is needed** [HW, 2026-12-10]. With P7_14 high, the SHARC
loads to the end (P7_7 falls as usual) but never raises P7_7 after the
run word `020000A0`. Pulling P7_14 low by hand (`mw`) and repeating
`dsp boot` made it run at once. Earlier runs worked only because P7_14
happened to be low. `dsp_fpga_config()` now sets it low after `02000030`,
as the stock firmware does. Later, while receiving, the stock firmware has
P7_14 high again (DSP.md, "The GPIO the stock firmware drives"); the SHARC
keeps running when `radio.c` raises it.

P1_7 (SCEN, an FPGA output with a 100k pull-down [SM p83]) reads high
once the FPGA is configured. Its input buffer is off by default
(`PIBC1` bit 7), so `PPR1` shows it as 0 until `PIBC1` bit 7 is set.

The stock firmware runs all of this only when P1_7 is high [FW 0x2007B2EC].
What P1_7 is has not been looked up.

## Step 4: SHARC load  [FW 0x2011D3E0, 0x2011D378, 0x2011D35C] [HW]

The SHARC boots as an SPI slave (BOOT_CFG straps [SM]). The ARM reads the
flash from `0x040008` and keeps clocking it, and the SHARC takes the
flash's output. The ARM never looks at the data.

1. Boot word n = 1, b = 1 (`02000090`): the SHARC's SPI is switched to the
   flash. Wait 1 ms.
2. RSPI4 on in word mode (32-bit frames, `SPBR = 1`, so 33 MHz / 4).
   Send the word `03040008` (READ from `0x040008`) and wait for it to go.
3. **P7_5 high** (`PSR7 = 0x00200020`): the SHARC comes out of reset.
   Wait 500 µs, then empty the RSPI4 receive FIFO.
4. Clock words of `FFFFFFFF`, one at a time:
   - P7_6 high: send the next word;
   - P7_6 low: wait until it is high again;
   - **P7_7 low: the load is over; stop.**

How the stock firmware does step 4 [FW]:
- The RSPI4 receive interrupt (283) sends the next word while P7_6 is
  high. When P7_6 is low, it enables the P7_6 pin interrupt (TINT105, GIC
  521) instead, and that interrupt sends the next word.
- The interrupt stops by itself after `0x40000` bytes. It does not read the
  program's header or look for an end mark.
- The task polls P7_7. When P7_7 goes low, it stops the stream. It also
  stops 2 s after step 2, or 100 ms after the `0x40000` bytes.

What the radio does [HW, `dsp boot` with its pin trace]:

| Time after step 2 | Bytes clocked | P7_6 | P7_7 |
|---|---|---|---|
| 1.6 ms | 0 | high | high |
| 3.1 ms | 1 664 | low for 1 µs | high |
| … | | about 16 short lows, a few µs each, all before 35 KB | high |
| 172.0 ms | 188 044 | **low, stays low** | high |
| 174.3 ms | 188 044 | low | **low** |

- The program in the flash ends at 144 348 bytes after `0x040008`; after
  that the flash holds `FF`. The SHARC keeps P7_7 high for a while after
  its program has started, so about 44 KB of `FF` are clocked out for
  nothing. The stock firmware does the same. This is harmless.
- The extra amount depends on the clock, not on the data:
  - SPBR 1: 188 KB.
  - SPBR 3: 172 KB.
  - SPBR 7: 161 KB.
  - SPBR 1 with a 20 µs gap per word: 151 KB.

  So P7_7 falls a fixed time after the program has started.
- It is the same every time (188 424 to 188 448 bytes, 16 waits, 173 ms)
  [HW].

`dsp boot [SPBR [GAP_US]]` runs steps 4 and 5 and prints the pin trace.

## Step 5: run word `020000A0`  [FW 0x2011D544, 0x2011D5A0] [HW]

1. RSPI4 off, pins P4_0..P4_3 back to GPIO, RSPI4 clock stopped.
2. Boot word n = 2, b = 1 (`020000A0`).
3. Wait for **P7_7 high**: the SHARC is running. On the radio this takes
   0.4 ms [HW]. The stock time-out is the rest of the same 2 s.

After this, P7_6 means "the SHARC has words for the ARM", as in DSP.md
("Status words").

## Step 6: start-up words and versions  [VM] [HW]

The SHARC answers the version requests only after the first block of
start-up words. Send these first, as the stock firmware does (DSP.md, "RSPI3
words after boot"):

```
00000000 01000200 020000A0 11000000 13000000 20000000 22000000 2300FF00
24000000 25000000 27000000 4007BDEF 41000000 42000000 43000000 44000000
45000000 46000000 50000000 51000000 52000000 57000000 58000000 59000000
61000000 62000000 71000000
```

Then ask for each version k in the order 2, 3, 0, 1, 4, 5:

| Word | Then |
|---|---|
| `E000000k` | right away |
| `80000000` | wait 0.15–0.2 ms |
| `FFFFFFFF` | the reply comes back: the version |
| `FFFFFFFF` | the reply comes back: the filler `10000000`. Wait 2 ms before the next request |

> **Pitfall:** keep this timing. With other spacing, the SHARC's 32-bit
> frames slip by whole bytes against the ARM's, and replies come split
> over two words (`000000F0 31303110` for `F0313031`). Once that happens
> it stays out of step.

On the radio [HW], three times in a row, the same as the emulator:

| k | Reply | Tag |
|---|---|---|
| 2 | `F0333030` | FPGA "3000…" |
| 3 | `F0313031` | FPGA "…1010" |
| 0 | `F0333036` | SHARC program "3060…" |
| 1 | `F0313132` | SHARC program "…1120" |
| 4 | `F0333030` | SHARC data "3000…" |
| 5 | `F0313030` | SHARC data "…1000" |

The SHARC reads these tags from the flash itself, so matching replies show
that the SHARC, the FPGA's RSPI3 path and the flash all work.

## Repeating it

After loading our firmware (`tools/ic705_update.py APP.BIN --boot`, then
`--run`):

```
python tools/ic705_update.py --cmd "dsp pins" --cmd "dsp fpga" --cmd "dsp boot" \
  --cmd "dsp w 00000000 01000200 020000A0 11000000 13000000 20000000 22000000 2300FF00 24000000 25000000 27000000 4007BDEF" \
  --cmd "dsp w 41000000 42000000 43000000 44000000 45000000 46000000 50000000 51000000 52000000 57000000 58000000 59000000" \
  --cmd "dsp w 61000000 62000000 71000000" --cmd "dsp ver"
```

The FPGA stays configured until power-off. `dsp boot` can be repeated on
its own, because it resets the SHARC first.

## Open

- The time-out wait after `02000030` and P7_14 low: probably the C5517's
  start (DV DSP; DSP.md, "DV DSP"); why the SHARC needs P7_14 low.
- What P1_7 (SCEN) means to the FPGA; it is high once it is configured.
- The second boot word `020001A0` and what the later start-up words
  set up (DSP.md).
- How long the SHARC keeps P7_7 high after its program starts, and why.
- The emulator's P7_7 does not model the load (low at once on `02000090`,
  high on `020000A0`). A closer model would hold P7_7 high for about 2 ms of
  clocking after the program's length.
