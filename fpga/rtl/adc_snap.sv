// Step 7 of docs/fpga/PLAN.md: raw ADC samples to the ARM. Everything of
// step 4 (the clocks, the SHARC's boot switch), and:
// - the AD9266's eight data lines (bank 3), taken on both halves of its
//   DCO (adc_in.sv, with pll_dco.sv's clock);
// - snapshots of 4096 samples (snapshot.sv) on DFR_RXIF, SPORT4A, which
//   our SHARC program passes on to the ARM (SSIF5): "fpga snap" there.
// DFR_WFM and DFR_SCIF send zeros: in WFM the speaker stays quiet.
//
// The SHARC's writes to the ADC's registers do not reach it with this
// design (2026-12-14): they come out of the SHARC and reach our pins
// (SCS_ADC, the SPI clock and data: counted), but not the ADC, also when
// passed on to bank 2's J1, J2, P2 in all six orders. So the ADC runs on
// its power-up settings, and its bit order is found from real signals
// (tools/fpga_snap.py order), not from its test patterns.
`default_nettype none

module adc_snap (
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

    // The AD9266 (docs/fpga/PINS.md: its eight DDR lines are bank 3's, its
    // DCO T8; which ball is which bit: to be found with this design)
    input  logic X_T8,      // T8:  DCO, 64.512 MHz
    input  logic X_R3,      // the eight data lines, 1.8 V
    input  logic X_T3,
    input  logic X_R5,
    input  logic X_T5,
    input  logic X_R6,
    input  logic X_T6,
    input  logic X_R7,
    input  logic X_T7,

    // The data lines to the SHARC's SPORTs
    output logic DFR_RXIF,  // D1:  SPORT4A, the snapshots
    output logic DFR_WFM,   // C2:  SPORT4B, zero
    output logic DFR_SCIF   // G2:  SPORT3A, zero
);
    logic [7:0]  count;     // MCLKs into audio_clocks.sv's frame
    logic        on;        // the boot switch
    logic        aclk;      // the ADC's data clock, 90 degrees after the DCO
    logic [15:0] raw;       // a sample as it came: adc_in.sv
    logic [31:0] slot0, slot1;

    pll_mclk pll (.tcxo(X_T9), .mclk(MCLK));
    audio_clocks div (.clk(MCLK), .bclk(BCLK), .frm(FRM), .count);

    sharc_boot sw (.DSPCK, .DSPCS, .DSPR, .on);
    assign RBT_CK_IF = on ? RBT_CK : 1'bz;
    assign RBT_CS_IF = on ? RBT_CS : 1'bz;
    assign RBT_DO_IF = on ? RBT_DI : 1'bz;

    // raw bit i of each half is d[i]: R3 is bit 0, T7 bit 7
    pll_dco dpll (.dco(X_T8), .clk(aclk));
    adc_in adc (.clk(aclk), .d({X_T7, X_R7, X_T6, X_R6, X_T5, X_R5, X_T3, X_R3}), .raw);

    snapshot snap (.wclk(aclk), .sample(raw), .clk(MCLK), .count, .slot0, .slot1);
    sport_out rxif (.clk(MCLK), .count, .sd(DFR_RXIF), .slot0, .slot1);

    assign DFR_WFM  = 1'b0;
    assign DFR_SCIF = 1'b0;
endmodule

`default_nettype wire
