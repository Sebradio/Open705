# IC-705 sub-CPU application: behavioural spec

What Icom's sub-CPU program (IC901, STM32L051R8, Cortex-M0+) does, read from
the stock image `aux2.application.bin` (64 KiB at 0x08000000) and checked
against the emulator trace of the stock radio. The aim is a replacement that
behaves the same towards the RZ/A1 main CPU, the LMX2571 PLL and the FPGA.

Sources and marks:

- [FW 0x0800xxxx]: read in the code at that address.
- [TR]: seen in the emulator trace (`~/subcpu/tl.txt`, `sub.log`).
- [SM]: service manual p86 (net names at the IC901 balls).
- [DS]: TI LMX2571 datasheet SNAS654A.
- [inferred]: a conclusion, not read directly.

The bootloader (0x08000000-0x08001FFF) is not covered, except for the five
functions the application calls (section 1.6).

## 1. Start-up and run states

### 1.1 Clocks

The bootloader sets the clocks; the application keeps them [FW 0x08000D28]:

- SYSCLK = HSI16 (16 MHz). RCC_CFGR.SW = 01. AHB, APB1 and APB2 are not
  divided. There is no PLL. MSI is left on but not used. HSI16TRIM = 16.
- RCC_CFGR.STOPWUCK = 1: the chip wakes from STOP on HSI16.
- PWR_CR.VOS = 01 (1.8 V, range 1). FLASH_ACR |= 0x40 (PRE_READ).
  The wait state stays 0.
- SCB.VTOR = 0x08000000. The bootloader's vectors jump to the trampolines at
  0x08002000. Each trampoline calls the handler at the table 0x08004CDC
  (offset 4·(n−1) for exception n).
- The ADC init also sets RCC_CR.HSI16ON again [FW 0x0800448C].

Timer clocks are therefore 16 MHz.

### 1.2 Interrupts

| Vector | Handler | Priority | Use |
|---|---|---|---|
| NMI | 0x080035A3 | – | `bx lr` |
| HardFault | 0x080035A5 | – | endless loop |
| SVC, PendSV, SysTick | 0x080035A7/A9/AB | – | `bx lr` (SysTick not used) |
| IRQ7 EXTI4_15 | 0x080039ED | 0x40 | SCTRG (EXTI13) and SCTXD (EXTI5) edges |
| IRQ12 ADC_COMP | 0x08004603 | 0x40 | end of an ADC sequence |
| IRQ20 TIM21 | 0x0800373F | 0x40 | 0.5 ms tick |
| IRQ22 TIM22 | 0x0800467F | 0x40 | 2 ms ADC scheduler |
| IRQ27 USART1 | 0x0800285D | 0x40 | FP word to the FPGA |
| all others | 0x0800440F | – | `bx lr` |

All application interrupts have the same priority (0x40, level 1 of 0..3).

### 1.3 GPIO at reset

The application entry (0x0800220C) and the "full init" both configure all
ports the same way [FW 0x080022BA, loader 0x080008F0]. RCC_IOPENR |= 0x8F
(ports A, B, C, D, H). OSPEEDR is "very high" on every pin except PC3.

| Pin | Net [SM] | Mode at reset | Use |
|---|---|---|---|
| PA0 | KI0 | analog | key ladder 0, ADC ch0 |
| PA1 | KI1 | analog | key ladder 1, ADC ch1 |
| PA2 | (SUBTXD) [inferred] | output, low | not used by the application |
| PA3 | SUBRXD | input | not used by the application |
| PA4 | VIN_ | analog | ADC ch4 |
| PA5 | TEMP | analog | ADC ch5 |
| PA6 | ALCL | analog | ADC ch6 |
| PA7 | BTSENC_ | analog | ADC ch7 |
| PA8 | FP_CLK | output, low | AF4 USART1_CK after the radio init (section 5) |
| PA9 | FP_TXD | output, low | AF4 USART1_TX after the radio init |
| PA10 | FP_STB | output, low | strobe after each FP word |
| PA11 | RDS | output, low | RX LED, reg 2 bit 0 |
| PA12 | TDS | output, low | TX LED, reg 2 bit 1 |
| PA13, PA14 | SWDIO, SWCLK | AF0, pull-up / pull-down | debug |
| PA15 | BKLV | AF5 TIM2_CH1 | backlight PWM |
| PB0 | VDL | analog | ADC ch8 |
| PB1 | THML | analog | ADC ch9 |
| PB2 | TEMP_PWS | output, low | reg 2 bit 2 |
| PB3 | SCSCK | AF0 SPI1_SCK | link clock |
| PB4 | SCRXD | output, **high** | "I have data" (low); AF0 SPI1_MISO while the sub sends |
| PB5 | SCTXD | input | AF0 SPI1_MOSI while the ARM sends; EXTI5 while the sub sends |
| PB6 | SCTXS | input | transmit request from the RZ (section 7.3) |
| PB7 | SCACK | output, **high** | low = ready for a frame |
| PB8..PB15 | IMS0..IMS7 | output, low | diode-matrix drive (section 7.1) |
| PC0..PC2 | IMR0..IMR2 | input, no pull | diode-matrix sense |
| PC3 | – | input | not used |
| PC4, PC5 | KI2, KI3 | analog | ADC ch14, ch15 |
| PC6 | TXS | output, low | transmit enable (section 7.3) |
| PC7 | VTXS | output, low | V (VHF) transmit enable |
| PC8 | UTXS | output, low | U (UHF) transmit enable |
| PC9 | PCK | output, low | LMX2571 clock |
| PC10 | PDAT | output, low | LMX2571 data |
| PC11 | PLSTB | **input** | becomes an output, high, at the radio init |
| PC12 | RESPL | output, low | high from the radio init on |
| PC13 | SCTRG | input, EXTI13 falling | frame request, STOP wake |
| PC14 | EXTSPK | input, no pull | reported in block byte 0x35 |
| PC15 | XFCK | input, pull-up | XFC key, low = pressed |
| PD2 | – (not labelled) | input, pull-up | read, not reported (section 3.4) |
| PH0 | BT_TEST | output, low | reg 2 bit 3 |
| PH1 | BTHOP | output, low | reg 2 bit 4 |

