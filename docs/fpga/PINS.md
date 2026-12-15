# IC521's pins

The FPGA is an Intel **Cyclone 10 LP 10CL025ZU256I8G**:
- 256-ball UBGA (U256);
- **1.0 V core** (the "Z" in the name);
- industrial temperature range, speed grade 8.

The ball list is [fpga/pins.csv](../../fpga/pins.csv), one row per ball:

| Column | Meaning |
|---|---|
| ball, bank, vccio | where the ball is and its bank voltage |
| pin | its function name on the schematic |
| net | the net it is wired to |
| dir | seen from the FPGA |
| series | a series resistor on the way |
| far_end | where the net goes |
| note | anything else |

Sources: service manual p83 (MAIN UNIT 4/8). The far ends are from p77
(block diagram), p80 (power), p81 (SHARC), p82 (ADC/DAC) and p86 (sub-CPU).

## How the table was made

The manual's PDF holds the schematic as vector graphics.
`fpga/tools/sm/trace.py` works on p83:
- it reads every wire segment and every word with its position;
- it joins the wires into nets, leaving out buses, junction dots and the
  symbol outlines;
- for each ball it finds the pin line and what the line connects to.

Every named net was then checked by eye on 200-dpi crops
(`fpga/tools/sm/crop.sh`). `make_pins.py` turns the trace and the nets
read by eye into `pins.csv`. Directions come from the arrows of the
off-page connectors on the other pages, or from what the net is.

## Summary

| Kind | Balls |
|---|---|
| Power and ground | 94 |
| Marked unused (an X on the pin) | 87 |
| Wired to a named net | 48 |
| **Hidden**: a pin line with no wire and no X | 27 |

**The manual leaves out the RX ADC and TX DAC.** On p82 both are empty
dashed boxes ("RX ADC BLOCK", "TX DAC BLOCK"). On p83 the FPGA pins that
go to them are drawn as bare pin lines: no wire and no X. They come in
differential pairs, and they are the only clock pins in use (T8, T9):

| Bank (VCCIO) | Hidden balls | Guess |
|---|---|---|
| 3 (1.8 V) | R3/T3, R5/T5, R6/T6, R7/T7 (pairs B2, B6, B7, B8), T8 (DIFFCLK_6n) | ADC data: 8 lines, DDR, plus its clock on T8 |
| 4 (3.3 V) | R11/T11, R12/T12, R13/T13, T14/T15 (pairs B17, B18, B20, B23), T9 (DIFFCLK_7n) | DAC data: 8 lines, plus a clock on T9 |
| 2 (1.8 V) | J1/J2 (L7), N1 (L13n), P1/P2 (L15) | more ADC lines or ADC control |
| 5 (3.3 V) | N15/N16 (R13), P16/R16 (R15) | more DAC lines or DAC control |

These guesses rest only on the bank voltages and the pin counts. **Until
these pins are measured, our design must leave all 27 as inputs.**

**The chips, from the board photo** (manual p. 2-2, "MAIN UNIT (TOP
VIEW)": the photo shows them; the labels leave them out). Both sit right
of the FPGA, next to its bottom-row balls:
- lower: **AD9266BCPZ-65** (Analog Devices), read off the photo as
  "AD9266 BCPZ-65 #1942"; the third digit is blurred, so check it on the
  board. A 16-bit, 65 MSPS, 1.8 V ADC in a 32-lead LFCSP, CMOS outputs
  and a data clock (DCO). With 32 leads it cannot bring out 16 bits side
  by side; its datasheet will say how they share pins. That and the DCO
  would fit bank 3's lines with T8, a clock input, as the DCO.
- upper: an Analog Devices **TxDAC**, 32-lead LFCSP. Read on the user's
  board (2026-12-14, a close photo): "TxDAC 9706BCPZ #1926", the
  **AD9706**, 12 bits, up to 175 MSPS; its datasheet is
  `private/datasheets/AD9704_9705_9706_9707.pdf` (gitea only).

### The RX ADC, AD9266, against the FPGA

