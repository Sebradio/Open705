// The clock that takes the ADC's data (docs/fpga/PLAN.md, step 7).
//
// The AD9266 sends each 16-bit sample on eight lines in two halves, one
// for each half of its DCO (T8, 64.512 MHz), and the data change at the
// DCO's edges (edge-aligned; data to DCO skew 0.1 ns typical, -0.53 to
// +0.72 ns at most: the datasheet's tSKEW). So the DCO itself cannot take
// them. This PLL makes the same frequency a quarter period later (90
// degrees, 3876 ps): its rising edge falls in the middle of the DCO's high
// half, its falling edge in the middle of the low half.
//
// altpll is Quartus's (as pll_mclk.sv); sim/altpll.sv passes the input
// through.
`default_nettype none

module pll_dco (
    input  logic dco,                   // the ADC's DCO, T8
    output logic clk                    // dco, 90 degrees later
);
    /* verilator lint_off UNUSEDSIGNAL */
    logic [4:0] out;                    // the PLL's five outputs: only 0 used
    /* verilator lint_on UNUSEDSIGNAL */

    altpll #(
        .intended_device_family ("Cyclone 10 LP"),
        .lpm_type               ("altpll"),
        .operation_mode         ("SOURCE_SYNCHRONOUS"), // the data's pins and the DCO's alike
        .inclk0_input_frequency (15501),        // ps: 64.512 MHz
        .clk0_multiply_by       (1),
        .clk0_divide_by         (1),
        .clk0_duty_cycle        (50),
        .clk0_phase_shift       ("3876"),       // ps: a quarter of 15 501
        .port_clk0              ("PORT_USED"),
        .port_inclk0            ("PORT_USED"),
        .width_clock            (5)
    ) pll (
        .inclk ({1'b0, dco}),
        .clk   (out)
    );

    assign clk = out[0];
endmodule

`default_nettype wire