Register values: GPIOA MODER 0xA955FF1F, PUPDR 0x24000000, AFRH |= 0x50000000;
GPIOB ODR 0x0090, MODER 0x5555419F, AFRL PB3 = 0; GPIOC MODER 0x01155F00,
PUPDR 0x40000000, OSPEEDR 0xFFFFFF3F; GPIOD MODER 0, PUPDR 0x10;
GPIOH MODER 0x5. All ODRs 0 except GPIOB (0x90).

### 1.4 Run states and the main flow

The state byte `state` (0x2000022C) has three values. Commands `fb` change it
(section 2.5).

| state | Name here | What runs |
|---|---|---|
| 1 | sleep | STOP mode between frames; nothing else |
| 2 | standby-UI [inferred name] | main loop without the radio part: link, register block, reports, keys, ADC, backlight, reg 2 outputs |
| 0 | run | main loop with the radio part too: LMX2571, FP word, TX lines |

Flow of the entry 0x0800220C [FW 0x0800220C-0x0800238A]:

1. `state` = 1.
2. "Reset part" (0x08002290): the shadow block S (0x20000198, 24 bytes) is
   filled with 0xFF; the register block R (0x200001B0, 22 bytes) is cleared;
   both report images (0x2000007C, 0x200000B4) are set to their defaults
   (0x08004D98: readings 0x3FF, keys 0); flags cleared; GPIO as in 1.3;
   EXTI13 on PC13 falling edge only (EXTI_IMR = 0x2000, SYSCFG_EXTICR4 =
   0x20, EXTI_FTSR = 0x2000); NVIC IRQ7 priority 0x40; SPI1 init
   (0x08003970); DMA init (0x080039BA); TIM2 PWM init (loader 0x08000A58,
   CCR1 = 0, so the backlight is dark).
3. Flags `trg_fall` (0x20000229) and `trg_rise` (0x2000022A) cleared;
   `go_sleep` (0x2000022B) = 1; EXTI13 pending cleared; IRQ7 enabled.
4. If `state` == 1: STOP (section 1.5). On wake, the link is polled
   (0x08004018) until `trg_fall`, `trg_rise` and the "sending" flag are all
   clear. If a command cleared `go_sleep` (`fb a1` or `fb a4`), go to 5;
   else back to 3.
   If `state` != 1: go to 5.
5. "Full init" (0x08002244): GPIO again (loader 0x080008F0), TIM21 tick,
   TIM6 pacing timer, ADC + TIM22, TX-line state reset, diode-matrix scan
   (0x08004A50), flags: 0x2000022D = (x & 0x1F) | 0x10, 0x2000022F |= 0xF0,
   cached frequencies 0, band 0, FP state cleared.
6. Main loop (0x0800425C) until an exit flag (0x20000228) is set.
7. Exit (0x08004244): backlight off (TIM2 stopped, clock off, reset),
   USART1 off (and the LMX/FP state cleared), ADC and TIM22 off, TIM21 off,
   TIM6 off. Then back to 2. The reset part clears the register block, so
   the ARM must write it again after every run.

Main loop, one pass [FW 0x0800425C]:

1. Link poll (0x08004018), section 2.
2. If the exit flag is set: exit (step 7 above).
3. Apply the register block (0x08003BD4): requests, frequency decode.
4. Only in `state` 0: TX request input (0x0800361E), radio engine
   (0x08002568).
5. XFC key, EXTSPK and PD2 into the report image; queue reports on change.
6. Register 2 to the output pins.
7. Backlight (0x080049C6).
8. Key ladders, at most every 4 ms (0x08004834).
9. Send a report if one is queued (0x080033C4).

There is no delay in the loop; it spins.

### 1.5 STOP mode

0x08004E0C(mode=`state`, wfi=1): PWR_CR = (PWR_CR & ~3) | 1 (LPDS = 1, PDDS = 0:
STOP with the low-power regulator), SCB_SCR.SLEEPDEEP = 1, `wfi`, then
SLEEPDEEP = 0. It is only called with `state` == 1.

Wake source: EXTI13 (SCTRG falling). The clock after wake is HSI16
(STOPWUCK). Before STOP all timers, the ADC, USART1 and TIM2 are off (exit,
step 7), and all outputs are at their reset levels (RESPL low, LEDs off,
PLSTB an input, TX lines low).

### 1.6 Loader functions the application calls

| Address | What |
|---|---|
| 0x08000100 | `memcmp(a, b, n)`, returns 0 or 1 |
| 0x080007BC | enter the loader (`fb a2 a2`) |
| 0x080008D4 | dummy reads of SPI1 DR and SR (clears OVR) |
| 0x080008F0 | the GPIO setup of section 1.3 |
| 0x08000A58 | TIM2 PWM: APB1 reset pulse, clock on, PSC 0, ARR 415, ARPE, CH1 PWM mode 1 with preload (CCMR1 0x68), CC1E, CCR1 0, CEN |

### 1.7 Not used

No watchdog (IWDG, WWDG), no RTC, no LPTIM, no data EEPROM (0x08080000) and
no flash writes in the application. No SysTick. No `sev`/`wfe` path is
taken (0x08004E0C is always called with wfi = 1).

## 2. The link to the ARM (SPI1 slave)

### 2.1 Hardware set-up

- SPI1 [FW 0x08003970, 0x080039A0]: reset pulse, then CR1 = 0x0283: slave,
  CPOL = 1, CPHA = 1 (mode 3), LSB first, SSM = 1 with SSI = 0 (always
  selected), 8 bits. CR1 is rewritten before every transfer. SPE is only on
  during a transfer.