From its datasheet (Rev. B, `private/datasheets/AD9266.pdf`, gitea only).
It has only 10 outputs:
- **8 data lines, two bits each (DDR)**: D1_D0 (pin 14) … D15_D14 (pin
  21). While DCO is high a line carries the odd bit (D1 … D15) of a
  sample, while DCO is low the even bit (D0 … D14). Data and DCO change
  together (skew 0.1 ns typ.), so the FPGA must sample in the middle of
  each half, e.g. on a DCO shifted 90° by a PLL;
- **DCO** (pin 22): one cycle a sample, at the sample rate;
- **OR** (pin 23): out of range, the default function of MODE/OR.

| AD9266 | Signal | FPGA | How sure |
|---|---|---|---|
| 14–21 D1_D0 … D15_D14 | data, DDR | bank 3: R3 D15_D14, T3, R5, T5, R6, T6, R7, T7 D1_D0 (below) | measured (step 7) |
| 22 DCO | data clock | T8 (DIFFCLK_6n) | inferred: bank 3's only clock input |
| 23 MODE/OR | out of range | one of bank 2's J1, J2, N1, P1, P2 | guess |
| 1, 2 CLK± | sample clock | not the FPGA: IC416 (LVDS) from the TCXO, p. 82 | drawn |
| 4 CSB | SCS_ADC, the SHARC's FLAG7; also into the FPGA (C14) | | drawn |
| 5 SCLK, 6 SDIO | the SHARC's SPI (RBT_CK_IF, RBT_DO_IF) | | drawn (p. 81) |

So bank 2's other four lines are not the ADC's: the RX front end or the
DAC, still open.

What the ADC does without the FPGA: at power-up it runs, divides its
clock by 1, outputs offset binary, and pin 23 is OR (registers 0x08,
0x0B, 0x14, 0x2A at their defaults). Its clock comes from the TCXO, so it
outputs samples whatever the FPGA does. Stock's SHARC may change these
over SPI at start-up; the settings stay until power-off. Its input clock
may be up to 520 MHz with its divider: the rate is 65 MSPS at most after
it.

What `listen` should show, if this is right: T8 at the sample rate
(DCO), the eight data balls busy, OR mostly low. Which data ball carries
which bits cannot be told from edge counts. That is for step 7: catch
raw samples and try the orders; the right one gives a clean spectrum.

### The bit order (step 7, 2026-12-14)

Found from raw samples (`fpga/rtl/adc_snap.sv`, `tools/fpga_snap.py`),
not from the ADC's test patterns (below):

| Ball | R3 | T3 | R5 | T5 | R6 | T6 | R7 | T7 |
|---|---|---|---|---|---|---|---|---|
| ADC pin | D15_D14 | D13_D12 | D11_D10 | D9_D8 | D7_D6 | D5_D4 | D3_D2 | D1_D0 |

- The balls in this order run from the top pair to the bottom one.
- A sample's odd bits come while the DCO is **low** (our 90° clock's
  falling edge), its even bits in the **next high** half. So in adc_in.sv's
  raw words: odd bits in raw[7:0] of word n, even bits in raw[15:8] of
  word n + 1.
- Two's complement: what stock's SHARC set (register 0x14 = 0x81) before
  our FPGA was loaded; the ADC keeps it until power-off. Its own default
  is offset binary.

How it was found: each line carries one pair of bits, so there are 8!
orders, two pairings of the halves and two formats. All were tried on
bursts with real signals, keeping the order whose spectrum stands out
most from its noise. One set of bursts cannot settle it all: bits above
the signal are copies of the sign, and bits below the noise are noise. A
strong signal (WFM, rms 3100) fixed R3 .. R6 as the top five pairs; a weak
one (10 MHz, rms 500) fixed T5 > R6 > T6 > R7 > T7. Together: the order
above. Checked on five HF bands: each spectrum shows the band filter's
passband round the frequency tuned (80 m: 3–5 MHz; 40 m: 6–8 MHz; 10 MHz:
6–17 MHz; 15 m: 15–25 MHz; 10 m: 15–32 MHz), and outside it a flat floor
near −105 dBFS (4096 points, 15.75 kHz a bin).

**The ADC's SPI goes through the FPGA** (found 2026-12-15 with
`fpga/rtl/spi_probe.sv` and the SHARC's read-back word 6B): its pins are
1.8 V, the SHARC's 3.3 V, and stock's FPGA passes the SHARC's SPI on to
bank 2:

| AD9266 | FPGA ball | From |
|---|---|---|
| 4 CSB | P2 | SCS_ADC (C14, the SHARC's FLAG7) |
| 5 SCLK | P1 | RBT_CK_IF (B4) |
| 6 SDIO | N1, both ways | RBT_DO_IF (D9); after a read's 16-bit instruction the part answers on it, passed back on RBT_DI_IF (C9, the SHARC's MISO) |

Of the 85 routings tried only this one read the chip ID (register 1,
0x78). It fits `listen`: N1 and P1 low (the ADC's 30k pull-downs on
SCLK and SDIO), P2 high (CSB's pull-up). J1 and J2 are still unknown.

### The TX DAC, AD9706, against the FPGA (step 12, 2026-12-14)

Its pins (datasheet Table 10): DB11 (MSB) 27, DB10..DB6 28..32, DB5 and
DB4 1 and 2, DB3..DB1 4..6, DB0 7; CLK+ 12 (its clock: the TCXO through
IC412/IC413, the same as T9); CMODE/SCLK 15, MODE/SDIO 16, PIN/SPI/RESET
17, SLEEP/CSB 25. Data are taken on CLK's rising edge.

Stock's SHARC writes it on FLAG6 (src/dsp/rf.c): `0001` (register 0 = 1:
on, external reference: the full-scale current comes from REFIO), `0200`
(register 2 = 0: unsigned binary, single-ended clock), and `000F`
(powered down) while receiving. Our SHARC does the same, and these
with our FPGA the DAC works (below); whether it takes these writes or
runs on its defaults is not proven.

**The twelve lines are its data**, found with fpga/rtl/dac_bits.sv:
square waves on chosen lines (our RSPI3 words 1B, 1C), transmitting 2 s
at drive 20 (DAC 1 channel 0) on 7.2 MHz into a dummy load, the
radio's own forward-power reading (FORL) the meter:

| Ball | R11 | T11 | R12 | T12 | R13 | T13 | T14 | T15 | R16 | P16 | N15 | N16 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| DAC bit | DB0 | DB1 | DB2 | DB3 | DB4 | DB5 | DB6 | DB7 | DB8 | DB9 | DB10 | DB11 |

- All twelve toggling: FORL 42 (ALC-limited); all held (0, 0x800 or
  0xFFF): FORL 4..10, as with no signal.
- Each alone, all at one frequency: FORL 4, 5, 5, 5, 8, 12, 18, 24 for
  R11..T15, then 41 (N15), 48 (N16), 36 (P16), 31 (R16).
- Pairs, one inverted (a tone of the difference of the two weights):
  T15 - T14 reads as T14 alone, R16 - T15 as T15, P16 - R16 as R16,
  N15 - P16 as P16, N16 - N15 as N15: each is twice the next.
- N16 against all eleven others inverted (2048 - 2047) and T15 against
  R11..T14 (128 - 127): FORL 4..8, the noise. So the weights are
  binary.
- The order of the four lowest (R11, T11, R12, T12) is too faint for
  FORL to tell; the table gives the obvious one. A spectrum will check
  it (a wrong order shows as spurs of about -50 dBc).

A sine of amplitude 0x400 of 0x7FFF at 7.135 MHz reads FORL 25..28, 0x1000
38, 0x4000 42. **Careful:** a sine outside the band's transmit filter
(12 MHz on 7.2 MHz, 0x4000) gave FORL 3 but IDL 420: the PA takes what
the filter sends back. Keep the DAC's signal in the band and small.

### Measured with `listen` (2026-12-13)

On the radio, after a normal start with stock's FPGA and SHARC (so the
ADC as stock set it up), receiving WFM at 100.7 MHz; then `fpga try`,
`fpga read` twice, `fpga stock`. Rising edges a second; level: the pin
when read, our weak pull-up on every hidden pin.

