; The boot kernel of our own SHARC program (ADSP-21478), for
; tools/sharc/sharc_asm.py; tools/sharc/sharc_boot.py puts it at the start of
; every DSP*.BIN.
;
; The SHARC boots as an SPI slave: its boot ROM takes the first 384 words
; the ARM clocks in on the image flash's lines (by GPIO, drivers/dsp.c:
; these 256 instructions, IW 0x8C000..0x8C0FF) and runs them from 0x8C004.
; The rest of the stream comes on the ARM's RSPI3 instead, a hardware SPI,
; into SPIB (DPI pins 5, 8: DSPCK, DSPR), read word by word by the core:
;
;     destination  count  count words     a block (destination: a normal-
;                                         word address; code is in its
;                                         normal-word form, see sharc_boot.py)
;     destination  0x80000000 + n         n zero words (no words follow)
;     entry        0                      the end: jump to entry (an
;                                         instruction address)
;
; The FPGA listens on RSPI3 too, but only while DSPCS is low: the ARM keeps
; DSPCS high for the stream, and SPIB's select is routed to "low" here, so
; that the SHARC takes it alone. 32-bit words, MSB first, CPHASE 1 (no
; select between words).
;
; The ARM has RSPI3 on, its clock driven, before the SHARC leaves reset:
; turned on later, its clock's first edge reached SPIB, which took it for a
; bit (drivers/dsp.c, rspi3_fast).
;
; P7_6 on the ARM is FLAG2 here: the handshake. Low from the kernel's start
; until SPIB is ready, then high (k_mark's pause, so the ARM sees both).
; Then low while the kernel deals with a header (and during a zero fill),
; high when it may have the block's words or the next header. The ARM waits
; for high after each header.
;
; DPI routing: SRU2_INPUT0 0x1C00 bits 24..20 SPIB's MOSI (9: DPI pin 8),
; SRU2_INPUT1 0x1C01 bits 4..0 its select (0: low), bits 9..5 its clock (6:
; DPI pin 5); SRU2_PBEN0 0x1C20 bits 29..24 DPI pin 5's output buffer.

.equ SPICTLB,  0x2800
.equ SPIFLGB,  0x2801
.equ SPISTATB, 0x2802
.equ RXSPIB,   0x2804
.equ SPIDMACB, 0x2884
.equ SRU2_IN0, 0x1C00
.equ SRU2_IN1, 0x1C01
.equ SRU2_PB0, 0x1C20
.equ SYSCTL,   0x30024

; SPICTLB: a slave, core transfers (TIMOD 0), SENDZ, 32-bit words, MSB
; first, CPHASE 1, CLKPL 0 (SPI mode 1, as RSPI3 sends); bit 14 SPIEN,
; bits 18, 19 flush the transmit and receive buffers
.equ SPIB_OFF,   0xC0704
.equ SPIB_FLUSH, 0xC4704
.equ SPIB_ON,    0x04704

.code 0x8C000
        .ins 0xA5               ; as in the ADI boot kernels
        NOP
        NOP
        NOP
        NOP                     ; 0x8C004, the reset vector: the boot ROM
                                ; jumps here. A NOP first and the CALL (DB)
                                ; below, as stock has them: the version that
                                ; worked on the radio has both; whether each
                                ; is needed was not tried
        CALL k_init (DB)
        IMASK = 0               ; no more interrupts: the kernel polls
        IRPTL = 0
        JUMP k_start

; 0x8C000..0x8C0FF is also the interrupt vector table, four instructions a
; vector. The boot ROM loads this kernel by DMA and idles until the SPI
; interrupt (SPII, IMASK bit 12): it lands on 0x8C030 in the kernel just
; loaded, which must return at once. Then the ROM jumps to 0x8C004.
.code 0x8C030
        RTI

.code 0x8C040
k_init:
        BIT SET FLAGS 0x30      ; FLAG2 (P7_6) an output, high
        USTAT1 = DM(SYSCTL)
        BIT SET USTAT1 0x600000 ; as the stock kernel
        BIT CLR USTAT1 0x200    ; IMDW0 off while the core writes the code
        DM(SYSCTL) = USTAT1     ; into block 0 as 32-bit words (k_end sets it)
        RTS
k_start:
        BIT CLR FLAGS 0x10      ; FLAG2 low: the ARM waits until SPIB is ready
        R0 = DM(SRU2_IN0)       ; SPIB's MOSI from DPI pin 8 (DSPR); the
        R1 = 0xFE0FFFFF         ; boot SPI's routing kept
        R0 = R0 AND R1
        R1 = 0x900000
        R0 = R0 OR R1
        DM(SRU2_IN0) = R0
        R0 = DM(SRU2_PB0)       ; DPI pin 5 an input only (its buffer off),
        R1 = 0xC0FFFFFF         ; as stock's program has it
        R0 = R0 AND R1
        DM(SRU2_PB0) = R0
        R0 = 0xC0               ; SPIB's clock from DPI pin 5 (DSPCK), its
        DM(SRU2_IN1) = R0       ; select low
        R0 = 0
        DM(SPIDMACB) = R0       ; no DMA
        DM(SPIFLGB) = R0
        CALL k_spib             ; SPIB on, flushed
        M0 = 1
        CALL k_mark             ; FLAG2 high at its end: "send the first header"
k_hdr:
        CALL k_rx               ; destination
        R0 = PASS R4
        CALL k_rx               ; count
        BIT CLR FLAGS 0x10      ; FLAG2 low: busy with the header
        R1 = PASS R4
        IF EQ JUMP k_end
        IF LT JUMP k_zero       ; bit 31: a zero fill
        I0 = R0
        BIT SET FLAGS 0x10      ; "send the block"
k_blk:
        CALL k_rx
        DM(I0,M0) = R4
        R1 = R1 - 1
        IF NE JUMP k_blk
        JUMP k_hdr
k_zero:
        R1 = BCLR R1 BY 31
        I0 = R0
        R2 = 0
        LCNTR = R1, DO k_zero1 UNTIL LCE
k_zero1:
        DM(I0,M0) = R2
        BIT SET FLAGS 0x10      ; "filled: send the next header"
        JUMP k_hdr
k_end:
        R2 = 0                  ; SPIB off: the program sets it up again
        DM(SPICTLB) = R2
        USTAT1 = DM(SYSCTL)     ; IMDW0 (block 0's data 48 bits wide), as
        BIT SET USTAT1 0x200    ; the stock kernel leaves it
        DM(SYSCTL) = USTAT1
        BIT SET FLAGS 0x10      ; FLAG2 high into the program, as the ROM
                                ; leaves it: low, it took 1.5 s more to raise
                                ; P7_7 [HW, 2026-12-11; why: not known]
        FLUSH CACHE
        I8 = R0                 ; the entry
        M8 = 0
        JUMP (M8,I8)

; SPIB off, both buffers flushed, on again
k_spib:
        R2 = SPIB_OFF
        DM(SPICTLB) = R2
        R2 = SPIB_FLUSH
        DM(SPICTLB) = R2
        R2 = SPIB_ON
        DM(SPICTLB) = R2
        RTS

; The next word from SPIB into R4: wait for RXS (SPISTATB bit 5), read
; RXSPIB. By the core, not by DMA: it has hundreds of cycles a word, and
; the receive buffer holds the next word meanwhile.
k_rx:
        USTAT1 = DM(SPISTATB)
        BIT TST USTAT1 0x20
        IF NOT TF JUMP k_rx
        R4 = DM(RXSPIB)
k_rx1:
        USTAT1 = DM(SPISTATB)   ; RXS falls a few PCLK cycles after the read:
        BIT TST USTAT1 0x20     ; until then the word must not be taken again
        IF TF JUMP k_rx1
        RTS

; P7_6 low for about 100 000 cycles, then high: the ARM sees the kernel
; start, and its load trace (drivers/dsp.c) shows when
k_mark:
        BIT CLR FLAGS 0x10
        R2 = 100000
        LCNTR = R2, DO k_mark1 UNTIL LCE
k_mark1:
        NOP
        BIT SET FLAGS 0x10
        RTS
