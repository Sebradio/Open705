# IC-705 DSPs and FPGA: start-up and links

How the stock firmware (E1.40) brings up the main DSP, the DV DSP and the
FPGA, and what it says to them afterwards. First version (2026-12-07):
what one emulator run and a first read of the code show. Much is still
open; the open questions are listed at the end.

Each fact carries where it comes from:

| Tag | Source |
|---|---|
| [FW] | read in the stock firmware's code (addresses are E1.40 main, loaded at `0x20005000`) |
| [VM] | seen in the emulator running the stock firmware unmodified (`RZA1H_DEBUG=dsp,dv,flash,rspi,fpga,ssif`). The emulator only stands in for the DSPs (BOARD.md), so [VM] shows what the ARM sends; what the parts answer is the stand-in's answer unless it is also [FW] |
| [SM] | the service manual |
| [HW] | measured on the real radio with our own driver (DSP_BOOT.md) |
| [inferred] | follows from the above but is not seen directly |

## Parts and links

| Ref [SM] | Part | Link from the ARM |
|---|---|---|
| IC202 | Main DSP ("IF-DSP"), ADI SHARC ADSP-21478 | RSPI3, 4-byte words, one chip select per word [FW] [VM] |
| IC602 | DV DSP, TI TMS320C5517 | RSPI0, byte packets `[L][type][data…][FF]` [FW] [VM] |
| IC553 | DSP/FPGA image flash, IS25LP016D, 2 MiB (RDID `9D 60 15`) | RSPI4 [VM] |
| IC521 | FPGA, Intel/Altera Cyclone 10 LP 10CL025 | RSPI4 (passive serial configuration) and RSPI3 [SM] |
| IC251, IC301 | Audio codecs, AK4951, two | none: on the SHARC's ports and I²C [SM] |

The ARM's own boot flash (IC704, IS25LP128F) is a different part. RSPI1 is
the Wi-Fi module and RSPI2 a SPI flash (see "Band scope": not the scope,
as on the IC-7300); neither is part of this document. The band scope comes
from the SHARC on SSIF3 ("Band scope (SSIF3)").

### ARM pins  [SM, unless tagged]

The schematic names nets, not the RZ/A1H peripherals. Which RSPI is which
comes from the firmware, and it agrees with the wiring.

| ARM pin | Net | Goes to |
|---|---|---|
| P3_0 / P3_1 / P3_2 / P3_3 (RSPI3) | DSPCK / DSPCS / DSPR / DSPX | SHARC DPI_P05 / P06 / P08 / P07 (DSPX is SHARC → ARM). CK, CS and DSPR also go to the FPGA |
| P2_12 / P2_13 / P2_14 / P2_15 (RSPI0) | DSP_CK / DSP_STB / DSP_SO / DSP_SI | C5517 McSPI CLK / CS0 / SIMO / SOMI |
| P4_0 / P4_1 / P4_2 / P4_3 (RSPI4) | RBT_CK / RBT_CS / RBT_DO / RBT_DI | flash SCK / CE# / SI / SO, and the FPGA: DCLK = RBT_CK, **DATA0 = RBT_DI** (the flash's output). CE# and SO are drawn without a net; the nets given are [inferred] |
| P2_2 | RBT_CFG | FPGA nCONFIG |
| P2_3 | RBT_ST | FPGA nSTATUS |
| P2_7 | RBT_BT | FPGA CONF_DONE (pull-up; also an LED) |
| **P7_5** | DRESD | **SHARC RESET** |
| **P7_6** | HSK0 | SHARC DATA2, and the FPGA. The SHARC's FLAG0–3 pins are not connected, so its "flag" comes out on DATA2 |
| **P7_7** | HSK1 | SHARC DATA1 |
| P0_5 | RTD | ← SHARC DATA3 |
| P7_3 | PSVS | SHARC DPI_P12 and DATA0, FPGA |
| P4_8 | DRESDD | C5517 RESET |
| P3_8 | DSP_REQ | ← C5517 GP15 |
| P3_7 | DSP_DEMP | C5517 GP17 |
| P7_14 | DSP_PD | C5517 GP16 and INT0 |
| P2_8 / P2_9 | BCLK / FRM | FPGA, SHARC, C5517 McBSP and both codecs (bit clock, frame) |
| P2_10 / P2_11 / P2_6 / P7_10 | DCX_REC / DCR_PLAY / DCX_LAN / DCX_FMT | SHARC DAI pins (audio data to and from the ARM; these being SSIF pins is [inferred]) |

No ARM pin is wired to a DSP clock. MCLK comes from the FPGA and goes to
the SHARC, the C5517 and the codecs [SM].

### Between the other chips  [SM]

- **SHARC boot.** The SHARC's SPI port (RBT_*_IF) goes to the FPGA, not to
  the flash. The FPGA passes the ARM's RSPI4 bus through to it [inferred]. The
  boot straps are pulled down: BOOT_CFG2..0 = 000, which is SPI slave boot
  according to the ADI datasheet [inferred, not checked against the datasheet].
- **C5517 boot.** The C5517's boot SPI (RBT_*_DV) also goes to the FPGA,
  which connects it to the flash or acts as one [inferred]. The C5517 boots
  as SPI master.
- **FPGA ↔ SHARC.** This is the IF sample path: four serial lines on DAI
  pins, plus a converter select.
- **SHARC ↔ C5517.** Two serial data lines (McBSP) on the shared BCLK/FRM.
- **SHARC ↔ codecs.** Data on DAI pins, I²C on DPI pins, and power-down on
  SHARC address pins. Some SHARC address and data pins also drive RF
  switches (attenuator, RX through).

## The image flash (RSPI4)

