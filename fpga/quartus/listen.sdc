# Timing of rtl/listen.sv. Each counted pin clocks its own halving
# flip-flop, and that flip-flop clocks the channel's counter
# (edge_counter.sv), so both are clocks:
# - the pins are given 250 MHz, the fastest a pin may toggle;
# - the halved signals (derive_clocks: every clock not named here) 125 MHz.
# The timing report's Fmax summary then says how fast a signal each
# counter can follow. All clocks are unrelated to each other: the read-out
# crosses between them through Gray code.
set counted {
    X_J1 X_J2 X_N1 X_P1 X_P2
    X_R3 X_T3 X_R5 X_T5 X_R6 X_T6 X_R7 X_T7 X_T8
    X_R11 X_T11 X_R12 X_T12 X_R13 X_T13 X_T14 X_T15 X_T9
    X_N15 X_N16 X_P16 X_R16
    FP_CLK FP_STB FP_TXD
}
foreach p $counted {
    create_clock -name $p -period 4.0 [get_ports $p]
}
# the ARM's GPIO read-out: about 250 kHz
create_clock -name DSPCK -period 100.0 [get_ports DSPCK]
derive_clocks -period 8.0

set groups {}
foreach_in_collection c [all_clocks] {
    lappend groups -group [get_clock_info -name $c]
}
set_clock_groups -asynchronous {*}$groups
