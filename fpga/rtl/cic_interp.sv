// A CIC interpolator, one channel: 5 combs at the input's rate (tick, one
// clock in R), then 5 integrators at the clock, R times the rate: 48 kHz
// up to 64.512 MHz with R = 1344 for the transmitter (tx.sv). The comb
// output goes into the integrators on tick and zeros between: their DC
// gain is R^4 (1344^4 = 2^41.58), so 18 bits in need 60 bits; they wrap,
// and that is fine, as in cic.sv. y is 18 bits from SHIFT up: a gain of
// R^4 / 2^SHIFT, 0.742 with SHIFT 42.
//
// For a narrow signal this alone is enough: the images sit around the
// multiples of 48 kHz, where the CIC's nulls are; within +-3 kHz of them
// it takes off over 120 dB (sinc^5), and the passband droops 0.3 dB at
// 3 kHz.
`default_nettype none

module cic_interp #(
    parameter int SHIFT = 42            // the bits dropped at the output
) (
    input  logic               clk,
    input  logic               tick,    // a new input sample: x is taken
    input  logic signed [17:0] x,
    output logic signed [17:0] y
);
    logic [59:0] z [0:4] = '{default: '0};      // each comb's input a tick ago
    logic [59:0] c [0:4] = '{default: '0};      // each comb's output
    logic [59:0] a [0:4] = '{default: '0};      // the integrators
    /* verilator lint_off UNUSEDSIGNAL */
    logic [59:0] out;
    /* verilator lint_on UNUSEDSIGNAL */

    always_ff @(posedge clk) begin
        if (tick) begin
            z[0] <= 60'(x);
            c[0] <= 60'(x) - z[0];
            for (int k = 1; k < 5; k++) begin
                z[k] <= c[k - 1];
                c[k] <= c[k - 1] - z[k];
            end
        end
        a[0] <= a[0] + (tick ? c[4] : 60'd0);
        for (int k = 1; k < 5; k++)
            a[k] <= a[k] + a[k - 1];
    end

    assign out = a[4];
    assign y = out[SHIFT + 17:SHIFT];
endmodule

`default_nettype wire