- DMA1 [FW 0x080039BA]: reset pulse, clock on, CSELR C2S = 1, C3S = 1 (SPI1).
  Channel 2 = SPI1_RX into the receive buffer; channel 3 = SPI1_TX from the
  send buffer. No DMA interrupts.

### 2.2 ARM → sub (a frame for the sub)

1. The ARM pulls SCTRG low. EXTI13 ISR [FW 0x080039EC]: if PC13 reads low,
   `trg_fall` = 1 and EXTI13 is switched to the rising edge. (If PC13 already
   reads high, `trg_rise` = 1 instead.)
2. Link poll [FW 0x08004018], `trg_fall` set and `trg_rise` clear: wait for
   the receive state (see the note below) to be idle, then DMA ch2:
   CPAR = SPI1_DR, CMAR = 0x2000015C, CNDTR = 34, CCR = MINC | PL high
   (0x2080) + EN; SPI1 reset and CR1 = 0x283; PB5 → AF0 (MOSI); drain DR;
   CR2.RXDMAEN; SPE; **SCACK (PB7) low**.
3. The ARM clocks the frame in and releases SCTRG. EXTI13 ISR: `trg_rise` = 1.
4. Link poll, `trg_rise` set: **SCACK high**; length = 34 − CNDTR; error if
   SPI SR.OVR; DMA ch2 off, RXDMAEN off, SPE off; PB5 back to input; EXTI13
   back to falling; IRQ7 enabled; then the frame is parsed (2.4).

If both `trg_fall` and `trg_rise` are already set when the poll runs, the
frame is dropped: only the EXTI is re-armed for a falling edge.

At most 34 bytes are received; longer frames are cut (the end byte is then
missing and the frame is ignored).

Note: the receive state byte is 0x2000015C+0x23 (1 while receiving, 3 on
overrun, 0 after parsing). 0x2000017F is the "sending" flag (2.3).

### 2.3 Sub → ARM (a report)

Send function 0x08003F48(buf, len):

1. Refused (returns 0) if `trg_fall` is set or SCTXD (PB5) reads low.
2. DMA ch3: CPAR = SPI1_DR, CMAR = buf, CNDTR = len, CCR = DIR | MINC | PL
   high (0x2090).
3. **SCRXD (PB4) low**: "I have data".
4. Busy-wait until the ARM pulls SCTXD low, or `trg_fall` gets set. On
   `trg_fall`: PB4 high again, return 0 (the ARM's frame wins; the report is
   queued again).
5. EXTI: only line 5 (EXTICR2 = 0x10, PB5), rising edge; IRQ7 enabled;
   "sending" (0x2000017F) = 2; **PB4 high**; SPI1 reset, CR1 = 0x283; PB4 →
   AF0 (MISO); DMA ch3 EN; CR2.TXDMAEN; SPE. Return non-zero.
6. The ARM clocks the bytes out and releases SCTXD. EXTI ISR (line 5 path)
   [FW 0x08003A20]: DMA ch3 off, TXDMAEN off, SPE off, drain RX, "sending" =
   0, PB5 input, EXTI back to PC13 falling, PB4 GPIO output high.

While a report is out, SCTRG is not watched (only EXTI5 is enabled). The
send buffer is 0x20000008; bytes after the end byte are whatever the DMA
finds (the ARM stops at `fe`).

### 2.4 Frame grammar

Both ways: start byte, payload, end byte 0xFE.

- `fb c c fe`: command. Both command bytes must be equal.
- `fc i v… fe`: register write from index i on (ARM → sub), or report from
  block index i on (sub → ARM).

A frame is taken if length > 2, the first byte is 0xFB or 0xFC, the byte at
length−1 is 0xFE and there was no overrun [FW 0x080040FA].

Escape:

- ARM → sub: `ff x` stores 0xF0 | x (x is not masked). A lone `ff` as the
  last data byte is stored as 0xFF [FW 0x08003AC0].
- Sub → ARM: a byte ≥ 0xFB is sent as `ff (b & 0x0F)` [FW 0x0800342A].

`fc` write handler [FW 0x08003A80]: needs length > 3 and i ≤ 21. Bytes go to
R[i], R[i+1], …; indexes above 21 are dropped. Side flags in F
(0x2000022E):

| Index written | Flag |
|---|---|
| 0, 1, 14..21 | none |
| 2..10 | F bit 7 (radio inputs changed) |
| 11..13 | F bit 2 (requests changed) |

### 2.5 Commands

Handled in the link poll [FW 0x08004138]. `exit` is 0x20000228.

| Command | Condition | Effect |
|---|---|---|
| `fb a1 a1` | any | if `state` == 2: `exit` = 1. `state` = 0. `go_sleep` = 0 |
| `fb a3 a3` | any | `exit` = 1. `state` = 1 |
| `fb a4 a4` | any | if `state` == 0: `exit` = 1. `state` = 2. `go_sleep` = 0 |
| `fb a2 a2` | `state` == 0 only | jump to the loader (0x080007BC) |
| others | | ignored |

So:

- In sleep (`state` 1), `a1` wakes to run; `a4` wakes to standby-UI. `a3`
  keeps it asleep.
- From run, `a4` restarts into standby-UI, `a3` puts it to sleep.
- From standby-UI, `a1` restarts into run, `a3` puts it to sleep.
- Each restart goes through the exit and reset part, which clears the
  register block and turns the backlight off.

Stock power-on [TR 0.226-0.338 s]: `a4` (wake, matrix scan), `fc 02 04`,
`fc 0c 3f`, `a3` (sleep), `a1` (wake to run, matrix scan), `fc 02 04`,
`fc 00 …` (whole block). Power-off: `fc 00 00 00 00`, `a3`.

Note: `sublink.c` calls `a3` "backlight PWM on". That is not what the code
does: TIM2 is set up by the reset part in every case; `a3` means sleep.

