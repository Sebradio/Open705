// Simulation only: rtl/rx_scope.sv with tb_adc.sv as its AD9266, for
// test_rx_scope.py. Everything else of rx_scope's comes from the test.
`default_nettype none

module tb_rx_scope (
    input  logic        clk4,           // tb_adc's
    input  logic [31:0] inc,
    input  logic [31:0] mod_inc,
    input  logic [31:0] dev,
    input  logic [15:0] amp,
    input  logic        X_T9,
    output logic        MCLK,
    output logic        BCLK,
    output logic        FRM,
    input  logic        DSPCK,
    input  logic        DSPCS,
    input  logic        DSPR,
    input  logic        RBT_CK,
    input  logic        RBT_CS,
    input  logic        RBT_DI,
    output logic        RBT_CK_IF,
    output logic        RBT_CS_IF,
    output logic        RBT_DO_IF,
    input  logic        FP_CLK,
    input  logic        FP_TXD,
    input  logic        FP_STB,
    output logic        DFR_RXIF,
    output logic        DFR_WFM,
    output logic        DFR_SCIF
);
    logic       dco;
    logic [7:0] d;

    tb_adc adc (.clk4, .inc, .mod_inc, .dev, .amp, .dco, .d);
    rx_scope dut (.X_T9, .MCLK, .BCLK, .FRM, .DSPCK, .DSPCS, .DSPR, .RBT_CK, .RBT_CS, .RBT_DI,
                  .RBT_CK_IF, .RBT_CS_IF, .RBT_DO_IF, .X_T8(dco),
                  .X_R3(d[0]), .X_T3(d[1]), .X_R5(d[2]), .X_T5(d[3]),
                  .X_R6(d[4]), .X_T6(d[5]), .X_R7(d[6]), .X_T7(d[7]),
                  .FP_CLK, .FP_TXD, .FP_STB, .DFR_RXIF, .DFR_WFM, .DFR_SCIF);
endmodule

`default_nettype wire
