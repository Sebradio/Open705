// The audio clocks the FPGA gives the ARM, the SHARC, the C5517 and the
// codecs (docs/fpga/PINS.md): BCLK and FRM, divided from MCLK.
//
//   MCLK  12.288 MHz  = 256 x 48 kHz, the input clk
//   BCLK   3.072 MHz  = MCLK / 4
//   FRM   48 kHz      = MCLK / 256: 32 BCLKs one level, 32 the other
//
// One 8-bit counter of MCLKs: BCLK is its bit 1, FRM its bit 7. Bit 7 only
// changes when bits 1..0 go from 11 to 00, which is when BCLK falls, so
// FRM changes on BCLK's falling edge and the receivers, sampling on the
// rising edge, see it settled. FRM is high in the first half of the
// frame: whether stock's is too is not measured yet. No reset: the counter
// runs from its power-up value, and any value is a valid place in a frame.
`default_nettype none

module audio_clocks (
    input  logic       clk,             // MCLK
    output logic       bclk,
    output logic       frm,
    output logic [7:0] count = '0       // MCLKs into the frame, for sport_out.sv
);
    always_ff @(posedge clk)
        count <= count + 1'b1;

    assign bclk = count[1];
    assign frm  = ~count[7];
endmodule

`default_nettype wire
