// The band scope's CIC, one channel: as cic.sv, but 4 stages and its
// decimation R and output shift set while it runs (scope_set.sv), from 1
// (64.512 MHz: none) to 16384 (3.9 kHz). fpga/model/scope.py has it bit for bit.
//
// Its gain is R^4, at most 16384^4 = 2^56: 18 bits in need 74-bit
// registers, which wrap as cic.sv's. y is 24 bits from bit shift up; the
// ARM picks shift = the top bit of R^4 less 6, so that y keeps the
// signal's top bits and the rest of the gain (R^4 / 2^shift, 32 .. 64)
// goes into the FFT's scale (src/dsp/scope.c). A new R gives a few
// sweeps of rubbish while the combs refill.
//
// The combs run on tick (every R-th clock) as cic.sv's, a pipeline; y and
// done follow one clock after.
`default_nettype none

module cic_var (
    input  logic               clk,
    input  logic               tick,
    input  logic [5:0]         shift,
    input  logic signed [17:0] x,
    output logic signed [23:0] y = '0,
    output logic               done = 1'b0
);
    logic [73:0] a [0:3] = '{default: '0};
    logic [73:0] z [0:3] = '{default: '0};
    logic [73:0] c [0:3] = '{default: '0};
    logic        t1 = 1'b0;

    always_ff @(posedge clk) begin
        a[0] <= a[0] + 74'(x);
        for (int k = 1; k < 4; k++)
            a[k] <= a[k] + a[k - 1];
        if (tick) begin
            z[0] <= a[3];
            c[0] <= a[3] - z[0];
            for (int k = 1; k < 4; k++) begin
                z[k] <= c[k - 1];
                c[k] <= c[k - 1] - z[k];
            end
        end
        t1 <= tick;
        done <= t1;
        if (t1)
            y <= 24'($signed(c[3]) >>> shift);
    end
endmodule

`default_nettype wire