### 2.6 Register block, ARM → sub (R, 0x200001B0)

| Reg | Meaning | Applied |
|---|---|---|
| 0, 1 | backlight level, big-endian (R0·256 + R1) | main loop, on change (4) |
| 2 | outputs: bit 0 RDS PA11, 1 TDS PA12, 2 TEMP_PWS PB2, 3 BT_TEST PH0, 4 BTHOP PH1 | every main-loop pass |
| 3 | offset control: bit 0 offset in RX, bit 1 offset in TX, bit 2 minus | (5) |
| 4, 5 | offset, 4 BCD digits, Hz (0..9999) | (5) |
| 6 | frequency, 2 BCD digits, × 100 000 000 Hz | (5) |
| 7, 8 | frequency, 4 BCD digits, × 10 000 Hz | (5) |
| 9, 10 | frequency, 4 BCD digits, Hz | (5) |
| 11 | bit 0 TX state, bit 1 second TX state [inferred], bit 2 report EXTSPK (one-shot), bit 3 report keys (one-shot) | (2.7) |
| 12 | one-shot reading requests, bits 0..5 (section 8) | (2.7) |
| 13 | bit 0 radio init, bit 1 report header, bit 2 LO off (level), bit 3 report key-ladder readings, bit 4 rewrite all LMX registers, bit 5 resend the FP word | (2.7) |
| 14..21 | key-ladder thresholds (section 3) | every 4 ms |

Frequency (0x0800490C): f = BCD(R6)·10⁸ + BCD(R7 R8)·10⁴ + BCD(R9 R10).
Example `r6=01 r7=45 r8=50 r9=00 r10=00` = 145 500 000 Hz.
Offset (0x080048CC): BCD(R4 R5), e.g. `r5=40` = 40 Hz. Calling it RIT/XIT
is [inferred].

### 2.7 Applying the block (0x08003BD4), every main-loop pass

Only when F bit 2 is set (11..13 written), first clear it, then:

- If R11 bit 0 or 1 differs from the copy in S[12], or 0x2000022F bit 4
  is set: F bit 7.
- R11 bit 2: queue report item 9 (EXTSPK), clear R11 bit 2.
- R11 bit 3: queue item 8 (keys), clear R11 bit 3.
- R12 bit n (n = 0..5): copy the ADC value into the report image, queue its
  item, clear the bit (section 8).
- R13 bit 0: S[14] bit 0 = 1, F |= 0xC0 (radio init, section 5.1), clear.
- R13 bit 1: queue item 0 (header), clear.
- R13 bit 2: if it differs from S[14] bit 2, copy it and set F bit 5 (LMX
  power decision). Not cleared: it is a level.
- R13 bit 3: queue item 1 (key-ladder readings), clear.
- R13 bit 4: F bit 1 (rewrite LMX registers), clear.
- R13 bit 5: F bit 0 (resend FP word), clear.
- 0x2000022F bit 4 cleared.

Every pass:

- S[12] bits 0,1 = R11 bits 0,1. f = BCD frequency; S[3] = R3; offset =
  BCD(R4 R5).
- fo = f ± offset if R3 bit 1 (TX offset) is set, else f. If fo changed
  (0x200001D8), note it.
- If f changed (0x200001DC): band = 0x08004938(f) (0x20000230), F bit 5.
- If f or fo changed: the TX-inhibit bit (0x2000022D bit 4) = check(f) or,
  when R3 bit 1, check(fo). The check (0x0800498C) always returns 0, so
  this bit is always cleared [FW]. (A table of band edges, 1.6-26, 28-30,
  50-54, 144-146, 430-440 MHz, is copied to 0x20000130 by 0x08004A24 but
  never read.)
- 0x2000022D: bit 7 = R11 bit 0, bit 6 = R11 bit 1, bit 3 = R13 bit 2 (LO
  off), bit 4 = inhibit; bits 0..2 kept.
- If the TX lines are on (0x20000226 bit 7) and (R11 bit 0 is clear, or
  inhibit, or f ≥ 25 MHz with LO off): 0x2000022D bit 5 ("drop TX").

## 3. Front-panel keys

### 3.1 ADC sampling

ADC init [FW 0x08004472]: DMA ch1 (CSELR C1S = 0) from ADC_DR into
0x20000108, 10 half-words, MINC, 16-bit, PL high; ADC clock on; SMPR = 4
(19.5 ADC cycles); calibration; RES = 10 bits, DMAEN, single sequence;
EOSEQ interrupt; ADEN. TIM22: PSC 15, ARR 1999: an interrupt every 2 ms.

TIM22 ISR [FW 0x0800467F], tick c = 1..10, starts a sequence only if the
previous one ended:

| c | CHSELR | Channels |
|---|---|---|
| 2, 4, 6, 8 | 0xC003 | ch0, ch1, ch14, ch15 (the ladders) |
| 5 | 0x03F0 | ch4..ch9 |
| 10 | 0xC3F3 | all ten |
| 1, 3, 7, 9 | none | – |

ADC ISR [FW 0x08004603] copies the DMA buffer into the result array
`adc[0..9]` at 0x200000F4 (channels in ascending order: ch0, ch1, ch4, ch5,
ch6, ch7, ch8, ch9, ch14, ch15), then clears EOS. The ladders are thus
converted every 4 ms, the other channels every 10 ms.

### 3.2 Decoding a ladder (0x08004714)

Run from the main loop when the 1 ms counter (TIM21) reaches 4, i.e. every
4 ms. For each ladder L = KI0 (ch0), KI1 (ch1), KI2 (ch14), KI3 (ch15):

- The 10-bit value goes into the report image (section 4.2).
- v = (adc >> 2) & 0xFF. With T14..T21 = R14..R21:

```
if v >= T14:            key = 0          (none)
else if v >= T16:       key = 4, top = T15
else if v >= T18:       key = 3, top = T17
else if v >= T20:       key = 2, top = T19
else:                   key = 1, top = T21
if key != 0 and v > top: key = 0xFF      (between bands)
```

Stock thresholds (`e6 cc b9 8d 74 48 35 19`): none ≥ 0xE6; key 4 0xB9..0xCC;
key 3 0x74..0x8D; key 2 0x35..0x48; key 1 ≤ 0x19.

Debounce: the key is taken only if it equals the previous scan's key for
that ladder (4 ms earlier) and is not 0xFF. A run of 0xFF keeps the last
state.

### 3.3 Key bits (0x2000011C, 15 bits)

Table at 0x08004878: each ladder has a mask and a bit per key.

| Ladder | key 1 | key 2 | key 3 | key 4 |
|---|---|---|---|---|
| KI0 | bit 0 | bit 1 | bit 2 | – (no bit: counts as no key) |
| KI1 | bit 3 | bit 4 | bit 5 | bit 6 |
| KI2 | bit 7 | bit 8 | bit 9 | bit 10 |
| KI3 | bit 11 | bit 12 | bit 13 | bit 14 |

Only one key per ladder can be seen. If the bits change, 0x2000022F bit 0 is
set.

### 3.4 XFC, EXTSPK, PD2 (main loop)

- XFCK (PC15): bit 7 of block byte 0x34 = 1 when PC15 is low.
- Byte 0x33 = key bits 0..7; byte 0x34 bits 0..6 = key bits 8..14.
- If 0x2000022F bit 0 or bit 6 is set, or the XFC bit changed: queue item 8
  (bytes 0x33..0x34), clear those two flag bits.
- Internal byte = PD2 << 1 | PC14 (EXTSPK). If it changed, or 0x2000022F
  bit 5 is set: queue item 9 (byte 0x35), clear bit 5. Only bit 0 (EXTSPK,
  1 = high) is reported; a PD2 change sends a report with no visible change.

0x2000022F is set to 0xF0 at the full init, so keys and EXTSPK are reported
once after each start.

## 4. Reports to the ARM

### 4.1 When

A report goes out when F bit 4 (0x2000022E) is set, the sub is not sending,
and `trg_fall`/`trg_rise` are clear (0x080033C4). Items are queued by bits
in S[12..14]:

| Item | Bytes | Queued by |
|---|---|---|
| 0 | 0x00..0x1E (matrix, version, zeros) | R13 bit 1 |
| 1 | 0x1F..0x26 (ladder readings) | R13 bit 3 |
| 2..7 | 0x27..0x32 (readings) | R12 bits 0..5 |
| 8 | 0x33..0x34 (keys, XFC) | R11 bit 3; key/XFC change |
| 9 | 0x35 (EXTSPK) | R11 bit 2; EXTSPK/PD2 change |

One frame carries the contiguous range from the lowest queued byte to the
highest queued byte (0x08003300, pairs at 0x080034FC), including unqueued
bytes in between: `fc <first> <bytes…> fe`. The image is rebuilt just before
(0x08003210). If the send is refused, F bit 4 is set again and it is tried
on the next pass; on success the queued items are cleared.

### 4.2 Block layout (54 bytes, 0x00..0x35)

| Byte | Content |
|---|---|
| 0x00..0x02 | diode matrix: IMR0, IMR1, IMR2 rows, bit k = IMSk (section 7.1) |
| 0x03..0x0E | ASCII "120E00101E00" (constant in code, 0x08003228) |
| 0x0F..0x1E | 0 |
| 0x1F/0x20 | KI0 (ch0) |
| 0x21/0x22 | KI1 (ch1) |
| 0x23/0x24 | KI2 (ch14) |
| 0x25/0x26 | KI3 (ch15) |
| 0x27/0x28 | ALCL (ch6) |
| 0x29/0x2A | VDL (ch8) |
| 0x2B/0x2C | THML (ch9) |
| 0x2D/0x2E | BTSENC_ (ch7) |
| 0x2F/0x30 | VIN_ (ch4) |
| 0x31/0x32 | TEMP (ch5) |
| 0x33 | key bits 0..7 |
| 0x34 | bit 7 XFC pressed, bits 0..6 key bits 8..14 |
| 0x35 | bit 0 EXTSPK level |

Readings: 10-bit ADC value, high byte = bits 9..7, low byte = bits 6..0
(0x080045F4). Value = hi·128 + lo. Default (no sample yet) 0x3FF.

The power-on block (R11 = 0x0C, R13 = 0x03) queues items 0, 8 and 9, so the
first report is the whole block 0x00..0x35.

## 5. Radio engine: frequency, FP word, LMX2571

Runs only in `state` 0, as 0x08002568 once per main-loop pass. The RAM
structures: 0x20000180 (P: LMX/FP cache) and 0x200001C8 (U: R22 shadow and
USART state).

At the top of each pass: if an FP word is being sent and its last bit is
out, FP_STB goes low and the rest of the pass runs; if it is still being
sent, the pass ends here.

### 5.1 Radio init (F bit 6, from R13 bit 0)

[FW 0x08002576]

1. Clear R13 bit 2 and S[14] bit 2; mark the radio down (U+2 = 0); TX lines
   off.
2. USART1: reset pulse, kernel clock HSI16 (RCC_CCIPR.USART1SEL = 10),
   clock on; PA8, PA9 → AF4; CR1.OVER8 = 1; CR2.CLKEN = 1, CR2.LBCL = 1
   (CPOL = 0, CPHA = 0); BRR = 0x0010; CR1.TXEIE = 1; IRQ27 priority 0x40
   (not yet enabled); TE; UE. Bit rate: 2·16 MHz / 16 = 2 Mbit/s, so FP_CLK
   runs at 2 MHz. 8 data bits, LSB first, 1 stop bit.
