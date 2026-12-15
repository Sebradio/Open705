// Step 3 of docs/fpga/PLAN.md: the audio clocks, and nothing else.
//
// The board's reference is the TCXO X411, 64.512 MHz (measured with
// listen.sv). It reaches no FPGA pin directly: T9 (DIFFCLK_7n) brings it
// back from the TX DAC block's clock buffers. (T8 brings the same
// frequency from the ADC, but that may be the ADC's DCO, which the
// SHARC's ADC set-up could change.)
//
//   MCLK = 64.512 MHz x 4 / 21 = 12.288 MHz   (the PLL)
//   BCLK = MCLK / 4, FRM = MCLK / 256         (audio_clocks.sv)
//
// The ARM counts FRM on P2_9 ("fpga frm"); 48 000 Hz says the chain works.
`default_nettype none

module clocks (
    input  logic X_T9,                  // 64.512 MHz from the TCXO
    output logic MCLK,
    output logic BCLK,
    output logic FRM
);
    /* verilator lint_off UNUSEDSIGNAL */
    logic [7:0] count;                  // for SPORT data lines: none here
    /* verilator lint_on UNUSEDSIGNAL */

    pll_mclk pll (.tcxo(X_T9), .mclk(MCLK));
    audio_clocks div (.clk(MCLK), .bclk(BCLK), .frm(FRM), .count);
endmodule

`default_nettype wire
