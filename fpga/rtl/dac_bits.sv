// Step 12's first test (docs/fpga/PLAN.md): the twelve lines to the TX
// DAC (AD9706), each with a tone of its own (dac_tones.sv), and step 7's
// ADC snapshots (adc_snap.sv) to see them. With the DAC on while
// receiving (the SHARC's debug word 6D000001), what leaks from the DAC
// into the receiver shows each line's tone at its bit's weight. Nothing
// transmits: the PA stays off.
//
// The twelve balls, tone 0 to 11: bank 4's R11 T11 R12 T12 R13 T13 T14
// T15, then bank 5's N15 N16 P16 R16. They are "trial" pins in pins.csv:
// driven at 2 mA. Our word 1B on RSPI3 picks the lines that have their
// tones; the others hold a level (dac_tones.sv).
`default_nettype none

module dac_bits (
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
    output logic DFR_SCIF,  // G2:  SPORT3A, zero

    // The sub-CPU's front-unit serial: the frequency (fp_freq.sv)
    input  logic FP_CLK,    // K16
    input  logic FP_TXD,    // L16
    input  logic FP_STB,    // K15

    // The TX DAC's data lines (bank 4 and 5, 3.3 V): tone 0 to 11
    output logic X_R11,
    output logic X_T11,
    output logic X_R12,
    output logic X_T12,
    output logic X_R13,
    output logic X_T13,
    output logic X_T14,
    output logic X_T15,
    output logic X_N15,
    output logic X_N16,
    output logic X_P16,
    output logic X_R16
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

    // our word 1B on RSPI3 sets which lines have tones (dac_tones.sv)
    logic [31:0] cword;
    logic        cgot;
    rspi_word cmd (.clk(X_T9), .DSPCK, .DSPCS, .DSPR, .word(cword), .got(cgot));

    logic [31:0] fp_inc;
    fp_freq freq (.clk(X_T9), .FP_CLK, .FP_TXD, .FP_STB, .inc(fp_inc));

    dac_tones tones (.clk(X_T9), .word(cword), .got(cgot), .fp_inc, .d({X_R16, X_P16, X_N16, X_N15, X_T15, X_T14,
                                     X_T13, X_R13, X_T12, X_R12, X_T11, X_R11}));

    assign DFR_WFM  = 1'b0;
    assign DFR_SCIF = 1'b0;
endmodule

`default_nettype wire