3. U+2 = 1 (radio up).
4. Wait for TIM6 (section 5.6). PLSTB (PC11) high and made an output.
   **RESPL (PC12) high.**
5. P cache set to "unknown" (all 0xFF), the LMX down flag cleared.
6. LMX R0 = (shadow & ~1) | 0x2000 (RESET). The first time the shadow is 0,
   so `002000` goes out [TR 0.3383]. Then the shadow loses bit 13.
7. Shadows set to the defaults and the full register table written (5.4).
8. P+22 = 1 (LMX initialised).

### 5.2 FP word and LO (0x0800247A)

Inputs: f, TX state (0x2000022D bits 7,6), R3, offset. If none changed
since the last time, nothing happens. Else:

```
if f >= 25 000 000:
    k  = f mod 1 000 000
    FP = 25 162 000 + k
    LO = (f - k) + 39 350 000
    if LO changed: remember it, mark "LO changed", compute the LMX
                   registers (5.3)
else:
    FP = f, LO = 0 (LMX not used)
tx = (0x2000022D & 0xC0) != 0
if (tx and R3 bit 1) or (not tx and R3 bit 0):
    FP = FP - offset if R3 bit 2 else FP + offset
mark "FP pending"
```

The offset changes only the FP word, never the LO. A change of the TX state
alone resends the FP word even if it is the same value.

Consequence [inferred]: LO − f = 39.35 MHz − k/10⁶ MHz and FP + (LO − f) =
64.512 MHz, the LMX reference (5.3).

Examples [TR]: 14.104810 MHz → FP `00 d7 38 ea`; 25 MHz → `01 7f f1 10`
(25 162 000); 28.5 MHz → 25 662 000.

### 5.3 LMX2571 frequency algorithm (0x080028D8)

The firmware uses the F2 register set (R17..R24) and R0.F1F2_SEL = 1 [DS].

Table at 0x080029F8, 14 rows of 16 bytes: `limit` (u32), then CHDIV2,
CHDIV2 code, CHDIV1, CHDIV1 code, PLL_R_PRE, MULT, PLL_R, pad, DEN (u32).
The row used is the first with LO < limit.

| Row | LO below (Hz) | CHDIV2 (code) | CHDIV1 (code) | R_PRE | MULT | R | DEN |
|---|---|---|---|---|---|---|---|
| 0 | 67 350 000 | 16 (4) | 5 (1) | 4 | 8 | 2 | 64512 |
| 1 | 77 350 000 | 16 (4) | 4 (0) | 4 | 8 | 2 | 64512 |
| 2 | 90 350 000 | 8 (3) | 7 (3) | 4 | 8 | 2 | 64512 |
| 3 | 108 300 000 | 8 (3) | 6 (2) | 4 | 8 | 2 | 64512 |
| 4 | 135 350 000 | 8 (3) | 5 (1) | 4 | 8 | 2 | 64512 |
| 5 | 154 350 000 | 8 (3) | 4 (0) | 4 | 8 | 2 | 64512 |
| 6 | 179 350 000 | 4 (2) | 7 (3) | 4 | 8 | 2 | 64512 |
| 7 | 215 350 000 | 4 (2) | 6 (2) | 4 | 8 | 2 | 64512 |
| 8 | 439 350 000 | 4 (2) | 5 (1) | 4 | 8 | 2 | 64512 |
| 9 | 469 350 000 | 2 (1) | 5 (1) | 4 | 8 | 2 | 64512 |
| 10 | 470 350 000 | 2 (1) | 5 (1) | 5 | 7 | 2 | 57344 |
| 11 | 477 350 000 | 2 (1) | 5 (1) | 4 | 8 | 2 | 64512 |
| 12 | 478 350 000 | 2 (1) | 5 (1) | 4 | 6 | 1 | 96768 |
| 13 | 0xFFFFFFFF | 2 (1) | 5 (1) | 4 | 8 | 2 | 64512 |

Rows 10 and 12 change the reference for LO 469.35-470.35 MHz (f 430 MHz)
and 477.35-478.35 MHz (f 438 MHz), likely for spurs [inferred].

Computation, all integer:

```
K    = 129 024 000                       (constant 0x07B0C000)
fpd2 = MULT * K / (R_PRE * R)            (32-bit, truncated)
V    = LO * CHDIV1 * CHDIV2              (64-bit; the VCO frequency)
N    = V / fpd2,  rem = V mod fpd2       (64-bit)
NUM  = (DEN * rem / (fpd2 / 4) + 2) / 4  (each '/' truncates)
R23 = (R23 & 0xE0F8) | 0x0304            (stays 0x0344 or 0x0304)
R22 = 0x8060 | CHDIV2code << 10 | CHDIV1code << 8 | MULT
R21 = R << 8 | R_PRE
R20 = (R20 & 0x7000) | (N & 0x0FFF)      (keeps FRAC_ORDER 3, prescaler /2)
R19 = DEN & 0xFFFF
R18 = NUM & 0xFFFF
R17 = (DEN >> 16 & 0xFF) << 8 | (NUM >> 16 & 0xFF)
```

Meaning [DS]: R22 = LF_R3 4, CHDIV2, CHDIV1, PFD_DELAY 3, MULT; R21 =
PLL_R, PLL_R_PRE; R20 = PLL_N_PRE 0 (÷2), FRAC_ORDER 3, PLL_N; R19/R18/R17
= DEN, NUM. f_VCO = 2 · fPD · (N + NUM/DEN) with fPD = fOSCin · MULT /
(R_PRE · R); so K = 2 · fOSCin and fOSCin = 64.512 MHz [inferred]. R35's
MULT_WAIT = 1290 = 20 µs × 64.5 MHz agrees. fPD = 64.512 MHz in the usual
rows, 90.3168 MHz in row 10, 96.768 MHz in row 12. f_VCO stays inside
4300..5376 MHz [DS].

Checks against the trace (all match):

