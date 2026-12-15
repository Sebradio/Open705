// The AD9266's eight data lines, both halves of each sample.
//
// d is the eight balls of bank 3 in a fixed order (adc_snap.sv). Nothing
// is sorted here: raw holds what was on the lines
//   raw[15:8]  at clk's rising edge  (the middle of the DCO's high half)
//   raw[7:0]   at the falling edge just after (the middle of its low half)
// one word a clock. The order, found from snapshots (docs/fpga/PINS.md,
// "The bit order"): d[0] .. d[7] (R3 .. T7) carry pairs D15_D14 ..
// D1_D0; a sample's odd bits are in raw[7:0] of one word and its even
// bits in raw[15:8] of the next; two's complement. A later block sorts
// them (step 8).
`default_nettype none

module adc_in (
    input  logic        clk,            // pll_dco.sv's
    input  logic [7:0]  d,
    output logic [15:0] raw = '0
);
    logic [7:0] hi = '0, lo = '0;

    always_ff @(posedge clk)
        hi <= d;

    always_ff @(negedge clk)
        lo <= d;

    // hi of this clock's rising edge, lo of the falling edge after it
    always_ff @(posedge clk)
        raw <= {hi, lo};
endmodule

`default_nettype wire
