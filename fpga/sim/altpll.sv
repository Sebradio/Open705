// Stand-in for Quartus's altpll, for Verilator only (lint and cocotb).
// It does not multiply: clk[0] is inclk[0] passed through, so a testbench
// drives the input at the frequency it wants out. Quartus never sees this
// file (it compiles fpga/rtl only) and uses its own altpll.
`default_nettype none

/* verilator lint_off UNUSEDPARAM */
/* verilator lint_off UNUSEDSIGNAL */
module altpll #(
    parameter string intended_device_family = "",
    parameter string lpm_type               = "",
    parameter string operation_mode         = "",
    parameter int    inclk0_input_frequency = 0,
    parameter int    clk0_multiply_by       = 1,
    parameter int    clk0_divide_by         = 1,
    parameter int    clk0_duty_cycle        = 50,
    parameter string clk0_phase_shift       = "",
    parameter string port_clk0              = "",
    parameter string port_inclk0            = "",
    parameter int    width_clock            = 5
) (
    input  logic [1:0]             inclk,
    output logic [width_clock-1:0] clk
);
    assign clk = {{(width_clock - 1){1'b0}}, inclk[0]};
endmodule
/* verilator lint_on UNUSEDSIGNAL */
/* verilator lint_on UNUSEDPARAM */

`default_nettype wire
