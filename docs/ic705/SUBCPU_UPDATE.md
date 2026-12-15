# How the main firmware reflashes the sub-CPU

This note describes how Icom's IC-705 main firmware (ARM, RZ/A1H) puts a new
program into the sub-CPU (STM32L051R8, IC901) over their SPI link. It is
meant to be exact enough to reimplement the ARM side, and to send either
Icom's sub image or our own.

Sources and citation style:

- `[FW 0x2006B78C, main]`: the decoded ARM main image (RAM 0x20005000).
- `[FW 0x080005B6, aux2]`: the 64 KiB sub flash image (0x08000000); its first
  8 KiB (0x08000000..0x08001FFF) is Icom's sub loader.
- `[FW 0x200002B0, aux1]`: the 896-byte RAM flash writer the loader receives
  (loaded at 0x20000008).
- `sub3.log`: an emulator run where the stock ARM updated the sub (vt 4.0 to
  7.3 s). Section 6 rebuilds that whole exchange byte for byte.

The sub's normal program and the normal link are in SUBCPU.md and
IO_MAP.md. The normal link frames are as in `src/drivers/sublink.c`.

## 1. When the main firmware updates the sub

### 1.1 What it knows about the sub

At start-up the link driver runs `0x201211B4` [FW, main] (called from
[FW 0x2007B288, main]). It keeps two 8-character strings at 0x203E1B30:

| Bytes | Start value | Set to "0.01-000" | Set from the sub's report |
|---|---|---|---|
| 0..7 ("app") | "0.00-000" | no | block bytes 3..8: `b3 '.' b4 b5 '-' b6 b7 b8` |
| 8..15 ("second") | "0.00-000" | when the first frame to the sub was acknowledged (SCACK) | block bytes 9..14: `b9 '.' b10 b11 '-' b12 b13 b14` |

The stock sub app reports the constant "120E00101E00" in block bytes
0x03..0x0E (SUBCPU.md 4.2). So a healthy stock sub gives "1.20-E00" and
"1.01-E00".

The second string therefore tells three states apart:

| Second string | Meaning |
|---|---|
| "0.00-000" | the sub did not acknowledge a frame: dead or not powered |
| "0.01-000" | it acknowledged the frame but sent no report (for example it sits in the loader's update mode) |
| anything else | the app answered; the strings are its version |

### 1.2 The decision

`0x2006C1F4` [FW, main] runs once at boot ([FW 0x2007B5E0, main]). It sets
the flag byte 0x203802D7 (G+0x1B, G = 0x203802BC) when all of these hold:

1. The firmware package holds a sub image: the word at serial-flash offset
   0x00262000 (or 0x00852000, see 5.1) is not 0.
2. The app string passes `0x2006B1DC` [FW, main]: if its character 5 is 'J',
   characters 6..7 must be "SP". Any other character 5 passes.
3. The app string is not "1.20-E00". This is the version that this main
   firmware carries, a literal at [FW 0x2006C518, main].
4. The second string is not "0.00-000". A dead sub is not updated.

So the update runs when the sub reports another version, or when it
acknowledges frames but never reports. No timeouts are involved in the
decision itself; the report wait is in `0x201211B4` (a 4000-unit delay, then
a wait for SCRXD low).

### 1.3 Running it

`0x2006C2BC` [FW, main] is called from the main task
([FW 0x2007A68C, main]). If the flag is set it:

1. Clears the flag and calls `0x200910F4` [FW, main], most likely the
   "Updating SUB CPU firmware." screen (string at 0x2035E8C0; the message
   table link is not traced).
2. Sends the backlight level as `fc 00 hi lo fe` (values 0xFB and up escaped
   as `ff x`). If the second string is "0.01-000" it sends it one byte per
   SCTRG cycle, which the loader understands. Otherwise it sends it as one
   frame, as the app expects. In sub3.log: `fc 00 00 01 fe`, byte by byte.
3. Points the image buffer G+0x110 at 0x206C0DC0 and gets sizes and source
   pointers (`0x2006B6DC`, section 5).
4. Runs the updater `0x2006B78C(aux1_len, aux2_len, aux2_lzss, aux1_lzss,
   final_0f = 1)`.
5. Whatever the result: calls `0x20091120` (UI), masks the link interrupts,
   resets the sub (1.4), restarts the link (`0x20120EC4`, `0x20120B50`) and
   runs the start-up exchange `0x201211B4` again.

The SD-card firmware update path calls the same updater from
[FW 0x2006E59C, main] with `final_0f = 0`; a non-zero result becomes -27
there. That path is not traced further.

### 1.4 The sub reset (SCRES)

[FW 0x2006C4C4, main], the same sequence as the boot reset at
[FW 0x2007886C, main]:

| Step | Write | Effect |
|---|---|---|
| 1 | PSR10 (0xFCFE3128) = 0x00800000 | P10_7 output latch = 0 |
| 2 | PMSR10 (0xFCFE3828) = 0x00800000 | P10_7 becomes an output: SCRES low |
| 3 | `0x20005B6C(10000)` | wait, about 10 ms (unit inferred to be µs) |
| 4 | PMSR10 = 0x00800080 | P10_7 back to input: SCRES released |
| 5 | `0x20005B6C(10000)` | wait |

The updater itself never restarts the sub; this pulse does. The loader then
finds a valid app (2.1) and starts it.

### 1.5 Messages

`0x200799D8` [FW, main] (called from [FW 0x2007AD30, main]) compares the two
strings and raises a warning code through `0x20043150(code)`:

| Code | Condition |
|---|---|
| 0 | second string == "0.00-000" (no acknowledge) |
| 1 | second string == "0.01-000", or app string != "1.20-E00" (except 'J' models that are not "JSP") |
| 2, 3 | other version strings at 0x203E1B40.. (other chips; not the sub) |

The strings exist at: "Updating SUB CPU firmware." 0x2035E8C0, "Failed to
update SUB CPU" 0x203613CC, "SUB CPU is not working" 0x20361BE0, "SUB CPU
firmware is wrong" 0x20361D44. They are reached through message tables
(0x2030FD98, 0x20310090, 0x20310B40, 0x20310B8C). Code 0 is most likely
"not working" and code 1 "firmware is wrong"; this link is inferred, not
traced.

## 2. The sub side in brief

### 2.1 Loader start-up [FW 0x080008B4, aux2]

At reset the loader reads the word at 0x0800FFFC [FW 0x08000858, aux2]:

- 0 (erased L0 flash reads 0): update mode.
- Otherwise it compares the 8 bytes that word points to with "Icom Inc" at
  0x08000F4C. Equal: it calls the app at 0x0800220C. Different: update mode.

Update mode runs a GPIO init (0x080008F0), a clock init (0x08000A58) and then
`0x080007BC`. The app jumps to the same `0x080007BC` when it receives
`fb a2 a2 fe` [FW 0x080041AA, aux2]. `0x080007BC` never returns. It disables
interrupts, enables SPI1 (CR1 = 0x0283: slave, mode 3, LSB first, SSM),
sets the work base `*(0x20000000) = 0x20000008`, and loops:

- `0x0800034C`: takes bytes one at a time (2.2). It understands per-byte
  `fc` frames for register 0 (backlight, TIM2 CCR1, capped at 416) and
  register 2 (bits 0, 1 = PA11, PA12 LEDs). Outside a frame it keeps the last
  9 bytes and compares them with "ICOM4075S" (0x08000F10). On a match it
  answers 0x55 and enters `0x080005B6`.
- `0x080005B6` (the handshake, section 3.2) loads aux1 and erases the app
  area. On success it calls aux1's entry `*(0x20000008)`. On any failure or
  timeout it ends in `b .` (0x08000286): only a reset gets it out.

Constraints the loader places on any image we send:

| Address | Use |
|---|---|
| 0x08000000..0x08001FFF | the loader; its vectors point into 0x08002001 + 10n |
| 0x08002000..0x080021CB | IRQ trampolines: each calls through the table whose address is at 0x080021CC (stock: 0x08004CDC) |
| 0x0800220C | app entry, called directly |
| 0x08001FFC | pointer to the loader's tag string (stock "CTCSS AGC", 0x08000F04) |
| 0x0800FFF4 | pointer to the lowest loader-version string the app accepts (stock "0.00-000") |
| 0x0800FFF8 | stock: pointer to "1.20-E00" (not read by the loader) |
| 0x0800FFFC | pointer to "Icom Inc"; must be valid for the loader to start the app |

### 2.2 One byte from the ARM (loader and aux1 alike)

Loader `0x08000140` and aux1 `0x200000A4` poll, with interrupts off:

1. SCTRG (PC13) high: no byte; return "none".
2. SCTRG low: SPE on, PB5 to AF0 (MOSI), **SCACK (PB7) low**.
3. Wait until SCTRG is high again.
4. Read SPI1 DR. If OVR is set (more than one byte was clocked), the byte
   counts as failed.
5. **SCACK high**, PB5 back to input.

So in the update every byte needs its own SCTRG cycle. A multi-byte frame
fails with OVR and is dropped.

### 2.3 One byte to the ARM (loader `0x080001CE`, aux1 `0x2000000C`)

1. If SCTRG is low, return without sending.
2. Wait for SCTXD (PB5, a GPIO input here) high.
3. **SCRXD (PB4) low**: "I have a byte".
4. While SCTXD stays high: if SCTRG goes low, take that byte (2.2) and
   **throw it away**, with SCRXD high around it.
5. SCTXD low: PB4 to AF0 (MISO), write DR, wait RXNE (8 clocks done).
6. **SCRXD high**, PB4 back to GPIO output.

The ARM must read a pending answer before it sends again, or its next byte
is lost.

## 3. The ARM side, link level

### 3.1 Primitives [FW, main]

SCIF3 (0xE8008800) is set up by the normal link init `0x20120EC4`: clock
synchronous (SCSMR = 0x80), SCBRR = 7, FIFOs on (SCFCR = 0x30); as in
`sublink.c`. SCIF sends LSB first, which matches the sub's LSBFIRST.
Interrupt IDs 233..236 (SCIF3), 56 and 161 are masked during the update
(`0x20124570`) and partly unmasked at the end (`0x20124550`).

Pins: SCTRG = P7_11 (PSR7 0xFCFE311C: 0x08000000 low, 0x08000800 high);
SCACK = P7_9 (PPR7 0xFCFE321C bit 9); SCTXD = P5_3 (PSR5 0xFCFE3114:
0x00080000 low, 0x00080008 high); SCRXD = P5_4 (PPR5 0xFCFE3214 bit 4).
`0x2006B220(on)` switches only P5_3 between SCIF3 TxD (PMC/PFCAE/PIPC bit 3
set) and a GPIO output.

A "poll" below is `0x20072CE4(n)`: a busy loop of n × 65 passes, not
calibrated; n = 10 is a few µs.

**Send n bytes in one SCTRG cycle** `0x2006B350(buf, n)`:

| Step | Action | Limit |
|---|---|---|
| 1 | wait for SCACK high (sub idle), then SCTRG low | 20 polls of 10 |
| 2 | wait for SCACK low (sub ready) | 20 polls of 10 |
| 3 | P5_3 to TxD; SCSCR = 0x20 (TE) | |
| 4 | per byte: wait TDFE, write SCFTDR, SCFSR = 0, wait TEND and TDFE | none |
| 5 | SCSCR = 0; P5_3 high, back to GPIO; SCTRG high | |

It returns 0 when both SCACK waits succeeded. It does not wait for SCACK to
rise afterwards; the next call's step 1 does. The update uses it with n = 4
for `fb a2 a2 fe` only.

**Send one byte** `0x2006B498(b)` = `0x2006B350(&b, 1)`.
`0x2006B4AC(buf, n)` sends n bytes, each in its own SCTRG cycle, and stops at
the first failure. All update bytes after `fb a2 a2 fe` go this way.

**Read one answer byte** `0x2006B4E8(&b)`:

| Step | Action | Limit |
|---|---|---|
| 1 | wait for SCRXD low | 20 polls of 10 |
| 2 | P5_3 GPIO, **SCTXD low**; wait 50 units | |
| 3 | SCSCR = 0x10 (RE only: SCIF3 clocks 8 bits); wait RDF; SCSCR = 0; read SCFRDR | none |
| 4 | clear RDF, ER, BRK (SCFSR) and ORER (SCLSR) | |
| 5 | wait for SCRXD high | 20 polls of 10 |
| 6 | **SCTXD high** | |

It returns 0 only if both SCRXD waits succeeded. If the sub has nothing to
say, nothing is clocked at all. MOSI is not driven by SCIF3 during a read;
the emulator logs these bytes as `in ff`.

### 3.2 Timeouts

The updater uses two byte countdowns that a periodic task decrements
([FW 0x20105998, main]): T15 = 0x2040205F and T16 = 0x20402060. From the log,
"3" lasts about 250 ms, so the tick is most likely 100 ms (inferred, not
traced to the timer). T15 = 50 (about 5 s) is the answer timeout; it is set
when a step starts and again after each good page answer. When a state has
not advanced and T15 has run out, the updater fails with -14.

## 4. The exchange, message by message

The updater `0x2006B78C` [FW, main] is a state machine (r5 = state,
24 = done). "W" = bytes sent with `0x2006B4AC` (one SCTRG cycle each), "R" =
one `0x2006B4E8` read. The sub-side column cites `0x080005B6` [aux2] for the
loader and `0x200002B0` [aux1] for aux1.

### 4.1 Handshake with the loader

| State | ARM | Sub | Expected answer |
|---|---|---|---|
| 0 | `fb a2 a2 fe` as one frame; T16 = 3, T15 = 50 | app: jumps to the loader (`0x080007BC`). Loader: OVR, ignored | none |
| 1 | R; on 0x55 go on. Each time T16 runs out: W "ICOM4075S" (9 bytes), T16 = 3 | loader idle matcher sees the 9 bytes, answers 0x55 | 0x55 |
| 2 | W `00`; T15 = 50 | loader state 0: waits for a 0x00 byte (others ignored), answers 0x00 | 0x00 |
| 3 | R | | 0x00 |
| 4 | W `55` | loader state 1: stores it as K1, answers ~b | |
| 5 | R | | 0xAA (else -14) |
| 6 | W model byte M (4.2); keys K1 = M ^ 0x55, K2 = 0x4B | loader state 2: K1 ^= M, K2 = 0x4B; tag check | |
| 7 | R | answers 0xAA, or 0xFF and hangs | 0xAA |
| 8 | W "0.00-000" (8 bytes); T15 = 50 | loader state 3: version check (4.3) | |
| 9 | R | 0xAA, or 0xFF and hangs | 0xAA |
| 10 | W len_hi, len_lo (aux1 length, 0x03 0x80); T15 = 50 | loader states 4, 5: store, echo both | |
| 11, 12 | R, R | | len_hi, len_lo |
| 13 | unpack aux1 into buffer + 0x10000 | | |
| 14 | W aux1, each byte scrambled (4.4), up to 256 bytes per pass | loader state 6: unscramble into 0x20000008.. | none |
| 15 | R | loader copies its flash routines to RAM, erases the app area (4.6), answers | 0xAA |
| 16, 17 | T16 = 3, wait for it to run out; T15 = 50 | loader calls aux1's entry `*(0x20000008)` = 0x200002B1 | |

The loader's own byte wait (`0x080002AC`) gives up after 0x5AA8A polls
(roughly 0.5..1 s, not measured). It then hangs (2.1). A pause on the ARM
side during the handshake therefore needs an SCRES pulse to recover.

In sub3.log (MOSI / MISO):

```
49 43 4f 4d 34 30 37 35 53 ff 00 ff 55 ff 1e ff 30 2e 30 30 2d 30 30 30 ff 03 80 ff ff 27 ff 4f 6e ...
.. .. .. .. .. .. .. .. .. 55 .. 00 .. aa .. aa .. .. .. .. .. .. .. .. aa .. .. 03 80 .. .. .. ..
"ICOM4075S"             R  00 R  55 R  M  R  "0.00-000"             R  len   R  R  aux1 ...
```

### 4.2 The model byte

The ARM reads the 16-bit offset at image[0x1FFC] (the low half of the word at
0x08001FFC in the new image) and compares 9 bytes of the image at that offset
(`0x2006B654` [FW, main]):

| Tag in the new image | M |
|---|---|
| "P-SCAN ON" | 0x63 |
| "CTCSS AGC" (stock) | 0x1E |
| "MSK TRAIN" | 0x28 |
| other | 0x0A |

The loader (`0x08000494` [aux2]) compares 10 bytes (with the NUL) at
`*(0x08001FFC)` of the loader that is running:

- M = 0x63 is always accepted.
- A loader tagged "P-SCAN ON" accepts any M.
- M = 0x1E needs a "CTCSS AGC" loader; M = 0x28 a "MSK TRAIN" loader.
- Anything else: answer 0xFF, hang.

The stock loader is "CTCSS AGC", so stock sends M = 0x1E.

### 4.3 The version string

The loader turns the 8 received characters into a number (`0x080004F8`):
each character shifts the value left 4 bits, digits add their value, and
'.', '-', 'A', 'J', 'E' add nothing. Any other character gives 0. It
accepts when the received value is at least the value of the string that
`*(0x0800FFF4)` points to in the flash as it is now (`0x08000562`). Stock:
"0.00-000" against "0.00-000". With the app area erased the pointer is 0, the
bytes at 0 are the vector table, and the value is 0, so it always passes.

### 4.4 Scrambling

Both sides run one byte stream cipher over every byte from aux1's first
byte to the end of the update, framing bytes included:

```
send:     c = p ^ ((K1 + K2) & 0xFF);  K1 = p;  K2 = (K2 + 1) & 0xFF
receive:  p = c ^ ((K1 + K2) & 0xFF);  K1 = p;  K2 = (K2 + 1) & 0xFF
```

K1 is the previous **plain** byte; K2 counts bytes. The start is K1 =
0x55 ^ M, K2 = 0x4B (`0x2006AF60` [FW, main]). The loader keeps K1 and K2
at 0x20000809 and 0x2000080A and decrypts aux1 with them (`0x0800059C`
[aux2]); aux1 goes on with the same two bytes (`0x200002B0` [aux1]). It is never reset:
the ARM scrambles each frame as it goes (`0x2006AF70`) and the state runs on
across frames. Answer reads do not advance it. One lost byte desyncs the
rest of the update.

Check: aux1[0] = 0xB1, 0xB1 ^ (0x4B + 0x4B) = 0x27, the first data byte in
the log.

### 4.5 aux1 frames

Plain frame (before scrambling):

```
fe fe  cmd  esc(args...)  fd
```

- aux1 (after unscrambling): 0xFE starts a frame (clears it); 0xFD ends it
  (processed if it holds at least one byte); 0xFF means "the next byte | 0xF0".
- The ARM escapes every byte 0xFA..0xFF as `ff, b & 0x0F` (`0x2006AFB8`).
  So 0xFD, 0xFE, 0xFF never appear bare inside a frame.
- aux1 drops a frame that grows past 260 bytes.

Commands (`0x20000204` [aux1]); "n" is the unescaped byte count with cmd:

| cmd | n | Arguments | Action | Answer |
|---|---|---|---|---|
| 0x00 | 260 | off(3, big-endian), 256 data | write the page at 0x08000000 + off, 64 words, no erase (`0x20000130`) | 0xFB; on a flash error 0xFA and hang |
| 0x01 | 3 | sum(2, big-endian) | 16-bit byte sum of 0x08000000..0x0800FFFF | 0xFB; on mismatch 0xFA and hang |
| 0x08 | 260 | off(3), 256 data | compare the page (`0x200001AE`), see 4.6 | 0xFB or 0xFA |
| 0x0F | 2 | one byte, ignored | PA15 (BKLV) to GPIO output low: backlight off | none |

Frames the ARM builds (`0x2006B01C`, `0x2006B0E8`, `0x2006B158`):

```
page:      fe fe 08|00  esc(off>>16, off>>8, off)  esc(image[off .. off+255])  fd
checksum:  fe fe 01  esc(sum>>8, sum & 0xFF)  fd      sum = byte sum of image[0..0xFFFF]
end:       fe fe 0f 00 fd
```

Answers are single bytes read as in 3.1: 0xFB good, 0xFA bad.

### 4.6 Which flash is touched, in what order

1. **App erase by the loader**, before it answers 0xAA in state 15: it copies
   0x1D0 bytes of its flash routines (0x08000B58..) to RAM 0x20000608 and
   calls the copy of `0x08000CBA`. That scans 0x08002000..0x0800FFFF from the
   top down in 128-byte pages and erases each page that is not all zero. The
   word at 0x0800FFFC is now 0, so the sub restarts into update mode until the
   end. Erase failure: answer 0xFF, hang.
2. **Loader verify**, states 18 (ARM) / cmd 8 (aux1): pages 0x0000..0x1F00,
   ascending, one frame then one answer. aux1 keeps a sticky "differs" flag.
   For pages below 0x1F00 it answers 0xFB even if the page differs. At page
   0x1F00 (and any later cmd 8), if the flag is set it erases the loader area
   (the RAM copy of `0x08000CC6`: non-zero pages of 0x08000000..0x08001FFF)
   and answers 0xFA.
3. **Loader write**, state 19, only after that 0xFA: pages 0x0000..0x1F00 with
   cmd 0, all-zero pages skipped. A power loss here leaves no loader.
4. **App write**, state 20: pages 0x2000..0xFF00, ascending, cmd 0, all-zero
   pages skipped. Stock: 48 of 224 pages. The page 0xFF00 holds 0x0800FFFC; if
   it is not all zero it is the last page, and aux1 writes words in order, so
   0x0800FFFC is the last word programmed.
5. **Checksum**, state 21: cmd 1 over all 64 KiB. Zero pages need no write
   because erased L0 flash reads 0.
6. **End**, state 22: if `final_0f`, the 0x0F frame. No answer is read. The
   updater returns 0; the caller resets the sub (1.4).

Between pages the ARM does: R (answer to the previous frame), then the next
frame, in the same pass of its loop. An answer other than 0xFB in states
19..21 fails with -14. Return codes: 0 done, -14 no answer, wrong answer or
timeout, -19 a byte could not be sent (SCACK), -27 bad state.

### 4.7 The whole stream

```
F  fb a2 a2 fe
W  "ICOM4075S"                R 55
W  00                         R 00
W  55                         R aa
W  M (1e)                     R aa
W  "0.00-000"                 R aa
W  03 80                      R 03   R 80
W  S(aux1, 896 bytes)         R aa
32 × { W S(page frame cmd 8, off = 0x0000..0x1F00)   R fb }
[if the last R was fa: n × { W S(cmd 0, loader page) R fb }]
n × { W S(page frame cmd 0, off = 0x2000..0xFF00, non-zero pages)   R fb }
W S(checksum frame)           R fb
W S(fe fe 0f 00 fd)
SCRES pulse
```

S() = scrambled with the running state. Stock image: 22 679 SPI bytes
(22 586 written, 89 reads, 4 in the first frame).

## 5. Where aux1 and aux2 come from

### 5.1 In the firmware package

They are not in the decoded main image: a search of main.elf for an LZSS
stream that unpacks to either found nothing. They sit in the package copy in
the serial flash (read through the 0x18000000 window). `0x2006B6DC`
[FW, main] picks the base: 0x00262000 if the byte at 0x2038089D is not 0,
else 0x00852000 (the other package slot).

| Offset | Content (E140 package) | Read by the code |
|---|---|---|
| +0x0000 | LE32 aux1 packed size (939) | only "not 0" (1.2) |
| +0x0004 | LE32 aux1 size (896) | yes |
| +0x0008 | LE32 aux2 packed size (18995) | no |
| +0x000C | LE32 aux2 size (65536) | yes |
| +0x0010 | aux1 LZSS | yes |
| +0x1000 | aux2 LZSS | yes |

This matches decoder/IC705_DAT_FORMAT.md (DAT 0x262064 / 0x262074 /
0x263064, with the 0x64-byte DAT header).

### 5.2 Unpacking

`0x2006AE38` (init) and `0x2006AE70` (decode n bytes) [FW, main] are
Okumura LZSS: 4096-byte ring filled with 0x00, write index starting at 0xFEE.
A flag byte gives 8 items, LSB first. Bit 1 = one literal byte. Bit 0 = two
bytes b0 b1: ring position `b0 | (b1 & 0xF0) << 4`, length `(b1 & 0x0F) + 3`.
The updater unpacks aux2 to the buffer 0x206C0DC0 (G+0x110) at entry, and
aux1 to buffer + 0x10000 in state 13.

## 6. Python sketch, checked against sub3.log

```python
TAGS = {b"P-SCAN ON": 0x63, b"CTCSS AGC": 0x1E, b"MSK TRAIN": 0x28}

class Scrambler:
    def __init__(self, k1, k2):
        self.k1, self.k2 = k1, k2
    def __call__(self, data):
        out = bytearray()
        for p in data:
            out.append(p ^ ((self.k1 + self.k2) & 0xFF))
            self.k1, self.k2 = p, (self.k2 + 1) & 0xFF
        return bytes(out)

def escape(data):                       # 0xFA..0xFF -> ff, b & 0x0F
    out = bytearray()
    for b in data:
        out += bytes((0xFF, b & 0x0F)) if b > 0xF9 else bytes((b,))
    return bytes(out)

def page_frame(cmd, off, image):        # cmd 0 write, 8 verify
    return (b"\xfe\xfe" + bytes((cmd,)) + escape(off.to_bytes(3, "big"))
            + escape(image[off:off + 256]) + b"\xfd")

def build(image, aux1, loader_ok=True, final_0f=True):
    """List of (kind, data): "F" one SCTRG cycle with several bytes,
    "W" one byte per SCTRG cycle, "R" one read with the expected answer."""
    items = [("F", b"\xfb\xa2\xa2\xfe")]
    W = lambda bs: items.extend(("W", b) for b in bs)
    R = lambda b: items.append(("R", b))
    W(b"ICOM4075S"); R(0x55)
    W(b"\x00"); R(0x00)
    W(b"\x55"); R(0xAA)
    at = image[0x1FFC] | image[0x1FFD] << 8
    m = TAGS.get(bytes(image[at:at + 9]), 0x0A)
    W(bytes((m,))); R(0xAA)
    W(b"0.00-000"); R(0xAA)
    n = len(aux1)
    W(bytes((n >> 8, n & 0xFF))); R(n >> 8); R(n & 0xFF)
    s = Scrambler(m ^ 0x55, 0x4B)
    W(s(aux1)); R(0xAA)
    for off in range(0, 0x2000, 0x100):
        W(s(page_frame(8, off, image))); R(0xFB)
    if not loader_ok:
        items[-1] = ("R", 0xFA)          # then the loader pages are written
    for off in range(0 if not loader_ok else 0x2000, 0x10000, 0x100):
        if any(image[off:off + 256]):
            W(s(page_frame(0, off, image))); R(0xFB)
    W(s(b"\xfe\xfe\x01" + escape((sum(image) & 0xFFFF).to_bytes(2, "big"))
        + b"\xfd")); R(0xFB)
    if final_0f:
        W(s(b"\xfe\xfe\x0f\x00\xfd"))
    return items
```

The full script with the log check is `~/subcpu/subupd.py` in WSL (not in
the repo). With the stock aux2 and aux1 it gives 22 679 bytes. The log from
vt 4.018 to 7.25 s has 22 679 bytes. All MOSI bytes match (reads as 0xFF),
and every sub answer at a read position matches the expected answer (89 of
89). Stock checksum: 0xA405.

To send our own image: keep Icom's loader (pages 0x0000..0x1FFF equal to the
radio's, so all verify frames answer 0xFB), keep the constraints of 2.1, and
build the stream the same way. Our own aux1 is possible too: it must fit
below 0x20000608 (the loader puts its flash routines there after the load;
at most 1536 bytes), keep clear of 0x20000809/080A if it uses the stream
state, and start with its Thumb entry address.

## 7. Where the emulator log may differ from hardware

- The emulator does not model flash programming. On hardware the app erase
  before the 0xAA of state 15 and each cmd 0 page take real time (STM32L0
  data sheet: about 3.2 ms per page erase and per word, so roughly 0.2 s per
  page; estimate). The ARM keeps polling and T15 is 5 s per page, so this
  fits. The answers in sub3.log after aux1 starts (all 0xFB) assume the flash
  held the same image: on hardware, cmd 8 compares the real loader, cmd 0
  answers from the real flash status, and cmd 1 sums the real flash.
- The log shows no sub reset after the update, although the ARM ran the
  SCRES pulse of 1.4 (the next link frames follow 40 ms later). The emulated
  sub kept running aux1 and took those frames as noise. On hardware the
  pulse restarts the sub into the new app.
- vt times are emulated. The 100 µs per byte cycle and the 3 s total do not
  carry over.

## 8. Open questions

1. The tick of the T15/T16 countdowns: 100 ms is inferred from the log, not
   from the timer set-up.
2. Which message index each warning code and `0x200910F4` / `0x20091120`
   show. The string addresses are known; the table links are not traced.
3. What the sub's second version field "1.01-E00" stands for (the app sends
   the constant "120E00101E00").
4. Why the region check treats 'J' versions other than "JSP" as "do not
   update".
5. The real length of the busy-wait unit `0x20072CE4` and of the loader's
   byte timeout (0x5AA8A polls).
6. The SD-card path [FW 0x2006E59C, main] (`final_0f = 0`), not traced.
7. Whether the emulator should reset the sub on the post-update SCRES pulse.
