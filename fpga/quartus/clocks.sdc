# Timing of rtl/clocks.sv: the TCXO's 64.512 MHz on T9, and the PLL's
# MCLK derived from it. BCLK and FRM are plain register outputs, not
# clocks inside the FPGA.
create_clock -name X_T9 -period 15.501 [get_ports X_T9]
derive_pll_clocks
derive_clock_uncertainty
