// MCLK from the TCXO: 64.512 MHz x 4 / 21 = 12.288 MHz, by one of the
// FPGA's PLLs (docs/fpga/PLAN.md, step 3).
//
// altpll is Quartus's: we give it the ratio and Quartus chooses the VCO
// and the counters (here M 8, N 1, K 2, C0 42: VCO 1032 MHz).
// sim/altpll.sv is the stand-in Verilator uses.
`default_nettype none

module pll_mclk (
    input  logic tcxo,                  // 64.512 MHz, T9
    output logic mclk                   // 12.288 MHz
);
    /* verilator lint_off UNUSEDSIGNAL */
    logic [4:0] out;                    // the PLL's five outputs: only 0 used
    /* verilator lint_on UNUSEDSIGNAL */

    altpll #(
        .intended_device_family ("Cyclone 10 LP"),
        .lpm_type               ("altpll"),
        .operation_mode         ("NORMAL"),
        .inclk0_input_frequency (15501),        // ps: 64.512 MHz
        .clk0_multiply_by       (4),
        .clk0_divide_by         (21),
        .clk0_duty_cycle        (50),
        .clk0_phase_shift       ("0"),
        .port_clk0              ("PORT_USED"),
        .port_inclk0            ("PORT_USED"),
        .width_clock            (5)     // the hard PLL's 5 outputs: 1 fails in Quartus
    ) pll (
        .inclk ({1'b0, tcxo}),          // a second reference: none
        .clk   (out)
    );

    assign mclk = out[0];
endmodule

`default_nettype wire
