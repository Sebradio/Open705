// Step 8 of docs/fpga/PLAN.md: receive on HF. Everything of step 4 (the
// clocks, the SHARC's boot switch), step 7's ADC input, and the main
// receiver as stock's FPGA sends it: 48 kHz I/Q on DFR_RXIF (SPORT4A),
// slot 0 I, slot 1 Q, 24 bits, the spectrum mirrored. Our SHARC program
// takes it unchanged.
//
// At the ADC's clock (64.512 MHz):
//   adc_in, adc_sort   the samples, bits in order (16 bits, two's complement)
//   fp_freq            the frequency from the sub-CPU (FP_*), the NCO's step
//   ddc_mix            NCO and mixer: I and Q at baseband, 18 bits
//   cic (x2)           decimate by 336: 192 kHz, 24 bits
//   fir                decimate by 4: 48 kHz, flat to 18 kHz
// then to_frames into MCLK's SPORT frames. fpga/model/ddc.py is the same
// chain in numpy.
//
// DFR_WFM and DFR_SCIF send zeros: no WFM, no band scope yet.
`default_nettype none

module hf_rx (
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
    output logic DFR_WFM,   // C2:  SPORT4B, zero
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

    assign DFR_WFM  = 1'b0;
    assign DFR_SCIF = 1'b0;
endmodule

`default_nettype wire
