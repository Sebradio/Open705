// Step 2 (docs/fpga/PLAN.md): a design that only listens.
//
// It counts the rising edges on the 27 pins that the service manual leaves
// unlabelled (docs/fpga/PINS.md, "hidden") and on three front-unit lines
// whose activity is known, as a check. It drives one pin, FRM, and only to
// answer the ARM. Every other pin is an input or unused.
//
// The ARM reads it by GPIO (src/drivers/fpga_test.c), with the SHARC held
// in reset, on three lines that run into the FPGA anyway:
//   DSPCS (ARM P3_1)  low while it reads; FRM is 0 otherwise
//   DSPR  (ARM P3_2)  high at a rising DSPCK: load every count and level
//                     into the shift register, as they are then
//   DSPCK (ARM P3_0)  each rising edge with DSPR low: shift out one bit
// and the bit comes back on FRM (ARM P2_9), the register's bottom bit.
//
// What the register holds, 32-bit words, each LSB first:
//   ID         4C53_0002
//   N          the number of channels, 30
//   N counts   one per channel, channel 0 first, in Gray code (the ARM
//              converts): the channel's rising edges halved
//              (edge_counter.sv), so twice the count is its edges
//   levels     each channel's level, channel i in bit i
// The counts never reset: the ARM reads twice and divides the difference
// by the time between the two loads.
`default_nettype none

module listen (
    // the hidden pins, named X_<ball>
    input  logic X_J1, X_J2, X_N1, X_P1, X_P2,                      // bank 2, 1.8 V
    input  logic X_R3, X_T3, X_R5, X_T5, X_R6, X_T6, X_R7, X_T7,
    input  logic X_T8,                                              // bank 3, 1.8 V
    input  logic X_R11, X_T11, X_R12, X_T12, X_R13, X_T13, X_T14, X_T15,
    input  logic X_T9,                                              // bank 4, 3.3 V
    input  logic X_N15, X_N16, X_P16, X_R16,                        // bank 5, 3.3 V
    // known lines, as a check: the sub-CPU's front-unit bus
    input  logic FP_CLK, FP_STB, FP_TXD,
    // the ARM's read-out
    input  logic DSPCS, DSPR, DSPCK,
    output logic FRM
);
    localparam int N = 30;

    // the channels: channel i is ch[i]
    logic [N-1:0] ch;
    assign ch = {
        FP_TXD, FP_STB, FP_CLK,                                     // 29..27
        X_R16, X_P16, X_N16, X_N15,                                 // 26..23
        X_T9, X_T15, X_T14, X_T13, X_R13, X_T12, X_R12, X_T11, X_R11,   // 22..14
        X_T8, X_T7, X_R7, X_T6, X_R6, X_T5, X_R5, X_T3, X_R3,       // 13..5
        X_P2, X_P1, X_N1, X_J2, X_J1                                // 4..0
    };

    logic [N-1:0][31:0] gray;                   // channel i's count is gray[i]
    genvar i;                                   // (Quartus Lite: no "for (genvar ...")
    generate
        for (i = 0; i < N; i++) begin : cnt
            edge_counter c (.sig(ch[i]), .gray(gray[i]));
        end
    endgenerate

    // bit 0 goes out first: the ID, N, gray[0] .. gray[N-1], the levels
    logic [(N + 3) * 32 - 1:0] shift;
    always_ff @(posedge DSPCK)
        if (DSPR)
            shift <= {32'(ch), gray, 32'(N), 32'h4C53_0002};
        else
            shift <= shift >> 1;

    assign FRM = ~DSPCS & shift[0];
endmodule

`default_nettype wire