The 2 MiB flash comes from the firmware package (the decoder's DSP image).
Layout of the E1.40 image [VM: read from the emulator's `dsp.image.bin`]:

| Offset | Starts with | Data up to about | What [inferred unless tagged] |
|---|---|---|---|
| `0x000000` | `09 AA 00 00 …` | `0x010000` | a C55x boot image (same magic as the next) |
| `0x010000` | `09 AA 00 00 …`, then "1.11-000" "1.41-000" as 16-bit chars | `0x02A000` | DV DSP (C5517) boot table; holds the versions the C5517 reports |
| `0x040000` | tag `"30601120"` | `0x064000` | SHARC program; the tag is its version (below) |
| `0x080000` | tag `"30001000"`, then a table of 32-bit offsets | `0x14E000` | SHARC data (filter tables etc.) |
| `0x180000` | tag `"30001010"` | `0x1D6000` | FPGA bitstream |

A tag is 8 ASCII characters; the version reply (below) sends them as two
halves.

## Start-up timeline

One run, stock E1.40, cold start into standby, POWER pressed at about
2.7 s (virtual time). [VM] unless tagged.

| vt (s) | Link | What |
|---|---|---|
| 0.799 | FPGA | nCONFIG pulsed low then high (configuration cleared, then restarted) |
| 0.899 | RSPI3 | `02000030`: boot word, n = 3 (still in standby) |
| 0.899 | RSPI4 | read 13 bytes at `0x180011` (inside the FPGA image header) |
| — | | standby until POWER |
| 2.901 | RSPI0 | DV DSP version request `03 00 00 FF`; reply `16 00 "1.11-000" "1.41-000" 01 01 01 01 FF` |
| 2.903 | RSPI3 | `02000090`: boot word n = 1, b = 1 — SHARC into boot |
| 2.9045 | RSPI4 | read command at `0x040008` (program after its tag; emulator log shows `0x04000C`, 8 bytes) |
| 2.9045 | RSPI3 | `020000A0`: boot word n = 2, b = 1 — run |
| 3.2356 | RSPI3 | first command block (below) |
| 3.237–3.249 | RSPI3 | six version requests and replies |
| 3.249 | SSIF0 | TX and RX on (`SSICR = 3C2B0033`); from here SSIF0 is switched off and on about once a second |
| 3.251 | RSPI3 | `12000000`, `30000500`, `3100CB33` |
| 7.792 | RSPI3 | `020001A0` |
| 10.28–10.36 | RSPI3, RSPI0 | second command block, and three packets to the DV DSP (below) |
| 3.26 → | RSPI3 | `80000000` polls, about 420 a second (22 195 in 53 s) |

The emulator's SHARC takes no time to boot, so the 2.903 → 2.9045 gap is
not what the radio does; see the next section.

## Main DSP (SHARC) boot  [FW 0x2011D3E0]

The whole start-up as done on the real radio, with measurements, is in
[DSP_BOOT.md](DSP_BOOT.md). On the radio P7_7 falls after about 188 KB,
long before `0x40000` bytes [HW].

The ARM does not send the program itself. It starts a read of the image
flash on RSPI4 and keeps clocking it; the flash's data goes to the SHARC.
In order:

1. Boot word with n = 1, b = 1 (`02000090`) on RSPI3 [FW 0x20119520(1, 1)] [VM].
2. Wait 1000 (`0x20005B6C`; the trace shows 1.5 ms, so µs) [FW] [VM].
3. `0x2011CDEC(1)`, then `0x2011CF84(1, 0x040008, 20)`: RSPI4 gets the
   32-bit word `03 04 00 08` — READ from `0x040008`, the program right after its
   8-byte tag — and it waits for the word to go (SPSR TEND), within the
   routine's 2 s time-out [FW].
4. **P7_5 set high** (`PSR7 = 0x00200020`): the SHARC comes out of reset
   (P7_5 = DRESD, SHARC RESET [SM]). Wait 500 µs; empty the RSPI4 receive
   FIFO [FW].
5. Interrupts [FW]:
   - GIC 283 (RSPI4 SPRI) → `0x2011D378`;
   - GIC 521 (a pin interrupt, TINT105) → `0x2011D35C`.
6. Byte count `[0x20380B48] = 0`; RSPI4 `SPCR = 0xE8`; write `FFFFFFFF` to SPDR4 [FW].
7. Receive interrupt `0x2011D378` [FW]:
   - It drops the word read.
   - If **P7_6 is high**: count += 4, and while count < `0x40000` it writes `FFFFFFFF` again. So at most 256 KiB (`0x040008`–`0x080007`) are clocked out. At the end: count = −1, and a 1 ms tick counter (`[0x204995C2]`) is reset, so the task gives up 100 ms later.
   - If **P7_6 is low**: it arms TINT 521 and stops clocking.
   - TINT 521 (`0x2011D35C`) turns itself off and writes `FFFFFFFF` to start again.
   - So P7_6 is the SHARC's flow control during boot, and TINT 521 is P7_6's pin interrupt [inferred from the handler reading P7_6].
8. The task waits [FW 0x2011D514]:
   - while P7_7 (`PPR7` bit 7) is high, polling with a time-out (`[0x20380BCE]` < 20; it counts 100 ms, so 2 s from the start of the routine);
   - when **P7_7 goes low** (or on time-out): clean-up `0x2011D128`, TINT 521 off, boot word n = 2, b = 1 (`020000A0`).
9. Then it waits for **P7_7 high** = SHARC running, with the same time-out [FW 0x2011D5A0].

So the SHARC boots as an SPI slave. It takes the flash's output while the
ARM is the master, the FPGA passing the bus through. This fits the boot
straps and the RBT_*_IF wiring [SM], but the FPGA's routing is [inferred].
The emulator skips the stream: its P7_7
goes low on n = 1, so step 8 ends at once and only 8 bytes are read [VM].

A second routine nearby (`0x2011D01C`) sets up a DMA channel on SPDR4. It
was not used in this run [FW, purpose unknown].

### Boot word  [FW 0x20119520]

`0x20119520(n, b)` waits for the RSPI3 queue to be idle (`[0x20119B34]` = 0)
and sends `0x02000000 | b << 7 | n << 4` (`0x20118E00`). Seen: n = 3, b = 0
in standby; n = 1, b = 1 boot; n = 2, b = 1 run [VM]. `020001A0` and
`020001A4` (bit 8, bits 2..0) come later; their meaning is unknown.

## Our program  (2026-12-12)

Our SHARC program (`src/dsp`, `tools/sharc/build_dsp.py`) is one
image for every mode, `DSPPROG.BIN` on the card: the boot kernel
(`src/dsp/kernel.s`, 384 words for the boot ROM), then the program's
load blocks and the end `[entry, 0]` (`tools/sharc/sharc_boot.py`):
about 40 KB, 6 170 instructions. The ARM loads it at start
(`src/app/dsp_files.c`); without it the flash's (stock's) program
runs, and the digital voice modes are not offered.

The digital voice modes' protocols and vocoders run on the ARM
(`src/modes`, `src/vocoder`; "The digital modes on the ARM" below); the
SHARC is only their modem's front end (`src/dsp/armlink.c`), the same
for every mode, so a mode change needs no load.

The stream after the kernel goes by RSPI3 at 16.7 MHz, set up before the
SHARC leaves reset [HW: set up after, SPIB counted RSPI3's first clock
edge as a bit, and every word came one bit late].

Until 2026-12-12 the program was built in parts, packed into `DSP.BIN`:
a common part and one mode part per digital mode (its receiver, and its
vocoder while those ran on the SHARC), in a slot of the memory map; a
mode change loaded only the mode part into the running program (46 to
100 ms). With every mode on the ARM the parts were all the same, and the
parts, the slot and their loader (`dsp_pack.py`, `src/dsp/load.c`,
`dsp_load_part()`) were removed; the slot's room went to the code and
data segments (`src/dsp/ic705.ach`).

## RSPI3 words after boot

All words are 32-bit, big-endian, one chip select each [FW] [VM]. In the
first byte, the high nibble looks like a group and the low nibble an item
(`4x`, `5x`, …) [inferred]. Meanings are unknown unless stated.

**First block, 3.2356 s** (after the boot word again):

```
00000000 01000200 020000A0 11000000 13000000 20000000 22000000 2300FF00
24000000 25000000 27000000 4007BDEF 41000000 42000000 43000000 44000000
45000000 46000000 50000000 51000000 52000000 57000000 58000000 59000000
61000000 62000000 71000000
```

**Versions** [FW 0x201195B0, 0x2011955C] [VM]:
- The ARM sends `E000000k`, then `80000000`, then clocks out two words with `FFFFFFFF`.
- The reply is a version word, then the filler `10000000`.
- k: bit 0 = which half of the tag; bits 2..1 = which tag. 1 = FPGA (`0x180000`), 0 = SHARC program (`0x040000`), 2 = SHARC data (`0x080000`). Order sent: 2, 3, 0, 1, 4, 5.
- A version word is `F`, the 4th character as a digit, then the first three characters. For example "3060" → `F0333036`. The ARM turns it into "3.06" and the digit as two characters, "00" [FW 0x2011955C].
- The tags come from the flash. In the emulator, the stand-in reads them; on the radio, the SHARC does [inferred from the reply format].

**After the versions, 3.251 s:** `12000000 30000500 3100CB33`.

**Second block, 10.28–10.36 s** (probably the saved operating state being
applied):

```
01000201 01001201 00400306 020001A4 130226C8 2082986C 22000013 2300FF07
24078080 27003700 4201C222 43003C00 44640000 45800000 50808033 51808064
52808033 572B2B00 30000502 80000000 01841651 44000000 01841650 01841E50
```

Compared with the first block, the same item numbers come back with
values (`13`, `20`, `22`–`27`, `42`–`45`, `50`–`57`, `30`). They look like a
"set parameter" table: item in the first byte, value in the rest
[inferred]. The block comes when the radio has finished starting
(10.3 s in a cold start; 5.8 s when the EEPROM already holds the state).

### What the words do: frequency, mode, filter  (2026-12-07)

**How this was measured.** The stock firmware ran in the emulator. It was
driven by three inputs:
- the main dial (QOM `/machine/mtu2 dial N`; one count is 10 Hz);
- taps on the touch screen (QOM `/machine touch`, raw values worked out from the firmware's default calibration, BOARD.md);
- markers in the trace between the steps.

USB CI-V cannot be used for this: the emulator does not model the D0/D1
FIFOs that the stock firmware uses for the bulk data, so its CI-V port
never answers [VM].

Every change below was confirmed on the screen. [VM] unless tagged; the
meanings are [inferred] from the values.

**Frequency: `13 nnnnnn`.** nnnnnn is the frequency in 100 Hz units.

| Displayed | Word |
|---|---|
| 14.100.00 | `130226C8` (0x0226C8 = 141 000) |
| 14.101.05 | `130226D2` (141 010) |
| 14.101.15 | `130226D3` |
| 14.101.25 | `130226D4` |
| back 200 Hz | `130226D2` |

A step that stays inside the same 100 Hz (14.100.00 → 14.100.04) sends
nothing to the DSP: nothing goes out on RSPI0, RSPI2, RSPI3 or the 595
shift registers. Only 0x13 changes while tuning. The full frequency goes to
the sub-CPU instead (below).

Checked again on 2026-12-09 [VM, FW]:
- The display stepped through 14.104.11 → 14.104.80, changing the 10 Hz digit. Across those steps the ARM's 28 stored words (`0x204987C0`) differed only in `13`.
- The builder divides the frequency in Hz (record `0x20498EC0` + 16·receiver, + 4) by 100 at `0x2011A294`, and the remainder is not used there.
- So the DSP is tuned in 100 Hz steps.

**The full frequency goes to the sub-CPU** (2026-12-09) [VM]. The trace
had the sub-CPU debug on (`runv.sh`). Each 10 Hz step of the main dial, in
CW at 14.104.8x, produced one ARM → sub frame (IO_MAP.md, "ARM ↔ sub-CPU
link"). The sub-CPU then wrote four bytes on USART1 (PA8 FP_CLK, PA9
FP_TXD) and pulsed PA10 (FP_STB):

| Display | ARM → sub frame | Sub USART1, then FP_STB |
|---|---|---|
| 14.104.80 (power on) | | `00 d7 38 e0` |
| 14.104.81 | `fc 0a 10 fe` | `00 d7 38 ea` |
| 14.104.82 | `fc 0a 20 00 10 fe` | `00 d7 38 f4` |
| 14.104.81 | `fc 0a 10 fe` | `00 d7 38 ea` |

- The frame writes the sub's register 10, the lowest byte of the BCD frequency in registers 6..10 (IO_MAP.md). The second frame also rewrites registers 11 and 12, the data-request bits.
- The USART1 word is the frequency in Hz, big-endian, with no offset: `0x00D738EA` = 14 104 810. It does not include the CW pitch.
- Only these five USART1 writes appear in the whole trace: zero at power on, then one per frequency change. So this serial line carries only the frequency [VM].
- So the 10 Hz and 1 Hz part goes to whatever is on FP_* (IO_MAP.md calls it the front-unit serial). The DSP gets 100 Hz steps [VM]. Only CW was checked.
- **FP_* goes to the FPGA, which tunes by it** (2026-12-14). The three lines are drawn to the FPGA (K15 FP_STB, K16 FP_CLK, L16 FP_TXD; fpga/pins.csv). With stock's FPGA and SHARC, tuning 10.001500 → 10.001550 → 10.001590 MHz (the same `13` word) moved a carrier in SPORT4A's I/Q by 49.0 and 89.9 Hz [HW]. Our FPGA (fpga/rtl/fp_freq.sv) takes the word the same way.
- **The format** [FW, the sub-CPU's program]: USART1 synchronous (CR2 CLKEN, CPOL 0, CPHA 0, LBCL; CR1 OVER8, BRR 0x10: about 2 MHz; set up at `0x080025AA`). Each byte LSB first, taken as FP_CLK rises; 4 bytes, the top one first. After the last bit (TC, `0x0800288E`) it raises FP_STB (PA10); the main loop lowers it later (`0x0800282C`).
- **What the word is** [FW, `0x080024CE`]: below 25 MHz the frequency in Hz. From 25 MHz up, 25 170 192 Hz + the frequency's part below 1 MHz, and the MHz part + 39 350 000 Hz goes to another device (`0x080028D8`, a front-end oscillator): the front end mixes those bands down. Either way the word is where the FPGA's NCO goes.

**Mode** (14.1036 MHz, from the MODE screen). Order of the words as sent;
`—` means not sent, so the earlier value stays:

| Mode (filter) | `00…` | `02…` | `11…` | `2x…` | `22…` | `23…` | `42…` |
|---|---|---|---|---|---|---|---|
| USB (FIL2) | `00400106` | `020001A4` | `11000000` | `2082986C` | `22000013` | `2300FF07` | `4201C222` |
| CW (FIL2) | — | `020001A6` | `11000258` | `2103C20A` | `22020213` | `2300FF03` | — |
| AM (FIL2) | — | `020001A5` | `11000000` | `20019078` | `220A0A13` | `2300FF0B` | — |
| FM (FIL1) | — | `020001A6` | — | `21000027` | `220C0C13` | `2300FF00` | — |
| RTTY (FIL2) | `00400906` | — | `1100084D` | `210DD20A` | `22040413` | `2300FF03` | `4221C222` |

What the values suggest [inferred]:
- **`11` = the BFO offset in Hz.** CW 600 (`0x258`), the default CW pitch; RTTY 2125 (`0x84D`), the RTTY mark tone; 0 in SSB and AM.
- **`20` / `21` = demodulator settings.**
  - `20` goes with SSB and AM.
  - `21` goes with CW, FM and RTTY.
  - The value changes with the filter (below).
- **`22 aa aa tt`: the mode code, sent twice**: USB 00, LSB 01 (7 MHz, below), CW 02, RTTY 04, AM 0A, FM 0C. FM FIL2 and FIL3 send 0B, so 0B is probably narrow FM [inferred]. Rechecked on 2026-12-09: FIL1 0C, FIL2 0B, FIL3 0B [VM]. In Icom radios FM FIL2/FIL3 are FM-N (the narrow deviation), so 0B is FM-N [inferred]. The low byte is the TX bandwidth (TBW, below).
- **`23 00 FF xx` = per-mode AGC.** SSB 07, CW 03, RTTY 03, AM 0B, FM 00. FM shows AGC-F, the others AGC-M [VM].
- **`02 0001 Ax`**: the low bits follow the mode and the band. On HF: SSB 4, AM 5, CW/FM/RTTY 6. FM on 144 MHz is 2. So bit 2 may mean HF and bits 1..0 the demodulator group. This is the same command group as the boot word (`0x20119520`).
- **`00 40 0x 06`**: SSB 1, RTTY 9, and 3 at start-up.
- **`42 xx C2 22`**: bit 0x20 of the second byte is set in RTTY.

**Mute while switching.** Around a mode change the ARM sends `0184xx51`,
then `0184xx50`, with the new mode's words in between. So bit 0 of `01 84`
probably mutes the audio while the DSP is reconfigured [inferred].

**Filter: only the `20` word changes** (USB):

| Filter | Word |
|---|---|
| FIL1 | `20828078` |
| FIL2 | `2082986C` |
| FIL3 | `2082B060` |

The bytes are the passband edges; see "Filter passband" below.

**Beep: `44 64 00 00` then `44 00 00 00`.** Every tap sends this pair,
36 ms apart, as do the 1 s events after start-up. So `44` is probably the
beep tone, and `0x64` its level or pitch [inferred].

### AGC, NB, NR, notch, preamp, PBT, band  (2026-12-07)

Measured the same way, in USB on 14.1036 MHz, FIL3. The FUNCTION key is
sub-CPU ADC channel 14 at level `0x0C0`. On the FUNCTION screen the
buttons are at (52, 62) P.AMP/ATT, (148, 62) AGC, (240, 62) NOTCH,
(334, 62) NB and (428, 62) NR. Each state below was checked on the screen
[VM].

**AGC: the low byte of `23 00 FF xx`.**

| AGC (USB) | Word |
|---|---|
| FAST | `2300FF02` |
| MID | `2300FF07` |
| SLOW | `2300FF0C` |

Read with the per-mode values above (MID: CW 03, AM 0B), this is probably
an index into a table of AGC time constants [inferred].

**The AGC time constant** (2026-12-09) [FW 0x2011A488, VM]. The builder
takes a byte t at G+0x376+23 (`0x203E1EBD`). That byte is the selected
preset's time constant: 0 = OFF, then 1, 2, 3 … 13 for 0.1, 0.2, 0.3 …
6.0 s.
- When t ≠ 0, it sets bit 8 of the `00` word and puts t − 1 in the low nibble of `23`.
- When t = 0 (AGC OFF), bit 8 is clear and the nibble is not written, so it is 0.
- Byte 1 of `23` is the byte at G+0x376+22, normally `FF`. The builder forces it to `FF` when G+0x376+66 is set.

Set on the AGC screen (touch AGC on the FUNCTION screen for about 3 s,
then turn the main dial) [VM, USB]:

| Preset value | t | `00` | `23` |
|---|---|---|---|
| FAST 0.3 s | 3 | `00400106` | `2300FF02` |
| MID 2.0 s | 8 | `00400106` | `2300FF07` |
| SLOW 1.6 s | 7 | | `2300FF06` |
| SLOW 5.0 s | 12 | | `2300FF0B` |
| SLOW 6.0 s | 13 | | `2300FF0C` |
| FAST OFF (AGC-OFF) | 0 | `00400006` | `2300FF00` |

The steps fit Icom's usual list 0.1, 0.2, 0.3, 0.5, 0.8, 1.2, 1.6, 2.0,
2.5, 3.0, 4.0, 5.0, 6.0 s [inferred from the five points]. FM's AGC-F is
t = 1 (0.1 s).

**NB, NR and notch: bits of the `00 40 xx 06` word**, starting from
`00400106` (USB, everything off):

| Change | Word | Also sent |
|---|---|---|
| NB on | `00404106` | |
| NR on (NB still on) | `00406106` | `46000004`, the NR level (below) |
| NR off | `00404106` | |
| NOTCH AUTO | `00405106` | |
| NOTCH MANUAL (MN, MID) | `00404146` | `2501012C`, probably the manual notch's position and width [inferred] |
| NOTCH off | `00404106` | |

So in the third byte: 0x40 = NB, 0x20 = NR, 0x10 = auto notch. In the
fourth byte, 0x40 = manual notch. In the third byte, 0x01 = SSB and
0x09 = RTTY (above), so the low bits are probably the demodulator
[inferred].

**Preamp: P.AMP1 → P.AMP2 → OFF → P.AMP1.**

| Change | RSPI3 |
|---|---|
| P.AMP1 → P.AMP2 | only the mute pulse `01841E51`, `01841E50` |
| P.AMP2 → OFF | `27004A00`, then the mute pulse |
| OFF → P.AMP1 | `27003700`, then the mute pulse |

The RF switching itself is not on RSPI3: it goes out on the port-6 serial
chain (below). So `27` is probably a gain correction (S-meter or AGC), not
the switch [inferred]. Also seen: 7 MHz
without a preamp `27004A00`, 144 MHz P.AMP `27003700`, 430 MHz P.AMP
`27004100`.

ATT (touch P.AMP/ATT for about 2.5 s) sends `27004A00` like preamp OFF,
and leaving it sends `27003700` again [VM, 2026-12-09, USB 14.1 MHz]. So
on HF the DSP only learns "preamp on" (0x37) or "preamp off or ATT"
(0x4A). It is not told P.AMP1 from P.AMP2, or OFF from ATT.

**TWIN PBT: the middle byte of the `20` word, 4 per click.** TWIN PBT is
the encoder on P8_0/P8_1. One click is two Gray-code transitions
(`ic705_panel.py`):

| Clicks | Word |
|---|---|
| 0 | `2082B060` |
| +1 … +4 | `2082B460`, `2082B860`, `2082BC60`, `2082C060` |
| back to 0 | the same, in reverse |

After +4 clicks the screen showed FIL3 with BW 1.60k and SFT +100. So each
click moves the low edge up by 50 Hz. The meaning of the bytes is under
"Filter passband" below.

**Band change** (BAND STACKING REGISTER screen, opened by touching the MHz
digits):

| Band | Screen | RSPI3 |
|---|---|---|
| 7 | 7.050.00 LSB FIL2 | `13011364` (70 500), `20C2986C`, `22010113`, `27004A00`, mute pulse |
| 144 | 145.000.00 FM FIL1 | `00400106`, `020001A2`, `13162010` (1 450 000), `21000027`, `220C0C13`, `2300FF00`, `27003700`, mute on `01841651` |
| 430 | 433.000.00 FM FIL1 | `13421210` (4 330 000), `27004100` |

Two more findings:
- `13` holds the frequency in 100 Hz units on every band.
- In the `20` word, the second byte is 0x82 for USB and 0xC2 for LSB, so bit 6 is probably the sideband [inferred].

**The firmware stopped responding in FM; fixed 2026-12-09 in the emulator.**
What was seen [VM]:
- It was first seen on 433 MHz. On 2026-12-09 it also happened on 14.100 MHz FM, so it is FM, not the band.
- The first few seconds in FM go by normally.
- About 5–7 s after the last input, the ARM sent the mute word `01841651` and never the `…50` after it. From then on touch, the main dial and the keys did nothing, also after a restart.

The cause was an emulator gap, not a missing DSP reply. The CPU spun at
`0x201225CC`–`0x201225EC` [VM, PC samples]. The code [FW]:
1. `0x201224E0` calls `0x2011BB0C(2, 1)`, very likely the one that sends the mute word [inferred from the trace].
2. It then calls `0x20006188(32)`. That sets the flag at `0x20380005`, writes TGRF_0 = TCNT_0 + 32, and clears TSR2_0 bit 1.
3. It then loops while the flag is set and bit 1 of `0xFCFF0325` is clear.

`0x20006188` is one of six software timers on MTU2 channel 0. They all
come from one template (`0x20005FA8`–`0x200061E4`) [FW]:
- arm(delta) sets the flag byte `0x20380000 + k`, writes TGRx_0 = TCNT_0 + delta and clears the TSR flag;
- stop clears the flag byte;
- the waits spin while the flag byte is set and the TSR flag is clear.

| k | Arm | Compare register | Flag |
|---|---|---|---|
| 0–3 | `0x20005FA8`, `0x20006008`, `0x20006068`, `0x200060C8` | TGRA_0–TGRD_0 (`0x308`–`0x30E`) | TSR_0 (`0x305`) bits 0–3 |
| 4 | `0x20006128` | TGRE_0 (`0x320`) | TSR2_0 (`0x325`) bit 0 |
| 5 | `0x20006188` | TGRF_0 (`0x322`) | TSR2_0 bit 1 |

The register names are from the RZ/A1H MTU2 map. TCR_0 is `0x02`, P0φ/16,
so 32 counts are 16 µs [inferred from the map].

The emulator's MTU2 (`qemu/ic705/mtu2_timer.c`) already compared every
TGRx against a live TCNT, but channel 0 had only TGRA–TGRD. TGRE_0/TGRF_0
with TSR2_0 are now in the model the same way; their interrupts are not
wired, as nothing enables them. After that, FM runs on, and FIL taps still
work 40 s in [VM].

**A mute cycle in FM, idle** [VM]. About 5–6 s after the last input the
ARM starts a cycle of about 0.3 s:
`00400386`, `01841650`, `01841651`, `00000186`, `01841650`, `01841651`.
Any input stops it with `00400106`, and it starts again after the same
pause. The cycle starts at the same point where the firmware used to stop
responding. It runs while the FM squelch is closed (see "FM squelch"
under "Status words"). It is the power saver; see "The power saver
cycle" under "Status words".

### Filter passband, AF and RF gain, ATT  (2026-12-07)

Run from a blank test EEPROM, so with the default settings: 14.100 MHz,
USB. Each value below was checked on the screen [VM].

**Filter passband: `20 ff LL HH`.**
- The low edge is a 10-bit field: L = (ff & 3) << 8 | LL. The edge is (L − 0x280) × 12.5 Hz, so 0 Hz is `0x280`. In USB, ff = 0x82, which gives (LL − 0x80) × 12.5 Hz.
- The high edge is HH × 25 Hz.
- Measured: one PBT click from each filter, which shows the passband on the screen. In SSB each click raises the low edge by 50 Hz (L + 4), and the width and SFT change by 50 and 25 Hz. The formula fits all three filters:

| Filter | Word | On the screen after one click | Passband |
|---|---|---|---|
| FIL1 | `20828078` | 50–3000, BW 2.95k, SFT +25 | 0–3000 Hz |
| FIL2 | `2082986C` | 400–2700, BW 2.30k, SFT +50 (two clicks) | 300–2700 Hz |
| FIL3 | `2082B060` | 650–2400, BW 1.75k, SFT +25 | 600–2400 Hz |

Bit 6 of the second byte is LSB (`20C2…` on 7 MHz); bit 7 is set in SSB
only.

**The other modes** (2026-12-09; 14.100 MHz, blank test EEPROM, one PBT
click per filter as above) [VM]:

| Mode | Filter | Word | Screen after one click | Decoded |
|---|---|---|---|---|
| AM | FIL1 | `200118B4` | BW 8.8k, SFT +100 | −4500 … +4500 Hz |
| AM | FIL2 | `20019078` | BW 5.8k, SFT +100 | −3000 … +3000 Hz |
| AM | FIL3 | `2002083C` | −1300 … 1500, BW 2.8k, SFT +100 | −1500 … +1500 Hz |
| CW | FIL1 | `2042983C` | BW 1.15k, SFT +25 | 300 … 1500 Hz |
| CW | FIL2 | `2103C20A` | BW 450, SFT +25 | centre 601 Hz, 500 Hz wide |
| CW | FIL3 | `2103C205` | BW 200, SFT +25 | centre 601 Hz, 250 Hz wide |
| RTTY | FIL1 | `2042D088` | BW 2.35k, SFT +25 | 1000 … 3400 Hz |
| RTTY | FIL2 | `210DD20A` | BW 450, SFT +25 | centre 2211 Hz, 500 Hz wide |
| RTTY | FIL3 | `210DD205` | BW 200, SFT +25 | centre 2211 Hz, 250 Hz wide |
| FM | FIL1 | `21000027` | (no PBT in FM) | 15k |
| FM | FIL2 | `2100001D` | | 10k |
| FM | FIL3 | `21000017` | | 7k |

- **AM** uses the `20` word with the same formula. One PBT click is L + 0x10 = 200 Hz here, and the screen agrees.
- **Wide CW and RTTY filters** also use the `20` word, with bit 6 set. The RTTY passband is centred on 2200 Hz, close to the mark/space centre 2125 + 85 = 2210. The CW one is centred on 900 Hz, not on the 600 Hz pitch. It follows the pitch with the low edge about 300 Hz below it and the high edge about 900 Hz above, so it is centred on pitch + 300 [VM, 2026-12-09, CW FIL1, CW PITCH in the MULTI menu]:

| CW pitch (`11`) | FIL1 word | Passband |
|---|---|---|
| 315 Hz (`1100013B`) | `20428231` | 25–1225 Hz |
| 505 Hz (`110001F9`) | `20429038` | 200–1400 Hz |
| 600 Hz (`11000258`) | `2042983C` | 300–1500 Hz |
| 700 Hz (`110002BC`) | `2042A040` | 400–1600 Hz |

  The narrow filters stay centred on the pitch: FIL2 at 700 Hz is `2104620A`, centre 0x462 = 701 Hz.
- **Narrow filters: `21 0c cc ww`.**
  - ww is the width in 50 Hz units: 0x0A = 500, 0x05 = 250.
  - The 12-bit cc is the centre in 0.625 Hz units: CW 0x3C2 = 601 Hz, the pitch; RTTY 0xDD2 = 2211 Hz.
  - One PBT click sends cc + 40 (25 Hz) and ww − 1 (50 Hz), which matches the SFT +25 and BW −50 on the screen.
  - The units are [inferred] from these points.
- **FM:** `21 00 00 ww` with ww = 0x27, 0x1D, 0x17 for 15, 10 and 7 kHz. That fits (ww − 9) × 500 Hz, but three points are thin [inferred]. TWIN PBT sends nothing in FM.

**AF gain: the low byte of `50 80 80 xx`.**
- The AF/RF-SQL knob is the encoder on P8_8/P8_9. One click is two transitions, and adds 3.
- At `50808036` the screen shows AF GAIN 21%: 0x36 = 54, and 54/255 = 21%.
- So the low byte is the AF gain, 0–255 [inferred from one point and the steps].
- `51808064` and `52808033` have the same form. They are the USB and Bluetooth audio levels ("Audio levels" below).

### Audio levels: USB, Bluetooth headset, MIC GAIN  (2026-12-12)

Stock firmware in the emulator, FM, 14.100 MHz. Each setting was changed and the stored DSP words were compared (`0x204987C0`), while receiving and with the microphone PTT held [VM]. G = `[0x20119B50]` = `0x203E1B30`. The builder at `0x20119CC8` uses r5 = G+0x376, r6 = G+0x324, r7 = G+0x4C, so the setting bytes are at fixed addresses.

| Word | Byte 0 | Source | Setting |
|---|---|---|---|
| `50 80 80 vv` | AF gain | r5+20 | the AF knob; with a "headset" level setting (r7+0x21B, +0x21C) scaled [FW 0x2011A7B8] |
| `51 80 80 vv` | USB AF output level | r7+6 | SET > Connectors > USB AF/IF output > AF output level: 10 % `15`, 50 % `64`, 52 % `65`, 91 % `8D` (not linear: a table) |
| `52 80 80 vv` | Bluetooth headset AF level | r5+21 | its own setting; see below |
| `58 bb cc vv` | MIC GAIN | r6+0 | MULTI > MIC GAIN, while transmitting: 30 % `4D`, 50 % `80`, 76 % `C2` = round(% × 255 / 100) |

- **MIC GAIN goes in no word while receiving.** r6+0 is 0 then, and `58000000` is the word. At PTT the firmware copies MIC GAIN there, and `58` goes out with it. That is the `58640080` of the FM transmit trace above: 0x80 is MIC GAIN 50 %, not RF POWER.
- `58` bytes 1 and 2 are r6+0x49 and r6+7. Both were 0 in these runs (byte 2 was 0x64 in the earlier trace; what it holds is open).
- **There is no Bluetooth microphone gain.** SET > Bluetooth Set > Headset Set has AF Output (Headset Only / Headset & Speaker), Auto Disconnect, Headset Function and the Icom headset's items (Power Save, One-Touch PTT, PTT Beep, Custom Key Beep). Nothing is a level. MIC GAIN is the one gain for every transmit source.
- **The headset's AF level is a setting of its own.** The settings block X = `[0x20061578]` = `0x203EAA49` holds the AF gain at X+0x6CF and the headset's at X+0x6D0. `0x20060A5C` copies both to G+0x38A/0x38B, the bytes of `50` and `52`. Defaults on a blank EEPROM: both 0x33 (the start-up words `50808033`, `52808033` above). One reset path (`0x200D57F4`) sets both to 0x80.
- **The AF knob turns the headset's level** while a headset is connected and AF Output is "Headset Only": the getter `0x2002F2CC` returns X+0x6D0 when `0x200109D8` is true, and X+0x6CF otherwise. `0x200109D8` = (`0x200107B8`(0), a headset connected) and X+0x443 = 0. X+0x443 is AF Output: 0 Headset Only (the default), 1 Headset & Speaker; G+0x26E holds a copy.
- With "Headset & Speaker" and a headset connected (G+0x26C ≠ 0, G+0x26E = 1), `52` carries the AF gain and its bytes (r5+20, r5+73, r6+69), so the headset follows the AF knob [FW 0x2011A85C].
- The headset's own volume reports (HFP `21`/`22` frames) are stored but never read [FW].
- Changing the headphone level, the USB MOD level or the WLAN MOD level changed no word. The USB audio passes through the ARM, so its levels are probably applied there [inferred].

**RF gain: the third byte of `23 00 RR AA`.**
- Pushing the AF/RF-SQL knob (sub-CPU ADC channel 1, level `0x400`) switches the knob to RF GAIN / SQL.
- Turning it left sent `2300FD07`, `2300FA07`, `2300F807`, `2300F507`. The screen then showed RF GAIN 96%, and 0xF5 = 245; 245/255 = 96%. RF 100% is `FF`.
- So the word carries both the RF gain (RR) and the AGC (AA).
- Turning right at 100% sent nothing. SQL stayed at 30%: in SSB the knob only moves the RF gain.

**ATT.** On the FUNCTION screen, hold P.AMP/ATT for 3 s.

| Change | RSPI3 |
|---|---|
| ATT on (from P.AMP1) | `27004A00`, then the mute pulse |
| ATT off (back to P.AMP1) | `27003700`, then the mute pulse |

`27004A00` is the same word as P.AMP OFF. So `27` follows "no preamp in
the path", and the attenuator and preamp switching go elsewhere, as noted
above [inferred].

The switching itself goes out on the port-6 serial chain, not to the DSP
(2026-12-09, "Port 6 serial outputs" below) [FW, VM]. An earlier trace
missed it: the firmware moves the frames to PSR6 by DMA, and the emulator
logs neither port 6 nor that DMA.

### NB and NR levels, TBW, COMP  (2026-12-09)

USB, 14.100 MHz, blank test EEPROM. Touching and holding NB or NR on the
FUNCTION screen for 2.5 s opens its settings. The MULTI knob changes the
item that is selected: it is the encoder on P8_10/P8_11, active low, four
transitions a click (`ic705_panel.py`). Each value was read on the
screen [VM].

**NB: `24 DD WW LL`.**
- DD is DEPTH − 1: DEPTH 8, 9, 10 sent `07`, `08`, `09`.
- WW is WIDTH as 0–255. The screen shows it as 0–100: 48…53 sent `7A`, `7C`, `7F`, `81`, `84`, `86`, and each is the byte × 100/255, rounded.
- LL is LEVEL as 0–255, shown as a percentage: 50…53% sent `80`, `83`, `85`, `88`.
- So the defaults (LEVEL 50%, DEPTH 8, WIDTH 50) are `24077F80`.

**NR: `46 00 00 LL`.** LL is the LEVEL as shown, 0–15: 2…7 sent `02`…`07`.
The default is 4.

**TBW (TX bandwidth): the low byte of the `22` word.** The TBW key on the
FUNCTION screen cycles it:

| TBW | Word |
|---|---|
| WIDE | `22000013` |
| MID | `22000019` |
| NAR | `2200001C` |

A likely reading [inferred]: bits 3..2 are the low-cut index and bits 1..0
the high-cut index. With the low cuts 100/200/300/500 Hz and the high cuts
2500/2700/2800/2900 Hz, that gives WIDE 100–2900, MID 300–2700 and NAR
500–2500. These are the default TBW settings, but the TBW menu was not
opened to check them.

**COMP.** On: `4057BDEF`; off: `4007BDEF`. So 0x50 of the second byte is
the speech compressor [inferred]; the rest of the word is not decoded.

**Squelch: nothing is sent** (FM, 14.100 MHz, after the MTU2 fix) [VM].
- Push the AF/RF-SQL knob, then touch SQL in the pop-up at once. The knob then moves SQL: 30% went to 33% and 27% on the screen.
- Nothing went out on RSPI3 or RSPI0 for it. The squelch level stays on the ARM, which opens and closes the audio itself from a noise reading in the DSP's status words (see "FM squelch" under "Status words").
- Without touching SQL, the knob moves only RF GAIN, in FM as in SSB: `2300FD00` … `2300F000`, with the low byte FM's AGC 00.

**Status.** While the DSP has something to send it raises P7_6 (HSK0, the SHARC's
DATA2 pin [SM]; "FLAG2" in the emulator).
The ARM sends `80000000` and clocks the frame out with `FFFFFFFF` words. The
frame ends with `10000000` [emulator `dsp.c`]; the ARM reads that as a
type-1 status word (below). The ARM also polls with `80000000` about every
2.4 ms [VM]. The emulator's DSP has nothing to report on its own, so its
frames carry only the versions, unless words are injected (below).

The send path is a state machine. Its state is a byte at `[0x20380B26]`,
and it runs in the RSPI3 interrupt `0x20118E68` [FW]:
- `0x20118E00` sends a command word with `SPCR = 0xE8`.
- `0x20118E38` clocks four `FF` bytes to read a word.
- After a transfer, P7_6 decides the next step: read the DSP's word, send
  `80000000`, or go on to the next command (`0x2011EEA8`).
- `0x20118FA4` sorts a received word by its top nibble: 1 (the filler
  `10000000` is one), 2, 8 or 9, and F (versions).

The steps in full (2026-12-10) [FW]. The next step is timed by MTU2
channel 4 (TGRD_4, IRQ 162). TCR_4 is 0, so it counts P0φ/1, about
33 MHz [VM]: 160 ticks ≈ 5 µs, 960 ≈ 29 µs, 5344 ≈ 160 µs. The queue at
`0x2011EEA8` (74 entries of 8 bytes) holds commands (entry type 1) and polls
(entry type 2).

| State | Entered by | When the step comes |
|---|---|---|
| 1 | a command from the queue (`0x20118DE8`) | P7_6 low: send it (state 2). P7_6 high: the command is **dropped**; next entry after 160 ticks |
| 2 | command sent (`0x20118E00`) | received: next entry after 960 ticks |
| 3 | a poll from the queue (`0x2011950C`) | P7_6 high: read a word (state 6). Low: send `80000000` (state 4) |
| 4 | `80000000` sent | received: state 5; wait for P7_6 (pin IRQ 521) or 5344 ticks |
| 5 | P7_6 edge or the time-out | P7_6 high: read a word. Low: next entry after 160 ticks |
| 6 | `FFFFFFFF` sent (`0x20118E38`) | the word is filed (`0x20118FA4`). If the frame goes on and P7_6 is high: read again. Otherwise the frame is over: next entry after 160 ticks, or after **5344** if P7_6 is still high |

So the stock firmware never reads a word only because P7_6 is high: it
reads after a poll, or while a frame goes on. After a frame's last word
it waits about 160 µs if P7_6 is still high. It sends no command while
P7_6 is high.

**On the radio** (2026-12-10, WFM) [HW]:
- Read a word with `FFFFFFFF` only while P7_6 is high, as the stock
  firmware does. Clocking words without it shifted the replies by whole
  bytes (`00001cd3`, `d300001c`), and the stream then mostly stopped.
- With `80000000` every 10 ms, waiting up to 300 µs for P7_6 before each
  read, the SHARC answers about 100 type-1 words a second (`1C600000`,
  `1C6A0000`, …). Bits 27..26 are 3 in all of them.
- With no signal (no antenna), the S-meter field moved between `05A` and
  `06C`, about S2 on the stock scale.
- **But the SHARC then stops**, after anything from 17 to about 12 600
  words: P7_6 stays low, no more words come, and the receive audio stops
  until the DSP is started again. Tuning, or closing the squelch (a `01`
  word), seemed to bring it on, but it also stopped with no command at all.
  Tried without success: polling every 2 ms and draining, a fixed 150 µs
  before each read, reading only while P7_6 is high and sending nothing
  (command or poll) while it is high.
- All of those read on while P7_6 was high, also after a frame's last
  word, which the stock firmware never does (the table above).
- **Fixed** by following the stock steps (`radio.c`): read a word only
  after a poll or while a frame goes on; after a frame's last word, leave
  the SHARC alone for 160 µs if P7_6 is still high. P7_6 was still high
  after about half the frames. With it: 10 490 words in 100 s (one per
  10 ms poll, none unanswered), the squelch closed (`01845651`) and opened
  again, and the SHARC and its audio kept going. So the closed word was
  not the cause.
- The same mistake in the version requests at start-up made about one
  warm restart in three fail: the SHARC ran (P7_7 high), but some version
  replies were missing (tags such as `DSP 3060/`), the S-meter read
  exactly 0, the audio was silent, and later the SHARC answered only
  `FFFFFFFF`. With `dsp_read()` (the same rules) in `dsp_version()`, 9 warm
  restarts in a row came up with all tags and audio.

### Status words  (2026-12-09)

**How they are filed** [FW 0x20118FA4]:
- The type is the top nibble, with 9 counted as 1. The ARM keeps the last word of each type below 16 in a table at `0x20498770` + 4 × type.
- After the 80000000 request the ARM reads one word. Types 1, 2, 8 and F end the frame. With any other type it reads one more word.
- **Type 1:** bits 27..26 are a subtype.
  - Subtype 2: byte 1 is a sequence number and byte 0 a value. The value goes into a 10-entry ring (`0x2011E448`) once per sequence step, at most 9.
  - Subtype 1 sets a flag that `0x2011E024` uses.
- **Type 8:** byte 0 and bits 8 and 9 go to `0x20380B2B`. Bits 25..16 replace bits 9..0 of the type-1 word's upper half in the table.
- **Type F:** versions.

So the stand-in's filler `10000000` is not neutral. The ARM files it as a
type-1 word with every field 0.

**Where they go** [FW 0x2011E024]. The function copies the table into the
radio state at `0x203E1B30` (G below). It is called from the display code,
for example from `0x20078D98`.

| From | Field | To |
|---|---|---|
| type 1/9 | bits 25..16 | G+0x376: **S-meter** (below) |
| type 1/9 | bit 31 (type 9) | G+0x378: **OVF** (below) |
| type 1, subtype 1 | low half | G+0x37A |
| type 7 | bit 15; bits 13..0, signed | G+0x3AF; G+0x3B0: **CW AUTO TUNE error** (below) |
| type 0 | bits 8, 15, 5, 4 | G+0x3C7, G+0x33D, G+0x338, G+0x339 (see "Types 0 and 2") |
| type 2 | bits 23..16 | G+0x34C (see "Types 0 and 2") |

**Measured with injected words** [VM; USB, 14.100 MHz]. The stand-in now
takes test words through the machine properties `dsp-status` (queue words)
and `dsp-idle` (the word that ends each frame, default `10000000`). See
`qemu/ic705/dsp.c`. Each word below was sent as both. Only the queued
words reach the slot table at `0x20498770`; the frame-end word does not
[VM, 2026-12-09]. A queued word stays in its slot until the next word of
the same type, so one is enough.

The type-1 word's bits 25..16 are the S-meter. The reading is the end of
the bar against the screen's scale:

| Bits 25..16 | Reading |
|---|---|
| `000`, `040` | nothing |
| `080` | about S3.5 |
| `0C0` | about S6 |
| `100` | S9 |
| `140` | S9 + 13 dB |
| `180` | S9 + 26 dB |
| `1C0` | S9 + 37 dB |
| `200` | S9 + 50 dB |
| `280` and up | full scale |

- `91FF0000` gives a full meter and lights **OVF**; `11FF0000` the same meter without OVF. So type 9 (bit 31) is the ADC overload flag.
- Type 0, 2, 7 and 8 words changed nothing on the main screen.

**Type 7 is the CW AUTO TUNE error** (2026-12-09). The AUTO TUNE key is
sub-CPU ADC channel 15 at level `0x400`.
- While AUTO TUNE runs, bit 1 of the `01` word is set (`01841E52`) [VM].
- The loop at `0x2000AF84` reads the type-7 fields [FW]: bit 15 (valid) at G+0x3AF and bits 13..0 (signed error) at G+0x3B0. It multiplies the error by a per-step table byte.
- It stops with success when the result is within half a step (`0x2000B030`).
- It fails after 50 valid readings, or after 40 invalid ones (`0x2000AFF0`, `0x2000B05C`). Otherwise it retunes and tries again.

Measured in CW on 14.100 MHz, with one queued type-7 word each [VM]:

| Word | Result |
|---|---|
| `70008000` (valid, error 0) | done after 0.2 s; two beeps `44640000` |
| `70008123` (valid, +0x123) | the `13` frequency word steps down by 1 (100 Hz) every 200 ms, 10 steps; then fails, the frequency goes back to `130226C8`, and a lower beep `44320000` sounds |
| `70000000` (not valid) | fails after 0.6 s; beep `44320000` |

So a positive error tunes down. The size of the error that counts as
centred, and the step table at `0x2000B2FC`, are not read yet.

**Types 0 and 2** (2026-12-09) [FW `0x2011E188`–`0x2011E1E0`]. The reader
stores them like this:

| Field | To | Condition |
|---|---|---|
| type 0 bit 8 | G+0x3C7 | always |
| type 0 bit 15 | G+0x33D = 2 if set, 1 if clear | only when `0x20118C68` is true, else G+0x33D = 0 |
| type 0 bit 5 | G+0x338 | always |
| type 0 bit 4 | G+0x339 | always |
| type 2 bits 23..16 | G+0x34C (halfword) | only when `0x20118C24` is true, else 0 |

The two conditions read the copy of the last words sent (`0x2049882C`):
- `0x20118C68` is true when the byte behind `00` bit 22 (RX) is clear and the `22` mode code is 2 or 3 (CW, CW-R). That is CW transmit, or the receiver asleep.
- `0x20118C24` is true when the byte behind `00` bit 23 (TX) is set, the mode code is 0 or 1 (USB, LSB), and the COMP level (bits 23..20 of the `40` word) is not 0. That is SSB transmit with COMP on.
- During transmit the byte behind bit 23 (`0x204987B4` + 3) was 1 and the one behind bit 22 (+ 5) was 0 [VM].
- G+0x33D is read by `0x2010A6B0`/`0x2010A734`, entries of a table of handlers at `0x2030BB4C`. They return 6 for 0, 4 for 2 and 5 otherwise, or 7 when `0x2002EAE8` or G+0x37F holds. They are probably display-state getters [inferred].
- G+0x338 and G+0x339 become bits 5 and 6 of the byte `0x20380AF0` (`0x20115AE4`); bit 6 is held for 20 ticks.
- G+0x3C7 is read by a per-receiver state machine at `0x20100978`, `0x2010140C` and `0x20101998`.

Injecting `00000130` in CW, receiving [VM]: G+0x3C7, G+0x338 and G+0x339
became 1, and bit 6 of `0x20380AF0` was set. Nothing changed on the
screen.

**Tested in transmit** [VM; PTT = P5_5 high, see IO_MAP.md]:
- **Type 2 is the COMP meter.** USB, COMP on (level 5, `4057BDEF`), meter set to COMP, transmitting. G+0x34C followed bits 23..16 exactly, and the bar moved:

| Type 2 word | COMP meter (0–25 dB scale) |
|---|---|
| `20200000` | about 3 dB |
| `20400000` | about 8 dB |
| `20800000` | about 15 dB |
| `20C00000` | about 21 dB |
| `20FF0000` | full scale |

- **Type 0 bit 15 in CW transmit:** G+0x33D became 2 with `00008000` and 1 with `00000000`. Before any type-0 word in that transmit it was 0. Nothing visible changed on the main screen; what it shows is still open (break-in or keying state [inferred]).

**The slot writer** (`0x20118FA4`, every word) [FW]:
- It stores each word in slot (type) of `0x20498770`; type 9 goes to slot 1.
- **Type 1:** bits 11..10 of the low half are a subtype. 2 = a noise-ring sample (byte 1 is a sequence number, byte 0 the value; up to 9 missed samples are filled in). 1 sets flag +66 of the table, which makes the reader copy the low half to G+0x37A.
- **Type 8:** only when G+0x4C is 1. It puts byte 0, bit 8 and bit 9 in a struct at `0x20380B2B` (with a "new" flag at +3), and bits 25..16 into the S-meter field, as type 1 does. G+0x4C is copied from the byte `0x20380707`, which was 0 in every test, so type 8 is still untested.
- **Type 15** sets flag +65. `0x201195B0` sends a request word `E000000x` and then waits for that flag; the reply is slot 15. These are the version requests at start-up (see "RSPI3 words after boot").
- Types 3–6 and 10–14 are only stored; nothing in the ARM firmware reads their slots.
- At the end of a frame, while the RX byte (`0x204987B4` + 5) is 0, the S-meter field is cleared, so the meter falls to zero in transmit and in power-saver sleep.

**FM squelch: the noise reading is the type-1 subtype-2 ring** (2026-12-09).
The squelch state was read from the RX LED (sub-CPU PA11, as in
`ic705_panel.py`): on in SSB, and in FM on when the squelch is open.

With no status words at all [VM]:
- The squelch opens at SQL ≤ 30% and closes from 31% up.
- While it is closed, the ARM runs the cycle `00400386`, `01841650`, `01841651`, `00000186`, `01841650`, `01841651`, about every 0.3 s.
- When it is open, it sends `00400106` (with unmute `01841E50`), and the cycle stops.
- This cycle is the power saver, not an audio switch; see "The power saver cycle" below.

**The noise reading** [FW]:
- `0x2011E4D0` filters the values that type-1 subtype-2 words push into ring 0 (`0x2011E448`).
- Each value x, clamped to 64, is applied in two halves x/2 through `0x2011E490`: y ← (y × 1003 × 64 + h × 0xA7FEB) >> 16.
- That is a one-pole low-pass that settles at y ≈ 256·x [VM: x = 0x40 gave 16383, x = 0x0C gave 3071].
- y goes to G+0x2FE. Without ring data the code takes a default from `0x203E1D9A`, which holds `0x428F` [VM].
- `0x200B4310`, called from the squelch decision, copies y to `0x20380532` + 2·receiver. A read watchpoint on G+0x2FE found it. QEMU stops with "Raised interrupt while not in I/O function" at the first hit under -icount, but the register dump shows the PC.
- While the squelch is closed the filter takes few samples, probably only between the cycle's steps [VM: 600 samples moved y from 4329 to 4213].

**The decision** [FW 0x200B46D4, 0x200B44B8]:
- The noise is n = y >> 6 (`0x200B44A4`), about 4·x.
- The SQL setting is a byte s at `0x203EB11B` (0–255); SQL 45% is 115 [VM].
- s < 76 (SQL up to 30%): always open. That is the 30%/31% edge seen without status: the default n = 0x428F >> 6 = 266 is above every threshold.
- 76 ≤ s < 127 (noise squelch): `0x200B4364` picks a row (A, B, H) from the table at `0x20302E0A`. The threshold is T = A − (A − B)·(s − 76)/51 (integer division). While the squelch is open, H is added. It opens when n ≤ T, otherwise it closes.
- s ≥ 127 (above about 50%): the S-meter squelch, see below. The noise test still runs, with T = B.

| Row | A | B | H |
|---|---|---|---|
| 0, 3 | 212 | 12 | 32 |
| 1, 4 | 192 | 10 | 32 |
| 2, 5 | 122 | 10 | 32 |
| 6 | 200 | 135 | 32 |

The row comes from the byte at `0x203E2128` + 7·receiver: the high nibble
is the mode (`0x201182CC`) and the low nibble the filter, 0–2 for FIL1–3
(`0x2011832C`) [VM, read in each mode]:

| High nibble | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 |
|---|---|---|---|---|---|---|---|---|---|---|
| Mode | LSB | USB | CW | CW-R | RTTY | RTTY-R | AM | FM | WFM | DV |
| Class (`0x2002E534`) | 0 | 0 | 1 | 1 | 2 | 2 | 3 | 4 | 5 | 6 |

- The row is the filter number in FM, the filter number + 3 in DV, and row 6 in AM. So FM FIL1 is row 0, which fits the measurement below.
- When the byte at `0x20380B16` is not zero, the accessors return mode 7, filter 0 instead [FW]; what sets it is not known.
- The noise test runs only in FM and DV (classes 4 and 6), and in AM only in band 26, the air band (`0x200B43B0`, `0x2002ED7C`). In every other mode the noise test always passes, so the squelch stays open below s = 127 and only the S-meter squelch works above it.

**Bands** [FW, VM]: the byte at `0x2038070D` + receiver is the band
number; it was 10 at 14.100 MHz. It indexes 24-byte records at
`0x20307A9C`, whose first word is the lower edge in Hz (band 10:
13 900 000 to 14 350 000). There are 29 bands (0–28), from 30 kHz to
400 MHz and up. Byte 20 of the record is the S-meter table row below: 0
below 25 MHz, 1 from 25 to 74.8 MHz, 2 from 74.8 to 400 MHz, and 3
above. The other bytes of the record are not decoded.

Checked from the band stacking register [VM]: 3.55 MHz → 3, 7.05 → 6,
14.1 → 10, 28 → 18, the FM radio key (WFM) → 25, 118.5 (AM, air band)
→ 26, 145 → 27, 433 → 28. All of these fall inside the record edges.
(The 50 MHz key did not respond to the touch, so 50 MHz is untested.)

**Checked** [VM; FM FIL1, SQL 45%, s = 115, so T = 212 − 152 = 60 and
60 + 32 = 92 while open; ring fed 150 samples a step, n read from memory]:

| Ring value x | n | RX LED |
|---|---|---|
| `40` | 255 | closed |
| `0C` | 47 | open |
| `14`, `16`, `17` | 79, 87, 91 | open (≤ 92) |
| `18` | 95 | closed (> 92) |
| `13`, `11` | 75, 67 | closed (> 60) |
| `0E` | 55 | open (≤ 60) |

**The S-meter squelch, s ≥ 127** [FW 0x200B48F0, 0x200B45CC, 0x20126FBC]:
- The threshold is S_T = ((s − 127) × 16383) >> 7, from 0 at s = 127 to 16383 at s = 255. `0x200B48F0` stores it at `0x203804FA` + 2·receiver [VM: s = 179 gave 6655].
- The reading S is the S-meter (bits 25..16, kept at G+0x376) mapped through a 3-point table. `0x20126FBC` interpolates linearly between the points and keeps the end slope beyond the last one. `0x200B4750` caps S at 17293 (`0x438D`).
- The table: x from `0x203EBD97` + 6·r, y = 0, 8191, 16383 from `0x20302D3A`. r is byte 20 of the band record (see Bands above): 0 on HF, 1 for 25–74.8 MHz, 2 for VHF and 3 for UHF. At 14.100 MHz, band 10, r = 0 [VM]. The x table is in RAM at an odd address, so it is probably part of the adjustment data loaded from EEPROM, i.e. the per-band S-meter calibration [inferred].
- Row 0 is x = 61, 252, 558. So S = 8191 is about S9, and S = 16383 is about S9 + 60 dB [inferred, from the meter scale above].
- It opens when S > S_T, or S_T + 364 while the squelch is closed (state byte `0x203806FC` + receiver). The noise test (n ≤ B, + H while open) must pass as well.
- So SQL 50% opens on any signal, SQL 75% (s = 191) needs about S9, and SQL 100% about S9 + 60 dB [inferred].
- `0x200B48F0` also puts two display bytes at `0x203804EE` and `0x203804EF`. Both come from the same S_T, through 9-point tables at `0x20302DD4` → `0x20302DE6` (capped 138) and → `0x20302DF8` (capped 62). They are probably for the squelch mark on the meter [inferred].

| Row r | x (S-meter) | y |
|---|---|---|
| 0, below 25 MHz | `03D` `0FC` `22E` | 0, 8191, 16383 (all rows) |
| 1, 25–74.8 MHz | `039` `0F9` `228` | |
| 2, 74.8–400 MHz | `075` `0D5` `207` | |
| 3, 400 MHz and up | `06F` `0C3` `1F4` | |

These are blank-EEPROM stock's defaults. The rows are the radio's own
calibration: the EEPROM's `0x3FD00` (stock's `0x203EBD97`), 16-bit words,
little-endian. On the user's radio: `052 0CA 1FF`, `051 0BD 1F3`,
`05F 0CD 1FD`, `05B 0C6 1F6` [HW, the radio's EEPROM in the emulator,
2026-12-12]. Stock's screen draws S in dB as 54·S/8191 − 54 below S9 and
60·(S − 8191)/8192 above (S0 = −54 dB).

**The gain byte in the 27 word is a calibration too** (2026-12-12). The
EEPROM's `0x3FE0C` (struct + `0x10C`) holds three bytes per row group. The
first is the byte stock sends in `27` without a preamp (OFF or ATT), and
the second with one (P.AMP1/2; V/UHF always). The third is not known.

| Group | Blank EEPROM | User's radio |
|---|---|---|
| below 25 MHz | `4A 37 20` | `48 31 20` |
| 25–74.8 MHz | `38 31 26` | `3A 32 26` |
| 74.8–400 MHz | `72 37 2D` | `7F 32 2D` |
| 400 MHz up | `68 41 2D` | `89 48 2D` |

With the user's EEPROM, stock sent `27004800` at 14.1 MHz (no preamp) and
at 435 MHz, and `27003200` at 98.1 and 76 MHz [VM].

Stock's DSP stores the word at `DM(0xB2C10)`. In its S-meter, `0x12BE36`
takes bits 15..8 as a float g, then computes
103.68·log10(g · a · `DM(0xB283C)`) + 363.58. Here a is the measured
amplitude, `DM(0xB2954)`, smoothed, and `0x124412` is log10. The result
goes to `0x1249FA`, which clamps it to 0..`3FF` and puts it in bits 25..16
of the status word [stock DSP code]. So the field moves by
103.68·log10(g₁/g₀) when the byte changes. That is about 5.18 units per
dB, the same as stock's meter.

Our DSP leaves the byte out. Its field was matched to stock's at 98.1 MHz
WFM, where the byte was `32`. So the ARM adds 103.68·log10(g/`32`)
(drivers/radio.c, `radio_smeter_scaled`) and then maps the result through
the radio's row.

**The V/UHF tracking filters** (DAC 2 channels 2 and 3) are calibrated in
the EEPROM's `0x3FE7E`: ch2/ch3 pairs at 108, 146 and 200 MHz, then at
400, 435 and 470 MHz. The user's radio has `72 29`, `9F 81`, `DD E0`,
`97 43`, `C2 66`, `FC 8D`. Stock draws straight lines between the points:
in the emulator's sweep, 400–470 and 118–174 MHz, it matched to within one
step [VM].

On the radio, with a carrier from the DM-32 and the 30 dB pad in
(`23008203`), these values read more than the old fixed ones [HW,
2026-12-13]:
- 438.5 MHz: +24 units (≈ 4.7 dB) over `B6 88`.
- 145.0 MHz: +18 units (≈ 3.4 dB) over `B8 74`.

**Checked** [VM; FM FIL1, SQL 70%, s = 179, S_T = 6655, 7019 while closed; noise 0; meter stepped in `40`s]:
- Up the sweep, `0C0` (S = 5617) stays closed and `100` (S = 8298) opens.
- The S values read from memory were one step behind the meter word just fed, probably read before the new word was taken. Paired with the word before, each fits row 0 exactly: `080` 2873, `0C0` 5617, `100` 8298, `140` 10011, `180` 11724, `200` 15151, `280` and up 17293 (the cap).

The words of types 0, 2, 7, 8, 3–6 and A–E do not take part.

**The power saver cycle** (2026-12-09). The cycle that runs while the
squelch is closed is the power saver (SET > Function > Power Saver, here
in the Japanese menu). It was set to Auto (short), the default.
- With Power Saver OFF and the squelch still closed, no `00` or `01` words were sent for 15 s [VM].
- The stored words then were `00400106` and `01841650`.
- Timed from the trace over several minutes idle [VM]:

| Setting | First ~60 s after the last input | After that |
|---|---|---|
| Auto (short) | a wake-up every 303 ms | the same (checked to 138 s) |
| Auto (medium) | every 303 ms | every 653 ms (switched at 60.5 s) |
| Auto (long) | every 303 ms | every 952 ms (switched at about 61 s) |

- While the power saver ran, single taps and key presses were sometimes lost; a second one worked. Whether the first input only ends the power saver is not checked.
- Each wake-up stays awake for about 35–45 ms (median 34 ms, at most about 70 ms), in every setting. So short, medium and long differ only in the sleep time after the first minute.

The ARM keeps the words it last built at `0x204987C0` (`00`, `01`, `02`,
`11`, …), with a copy of what it last sent at `0x2049882C`.
`0x20119718` sends the `00` word when it differs from the copy [FW].
Polling the stored words through one cycle [VM]:

| Phase | `00` | `01` | byte `0x20380B8F` |
|---|---|---|---|
| awake | `00400186` (`00400386` as sent) | `01841650` | `80` |
| asleep | `00000186` | `01841651` | `00` |

From this and the builder at `0x20119CC8` [FW]:
- **`00` bit 22 (0x400000): the receiver is awake.** It comes from the byte at `0x204987B4` + 5, unless bit 0 of `0x204987B4` + 2 is set.
- **`00` bit 7 (0x80): the power saver is running.** It is set in both phases and cleared once the cycle stops (`00400106`).
- **`00` bit 9 (0x200): a one-shot on each wake-up.** `0x20119718` sends it, then clears it in the copy and clears bit 5 of `0x20380B8F`. That is why the word goes out as `00400386` but is stored as `00400186`.
- **`01` bit 0: mute**, set while asleep.
- **`01` bit 11 (0x800): the squelch is open**: `01841E50` when open, `01841650` when closed.
- `0x2011BA14` sets bits 7, 6 and 5 of `0x20380B8F` and `0x2011B9F8` clears them [FW]. By the polling these are the wake-up and the sleep [inferred].
- Bit 8 (0x100) of `00` is AGC on; it is set later in the same builder (`0x2011A4B0`, see "The AGC time constant").
- Bit 7 is also set there (`0x2011A4FC`): when G+0x376+71 or G+0x376+66 is set, or when G+0x376+65 and G+0x2D8+71 are both set. G+0x376+71 (`0x203E1EED`) was 1 while the power saver ran [VM].

Other bits of `00` that the builder sets [FW]: bit 14 NB, bit 13 NR,
bit 12 (0x1000) auto notch, bit 11 (0x800) for class 2 (RTTY), bit 6
(0x40) manual notch, bit 23 from `0x204987B4` + 3. Bits 21, 16, 15, 10,
5, 4, 3, 2, 1 and 0 come from settings bytes not yet named. These match
the NB/NR/notch measurements above.

**Transmit** (2026-12-09) [VM]. Transmit is driven by the microphone PTT,
P5_5 high (IO_MAP.md). The TX LED comes on. The words, in order:

| Mode | PTT on | PTT off |
|---|---|---|
| FM | `020011A6`, `00000100`, `45800000`, `58640080`, `01841650`, `00800100`, `00800510` | `00800100`, `020001A6`, `01845650`, `00000106`, `45800000`, `58000000`, `01845651`, `00400106`, `01845650` |
| CW | `020011A6`, `01845650`, `00000106`, `11000000`, `45800000`, `01841650`, `00800106`, `00800516` | `00800106`, `020001A6`, `01845650`, `00000106`, `11000258`, `45800000`, `01845651`, `01845E51`, `00400106`, `01845E50` |

- **`00` bit 23 (0x800000) is TX** and bit 22 is RX. The ARM first drops RX (`00000106`), then raises TX (`00800106`). In the middle it sets bits 10 and 4 (`…0516`); on release it reverses the steps.
- **`02` bit 12 (0x1000)** is set while transmitting.
- **`01` bit 11 (0x800)** is clear while transmitting, as when the squelch is closed: it gates the receive audio.
- In CW, `11` (the pitch) goes to 0 while transmitting and back to 600 (`258`) after.
- `45800000` is sent at both edges. `58640080` is sent only in FM, at PTT on, and is cleared with `58000000` at PTT off. Its low byte is MIC GAIN ("Audio levels").
- Changing RF POWER did not change any word in a quick test, but the knob turn may not have taken, so the power path is open. A second try on 2026-12-09 opened the MULTI menu (RF POWER HF 50%), but neither MULTI turns nor touching the item changed the value, so it is still untested.
- **`45` and `58` in the builder** [FW 0x2011A734, 0x2011A8C8]:
  - `45` = `0x45000000`
    - + `0x800000` when G+0x376+77 is 0;
    - bit 22 = G+0x376+78 bit 0;
    - bits 8..15 = G+0x376+79;
    - bits 0..7 = G+0x376+80.
    - If G+0x376+76 is set, the builder clears it and sets byte 7 of `[0x20119B24]`.
    - All five bytes are 0 in receive, which gives `45800000`.
  - `58` = `0x58` | G+0x324+7 | G+0x324+73 | G+0x324+0 (bytes 2, 1, 0).
    - The three bytes are set by the tone routine at 0x20060B84, which also reads the TONE/TSQL/DTCS flags.
    - Its usual source is `0x20380268`: +0 = `0x80` and +2 = `0x64`, matching `58640080` in FM transmit.
    - `0x20380268`+6/+7 are the drive level that ends up in DAC 1 channel 0 (port-6 section). So `0x80` there is probably the RF POWER setting (50 %) [inferred].
    - Correction (2026-12-12): the `58` source is r6 = G+0x324 with G = `0x203E1B30`, not `0x20380268`. Its byte 0 is MIC GAIN, which also happened to be 50 % (`80`); see "Audio levels" [VM].

An earlier reading here was wrong: a single injected word seemed to stop
the cycle for 10–20 s. That was at SQL 30%, right on the s = 76 edge, so
it was more likely the squelch flipping open.

## Port 6 serial outputs: preamp, ATT, band filters, power DAC  (2026-12-09)

The ARM switches the RF path itself. It sends serial frames bit-banged
on port 6, not RSPI3 words [FW, VM].

**How the frames go out** [FW]:
- 0x2011ED38 builds the frames, and 0x2011EC88 turns each bit into two 32-bit words for PSR6 (`0xFCFE3118`): `0x0003000d` (P6_0 = data bit d, P6_1 = clock low), then `0x00020002` (clock high).
- The strobe words come from the table at `0x2030C068`.
  - The 40- and 24-bit frames end with a high pulse on their strobe (a latch strobe).
  - The DAC strobes are held low for the whole frame and go high after it (a chip select).
- The words are collected in `0x20498B60`. DMA channel 10 (`0xE8200480`) copies them to PSR6, paced by an MTU2 timer (0x2011EBBC).
- Bits go out LSB first, byte 0 first.
- A queue of 74 entries at `0x204988E0` holds the frames waiting to go out (0x2011F1D8 adds one, 0x2011EEA8 sends the next).

| Strobe | Frame | Source in RAM | What it carries |
|---|---|---|---|
| P6_2 | 40 bits | `0x20380B7C` (5 bytes) | preamp, ATT, TX/RX path, band filters |
| P6_5 | 24 bits | `0x20380B81` (3 bytes) | VHF/UHF band (below) |
| P6_3 | 12 bits per channel | `0x20498B36` (8 channels) | DAC 1 |
| P6_6 | 12 bits per channel | `0x20498B3E` (8 channels) | DAC 2 |

- **DAC frames** are sent only for the channels marked changed. 0x2011B348 (channel, value) stores the value and sets the channel's bit in `0x20498B34` (DAC 1) or `0x20498B35` (DAC 2).
- **DAC frame format:** 4 bits of channel + 1, then the 8-bit value bit-reversed. This is the usual frame of an 8-channel serial DAC [inferred].

**Measured** (CW, 14.104 MHz unless noted; read from the RAM copies in the
emulator after each change) [VM]:

| State | 40-bit frame | 24-bit | DAC 1 ch 0..2 | DAC 2 ch 2..4 |
|---|---|---|---|---|
| P.AMP1 | `c0 54 4c 48 32` | `40 00 00` | `93 00 44` | `ff ff ff` |
| P.AMP2 | `a0 54 4c 48 32` | | | |
| P.AMP OFF | `00 55 4c 48 32` | | | |
| ATT | `10 55 0c 48 32` | | | |
| transmitting (PTT, P.AMP2 set) | `00 55 8c 48 32` | `40 00 00` | `93 61 44` | |
| 1.8 MHz | `00 47 4c 48 32` | | | |
| 3.5 MHz | `00 63 4c 48 32` | | | |
| 7 and 10 MHz | `00 1d 4c 48 32` | | | |
| 14 and 18 MHz | `xx 54 4c 48 32` (xx = the preamp bits) | | | |
| 21 and 24 MHz | `c0 38 4c 48 32` | | | `ff ff ff` |
| 28 MHz | `c0 38 4c a1 51` | | | `ff ff a3` |
| 144 MHz | `10 f1 21 14 4a` | `50 00 00` | `93 00 44` | `b8 74 ff` |
| 430 MHz | `10 f1 21 12 7a` | `28 00 00` | `96 00 44` | `b6 88 ff` |

**Every band record** (2026-12-10) [VM]: one frequency in each of the 29
band records (see "Bands"), entered with F-INP, checked by the DSP's `13`
word, then the RAM copies read. LSB, P.AMP as stored per band, SPLIT off
(with SPLIT on, byte 3 follows the transmit frequency: it held `54` with
the TX frequency at 102 MHz, so bytes 3 and 4 are probably the transmit
low-pass filters).

| Record (from) | Tried | 40-bit frame | 24-bit | DAC 2 ch 2..4 | P3 |
|---|---|---|---|---|---|
| 0 (30 kHz) | 0.5 | `00 0f 54 48 32` | `40` | `ff ff ff` | RXS |
| 1 (1.6) | 1.9 | `00 47 4c 48 32` | `40` | `ff ff ff` | RXS |
| 2 (2.0) | 2.5, 3.0 | `00 2b 4c 48 32` | `40` | `ff ff ff` | RXS |
| 3–5 (3.4, 4.7, 6.0) | 3.6, 5.3, 6.5 | `00 63 4c 48 32` | `40` | `ff ff ff` | RXS |
| 6–8 (6.9, 7.3, 8.0) | 7.1, 7.6, 10.1 | `00 1d 4c 48 32` | `40` | `ff ff ff` | RXS |
| 9 (11.0) | 12 | `c0 1c 4c 48 32` | `40` | `ff ff ff` | RXS |
| 10–13 (13.9 .. 20.0) | 14.1, 14.6, 18.1, 20.5 | `c0 54 4c 48 32` | `40` | `ff ff ff` | RXS |
| 14–16 (20.9 .. 22.0) | 21.1, 21.6, 24.9 | `c0 38 4c 48 32` | `40` | `ff ff ff` | RXS |
| 17–18 (25.0, 26.0) | 25.5, 28.5 | `c0 38 4c a1 51` | `40` | `ff ff a3` | RXS |
| 19 (30) | 30.5 | `c0 38 4c 21 51` | `40`, LPF 5 | `ff ff ff` | RXS |
| 20 (33) | 35 | `c0 38 4c 21 51` | `40`, LPF 6 | `ff ff ff` | RXS |
| 21 (40) | 42 | `c0 f0 62 21 41` | `40`, LPF 6 | `ff ff ff` | RXS |
| 22 (45) | 47 | `a0 f0 62 21 41` | `40`, LPF 6 | `ff ff ff` | RXS |
| 23 (50) | 50.1, 55 | `a0 f0 62 91 41` | `40`, LPF 6 | `ff ff bd` (50.1), `ff ff c4` (55) | RXS |
| 24 (60) | 65, 70.2 | `a0 f0 61 91 41` | `40`, LPF 6 | `ff ff c4` (65), `ff ff b6` (70.2) | RXS |
| 25 (74.8, FM radio) | 102.3 | `10 f1 21 14 4a` | `90` | ch 2 tracks, `ff ff` | RXS VRXS |
| 26 (108, air) | 118.5 | `10 f1 21 14 4a` | `50` | `a5 36 ff` | RXS VRXS |
| 27 (137) | 145.0 | `10 f1 21 14 4a` | `50` | `b8 74 ff` | RXS VRXS |
| 28 (400) | 433.0 | `10 f1 21 12 7a` | `28` | `b6 88 ff` | RXS URXS |

- **Records 19–24 (30–74.8 MHz)** were added on 2026-12-15 [VM]. The emulator's stock firmware had refused them because its sub-CPU reported the diode-matrix model code (block bytes 0..2) as `00 00 00`. The emulator now models the matrix, and with the radio's `71 4d 70` they work. They take the HF path (RXS only, the HF/V-UHF relay on HF). LPF 6 is byte 1 `08` (set) / `04` (reset) of the 24-bit frame. Records 19–24 were entered in turn, so the preamp bits of byte 0 are each record's stored ones. DAC 2 channel 4 changed with the frequency inside records 23–24.
- **Transmit from 25 MHz up** [VM, UNLK (ARM P0_4) held high so that stock keeps transmitting]: the HF changes (byte 0 → 0, byte 1 bit 0 set, byte 2 bit 6 → bit 7), plus byte 4 bit 6 → bit 7: 28.5 MHz `00 39 8c a1 91`, 50.1 MHz `00 f1 a2 91 81`, 70.2 MHz `00 f1 a1 91 81`. The relays get the HF pulses (`40 02 00` on, `40 01 00` off). DAC 1 channel 1 is `76` on 50.1 MHz and `61` on 70.2 MHz. The 02 word has no HF bit from 25 MHz up: USB `020001A0` on 28.5 and 50.1 MHz, `020001A4` on 7.1 MHz.
- Byte 1 of the 40-bit frame is byte 17 of the band record, with bit 0 set when the preamp is off (`0e`→`0f`, `46`→`47`, `1c`→`1d`; record 9 had P.AMP1, so `1c`). Byte 2 is byte 16 of the record (`54` below 1.6 MHz, else `4c`), byte 4 is byte 11 (`32`, `51`, `4a`, `7a`).
- P3 is the port-3 data register (`0xFCFE300C`): `2402` on HF, `6402` on VHF, `a402` on UHF. Bit 13 RXS, 14 VRXS, 15 URXS.
- On V/UHF DAC 2 channels 2 and 3 move with the frequency: tracking filters. As in WFM, the values are per radio (calibration), so these blank-EEPROM ones are only a starting point.

How to read the 40-bit frame [VM, bit meanings inferred from these states]:
- **Byte 0:**
  - bit 7 = preamp on (P.AMP1 or P.AMP2);
  - bit 6 = P.AMP1;
  - bit 5 = P.AMP2;
  - bit 4 = attenuator in. It is also set on 144 and 430 MHz with no ATT selected, so on V/UHF it may mean something else.
- **Byte 1:**
  - bit 0 = preamp bypassed (OFF, ATT, transmit);
  - bits 1..7 = the HF band-pass filter, one pattern per filter range (1.8, 3.5, 7–10, 14–18, 21–28 MHz, V/UHF).
- **Byte 2:**
  - bit 6 = no attenuator (cleared by ATT);
  - bit 7 = transmit, which also clears bit 6.
- **Bytes 3 and 4** change from 28 MHz up, so they probably hold the low-pass or band-select lines of the upper bands.

The band records seen on 3.5 and 7 MHz had the preamp off (`00` in byte
0); 18–28 MHz had P.AMP1. The preamp is stored per band.

**RF power:**
- DAC 1 channel 0 is the TX drive level. 0x20062730 sets it: it ramps `0x20380268`+6 one step per call towards the target at +7, then 0x2011B974 writes it as channel 0 (G+0x4E).
- The target comes from a per-band table of power points at `0x203EBD97` + 8·band + 94..101 (seen: `3f 66 93 d7 d7`).
- With RF POWER at 50 % (`0x80` in `0x20380268`) channel 0 holds `0x93`, the third point, so the table probably holds the drive values for 0.5, 1, 2.5 and 5 W [inferred]. It was `0x96` on 430 MHz.
- RF POWER itself could not be changed here (below), so this is from one setting only.
- DAC 1 channel 1 goes from 0 to `0x61` while transmitting; what it drives is open.

The emulator models a port-2 595 chain with the names HPR1S, HPR2S, HPOFS,
HATTS and HATOFS (`qemu/machine/gpio.c`, `RZA1H_DEBUG=sr595`). In this
trace that chain latched only three times, all near power on, while the
preamp and ATT changes above all went out on port 6. Which chain the
service-manual names really belong to is open.

**The chain at power on** [VM, decoded from the pins with
`RZA1H_DEBUG=gpio6`, 2026-12-10]. Before any band state, the stock
firmware sends:
1. Both frames all zero.
2. On each DAC, codes 9, 12 and 15 (beyond the eight channels, probably
   the DAC's own set-up) with `00`, `FF`, `FF`, then every channel 0.
3. The 24-bit frame `02 55 55`, then 30 ms later `00 00 00`.

The same decoding of the band frames gives the bytes of the RAM copies
above, so the bit order in this section is confirmed at the pins.

**The 24-bit frame also pulses latching relays** (2026-12-10) [VM, SM, HW].
The RAM copy only ever shows the resting value (`40` on HF). At the pins
(`RZA1H_DEBUG=gpio6`, a band change per step with F-INP), the stock
firmware sends short coil pulses on top of it. The frame goes to the PA
unit: three 74HC4094 on PASTB (service manual p92), whose outputs are
latching-relay coils (`L7SS`, `L7RS`, …).
- **Six HF low-pass filters**, one relay each, with a set and a reset coil:

  | LPF | Set coil | Reset coil | Band records | Tried |
  |---|---|---|---|---|
  | 0 | byte 2 `80` | byte 2 `40` | 0, 1 (to 2.0 MHz) | 0.5, 0.68, 1.9 |
  | 1 | byte 2 `20` | byte 2 `10` | 2, 3 (2.0–4.7) | 2.5, 3.6 |
  | 2 | byte 2 `08` | byte 2 `04` | 4–6 (4.7–7.3) | 5.3, 6.5, 6.95, 7.1 |
  | 3 | byte 2 `02` | byte 2 `01` | 7–10 (7.3–14.35) | 7.6, 10.1, 12, 14.1 |
  | 4 | byte 1 `80` | byte 1 `40` | 11–14 (14.35–21.45) | 14.6, 18.1, 20.5, 21.1 |
  | 5 | byte 1 `20` | byte 1 `10` | 15–18 (21.45–30) | 21.6, 24.9, 25.5, 28.5 |

- **One relay between the HF and the V/UHF path:** byte 0 bit 2 (`04`) switches to HF, bit 1 (`02`) to V/UHF.
- **The pulses**, ORed onto the new band's resting frame:
  - HF to HF with another filter: the old reset coil 4.5 ms, old reset + new set 7 ms, the new set 4.5 ms, then rest.
  - V/UHF to HF: `04` 7 ms, `04` + set 11 ms, `04` 14 ms, then rest.
  - HF to V/UHF: `02` with the old filter's reset coil, 13 ms, then rest.
  - Within one filter, or between V/UHF bands: no pulse.
- The power-on `02 55 55` is the same thing: every filter reset and the path on V/UHF.

**On the radio** [HW]: without these pulses, no HF filter is ever in after
power on. The HF antenna is then cut off: the S-meter at 680 kHz AM read
`0x18`–`0x1D` with an external antenna. With them (`radio.c`
`switch_relays()`), the same station read `0x1C6` with clear AM audio,
and the 7–15 MHz noise floor rose from about `0x18` to `0x0C8`–`0x0F8`.

**P8_14 is REFV** [SM p77/p82/p85]. It goes through a low-pass to the 64.512 MHz
TCXO's VCONT (X411), so it trims the reference frequency. Stock drives it
as a peripheral output: function 6, **PWM2G** of the PWM timer [FW
0x2011B418]: STBCR3 bit 0 cleared, PWM2's period `PWCYR_2` 0x1FF,
`PWBTCR` F7, the trim in `PWBFR_2G` (G+0x35E; 0xFF with a blank EEPROM,
updated by 0x2011B458), `PWCR_2` bit 3 to count, then the pin.

Held low as a GPIO, as our `radio.c` did until 2026-12-12, the radio was
about 9 ppm low (4 kHz at 438.5 MHz, 1 kHz at 145.5, against a DM-32);
high, about 6 ppm high [HW]. FM voice did not mind; M17 did not decode on
UHF. `radio.c` `ref_start()` now runs the PWM as stock, at 0xFF: within
about 0.4 kHz at 438.5 MHz. This radio's own trim (an EEPROM
calibration) is not found yet; console `tx ref HEX` sets it by hand.

## WFM broadcast receiving on the radio  (2026-12-10)

Our firmware (`src/drivers/radio.c`, `rf.c`) receives VHF broadcast on
the real radio. What it takes, in order:

1. The DSP start-up (DSP_BOOT.md), then the stock firmware's next words:
   `12000000 30000500 3100CB33`, 0.45 s later `020001A0`, then the saved
   state block (the second block in "RSPI3 words after boot").
2. Port 6 and P3_13..15 as outputs, then the power-on chain above.
3. The WFM band state, as the stock firmware's FM RADIO key [VM]:
   - 40-bit `10 f1 21 14 4a`, 24-bit `90 00 00`;
   - DAC 1 `93 00 44 00 00 00 00 00`, DAC 2 `00 00 xx ff ff 00 00 00`;
   - P3_13 RXS and P3_14 VRXS high;
   - DSP words `020001A2 11000000 13ffffff 01845E51 22000F13 2300FF00`,
     where `ffffff` is the frequency in 100 Hz.
4. The frequency in BCD into the sub-CPU's registers 6..10. The sub-CPU
   then sends its own word to the front unit and pulses its PLL lines, the
   same as for the stock firmware [VM].

**DAC 2 channel 2 is per radio** [HW]. It tunes a filter in front of the
receiver (a tracking band-pass, [inferred]), and the signal is only there
when it is close.
- The stock firmware with a blank EEPROM in the emulator used 0x10 at
  76.5, 0x40 at 88.0, 0x6E at 98.1, 0x82 at 102.3 and 0x9C at 107.9 MHz.
- On the user's radio those gave only noise. Swept by hand, the quietest
  audio was at 0x2A for 89.5 MHz and 0x56 for 102.1 MHz, each about
  ±0x10 wide. That is 3.5 steps per MHz, 0x1C..0x2B below the blank-EEPROM
  values.
- So the stock firmware must take it from the radio's calibration in the
  EEPROM. Where, and the curve below 88 MHz, are open; `radio.c` uses the
  straight line through the two points.
- DAC 1 channel 2 and DAC 2 channels 3 and 4 made no difference that
  could be heard over 0..FF.

**How it was measured.** The radio's USB sound card (PCM2901, "USB Audio
CODEC" on the PC) carries the receive audio. Recorded at 48 kHz:
- no signal gives FM noise at about −6 dBFS with a flat spectrum
  (spectral flatness 0.36..0.40 over 200 Hz..12 kHz);
- a station lowers the flatness (0.04..0.25 seen) and shows speech or
  music in a spectrogram.

Signals were weak even when tuned: no antenna was connected during
these tests [HW]. The weak signals are therefore not a sign of anything
missing in the set-up.

**The GPIO the stock firmware drives and ours did not** [VM]:
- P1_4, P1_5, P4_12 ESTA, P7_14 DSP_PD and P11_0..2 high;
- P4_9..11, P5_0 TRAS, P5_11..15, P8_14, P9_8..15 and P10_2/4/5 low.

Setting them changed nothing in the USB audio. `radio.c` sets them anyway,
in case the speaker path needs one of them.

## DV DSP (C5517) on RSPI0

Packets are `[L][type][data…][FF]`. L counts the bytes before `FF` [VM].

| vt (s) | ARM → DV DSP | Reply |
|---|---|---|
| 2.901 | `03 00 00 FF` (version) | `16 00 "1.11-000" "1.41-000" 01 01 01 01 FF` (stand-in, from the strings in flash `0x010000`) |
| 10.3176 | `08 01 10 00 00 0C 00 01 FF` | — |
| 10.3195 | `12 30 60 00 00 00 2A F8 00 0A 00 50 00 50 00 00 00 01 FF` | — |
| 10.3200 | `0C 31 02 78 00 01 00 03 00 05 00 02 FF` | — |

The three later packets come with the second RSPI3 block, so they are
probably settings (type `01`, `30`, `31`). Their meaning is unknown. The
C5517's boot itself (from flash `0x010000`) was not seen on any link in
this run. [FW 0x201FFF08] is where the version is asked.

## FPGA

The FPGA is configured in passive serial mode, with the ARM in charge:
- MSEL is strapped [SM]; reading those straps as passive serial is [inferred].
- Its own flash pins (ASDO, nCSO) are not connected [SM].
- nCONFIG, nSTATUS and CONF_DONE go to the ARM; DCLK is RBT_CK; DATA0 is RBT_DI [SM].

So when the ARM reads the image flash on RSPI4, the FPGA clocks in the same
bits. The likely sequence [inferred]:
1. The ARM pulses nCONFIG.
2. It reads the bitstream from `0x180000` on.
3. It watches CONF_DONE.

What the emulator shows [VM]:
- At 0.799 s, well before POWER, the ARM pulses nCONFIG.
- The emulator reports CONF_DONE at once.
- At 0.899 s the ARM reads only 13 bytes, at `0x180011`.

The configuration routine is `0x2011D1D4` [FW]; it and the real radio's
behaviour are in [DSP_BOOT.md](DSP_BOOT.md).

Its version is read through the SHARC (`E0000002/3`) [FW] [VM].

## The main receiver's IQ (SHARC SPORT4A)  (2026-12-10)

The FPGA sends the main receiver to the SHARC on SPORT4A (DFR_RXIF) as
complex baseband [HW]. Captured through our own SHARC program, which
copied SPORT4A to SSIF3 for `scope raw` (the low byte does not reach the
ARM; bit 8 marked the slots):
- 48 000 complex samples a second, one per SPORT frame: slot 0 I, slot 1
  Q, 24 bits, left-justified (the low byte is not data).
- Centred on the tuned frequency, about ±12 kHz flat in WFM.
- **The spectrum is mirrored:** I + jQ puts a station above the tuned
  frequency at a negative frequency. Tuned to 10.002 MHz, WWV's carrier
  (10.000 MHz, 2 kHz below) came at +1950 Hz; FT8 on 7.074 USB came at
  −0.75 … −1.6 kHz. I − jQ is the true baseband.
- WWV came about 40 Hz off (+1950 instead of +2000 Hz, about 4 ppm),
  probably the reference oscillator; not checked against stock.
- The level: noise about −62 dB full scale over the 48 kHz on 40 m, a
  local FM station (98.1 MHz) about −56 dB.

Our program's receive machines (src/dsp: ssb.c, am.c, nfm.c) demodulate
from it. WFM does not: the FPGA demodulates wide FM itself (SPORT4B).

**What SPORT4B carries in WFM** (2026-12-13, 99.9 MHz, a strong
station; captured with the probe word `7C 02/03 0001` and `scope dv`) [HW]:
- Slot 0, the demodulated signal at 48 kHz: flat to about 15 kHz, down
  more than 60 dB by 17 kHz, the 19 kHz pilot at about -36 dBFS, and
  nothing above 20 kHz (below -85 dBFS). Mono only: the stereo difference
  signal (23..53 kHz) and RDS (57 kHz) are not there.
- Slot 1 is not continuous. It carries blocks of 1024 words, then 576
  words of `0x8000..` (full negative), 1600 frames in all (33 ms, 30 a
  second), the same rhythm as the band scope's blocks on SPORT3A. In a
  block, even and odd words are two slowly changing series (an I/Q pair,
  [inferred]) at about -35 dBFS.
- So no stream from the FPGA holds RDS: slot 0 is filtered below it,
  SPORT4A is the main receiver's IQ at 48 kHz (too narrow for the ±75 kHz
  of broadcast FM), and slot 1 and the scope come in bursts with gaps of
  12 ms, longer than an RDS block (22 ms of 26 bits would mostly be cut).
The band scope's samples (SPORT3A) cannot serve: they come in blocks of
1024 every 33 ms, at a rate that depends on the span.

**WFM stereo** (ours, 2026-12-18, src/dsp/wfm.c; our FPGA only: its
SPORT4B carries the whole composite at 192 kHz, flat to 60 kHz).
- The composite is (L+R) + (L−R) sin 2ωt + p sin ωt (ITU-R BS.450). A
  phase-locked loop on the 19 kHz pilot (about 10 Hz wide) gives
  sin 2ωt; the difference D is the composite times it, through the same
  47-tap decimating FIR as the sum S, so both have the same delay; each
  then gets its own DC blocker, 75 µs de-emphasis and 15 kHz low-pass.
  L = S + D, R = S − D.
- Stereo is on after the pilot has been there and locked for 0.25 s, off
  as soon as that fails for as long. In the status word (`1C......`), bit
  15 (ours) is 1 in stereo; the ARM keeps it in radio.stereo.
- Checked in a Python model of the same arithmetic (L 1 kHz, R 3 kHz):
  nothing of either in the other channel, with the pilot 2 Hz off too,
  and with the composite upside down (which only turns L and R upside
  down). On the radio: 99.9 and 102.1 MHz lock (bit 15) [HW].
- **The SHARC's time** [HW]. The core runs at 245.76 MHz: 5120 cycles a
  48 kHz frame. The first version (a sine, a cosine and a division for each
  of the four samples, and four 47-tap FIRs with a ring's wrap on every
  tap) took 5727 cycles a frame on average: the input fell behind, main.c
  skipped ahead about 9 times a second, and every station sounded broken,
  in mono too. Now the pilot's oscillator turns by a rotation, the loop
  moves once a frame, and one loop works out the four FIRs (the sum, the
  difference, RDS's I and Q) on their symmetric taps from rings kept twice
  (no wrap): 4119 cycles a frame on average, the receiver 2772 at most, no
  skips. The debugging words `DB00008k` read the most cycles by part
  (k = 0 the whole frame, 1 before the receiver, 2 the receiver, 3 after
  it, 4 the transmitter) and `DB000085` the average (status.c).
- The web page plays it: the remote audio's words (armlink.h) carry, in
  stereo, a `17` word with R after each `1A` with L; `/audio` sends pairs,
  and the page's STEREO mark follows bit 15 (the `led` event's fourth
  field). The TCI server gets (L+R)/2.
- The speaker codec's two slots are L and R with headphones in, the sum
  without (above, "The headphones are stereo"). USB and the Bluetooth
  headset stay mono (the hardware).
- The ARM's `radio_wfm_mono` asks for mono (the `66` word's bit 1); no
  setting sets it yet.

