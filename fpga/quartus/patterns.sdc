# Timing of rtl/patterns.sv: as boot.sdc (the TCXO on T9 and the PLL's
# MCLK, the ARM's RSPI3 clock and DSPCS). The SPORT lines are set on MCLK
# and taken by the SHARC on BCLK, a quarter of MCLK's rate: a whole MCLK
# (81 ns) of margin, so they need no output constraint.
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