| f (MHz) | LO (MHz) | Row | f_VCO (MHz) | R22 | R20 | R18 |
|---|---|---|---|---|---|---|
| 26.0 | 65.35 | 0 | 5228.0 | 9168 (unchanged, not sent) | 3028 | 82f0 |
| 28.5 | 67.35 | 1 | 4310.4 | 9068 | 3021 | 66c0 |
| 145.5 | 184.35 | 7 | 4424.4 | 8a68 | 3022 | 4968 |
| 433.5 | 472.35 | 11 | 4723.5 | 8568 | 3024 | 9996 |

The defaults (5.4) are the values for f = 25 MHz (LO 64.35 MHz).

### 5.4 Register writes, power-on table

Shadows are in RAM (0x200001E0..0x20000200, R22 at 0x200001C8) with a "last
sent" copy for each (0x20000202..0x20000224). Defaults set by 0x08002F54;
the full table written by 0x08002CC0, in this order [FW, TR 0.3383]:

| Reg | Value | Meaning [DS] |
|---|---|---|
| R60 | A000 | required value |
| R58 | 8C00 | required value |
| R53 | 7806 | required value |
| R47 | 0000 | no dithering |
| R46 | 001A | VCO_SEL 2 |
| R42 | 0200 | external VCO unused |
| R41 | 0008 | CP_IDN 8 |
| R40 | 081C | CP_IUP 8, CP_GAIN 0 |
| R39 | 11FB | SDO_LD_SEL 1, LD_EN 1 |
| R35 | 2854 | MULT_WAIT 1290, OUTBUF_AUTOMUTE 1, both outputs push-pull |
| R34 | C000 | OSCin differential, 50 Ω termination, crystal off, FSK off |
| R33..R25 | 0000 | FSK deviations F2 |
| R24 | 0010 | OUTBUF_TX_PWR_F2 16, FSK off |
| R23 | 0344 | OUTBUF_RX_PWR 3, RFoutRx on, RFoutTx off, LF_R4 4 |
| R22 | 9168 | LF_R3 4, CHDIV2 ÷16, CHDIV1 ÷5, PFD_DELAY 3, MULT 8 |
| R21 | 0204 | PLL_R 2, PLL_R_PRE 4 |
| R20 | 3027 | prescaler ÷2, FRAC_ORDER 3, N 39 |
| R19 | FC00 | DEN 64512 |
| R18 | E2B0 | NUM 58032 |
| R17 | 0000 | DEN/NUM high bytes |
| R16..R9 | 0000 | FSK deviations F1 |
| R8 | 0000 | |
| R7 | 0000 | |
| R6 | 0061 | F1: PFD_DELAY 3, MULT 1 |
| R5 | 0101 | F1: R 1, R_PRE 1 |
| R4..R1 | 0000 | F1 set, unused |

R0 is not in the table; its shadow default is 0x0043 (F1F2_SEL = 1, bit 1 =
1 as required, FCAL_EN = 1). Each write is 24 bits: 8-bit address then 16
data bits.

### 5.5 Power, per-frequency writes and calibration

LMX power decision when F bit 5 is set (f changed, or R13 bit 2 changed)
and P+22 = 1 [FW 0x080026A2]:

- If R13 bit 2 (LO off) or f < 25 MHz: power down, if up. 0x08002BD8(0):
  R23 bit 6 (RFoutRx) off, R0 = (R0 & ~1) | 0x1000 (POWERDOWN), each sent
  if changed. E.g. `170304`, `001042`.
- Else power up, if down. 0x08002BD8(1): R23 bit 6 on, R0 bit 12 off, each
  sent if changed (`170344`, `000042`); then a short delay (0x0800386C),
  R0 bit 0 on in the shadow, and "send R0" is noted.

Both wait for TIM6 first.

Frequency writes (F bit 7, after 5.2) [FW 0x08002708]:

1. Start the FP word (5.6).
2. If the LMX is up and "LO changed": wait for TIM6; send each of R23, R22,
   R21, R20, R19, R18, R17 whose value differs from its last-sent copy (in
   that order); note "send R0".
3. If "send R0": send R0 (0x0043, FCAL_EN = 1) and restart TIM6.

So a typical retune is `R22?`, `R20`, `R18`, `R0=0043` [TR], and any LMX
write waits at least 200 µs after the last calibration start.

R13 bit 4 (F bit 1): if the LMX is up, wait for TIM6, write the full table
(5.4), then R0. R13 bit 5 (F bit 0): send the last FP word again.

### 5.6 Bit-banged writes and the FP word

LMX write (0x08002AD8, bytes 0x0800304C): PLSTB (PC11) low; 3 bytes, MSB
first; for each bit PDAT (PC10) is set with PCK (PC9) low, then PCK goes high
(data taken on the rising edge); after the last bit PCK and PDAT low; PLSTB
high (latch). No delays besides a few `nop`s: about 16 MHz CPU cycles per
edge.

FP word (0x0800244C): the 32-bit FP value, big-endian, top two bits cleared,
into U+8..U+11; the USART IRQ is enabled at the end of the pass. USART1 ISR
[FW 0x0800285C]: TXE puts the next byte (4 bytes); after the 4th, TXEIE off
and TCIE on; on TC: **FP_STB (PA10) high**, IRQ27 disabled, TC cleared,
TXEIE back on, "done" flag. The next main-loop pass sets **FP_STB low**.
Bytes go most significant first, each LSB first, with FP_CLK at 2 MHz (one
word about 20 µs). The FP_STB pulse lasts until the next pass: 0.1-2.4 ms
in the trace.

TIM6 (0x080037C6): PSC 15, ARR 199, no interrupt: UIF is set 200 µs after
the last restart (0x0800381A). 0x0800382E reads UIF; the code spins on it.

### 5.7 When the FP word and the LMX are (re)programmed