## Transmit from our SHARC program  (2026-12-11)

Our program (src/dsp: rf.c, tx.c) transmits as stock's does on the same
PA set-up (`drivers/radio.c`): 1.15 W and ID 0.62 A at RF POWER 10 % in
FM on 438.5 MHz, into the 5 W dummy load, the same as stock's SHARC
[HW]. What it took:

**The SHARC's SPI devices** [stock, seen in the simulator; HW]. Besides
the attenuator (FLAG9's latch, "RF gain" above), stock writes three
devices on its own SPI port, each selected by a FLAG held low:
- FLAG7, the receive ADC (SCS_ADC): 3-byte writes (16-bit register, then
  the value); `00FF01` makes the writes take effect. At start
  `000800 000901 000B00 000D00 001000 001481 001500 001600 001700
  002A01 010101 00FF01`. Register 8 is the power mode: `000801`
  (standby) when the `00` word's RX bit (22) goes off, `000800` when it
  comes back.
- FLAG6, the transmit DAC (SCS_DAC): 2-byte writes. `0001` at start and
  at TX on (bit 23), `0200` at start, `000F` at TX off (powered down).
  **Without `0001` there is no RF at all** [HW: FORL 4, the DM-32 at
  the noise floor, with a full IF].
- FLAG8: 4-byte writes at start only, `03040000 03180000 03080000`; what
  it is is open.
- At TX on stock also raises FLAG4 and drops FLAG5; at RX on, FLAG4 low
  and FLAG5 back (the 30 dB pad's line).
These writes take a while: done before P7_7 goes high, or the ARM's
version requests went unanswered.

**The transmit IF, SPORT2A (DAI P03)** [HW, DM-32 at 438.5 and 145.5 MHz]:
- Complex baseband at the tuned frequency, 48 000 samples a second,
  slot 0 I, slot 1 Q, as the receive IQ. Zeros: no RF.
- **Mirrored, like the receive IQ:** I + jQ = e^(+jωt) at +6 kHz came out
  6 kHz *below* the carrier on both bands. So z is sent as its
  conjugate. Not seen on HF, but the receive side is mirrored on HF
  too.
- The level: the RF follows |z| linearly up to about 0.03 of full scale.
  Above that the radio's ALC (the sub-CPU's ALCL reading rises) holds
  the power near the RF POWER setting:

  | Carrier (×32768) | 0x40 | 0x100 | 0x200 | 0x300 | 0x400 | 0x1000 | 0x2000 |
  |---|---|---|---|---|---|---|---|
  | DM-32 dBm | −84 | −71 | −64 | −60 | −58 | −57 | −57 |
  | Po (W) | — | 0.04 | — | 0.54 | 0.86 | 1.06 | 1.15 |

  These figures are at 10 %, UHF. How RF POWER and the IF level combine
  at higher settings is open.
- FM and CW run at 0.25 (in the ALC, as stock's power shows), SSB peaks
  at 0.03, AM's carrier at 0.015 (a quarter of the peak power: 0.2 W
  against 0.91 W PEP, measured).

**The microphone** [SM p81, HW]. The microphone's codec IC251 (the
speaker codec) sends its ADC on DAR_MIC1, DAI P19, which stock's SRU
routes to SPORT3B.
- Its right ADC (slot 1) is on, after 21 dB of PGA (stock's set-up); its
  left ADC is off and slot 0 reads 0.
- At rest: a DC offset of about 1366/32768 and noise of about 3 LSB of
  16 bits. Playing noise on the speaker raised the noise to 5 LSB.
- IC301 (the USB codec) sends its ADC on DAR_MIC2, DAI P11, SPORT0A:
  both slots live, the PC's audio [inferred].
- Reading a SPORT receive buffer that is empty stalls the SHARC's core
  (the DSP stopped answering) [HW]: read it by DMA.

**The headphones are stereo** [SM p81, HW, 2026-12-18]. The [SP] jack
has a left and a right channel (SM, the connector table); the speaker
codec IC251 drives both. Stock's set-up for the speaker (the one
board.c copied; what stock writes with headphones in is not known)
leaves the right DAC off (`25 A0`), muted (`2C 80`), and HPROUT muted
and fed from the left DAC: only the left ear heard anything. Tried with our test word
`67 00 00 0m` (a 1 kHz tone at the AF gain in slot 0 for bit 0, slot 1
for bit 1):
- Slot 0 (the left DAC, through HPLCOM) plays in the left ear and on the
  speaker.
