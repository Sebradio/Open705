// A CIC decimator, one channel: 5 integrators at the ADC's clock, 5 combs
// once every R clocks (tick: the caller counts R), 64.512 MHz down by R
// (fpga/model/ddc.py has it bit for bit). Two uses:
//   R 336, SHIFT 35: 192 kHz, step 8's receiver (hf_rx.sv)
//   R  84, SHIFT 26: 768 kHz, wide FM (wfm_rx.sv)
//
// Its gain is R^5 (336^5 = 2^41.96), so 18 bits in need 60-bit registers.
// They wrap, and that is fine: the combs take the differences back out,
// and the true result fits. y is 24 bits from SHIFT up (>>> SHIFT): a gain
// of R^5 / 2^SHIFT, 124.2 and 62.3.
//
// Each comb is a register and takes the one before it as it stood, so
// the five are a pipeline: y after a tick is the combs' result four ticks
// before, delayed but the same numbers. y is new one clock after tick.
`default_nettype none

module cic #(
    parameter int SHIFT = 35            // the bits dropped at the output
) (
    input  logic               clk,
    input  logic               tick,    // the combs run (every R-th clock)
    input  logic signed [17:0] x,
    output logic signed [23:0] y
);
    logic [59:0] a [0:4] = '{default: '0};      // the integrators
    logic [59:0] z [0:4] = '{default: '0};      // each comb's input a tick ago
    /* verilator lint_off UNUSEDSIGNAL */
    logic [59:0] c [0:4] = '{default: '0};      // each comb's output (c[4]: some bits)
    /* verilator lint_on UNUSEDSIGNAL */

    always_ff @(posedge clk) begin
        a[0] <= a[0] + 60'(x);
        for (int k = 1; k < 5; k++)
            a[k] <= a[k] + a[k - 1];
        if (tick) begin
            z[0] <= a[4];
            c[0] <= a[4] - z[0];
            for (int k = 1; k < 5; k++) begin
                z[k] <= c[k - 1];
                c[k] <= c[k - 1] - z[k];
            end
        end
    end

    assign y = c[4][SHIFT + 23:SHIFT];
endmodule

`default_nettype wire
