# Timing of rtl/trx.sv: rx_scope.sdc's. The transmitter runs at X_T9;
# its inputs from MCLK's domain and the ARM's and the sub-CPU's lines
# are taken through flip-flops (tx.sv, rspi_word.sv, fp_freq.sv).
# Timing of rtl/rx_scope.sv (as hf_rx.sdc): as adc_snap.sdc, and the sub-CPU's front-unit
# serial lines (FP_*), which fp_freq.sv takes through two flip-flops into
# the ADC's clock: no timing to check from them.
# - The TCXO on T9 and the PLL's MCLK, the ARM's RSPI3 clock and DSPCS
#   (as patterns.sdc).
# - The ADC: its DCO on T8, 64.512 MHz, and pll_dco.sv's clock from it.
#   The data change within the datasheet's tSKEW of each DCO edge (-0.53
#   to +0.72 ns): input delays on both edges, so the timing analysis says
#   how far pll_dco's 90 degrees are from the edges of the data's eye.
create_clock -name X_T9 -period 15.501 [get_ports X_T9]
create_clock -name DSPCK -period 100.0 [get_ports DSPCK]
create_clock -name DSPCS -period 1000.0 [get_ports DSPCS]
create_clock -name X_T8 -period 15.501 [get_ports X_T8]
derive_pll_clocks
derive_clock_uncertainty

set adc_data [get_ports {X_R3 X_T3 X_R5 X_T5 X_R6 X_T6 X_R7 X_T7}]
set_input_delay -clock X_T8 -max 0.72 $adc_data
set_input_delay -clock X_T8 -min -0.53 $adc_data
set_input_delay -clock X_T8 -clock_fall -max 0.72 $adc_data -add_delay
set_input_delay -clock X_T8 -clock_fall -min -0.53 $adc_data -add_delay

# Each half is taken by its own edge: the rising edge (90 degrees after
# the DCO's rising edge) takes what the DCO's rising edge launched, the
# falling edge what its falling edge launched. The other pairings are
# not paths.
set aclk [get_clocks *dpll*]
set_false_path -setup -rise_from [get_clocks X_T8] -fall_to $aclk
set_false_path -setup -fall_from [get_clocks X_T8] -rise_to $aclk
set_false_path -hold -rise_from [get_clocks X_T8] -rise_to $aclk
set_false_path -hold -fall_from [get_clocks X_T8] -fall_to $aclk

# Clocks that are not related: the TCXO's (MCLK), the DCO's (the ADC's
# data) and the ARM's. The DCO's two (X_T8 and pll_dco's) stay one group.
set dco_group [get_clocks {X_T8 *dpll*}]
set groups {}
foreach_in_collection c [all_clocks] {
    set name [get_clock_info -name $c]
    if {[string match "X_T8" $name] || [string match "*dpll*" $name]} {
        continue
    }
    lappend groups -group [list $name]
}
set_clock_groups -asynchronous -group $dco_group {*}$groups

set_false_path -from [get_ports {FP_CLK FP_TXD FP_STB}]

set_false_path -from [get_ports DFX_TXIF]