- Slot 1, once the right DAC is on and HPROUT is fed from it, plays only
  in the right ear: not in the left, not on the speaker.
- So board.c adds `25 E0`, `2C 00`, `3D 00` (the left DAC no longer into
  HPROUT), `40 80` (the right DAC into it) and `41 6F` (HPROUT on, not
  muted, +6 dB as stock's HPLCOM `3A 6F`). In mono main.c writes the
  same sound into both slots: both ears hear it; WFM stereo writes L and R
  (below).
- **Headphones in or not**: the sub-CPU's EXTSPK, bit 0 of its block byte
  0x35, 1 with a plug in [HW]. It reports it on a change and after its own
  start, not after the ARM's: the ARM asks once at start (register 11 bit
  2, docs/ic705/SUBCPU.md). The ARM tells the DSP with our word
  `66 00 00 0m`: bit 0 headphones in, bit 1 WFM in mono only. Without
  headphones the left slot (the speaker's) is (L+R)/2, so the speaker does
  not lose what is only on the right.
- USB and the Bluetooth headset cannot be stereo [SM p81, p87]: IC301's
  one USB_AF line feeds both inputs of the USB audio chip (IC1191,
  PCM2901), and one BT_AF line goes to the Bluetooth module (IC1131),
  whose right-channel pins are not connected.

**The modulators** (tx.c), by the `22` word's mode:
- FM: pre-emphasis, a clipper, a 3 kHz low-pass, 5 kHz deviation
  (2.5 kHz in FM-N). An 88 Hz test tone opened a DM-32's 88.5 Hz tone
  squelch, and 100 Hz did not.
- AM: carrier plus audio.
- SSB: the Weaver method (300–2700 Hz).
- The ALC (SSB and AM, ours) [HW, 2026-12-18, dummy load]: below the
  radio's ALC the RF follows the IF linearly, and how much depends on the
  band, not on RF POWER (an IF of 1024/32768 gave 0.34 W at 14.2 MHz at
  10, 50 and 100 %); RF POWER sets only where the ALC holds it. Per band
  at 1024 and 10 %: 1.9 MHz 0.40 W, 3.6 0.55, 7.1 0.40, 10.1 0.44, 14.2
  0.34, 18.1 0.24, 21.2 0.10, 24.9 0.05, 28.5 0.39, 50.2 0.24, 145 0.12,
  433.5 0.11. So the ARM sends a peak for the band and RF POWER (our
  `6F 00 LLLL`, L/32768; radio.c alc_level), just into the ALC, and
  tx.c's limiter (2 ms look-ahead, 0.5 ms attack, 200 ms release) holds
  the envelope's peaks there. A tone from 1x to 8x full scale then gave
  1.07–1.15 W at 10 % and 4.1–4.3 W at 40 % on 3.6, 14.2, 24.9, 50.2
  and 433.5 MHz, the ALC meter at 6–13 %. AM: the same limiter on the
  audio, never past 100 % (carrier 0.34 W, peak 1.2 W at 10 %, also at
  8x).
- COMP (SSB, ours): `6A 00 0E LL`, on (E 1) at level LL 0..10, up to
  2·LL dB of gain before the modulator (tx.c compress). While it is on
  and transmitting, the status word's type 1 carries subtype 1 (bits
  27..26) and the compression in dB×10 (bits 25..16) instead of the
  S-meter. [HW, 2026-12-18, 14.2 MHz, 10 %] a tone at 0.25: 0.08 W
  without, 0.89 W at level 5, 1.11 W at level 10 with the meter at
  7.6 dB.
