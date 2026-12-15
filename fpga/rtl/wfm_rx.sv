// Step 9 of docs/fpga/PLAN.md: wide FM, mono. Everything of step 8
// (hf_rx.sv: the main receiver's 48 kHz I/Q on DFR_RXIF, SPORT4A), and
// wide FM demodulated, as stock's FPGA sends it: 48 kHz on DFR_WFM
// (SPORT4B) slot 0, 24 bits at the top; slot 1 zero. Our SHARC program
// (src/dsp/wfm.c) does the de-emphasis and the 15 kHz low-pass.
//
// At the ADC's clock (64.512 MHz):
//   adc_in, adc_sort   the samples, bits in order (16 bits, two's complement)
//   fp_freq            the frequency from the sub-CPU (FP_*), the NCO's step
//   ddc_mix            NCO and mixer: I and Q at baseband, 18 bits
//   cic (x2)           decimate by 336: 192 kHz, 24 bits
//   fir                decimate by 4: 48 kHz, flat to 18 kHz
// then to_frames into MCLK's SPORT frames. And from the same mixer:
//   cic (x2)           decimate by 84: 768 kHz
//   fir (chan)         the channel: flat to 100 kHz, down from 150 kHz
//   fm_disc            the phase's turn a sample: +-2^31 = +-384 kHz
//   x2                 doubled and kept to 24 bits: full scale +-192 kHz,
//                      as stock's (the same station's audio and pilot,
//                      2026-12-14); past it only noise, and that clips
//   fir (audio)        decimate by 16: 48 kHz, flat to 15 kHz
// then to_frames into SPORT4B's frames. fpga/model/ddc.py and wfm.py are
// the same chains in numpy.
//
// DFR_SCIF sends zeros: no band scope yet.
`default_nettype none

module wfm_rx (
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
    output logic RBT_CK_IF, // B4:  SHARC SPICLK, while booting
    output logic RBT_CS_IF, // B7:  SHARC SPI_DS, while booting
    output logic RBT_DO_IF, // D9:  SHARC MOSI, while booting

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
    output logic DFR_WFM,   // C2:  SPORT4B, wide FM
    output logic DFR_SCIF   // G2:  SPORT3A, zero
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
    logic signed [23:0] wi, wq, chi, chq, d2, audio;
    logic        chdone, ddone, adone;
    /* verilator lint_off UNUSEDSIGNAL */
    logic signed [31:0] d;          // the audio filter takes bits 30..7
    logic signed [23:0] audio_q;    // the audio filter's Q: unused
    logic [31:0] wslot1;            // zero
    /* verilator lint_on UNUSEDSIGNAL */
    logic [31:0] wslot0;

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
    fir #(.TAPS(256), .D(16), .TAPFILE("wfm_audio.hex")) af (
        .clk(aclk), .tick(ddone), .xi(d2), .xq(24'sd0), .yi(audio), .yq(audio_q), .done(adone));
    to_frames wout (.aclk, .done(adone), .w0({audio, 8'h00}), .w1(32'd0), .clk(MCLK), .count,
                    .slot0(wslot0), .slot1(wslot1));
    sport_out wfm (.clk(MCLK), .count, .sd(DFR_WFM), .slot0(wslot0), .slot1(32'd0));

    assign DFR_SCIF = 1'b0;
endmodule

`default_nettype wire
