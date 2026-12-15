// Step 12 of docs/fpga/PLAN.md: transmit. Everything of rx_scope.sv (the
// receivers and the band scope), and the transmitter (tx.sv): the SHARC's
// transmit IF from DFX_TXIF (SPORT2A, sport_in.sv) up to the frequency
// the sub-CPU sends, out to the AD9706's twelve lines. Their order was
// found with dac_bits.sv (docs/fpga/PINS.md, "The TX DAC").
//
// The AD9266's SPI passes through here to bank 2 (adc_spi.sv). The
// C5517 must be held in reset by the ARM (src/drivers/dsp.c), or it holds
// BCLK low after power-up (docs/fpga/PLAN.md, step 12).
`default_nettype none

module trx (
    // The clocks (step 3)
    input  logic X_T9,      // T9:  the TCXO's 64.512 MHz
    output logic MCLK,      // A2:  12.288 MHz, also the SHARC's CLKIN
    output logic BCLK,      // B3:  3.072 MHz
    output logic FRM,       // A3:  48 kHz

    // The SHARC's boot switch (step 4, boot.sv has them explained)
    input  logic DSPCK,     // A5:  ARM P3_0
    input  logic DSPCS,     // A4:  ARM P3_1
    input  logic DSPR,      // B5:  ARM P3_2
    input  logic RBT_CK,    // A10: the flash's clock
    input  logic RBT_CS,    // B10: the flash's select
    input  logic RBT_DI,    // A11: the flash's output
    inout  wire  RBT_CK_IF, // B4:  SHARC SPICLK: ours while it boots, then its own
    output logic RBT_CS_IF, // B7:  SHARC SPI_DS, while booting
    inout  wire  RBT_DO_IF, // D9:  SHARC MOSI: ours while it boots, then its own
    output logic RBT_DI_IF, // C9:  SHARC MISO: the ADC's or the DAC's answer
    input  logic SCS_ADC,   // C14: the SHARC's FLAG7, the ADC's select

    // The AD9266 (step 7; docs/fpga/PINS.md, "The bit order")
    input  logic X_T8,      // T8:  DCO, 64.512 MHz
    input  logic X_R3,      // the eight data lines, 1.8 V: D15_D14 ..
    input  logic X_T3,
    input  logic X_R5,
    input  logic X_T5,
    input  logic X_R6,
    input  logic X_T6,
    input  logic X_R7,
    input  logic X_T7,      // .. D1_D0

    // The sub-CPU's front-unit serial: the frequency (fp_freq.sv)
    input  logic FP_CLK,    // K16
    input  logic FP_TXD,    // L16
    input  logic FP_STB,    // K15

    // The data lines to the SHARC's SPORTs
    output logic DFR_RXIF,  // D1:  SPORT4A, the main receiver's I/Q
    output logic DFR_WFM,   // C2:  SPORT4B, wide FM's composite, 192 kHz
    output logic DFR_SCIF,  // G2:  SPORT3A, the band scope

    // The transmitter (step 12)
    input  logic DFX_TXIF,  // G1:  SPORT2A, the transmit IF from the SHARC
    output logic X_R11,     // the AD9706's DB0 .. DB7 (bank 4)
    output logic X_T11,
    output logic X_R12,
    output logic X_T12,
    output logic X_R13,
    output logic X_T13,
    output logic X_T14,
    output logic X_T15,
    output logic X_R16,     // DB8 .. DB11 (bank 5)
    output logic X_P16,
    output logic X_N15,
    output logic X_N16,

    // Into the ADC/DAC block (manual p83): selects the DAC's output path,
    // 1 for HF, 0 for the 38.85 MHz IF used from 25 MHz up
    output logic HF_FILS,   // C16

    // The AD9266's SPI (1.8 V, adc_spi.sv)
    output logic X_P2,      // CSB
    output logic X_P1,      // SCLK
    inout  wire  X_N1       // SDIO
);
    logic [7:0]  count;     // MCLKs into audio_clocks.sv's frame
    logic        on;        // the boot switch
    logic        aclk;      // the ADC's data clock, 90 degrees after the DCO
    logic [15:0] raw;
    logic signed [15:0] sample;
    logic [31:0] inc;
    logic signed [17:0] mi, mq;
    logic [8:0]  dec = '0;  // aclk mod 336: the CICs' tick
    logic        tick, tick1 = 1'b0;
    logic signed [23:0] ci, cq, yi, yq;
    logic        done;
    logic [31:0] slot0, slot1;
    logic [6:0]  wdec = '0; // aclk mod 84: the wide CICs' tick
    logic        wtick, wtick1 = 1'b0;
    logic signed [23:0] wi, wq, chi, chq, d2;
    logic [47:0] pack = '0;         // the composite's last three samples
    logic [1:0]  np = '0;           // how many
    logic        pdone = 1'b0;
    logic [31:0] pw0 = '0, pw1 = '0;
    logic        chdone, ddone, adone;
    /* verilator lint_off UNUSEDSIGNAL */
    logic signed [31:0] d;          // the composite filter takes bits 30..7
    logic signed [23:0] mpx;        // the composite, its top 16 bits sent
    logic signed [23:0] mpx_q;      // the composite filter's Q: unused
    /* verilator lint_on UNUSEDSIGNAL */
    logic [31:0] wslot0, wslot1;
    logic [31:0] cword, sinc, sslot0, sslot1;
    logic        cgot, stick, sdone;
    logic [5:0]  sshift;
    logic [15:0] sr;
    logic signed [17:0] smi, smq;
    logic signed [23:0] sci, scq;
    logic [31:0] tslot0, tslot1, tinc;
    /* verilator lint_off UNUSEDSIGNAL */
    logic [31:0] tword;     // only the 00 word's bit 23 is wanted
    /* verilator lint_on UNUSEDSIGNAL */
    logic        tnew, tgot;
    logic        ttog = 1'b0, ton = 1'b0;
    logic        booted = 1'b0;     // the SHARC's boot word has been seen
    always_ff @(posedge X_T9)
        if (on)
            booted <= 1'b1;
    logic        n1_oe, miso;       // adc_spi's
    logic [11:0] dac;       // DB11 .. DB0

    pll_mclk pll (.tcxo(X_T9), .mclk(MCLK));
    audio_clocks div (.clk(MCLK), .bclk(BCLK), .frm(FRM), .count);

    sharc_boot sw (.DSPCK, .DSPCS, .DSPR, .on);
    assign RBT_CK_IF = on ? RBT_CK : 1'bz;
    assign RBT_CS_IF = on ? RBT_CS : 1'bz;
    assign RBT_DO_IF = on ? RBT_DI : 1'bz;

    pll_dco dpll (.dco(X_T8), .clk(aclk));
    adc_in adc (.clk(aclk), .d({X_T7, X_R7, X_T6, X_R6, X_T5, X_R5, X_T3, X_R3}), .raw);
    adc_sort sort (.clk(aclk), .raw, .sample);

    fp_freq freq (.clk(aclk), .FP_CLK, .FP_TXD, .FP_STB, .inc);
    ddc_mix mix (.clk(aclk), .inc, .s(sample), .i(mi), .q(mq));

    assign tick = dec == 9'd335;
    always_ff @(posedge aclk) begin
        dec <= tick ? 9'd0 : dec + 9'd1;
        tick1 <= tick;                  // the CICs' y is new a clock after tick
    end
    cic cic_i (.clk(aclk), .tick, .x(mi), .y(ci));
    cic cic_q (.clk(aclk), .tick, .x(mq), .y(cq));
    fir lp (.clk(aclk), .tick(tick1), .xi(ci), .xq(cq), .yi, .yq, .done);

    to_frames out (.aclk, .done, .w0({yi, 8'h00}), .w1({yq, 8'h00}), .clk(MCLK), .count,
                   .slot0, .slot1);
    sport_out rxif (.clk(MCLK), .count, .sd(DFR_RXIF), .slot0, .slot1);

    // wide FM
    assign wtick = wdec == 7'd83;
    always_ff @(posedge aclk) begin
        wdec <= wtick ? 7'd0 : wdec + 7'd1;
        wtick1 <= wtick;
    end
    cic #(.SHIFT(26)) wcic_i (.clk(aclk), .tick(wtick), .x(mi), .y(wi));
    cic #(.SHIFT(26)) wcic_q (.clk(aclk), .tick(wtick), .x(mq), .y(wq));
    fir #(.TAPS(64), .D(1), .TAPFILE("wfm_chan.hex")) chan (
        .clk(aclk), .tick(wtick1), .xi(wi), .xq(wq), .yi(chi), .yq(chq), .done(chdone));
    fm_disc disc (.clk(aclk), .tick(chdone), .xi(chi), .xq(chq), .d, .done(ddone));
    // 2 d >>> 8, clipped where 2 d does not fit
    assign d2 = d[31] == d[30] ? d[30:7] : d[31] ? -24'sd8388608 : 24'sd8388607;
    // the composite: 768 to 192 kHz, flat to 60 kHz (fpga/model/wfm.py)
    fir #(.TAPS(64), .D(4), .TAPFILE("wfm_mpx.hex")) mf (
        .clk(aclk), .tick(ddone), .xi(d2), .xq(24'sd0), .yi(mpx), .yq(mpx_q), .done(adone));
    // four samples' top 16 bits a frame (exactly four: 192 kHz is 4 x 48)
    always_ff @(posedge aclk) begin
        pdone <= 1'b0;
        if (adone) begin
            np <= np + 2'd1;
            if (np == 2'd3) begin
                pw0 <= pack[47:16];
                pw1 <= {pack[15:0], mpx[23:8]};
                pdone <= 1'b1;
            end
            pack <= {pack[31:0], mpx[23:8]};
        end
    end
    to_frames wout (.aclk, .done(pdone), .w0(pw0), .w1(pw1), .clk(MCLK), .count,
                    .slot0(wslot0), .slot1(wslot1));
    sport_out wfm (.clk(MCLK), .count, .sd(DFR_WFM), .slot0(wslot0), .slot1(wslot1));

    // the band scope
    rspi_word cmd (.clk(aclk), .DSPCK, .DSPCS, .DSPR, .word(cword), .got(cgot));
    scope_set sset (.clk(aclk), .word(cword), .got(cgot), .inc(sinc), .shift(sshift), .r(sr),
                    .tick(stick));
    ddc_mix smix (.clk(aclk), .inc(sinc), .s(sample), .i(smi), .q(smq));
    cic_var scic_i (.clk(aclk), .tick(stick), .shift(sshift), .x(smi), .y(sci), .done(sdone));
    /* verilator lint_off PINCONNECTEMPTY */
    cic_var scic_q (.clk(aclk), .tick(stick), .shift(sshift), .x(smq), .y(scq), .done());
    /* verilator lint_on PINCONNECTEMPTY */
    // Q's sign turned: a station above the centre at a positive frequency,
    // not mirrored as the receiver's I/Q is: src/dsp/scope.c draws the
    // negative frequencies on the left (seen on the radio: unturned, 7 MHz
    // came at 25 MHz in the 0 .. 32 MHz view)
    scope_burst sb (.wclk(aclk), .wr(sdone), .si(sci), .sq(-scq), .slow(sr >= 16'd448),
                    .clk(MCLK), .count, .slot0(sslot0), .slot1(sslot1));
    sport_out scif (.clk(MCLK), .count, .sd(DFR_SCIF), .slot0(sslot0), .slot1(sslot1));

    // the transmitter, at the TCXO's clock (the DAC's): its own copies of
    // the sub-CPU's frequency and of the ARM's words, for the 00 word's
    // transmit bit
    sport_in txif (.clk(MCLK), .count, .sd(DFX_TXIF), .slot0(tslot0), .slot1(tslot1), .got(tnew));
    always_ff @(posedge MCLK)
        if (tnew)
            ttog <= ~ttog;
    fp_freq tfreq (.clk(X_T9), .FP_CLK, .FP_TXD, .FP_STB, .inc(tinc));
    rspi_word tcmd (.clk(X_T9), .DSPCK, .DSPCS, .DSPR, .word(tword), .got(tgot));
    always_ff @(posedge X_T9)
        if (tgot && tword[31:24] == 8'h00)
            ton <= tword[23];
    // HF_FILS: 1 below 25 MHz, 0 from 25 MHz up, as the sub-CPU's word
    // says (found 2026-12-14: with 1, 433.5 MHz gives no RF; with 0,
    // 7.2 MHz gives none; left floating it came out either way, and
    // once drew IDL 419)
    assign HF_FILS = tinc < 32'd1664406349;    // 25 MHz
    // from 25 MHz up too (vu_ok): the sub-CPU's word is the IF there
    // (docs/fpga/PLAN.md, step 12)
    tx txc (.clk(X_T9), .tog(ttog), .slot0(tslot0), .slot1(tslot1), .inc(tinc), .on(ton),
            .vu_ok(1'b1), .fix_step(24'd0), .fix_iq(1'b0), .code(dac));
    assign {X_N16, X_N15, X_P16, X_R16, X_T15, X_T14, X_T13, X_R13, X_T12, X_R12, X_T11, X_R11} = dac;

    // the ADC's SPI on bank 2, the answers of ADC and DAC on the SHARC's
    // MISO (only once the SHARC runs: while it boots it may drive its own)
    adc_spi aspi (.clk(X_T9), .cs_n(SCS_ADC), .sck(RBT_CK_IF), .sdio(RBT_DO_IF), .n1(X_N1),
                  .n1_oe, .miso);
    assign X_P2 = SCS_ADC;
    assign X_P1 = RBT_CK_IF;
    assign X_N1 = n1_oe ? RBT_DO_IF : 1'bz;
    assign RBT_DI_IF = (booted && !on) ? miso : 1'bz;
endmodule

`default_nettype wire