- CW: the carrier follows the keyer's envelope (below). RTTY: a carrier
  (its mark only, no keying yet).
- Every mode has 5 ms raised-cosine ramps.
- The digital modes send nothing yet.

**PTT.** The microphone's PTT (P5_5, high when pressed) keys the transmitter for as long as it is held, 3 minutes at most (`drivers/radio.c`).

**The CW key and keyer** (ours; src/dsp/keyer.c, `drivers/radio.c` key
section) [HW, 2026-12-17]:
- The KEY jack: tip = dot (and a straight key), ring = dash, sleeve =
  common [SM p18]. Each side is a resistor ladder into the ARM's ADC,
  shared with the external keypad: AN4 (SKYS) the tip, AN5 (DSHK) the
  ring. Released 1023, the keypad's levels 412..880, the paddle closed
  about 110; under 300 is pressed.
- The ARM reads both every 2 ms (the radio task's loop) in CW, and sends
  the paddle when it changes: `69 00 00 0p`, bit 0 dot, bit 1 dash
  (swapped already for a reversed paddle).
- Its settings: `68 0k vvvv`, k = 0 KEY SPEED (WPM), 1 the key type
  (0 ELEC-KEY, 1 BUG-KEY, 2 STRAIGHT), 2 Iambic B, 3 the dash ratio x 10
  (28..45), 4 the rise time ms, 5 the side tone level %, 6 the pitch Hz,
  7 BK-IN, 8 BK-IN's delay in dots x 10, 9 on (the keyer in use: CW and
  our DSP). Sent when they change, and all again after a mode change.
  CW PITCH also sets the receiver's BFO (the `11` word) with our DSP.