| Balls | Edges/s | Level | Reading |
|---|---|---|---|
| T8 (bank 3), T9 (bank 4) | 64 514 108 both | | one clock, **64.512 MHz** = 1344 × 48 kHz (the ARM's tick is 31 ppm off) |
| R3, T3 | 26.0–26.3 M, the two always equal | equal | ADC data |
| R5 | 26.1–26.4 M | | ADC data |
| T5 | 31.2–31.6 M | | ADC data |
| R6, T6, R7, T7 | 32.2–32.8 M | | ADC data |
| R11, T11, R12, T12, R13, T13, T14, T15 (bank 4) | 0 | all 1 | nothing drives them: our pull-up |
| N15, N16, P16, R16 (bank 5) | 0 | all 1 | the same |
| J1, J2, P2 (bank 2) | 0 | 1 | undriven, or driven high |
| N1, P1 (bank 2) | 0 | 0 | **driven low**, against our pull-up |
| FP_CLK, FP_STB, FP_TXD | 0 | 0, 0, 1 | the front-unit bus was idle during the second |

What it says:
- **The ADC runs at 64.512 MSPS** (within the AD9266-65's 65), and the
  eight bank-3 balls are its eight data lines, all busy. T8 at the same
  rate fits DCO.
- Random bits on a DDR line give 0.25 × 2 = 0.5 rising edges a sample,
  32.3 M/s: R6, T6, R7, T7 are low bits. R3, T3, R5 change less: high
  bits. R3 and T3 always equal fits two high-order bit pairs that are
  equal while the signal is small (all copies of the sign).
- **T9 has the same clock**: the DAC side, so the DAC runs at 64.512 MHz
  too. Equal counts on T8 and T9 only say equal frequencies, not the same
  net.
- **Bank 4 and bank 5's twelve lines are not driven by anyone** while our
  design runs: they are inputs of the DAC, which stock's FPGA drives.
  Twelve lines: a 12-bit DAC, or part of a wider one.
- **N1 and P1 are outputs of something**, low: the ADC's OR (low unless
  overloaded) is probably one of them.

## The named nets

| Group | Balls | Notes |
|---|---|---|
| Configuration | H1 DCLK ← RBT_CK, H2 DATA0 ← RBT_DI, H5 nCONFIG ← RBT_CFG, F4 nSTATUS → RBT_ST, H14 CONF_DONE → RBT_BT, J3 nCE = GND | passive serial from the ARM, as DSP_BOOT.md describes. CONF_DONE has a 100k pull-up and drives an LED through Q521. **MSEL2 = 1 (1.8 V), MSEL1 = MSEL0 = 0**: check against the Cyclone 10 LP handbook |
| JTAG | H3 TCK, H4 TDI, J5 TMS, J4 TDO | brought out as FPTCK/FPTDI/FPTMS/FPTDO through buffers IC551/IC552 (74LVC2G17). TCK has a 1k pull-down, TDI/TMS 100k pull-ups. The board view lists J551 next to IC551/IC552: probably the JTAG point. Find it on the board |
| Audio clocks | A2 MCLK, B3 BCLK, A3 FRM | outputs, 22 Ω each. To the ARM, the SHARC, the C5517 and both codecs |
| To the SHARC | D1 DFR_RXIF, C2 DFR_WFM, G2 DFR_SCIF | outputs, 22 Ω: the main RX IQ (SPORT4A), WFM (SPORT4B), the scope samples (SPORT3A) |
| From the SHARC | G1 DFX_TXIF | input: TX IQ (SPORT2A) |
| ARM's RSPI3 | A5 DSPCK, B5 DSPR, A4 DSPCS | inputs. DSPCS selects the FPGA |
| ARM's RSPI4 | A10 RBT_CK, B10 RBT_CS, B11 RBT_DO, A11 RBT_DI | inputs: the image-flash bus |
| SHARC's SPI | B4 RBT_CK_IF, B7 RBT_CS_IF, D9 RBT_DO_IF, C9 RBT_DI_IF | see the warning below |
| C5517's boot SPI | B12 RBT_CS_DV, A12 RBT_CK_DV, B13 RBT_DO_DV, A13 RBT_DI_DV | the C5517 boots as SPI master. Which way each line goes is not settled |
| Handshakes | D14 HSK0, A7 PSVS | inputs. HSK0 is the SHARC's DATA2 and ARM P7_6; PSVS is ARM P7_3 |
| ADC select | C14 SCS_ADC | input: the SHARC's FLAG7, the ADC's SPI select |
| TX ALC | C15 AMS, G16 NASBS | outputs into the ALC-CTRL blocks (Q1055/Q1056, Q1053/Q1051) |
| ADC/DAC block | C16 HF_FILS | output into the ADC/DAC block (p83: "To MAIN UNIT 3/8"): the transmit path, **1 below 25 MHz, 0 from 25 MHz up** [HW, 2026-12-14: with 1 no RF at 433.5 MHz, with 0 none at 7.2 MHz; floating, either, at random]. trx.sv drives it by the sub-CPU's word |
| Front unit | K15 FP_STB, K16 FP_CLK, L16 FP_TXD | inputs: the front-unit serial bus that the sub-CPU drives |
| DC-DC sync | B6 DCCLK1_P, A6 DCCLK1_N, F8 DCCLK2_P, E8 DCCLK2_N | outputs, 22 Ω, each to one converter's SYNC pin (see below) |

**Warning: the SHARC's SPI bus is shared.** On p81, RBT_CK_IF, RBT_DO_IF
and RBT_CS_IF are drawn bidirectional, and RBT_DO_IF and RBT_CK_IF also
run to the ADC/DAC block. While the SHARC boots (as SPI slave), the FPGA
drives these lines. Afterwards the SHARC is master and writes the ADC
and the DAC (FLAG7, FLAG6) on them. **Our design must stop driving them
once the SHARC has booted**, or two outputs fight.

**DCCLK: the FPGA clocks the switching regulators.** The four lines go to
the SYNC pins of:
- IC1 TPS62110 (DCCLK1_N);
- IC2 ADP2370 (DCCLK1_P);
- a converter next to L42 (DCCLK2_P);
- IC501 TPS62300 (DCCLK2_N), on p83 itself, which looks like the FPGA's
  own 1.0 V supply.

The SYNC pins have 100k pull-downs, so the converters free-run until the
FPGA drives them. Presumably stock picks their frequencies to keep the
switching spurs out of the receiver. The frequencies are open; measure
them on stock.

## Bank voltages

| Bank | VCCIO | Evidence |
|---|---|---|
| 2, 3 | 1.8 V | traced to the 1R8V rail with MSEL2 |
| 4, 5, 6, 7 | 3.3 V | drawn on the 3R3V rail |
| 1, 8 | 3.3 V, probably | the rail is not labelled near the symbol; the nets go to 3.3 V parts (ARM, SHARC). Check |

## The clocks

The reference is X411 (TCXO, part CR-1089) on p82:
- Q411/Q412 amplify it, and the inverter IC414 squares it.
- Buffers IC412/IC413 feed the TX DAC block; IC416 (SN65LVDS1, an LVDS
  driver) feeds the RX ADC block; IC415 feeds J411.
- No FPGA clock pin is wired to X411 directly. The FPGA's own clock must
  come back from the ADC or DAC block: T8 (DIFFCLK_6n, bank 3) and T9
  (DIFFCLK_7n, bank 4), the only clock inputs in use.

The TCXO is **64.512 MHz** (1344 × 48 kHz): the block diagram (section
10, pp. 76–77) labels X411 "TCXO 64.512MHz", and `listen` measured the
same on T8 and T9. MCLK, 12.288 MHz, is 4/21 of it,
so it needs a PLL; step 3's `clocks.sv` takes T9 (a dedicated clock pin,
straight into the PLL) and gets FRM at 48 000 Hz.

## Open questions

1. The 27 hidden pins: which is which. Measure them under stock: a scope
   probe on the ADC and DAC parts' pins, or an FPGA design that only
   *listens* (all inputs) and counts edges on each pin.
2. ~~The frequency on T8 and T9, and the TCXO's.~~ 64.512 MHz, all three.
3. The C5517 boot SPI directions.
4. The MSEL value (100) against the Cyclone 10 LP handbook.
5. VCCIO of banks 1 and 8.
6. The DC-DC sync frequencies and AMS, NASBS, HF_FILS's levels under
   stock in each mode.
7. JTAG: is J551 reachable?

Questions 1 and 2 need no probe. A design for step 2 can do it:
- all 27 hidden pins as inputs, counting the edges on each;
- the counts sent to the ARM as a slow serial stream on FRM and BCLK,
  which reach ARM pins P2_9 and P2_8 (elsewhere they only feed inputs).

The ADC and DAC clocks come from the TCXO, not from the FPGA, so they run
whatever design is loaded. An input harms nothing.
