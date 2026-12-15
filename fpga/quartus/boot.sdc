# Timing of rtl/boot.sv: the TCXO on T9 and the PLL's MCLK (as clocks.sdc),
# the ARM's RSPI3 clock (2.08 MHz for words to the FPGA, 100 ns given) and DSPCS, which clocks the
# boot switch. The flash's lines pass through untimed: nothing in between
# is a register.
create_clock -name X_T9 -period 15.501 [get_ports X_T9]
create_clock -name DSPCK -period 100.0 [get_ports DSPCK]
create_clock -name DSPCS -period 1000.0 [get_ports DSPCS]
derive_pll_clocks
derive_clock_uncertainty

set groups {}
foreach_in_collection c [all_clocks] {
    lappend groups -group [get_clock_info -name $c]
}
set_clock_groups -asynchronous {*}$groups