- The DSP times the elements to the sample: a dot 1.2 s / WPM, the
  space a dot, a dash ratio x a dot; raised-cosine edges over the rise
  time. CW's carrier follows that envelope while transmitting; the side
  tone (the envelope x the level, at the pitch) goes to the speaker and
  the headset, transmitting or not. With BK-IN off the paddle makes the
  side tone alone (practice), and keys the carrier while the PTT holds
  the transmitter.
- BK-IN (semi break-in): the paddle pressed starts a transmission; the
  keyer remembers what the paddles do until the transmit bit has been on
  12 ms (the ARM's TX start takes about 60 ms, the PA's bias last), so
  the first element is late, never short. While transmitting, the status
  word's type 1 carries subtype 2 (bits 27..26), bit 16 1 while the
  keyer still wants the transmitter: sending, or within the delay of the
  last element. At 0 the ARM ends the transmission.

## Transmit meters and their calibration  (2026-12-11)

[FW, HW] The calibration struct in the EEPROM (the RAM copy is G-struct
`0x203EBD97`), per band group (HF, 50, 70, VHF, UHF):
- `0x3FD5E`: the power table, eight drive values a group (DAC 1 channel 0).
- `0x3FD87` + 4g: ALC, two LE16 words A, B. Stock's meter is
  (ALCL − A)·8191/(B − A) of 16383. Under a condition not yet known,
  stock scales A and B by 1.2. On UHF: 141, 936.
