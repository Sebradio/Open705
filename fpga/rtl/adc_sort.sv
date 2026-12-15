// The AD9266's samples with their bits in order, from adc_in.sv's raw
// words (docs/fpga/PINS.md, "The bit order"):
// - line i (raw bit i and 8 + i) carries the pair D(15-2i)_D(14-2i);
// - a sample's odd bits come in raw[7:0] of one word, its even bits in
//   raw[15:8] of the next;
// - two's complement (as stock's SHARC set the ADC; see adc_snap.sv).
// So each clock: the odd bits from the word before, the even bits from
// this one.
`default_nettype none

module adc_sort (
    input  logic               clk,     // pll_dco.sv's
    input  logic [15:0]        raw,     // adc_in.sv's
    output logic signed [15:0] sample = '0
);
    logic [7:0] odd = '0;               // raw[7:0] of the word before

    always_ff @(posedge clk) begin
        odd <= raw[7:0];
        for (int i = 0; i < 8; i++) begin
            sample[15 - 2 * i] <= odd[i];
            sample[14 - 2 * i] <= raw[8 + i];
        end
    end
endmodule

`default_nettype wire