- After the radio init: once (the cache is "unknown"); f = 0 gives FP `00
  00 00 00` and the LMX powered down [TR 0.3391].
- On a change of f, the offset, R3, or R11 bits 0/1 (writes to R2..R11 start
  the check; equal values send nothing, except a TX-state change).
- On R13 bit 5 (FP) or bit 4 (full LMX table).
- LMX registers only when the LO (the MHz part) changes, or on power-up
  across 25 MHz (the cached LO was 0).

## 6. Backlight PWM and outputs

- TIM2 CH1 on PA15 (AF5), PWM mode 1, PSC 0, ARR 415: 16 MHz / 416 =
  38.46 kHz. Started by the reset part with duty 0 (loader 0x08000A58).
- Level = R0·256 + R1. When it differs from the last applied (S[0..1]):
  CCR1 = level, but a level ≥ 415 becomes 416 (always high) [FW 0x080049B6].
- The exit (0x08004990) stops TIM2, gates its clock and resets it.
- R2 outputs are written through BSRR on every main-loop pass (section 2.6).

## 7. Other pins

### 7.1 Diode matrix IMS0..7 × IMR0..2

At each full init (0x08004A50): save PB8..PB15; for k = 0..7 drive IMSk
high and the others low; short delay (about 28 µs per step [TR]); sample
PC0, PC1, PC2 up to 10 times until 10 samples agree; bit k of row byte r =
IMRr. The three row bytes go to block bytes 0x00..0x02 (0x200001D4). PB8..
PB15 are restored (low) afterwards. The diodes D921..D940 [SM] make a
model/destination code [inferred]; the stock radio reads `71 4d 70`.

### 7.2 RESPL (PC12) and PLSTB (PC11)

Both low (PLSTB an input) after the reset part. The radio init (5.1) makes
PLSTB an output, high, and sets RESPL high. They drop again at the next
exit. RESPL goes to MAIN UNIT 1/8 and the PA unit [SM]; what it resets is
not known.

### 7.3 SCTXS (PB6) and TXS/VTXS/UTXS (PC6..PC8)

Every main-loop pass in `state` 0 (0x0800361E): TX wanted = PB6 high and
not inhibited and 0x2000022D bit 7 (R11 bit 0) and (f < 25 MHz or LO not
off). 0x20000226 bit 7 = TX wanted. If 0x2000022D bit 5 (drop TX) is set:
clear it, TX wanted = 0, F bit 7 (FP check).

Then 0x080035AC sets the code on PC6/PC7/PC8 when it changes (bit 0 TXS
PC6, bit 1 VTXS PC7, bit 2 UTXS PC8):

| Condition | Code | Lines |
|---|---|---|
| radio not up, or TX not wanted | 0 | none |
| band 0: f < 75 MHz | 1 | TXS |
| band 1: 75 ≤ f < 400 MHz | 3 | TXS, VTXS |
| band 2: f ≥ 400 MHz | 5 | TXS, UTXS |

Band (0x08004938, table 0x08004974) uses the dial f without offset.

### 7.4 Inputs only read

EXTSPK (PC14), XFCK (PC15), PD2: section 3.4. IMR0..2: 7.1. SCTRG, SCTXD:
section 2.

## 8. ADC readings on request

| R12 bit | Channel | Net [SM] | Block bytes |
|---|---|---|---|
| 0 | ch6 PA6 | ALCL | 0x27/0x28 |
| 1 | ch8 PB0 | VDL | 0x29/0x2A |
| 2 | ch9 PB1 | THML | 0x2B/0x2C |
| 3 | ch7 PA7 | BTSENC_ | 0x2D/0x2E |
| 4 | ch4 PA4 | VIN_ | 0x2F/0x30 |
| 5 | ch5 PA5 | TEMP | 0x31/0x32 |

The latest raw 10-bit value (at most 10 ms old) is copied when the request
is seen, then reported. No scaling or filtering in the sub. The ARM repeats
the requests (R12 = 0x0F, 0x10, 0x1F in turn [TR]). The ladder readings
(0x1F..0x26) are refreshed every 4 ms and reported on R13 bit 3.

## 9. Timers

| Timer | Set-up | Use |
|---|---|---|
| TIM2 | PSC 0, ARR 415, CH1 PWM | backlight |
| TIM6 | PSC 15, ARR 199, no IRQ | 200 µs pacing of LMX writes |
| TIM21 | PSC 15, ARR 499, IRQ | 0.5 ms tick; counters at 0x2000011E (1, 2, 4, 10, 100 ms). Only the 1 ms counter is used (key scan every 4 ms) |
| TIM22 | PSC 15, ARR 1999, IRQ | ADC sequence every 2 ms |

## 10. Open points

1. PD2: no net name on p86. It is read and can trigger a report, but is not
   reported.
2. R11 bit 1: only used to pick the TX offset (with bit 0). Its meaning on
   the RZ side is not known.
3. fOSCin = 64.512 MHz is inferred from K and MULT_WAIT, not read from the
   schematic.
4. What RESPL resets (LMX CE, PA unit?) is not known.
5. The TX band check (0x0800498C) is a stub returning 0; the band-edge table
   at 0x20000130 is never read. Whether Icom builds for other markets fill
   it in is not known.
6. State 2 (after `fb a4`): its purpose on the RZ side (keys and backlight
   without the radio?) is inferred.
7. PA2/PA3 (SUBTXD/SUBRXD) are plain GPIO in the application; maybe a
   loader or factory UART.
8. The send buffer (0x20000008) is 60 bytes. A whole-block report with
   several escaped bytes could run past it; not seen in practice.
9. 0x2000022F bit 7 is cleared by the FP code but never read. TIM21
   counters other than the 1 ms one are never read.
10. S[14] bits 4 and 5 are cleared by the "other" handler (bit 5 by the LMX
    rewrite, bit 4 by the FP resend). Harmless: neither bit is read
    elsewhere.