- `0x3FD9B` + 2g: a third ALC word, used only by the self-test.
- `0x3FDA5` + 8g: SWR, four LE16 words: FORL and REFL on 50 Ω (p0, p1),
  then on a 2:1 load (p2, p3). On UHF: 818, 400, 703, 795. Stock
  (0x200B59BC, 0x200B5B94):
  - K = 85·p2/(p3 − p1·p2/p0);
  - with FORL F and REFL R: 0 if F ≤ 20; T = F·p1/p0; 0 if R ≤ T;
  - d = (R − T)·K, full if d ≥ 0x40000;
  - d >>= 2, full if d > 64F;
  - |Γ|·1023 = d·1023/(64F).

  The meter's scale table (`0x20302D80`) puts SWR 1.5 at 20 %, 2 at 33 %
  and 3 at 50 %.
- `0x3FE24`: the PA's bias, FIDV ×5 then DIDV ×5 (`drivers/radio.c`).

The meter routines are in a jump table at `0x200B5C08`: index 3 is SWR,
4 is ALC.

ALCL comes from the sub-CPU. Bit 0 of its write register 12 asks for one
reading (bits 1 and 2 ask for two other slots). Each bit asks only once
(sub code 0x08003c58), so the ARM must ask again: we write `1F` every
100 ms while transmitting. The answer comes back in the sub's block at
0x27/0x28, 7 + 7 bits. It reads 142 at rest and 1023 in the ALC.

## Audio (SSIF0)

SSIF0 is switched on (TX and RX) right after the versions, at 3.249 s
[VM]. From then on the firmware switches it off and on about once a second
(virtual time). This may be a stall-recovery path that runs because the
emulated SSIF has no real DSP behind it [inferred]. Format, rate and
direction of the samples are open.

## Band scope (SSIF3)  (2026-12-10)

The SHARC sends the band scope's sweeps on a serial audio line to the ARM's
SSIF3, next to an audio slot. On the radio this works with
`drivers/scope_rx.c` [HW]; the stock steps are [FW] unless tagged.

**The receiver** (stock set-up `0x200FF40C`):
- Modules on: SSIF0, SSIF3, SSIF5 (STBCR11 bits 5, 2, 0) and SCUX (STBCR8 bit 1).
- Pins: P2_6, P2_8 (BCLK), P2_9 (FRM), P2_10, P2_11 function 4; P7_10 function 2. SSIF3's data is on P7_10 [HW: P7_10 idle while SSIF3 read zeros; P2_6 busy and SSIF5 receiving].
- **SSIF3 has no clock pins of its own.** SCUX: `SWRSR_CIM` (`0xE8209700`) 0 then 1, then `SSICTRL_CIM` (`0xE820975C`) = `4101`: SSIF3 and SSIF5 run on SSIF0's BCLK/FRM [FW `0x200FEEE0`]. Without this SSIF3 stays idle [HW].
- SSIF3: SSICR `002B0030` (slave, 32-bit system word, 24-bit data, I²S), FIFO reset `C3`, then RIE and REN; stock waits for an edge of FRM (P2_9) first.
- DMA channel 8: from SSIF3's receive register `0xE820C81C`, DMARS `EE`, CHCFG `61122260` (two register sets, alternating; 32-bit; source fixed). The DMAC clears REN at each switch: the stock handler `0x20100030` sets it again (CHCTRL `60`, CHCFG `| 41000000`). Stock blocks are 288 bytes; ours are 16 KB, re-armed every 10 ms.
- 48 000 frames a second, two 32-bit words each [HW: 96 000 words/s].

**The stream** (one slot; the other is audio, or 0) [FW `0x201204D8`, `0x201203B4`; HW]:
- 36 header words, bits 31..30 = `01`: bits 19..16 the tag of the `30` word the sweep was made with, bits 15..8 counting down 36 … 1 (the frames before the data). For example `40022400` … `40020100`.
- 238 data words, bits 31..30 = `10`, two 9-bit bins each: bits 16..8 bin 2k, bits 25..17 bin 2k+1. The first 475 bins are the sweep, the lowest frequency first [HW: a station tuned 200 kHz off showed where expected].
- Then `0` until the next sweep: 30 sweeps a second at ±500 kHz [HW].
- The stock screen shows bin + (G+0x86 / 5 − 80), clamped to 0 … 160 pixels (G+0x86: the REF level, inferred). Bins on the radio: about `060`–`090` for noise, up to about `140` for a strong station.

**The words that set it** (RSPI3, built in `0x2011FC24`, sent when they change) [FW]:
- `12xxxxxx`: bits 23..0 the window's centre minus the tuned frequency, in Hz, signed (`0x2011FA44`; 0 in centre mode). Stock in FIX mode, window 118.0–119.0 MHz, sends it after every `13` word: `12F9A466` at 118.916666 MHz, `12D9DA60` at 121.0 MHz, where the window stays and the marker leaves it. The `30`/`31` words stay those of the span (1000 kHz: `3093E804 31012401 30A3E800`, as in centre mode) [VM, 2026-12-10]. On the radio, `radio.c` uses it for FIX: the sweep stays put while the station moves [HW].
- `30xxxxxx`: bits 23..20 a tag (counts on whenever `30` or `31` changes; the sweeps carry it back), bits 17..8 the span in kHz across, bit 2 set in the first of the two `30` words sent. Bits 6, 4..3, 1, 0 from settings not yet named.
- `31xxxxxx`: bits 8..0 f = 1536 / span (so the SHARC samples 1.536 MHz wide), bits 15..9 18 + ⌈10 log₂ f⌉, bit 16 f = 1.
- Stock on switching to WFM: `30103204 3100881E 30203200`, ±25 kHz [VM]. The tag runs 0..15 and round.
- The SPAN key (centre mode) steps through 5, 10, 20, 50, 100, 200, 500, 1000 kHz across (±2.5k .. ±500k), then back to the narrowest. Stock in the emulator, from ±25k, one tap each [VM]: `3050C804 31005E07 3060C800` (100), `3071F404 31004403 3081F400` (500), `3093E804 31012401 30A3E800` (1000), `30B00504 3100CB33 30C00500` (5), `30D00A04 3100B699 30E00A00` (10), `30F01404 3100A24C 30001400` (20), `30103204 3100881E 30203200` (50), `30306404 3100740F 30406400` (200).
- A span over 1023 kHz spills into the tag; the SHARC then sends no sweeps until it restarts [radio, 4096 by mistake]. `radio_scope_span()` refuses it.
- The first sweep of a new span comes 60 ms after the words (±5k 175 ms, ±2.5k 260 ms); then one every 30 ms [radio].

**RSPI2 is not the scope.** The only stock code using RSPI2 (`0x2006D8B0`, `0x2006A76C`) sends SPI-flash commands (`66`, `99`: reset enable, reset): a flash, probably the Wi-Fi module's. The IC-7300 reads its scope from the FPGA on RSPI2; the IC-705 does not.

Not known: the SSIF5 stream (an audio slot, and a slot that swings between about ±full scale, `81681E00` / `7E97E100`); the REF level and speed settings (ARM side, probably).

## Links between the ARM and the SHARC  (2026-12-12)

Besides RSPI3 (command and status words), the ARM and the SHARC share
serial audio lines on the common BCLK/FRM from the FPGA (P2_8/P2_9): 48 000
frames a second, two 32-bit slots a frame, 24 bits of data at the top of
each. Every line carries 96 000 words a second whether it is used or not.
The idea (branch `arm-dv-link`): the SHARC only forwards, and the ARM does
the digital modes (modem and vocoder), which no longer fit the SHARC's
memory beside everything else.

| Net [SM p81] | ARM | SHARC | Direction | Use now |
|---|---|---|---|---|
| DCX_FMT | SSIF3 (P7_10), DMA ch 8 | DAI P10, SPORT6B (`buf_t`) | SHARC → ARM | slot 0: debug capture / echo; slot 1: band scope |
| DCX_LAN | SSIF5 (P2_6) | DAI P05, SPORT6A (`buf_a`) | SHARC → ARM | the main receiver's I/Q, raw |
| DCR_PLAY | SSIF0 transmit (P2_11), DMA ch 9 | DAI P09, SPORT5B (`buf_p`) | ARM → SHARC | the ARM vocoders' sound (or a test pattern) |
| DCX_REC | SSIF0 receive (P2_10) [inferred] | DAI P02 | SHARC → ARM? | none; board.c also drives P02: unclear |

**Link 1, SHARC → ARM (I/Q on DCX_LAN).** Our `board.c` has sent `buf_a`
(SPORT4A's input, the main receiver's I/Q) out on SPORT6A since 2026-12-10;
SPORT6A reads the same ring 4 words (2 frames, 42 µs) behind where
SPORT4A writes it [HW: debug word DB000062]. The ARM receives it on SSIF5
with DMA [HW: 96 003 words/s, I/Q noise]. Stock sends something else
there (an audio slot and a slot that swings to full scale; see "Band
scope"). The ARM sees new samples whenever it reads its DMA ring.

**Link 2, ARM → SHARC (DCR_PLAY).** Stock's SRU already routes DAI P09 to
SPORT5B (SRU_DAT2 = `0x207`); stock's use of the line is not known.
- ARM (`drivers/play_tx.c`): SSIF0 as slave transmitter, SSICR
  `002B0030` + TEN, FIFO TIE; DMA channel 9 from an 8192-word ring
  in two halves (CHCFG `61222269`, DMARS4 high half `E1`), re-armed every
  10 ms like the scope's receive. Pin P2_11 function 4.
- SHARC (`board.c`, `main.c play_take`): SPCTL5 `017189F0` (B only:
  SPEN_B, SDEN_B, SCHEN_B; I²S, 32 bits), DMA chained to itself into
  `buf_p`, a ring of 512 words like the input's. The loop reads it in
  step with the input: for input frame `rd`, the word at `rd` + the
  offset between SPORT5B's and SPORT4A's DMA (measured once at the
  start) less 8 words.
- **SPORT5B needs its DMA.** Read by the core instead, its 2-word receive
  buffer was full nearly all the time, and while it was, the main loop
  ran at 1/8 of the frame rate: 6.2k frames a second, about 240 resyncs
  a second (DB000024), even when the core did not read SPORT5B at all.
  SPCTL5 = 0 stopped it [HW]. With the DMA: 48k frames a second, no
  resyncs. (A core read of an empty SPORT buffer also hangs the core:
  BHD = 0.)
- Result [HW]: about 96k words a second arrive, all with the test
  pattern's marker, the count unbroken after the start.
- At first `buf_p` was 8 words (4 frames), read up to the DMA's index
  with the newest sample played: the ARM's sound shook [HW, the user].
  The loop stalls for up to a few ms (the longest frame 3 ms, a backlog
  of 420 words, when the SHARC still decoded AMBE itself) and then
  catches up with its input; an 8-word ring loses what came meanwhile.
  Read in step with the input from a 512-word ring it plays clean [HW].
  The room came from the vocoders leaving the SHARC (below).

**Round trip.** With the echo on (DB000060), the SHARC puts the last word
from DCR_PLAY into SSIF3's slot 0; the ARM (`scope play lag`) compares it
with where its DMA is sending: **4.78 ms, steady** (20 readings,
4770–4791 µs) [HW]. Of this, 4.67 ms is our SHARC program writing its
outputs 7/8 of a ring (224 frames) ahead of the input (`main.c`, `wr`);
the two lines with their FIFOs and DMAs take about 0.1 ms. So a line costs
next to nothing; the output ring's offset is what to shorten if the delay
ever matters.

**Tests** (console and debug words):
- `scope play on|off|st|lag`: the ARM's test pattern; `lag` gives 20
  round trips 50 ms apart (needs the echo).
- `DB00005k`: k = 0 the words read, 1 the frame's sound sample, 2 the
  sound words, 3 the word itself.
- `DB000060` / `DB000061`: echo on / off. `DB000062`: SPORT6A's index less
  SPORT4A's, + 0x10000. `DB000063`: the loop's frame count + 0x10000000
  (two readings give the frame rate). `DB000064` / `DB000065`:
  play_audio on (the default) / off. `DB000066`: SPORT5B's index less
  SPORT4A's, + 0x10000 (must stay steady). `DB000067`: core cycles over
  128 input frames >> 4 (0xA000 at 245.76 MHz). `DB000068`: PMCTL and
  the PLL's retries (below).
- A debug answer is the value at the time of the request; read it in
  the `fm` command's status words a second later.

**Slot plan for the digital modes on the ARM, and Wi-Fi later.** The lines
above are separate from RSPI1 (the Wi-Fi module) and RSPI3, so Wi-Fi does
not compete for them; remote audio and remote I/Q only need slots:

| Line | Slot 0 | Slot 1 |
|---|---|---|
| DCX_FMT (SSIF3) | receive audio (to the ARM: digital modes' discriminator, remote audio) | band scope |
| DCX_LAN (SSIF5) | I | Q |
| DCR_PLAY (SSIF0 TX) | transmit audio from the ARM (remote microphone, or a digital mode's modulator output) | digital modes' symbols / control |
| DCX_REC | spare | spare |

The lines run at 48 kHz whatever is sent; the ARM resamples for itself:
the vocoders (AMBE+2, IMBE, Codec 2) take 8 kHz (a 6× decimating low-pass
before the encoder, 6× interpolation after the decoder); 4FSK at 4800
symbols a second works at 48k (10 samples a symbol) or 24k (5).

**The vocoders on the ARM (2026-12-12).** The SHARC decodes no voice any
more: its digital voice machines pass each frame to the ARM as a callinfo
message `CI_FRAME` (codec 1 AMBE+2 and 2 D-STAR AMBE, 9 bytes; 3 IMBE,
18; 4 Codec 2, 8 + a play flag) in SSIF3's slot 0, and play silence
themselves (`dv/ambe_play.c`, `imbe_play.c`, `c2_play.c`). The ARM
(`src/vocoder`, `app/voc_cmd.c`, a task with the VFP) decodes,
interpolates 6× to 48 kHz and sends the sound on DCR_PLAY; the SHARC
plays it (`play_audio`, on from the start).
- AMBE+2 in float (as `dsp/dv`'s, built with `-fsingle-precision-constant`):
  decode 3.4 ms a frame on average at 400 MHz, encode 5.4 ms; the frames
  of a DMR and a D-STAR call from the DM-32 decode to the same sound as
  on the PC [HW].
- IMBE and Codec 2 are the SHARC's own C, unchanged: `voc test` gives the
  sums of the SHARC's old self-tests (000b60b9, 0050302f) [HW].
- The SHARC images shrank by half or more (DMR 90 → 36 KB); the mode slot
  has 10 000+ words free. The common data took 512 of them for `buf_p`.
- Open: the delay from the air to the speaker is longer than OpenDMR's
  [the user]; the encoders (microphone → ARM → transmitter).

**The PLL can stay in bypass (solved 2026-12-12).** With some builds the
SHARC started in 1.67 s instead of about 0.2 s and its loop could not keep
up (no sound, status answers late). PMCTL read back `0x28014`: PLLBP still
set, the core at CLKIN, 12.288 MHz (DB000067: 0x800). Which builds it hit
changed with the code's layout (a few instructions more in `main.c` or
`status.c`); an earlier "miscompile" was this.

The cause was our PLL steps, copied from stock's: they kept the post
divider at 2 throughout, so the steps ran at 393 MHz (the reset ratio,
over the chip's 266 MHz) and left bypass straight to the full speed. ADI's
steps for anomaly 15000020 ("the documented PLL programming sequence is
insufficient"), in the ADSP-2147x SPI boot kernel of CCES 2.12.1
(`SHARC/ldr/479_spi/479_spi.asm`, `_initPLL`), set the post divider to 4
first, change the VCO only with the core at half speed (INDIV and bypass,
out; the new PLLM in bypass, out), and set the post divider to 2 last.
`board.c`'s `pll_init()` now does exactly that, once, with no retry. On
the radio, PMCTL reads `0x20014` (DB000068 `40020014`), the core makes
5120 cycles a frame (DB000067 `0xA000`, 245.76 MHz), and the SHARC starts
in 128 ms. Five builds with the code shifted by 1, 2, 3, 5 and 9
instructions all started the same way [HW].

## Open questions

- How the FPGA routes RBT_* to the SHARC and the C5517 before it is
  configured, or whether the ARM configures it first. Also the SHARC
  BOOT_CFG and Cyclone MSEL tables: check them against the datasheets.
- When the C5517 boots (SPI master through the FPGA [SM]), and what
  P4_8 / P7_14 / P3_7 do in the sequence.
- RSPI3 words. Frequency, mode, filters, AGC, NB/NR, notch, PBT, AF/RF
  gain and TBW are decoded above; `00`, `02`, `27`, `40`, `42`, `51`–`57`
  only in part, and the status frames in part (S-meter, OVF, the noise ring). Next steps:
  - squelch and power saver: what sets `0x20380B16`; what G+0x376+65/66 mean (66 also forces byte 1 of `23` to `FF`);
  - what type 0 bit 15 and G+0x3C7 show; type 8 (needs `0x20380707` = 1);
  - the transmit words `45`, `58` and `00` bits 10/4 (`58` is probably the tone encoder's: it is built by the tone routine); the TX meters come from the ARM's ADC and the sub-CPU ("Transmit meters" above);
  - the port-6 serial chain: which chips hang on P6_2/P6_3/P6_5/P6_6, the meaning of each bit of the 40- and 24-bit frames and of the DAC channels, and how RF POWER maps to DAC 1 channel 0 (needs a working RF POWER change); 50 MHz was not reached.

  The status frames need either the SHARC program (`0x040000`,
  ADSP-21478 code) or a logic analyser on the radio.
- SSIF0: format and sample rate in stock; why it is switched off and on.
  Its transmit pin P2_11 is DCR_PLAY to the SHARC's DAI P09 [HW, "Links
  between the ARM and the SHARC"]. BCLK/FRM come from the FPGA
  [inferred from the block diagram].

## How to repeat the trace

In WSL, with a state directory of its own (never the user's profile):

```sh
XDG_STATE_HOME=$T/state RZA1H_DEBUG=dsp,dv,flash,rspi,fpga,ssif \
  python3 ic705_emu.py firmware/705E140.dat --screenshot OUT.png --seconds 120 \
  2>&1 | grep -v ' rspi4 ' > trace.txt
```

`rspi` logs every byte as `rspiN mosi -> miso`. RSPI4 is filtered out
because the flash reads are long. Group RSPI3 bytes by four to get the
words.

To drive the radio while tracing, run it with `--vnc N`; its QMP is on TCP
port 4400 + N. Then send QOM properties:

- `qom-set /machine/mtu2 dial 10` turns the main dial by 100 Hz.
- `qom-set /machine touch "X,Y"`, then `""`, is a tap. The values are raw
  12-bit: X = 3705 + (px − 25) · (418 − 3705) / 429 and
  Y = 3351 + (py − 25) · (655 − 3351) / 221, the firmware's default
  calibration.

On the main screen, the MODE button is at pixel (30, 40) and FIL at
(118, 40). On the MODE screen, the buttons are at (52, 190) SSB,
(163, 190) CW, (248, 190) RTTY, (334, 190) AM and (52, 238) FM.

Write a marker line into the trace file before each step.

More inputs used for the 2026-12-09 tests:

- `qom-set /machine dsp-status "W1 W2 …"` queues status words as if the
  SHARC had sent them; each stays in its type's slot until the next word
  of that type. `dsp-idle` sets the word that ends each frame, which does
  not reach the slots.
- `qom-set /machine/gpio pins 5_5=1` presses the microphone PTT; `5_5=0`
  releases it.
- `qom-set /machine/subcpu adc CH=LEVEL`, then `CH=0xfff`, presses a
  sub-CPU ladder key: MENU 1=0x0C0, FUNCTION 14=0x0C0, EXIT 14=0xC00,
  AUTO TUNE 15=0x400, MULTI push 0=0x400.
- `qom-set /machine/gpio pins 8_10=…,8_11=…` turns MULTI (active low, four
  Gray-code transitions per detent).
- The firmware's state can be read with `human-monitor-command "xp …"`.
- The port-6 serial state (preamp, ATT, band filters, DACs) is not logged. Read its RAM copies instead: `xp /8xb 0x20380B7C` (40- and 24-bit frames), `xp /8xb 0x20498B36` and `xp /8xb 0x20498B3E` (DAC 1 and DAC 2).
- The QMP `pmemsave` command dumps RAM to a file, for example to search the code for a literal address. The disassembly does not show the literal pools as data.
- A debug run that filters out RSPI1 and RSPI4 (Wi-Fi and the image flash) cannot show whether those links were idle.
  The stored DSP words are at `0x204987C0` (28 words), the status slots at
  `0x20498770`, and the radio state G at `0x203E1B30`.

The gdb stub (HMP `gdbserver`) halts the VM when a client attaches, and
QEMU exited each time a client dropped, so these tests poll memory
instead.

## Digital modes: transmitting  (2026-12-12)

(History: the SHARC's own transmitters, before the modes moved to the
ARM. Now the ARM makes the frequency: "The digital modes on the ARM".)

Our SHARC program transmits a digital mode from the mode part
(`src/dsp/dv/tx_*.c`, `struct dv_tx` in `rx.h`, reached through the
slot's entry `dv_slot_tx()`); `tx.c` turns the frequency it gives (Hz, a
sample) into the FM transmit IF. `dv/txmod.c` is the 4FSK modulator for
all of them: a root-raised-cosine pulse 8 symbols long, sampled at 48 kHz,
scaled to Hz a unit. While a digital mode transmits, its receiver is not
run.

**M17** (`dv/tx_m17.c`): OpenDMR's `m17_core.c` builds the frames
(preamble, LSF, stream frames), 4800 symbols/s, RRC 0.5, ±2.4 kHz.
Source VA3BPF, destination ALL, CAN 0. The voice is not the microphone
yet: a clip made on the host (Windows' speech synthesizer, through
OpenDMR's Codec 2 encoder: `dv/m17_voice.c`, 6.4 s) sent again and again.
Making a frame takes about 150 000 cycles (0.6 ms).

Results [HW, a DM-32 on OpenDMR receiving, its M17 counters read over the
cable]: at RF POWER 10 % (and drive 0x20) every transmission decodes, LSF
and every stream frame, no frame bad, on 145.5 and 438.5 MHz. At drive 0
(-97 to -101 dBm at the DM-32) nothing decodes. On UHF it decoded only
once REFV ran as stock (above).

Tests (ours, words to the SHARC):
- `75 00 00 01`: loopback. The transmitter runs while receiving and its
  IQ is the receiver's input (nothing to the FPGA): the mode's own
  receiver decodes it (`call` on the console shows the call). It decoded
  M17 whole before it worked on air.
- `74 00 0s mm`: the transmitter of digital mode mm (its part loaded)
  whatever the mode; s = 1: its frequency inverted.
- `7E 03 LLLL` with `7D ffffff`: the transmit IF a tone e^(j 2 pi f t) at
  level L in any mode. With L = 0x400 and RF POWER 10 % the power meter
  (FORL) stays flat from -6 to +8 kHz; a DM-32 tuned 10 kHz up hears the
  +10 kHz tone, the -10 kHz one 30 dB (VHF) to 70 dB (UHF) weaker.
- `DB00004k`: `tx_dbg[k]`, the transmitter's counters (M17: stream frames
  sent, the frame now, the LSF and first stream frame's checks, the
  longest frame's cycles).

## The digital modes on the ARM  (2026-12-12)

Every digital voice mode (M17, DMR, P25, YSF, NXDN48, NXDN96, D-STAR)
receives and transmits on the ARM (`src/modes`, run by
`app/voc_cmd.c`'s task, with the VFP). The SHARC (`armlink.c`):

- receiving: the channel's FM discriminator (5 units a Hz), low-passed
  and decimated to 24 kHz, a word `1D` a sample in SSIF3's slot 0; the
  channel 12.5 kHz wide, NXDN48's 6.25;
- transmitting: the microphone decimated to 8 kHz (words `1E`), and the
  ARM's frequency (DCR_PLAY words tagged 2, full scale 4000 Hz, one every
  2 frames) interpolated to 48 kHz for `tx.c`'s FM.

The rates are the ARM's choice, the word `73 rr mm tt` (48000 / k each):
`73020602` for every mode. 24 kHz is whole samples a symbol in all of
them (5 at 4800 symbols/s, 10 at 2400), 8 kHz the vocoders' rate.

The ARM's transmitters rebuild a frame as each vocoder frame is encoded;
one not ready when its symbols are due goes as silence. At the end
(the PTT let go, or the time asked for up) `radio.c` keeps the
transmitter on while the mode sends its protocol's terminator (M17 EoT,
DMR terminator with LC, P25 TDU after an LDU2, YSF TC, NXDN TX_REL,
D-STAR end pattern), 800 ms at most.

Tested [HW, 438.5 MHz, OpenDMR handhelds]: every mode receives and
transmits but NXDN96 receive (no source for it).
