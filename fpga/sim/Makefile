# cocotb testbenches on Verilator: make (lint, then every test), make
# listen (one), make lint (verilator -Wall on every top module).
# Needs the tools from fpga/setup.sh on PATH: . ~/fpga/env.sh
SIM ?= verilator
TOPLEVEL_LANG = verilog
RTL = $(abspath ../rtl)
COCOTB_HDL_TIMEUNIT = 1ns
COCOTB_HDL_TIMEPRECISION = 1ps
export COCOTB_HDL_TIMEUNIT COCOTB_HDL_TIMEPRECISION

TESTS = audio_clocks listen clocks sharc_boot boot patterns adc_snap \
    fp_freq ddc_mix cic fir hf_rx fm_disc wfm_rx \
    rspi_word cic_var scope_burst tb_rx_scope sport_in tx spi_probe adc_spi
# lint: the design's top modules (not the testbenches' tb_*)
LINT = $(filter-out tb_%,$(TESTS)) rx_scope trx

# each test's top module and its sources; altpll.sv here stands in for
# Quartus's PLL
SRC_audio_clocks = $(RTL)/audio_clocks.sv
SRC_listen = $(RTL)/listen.sv $(RTL)/edge_counter.sv
SRC_clocks = $(RTL)/clocks.sv $(RTL)/pll_mclk.sv $(RTL)/audio_clocks.sv $(abspath altpll.sv)
SRC_sharc_boot = $(RTL)/sharc_boot.sv
SRC_boot = $(RTL)/boot.sv $(RTL)/sharc_boot.sv $(SRC_clocks)
SRC_patterns = $(RTL)/patterns.sv $(RTL)/sport_out.sv $(RTL)/sine_1k.sv $(RTL)/sharc_boot.sv \
    $(RTL)/pll_mclk.sv $(RTL)/audio_clocks.sv $(abspath altpll.sv)
SRC_adc_snap = $(RTL)/adc_snap.sv $(RTL)/adc_in.sv $(RTL)/snapshot.sv $(RTL)/pll_dco.sv \
    $(RTL)/sport_out.sv $(RTL)/sharc_boot.sv $(RTL)/pll_mclk.sv $(RTL)/audio_clocks.sv \
    $(abspath altpll.sv)
SRC_fp_freq = $(RTL)/fp_freq.sv
SRC_ddc_mix = $(RTL)/ddc_mix.sv
SRC_cic = $(RTL)/cic.sv
SRC_fir = $(RTL)/fir.sv
SRC_hf_rx = $(RTL)/hf_rx.sv $(RTL)/adc_in.sv $(RTL)/adc_sort.sv $(RTL)/fp_freq.sv \
    $(RTL)/ddc_mix.sv $(RTL)/cic.sv $(RTL)/fir.sv $(RTL)/to_frames.sv $(RTL)/pll_dco.sv \
    $(RTL)/sport_out.sv $(RTL)/sharc_boot.sv $(RTL)/pll_mclk.sv $(RTL)/audio_clocks.sv \
    $(abspath altpll.sv)
SRC_fm_disc = $(RTL)/fm_disc.sv
SRC_wfm_rx = $(SRC_hf_rx:$(RTL)/hf_rx.sv=$(RTL)/wfm_rx.sv) $(RTL)/fm_disc.sv
SRC_rspi_word = $(RTL)/rspi_word.sv
SRC_cic_var = $(RTL)/cic_var.sv
SRC_scope_burst = $(RTL)/scope_burst.sv
SRC_rx_scope = $(SRC_wfm_rx:$(RTL)/wfm_rx.sv=$(RTL)/rx_scope.sv) $(RTL)/rspi_word.sv \
    $(RTL)/scope_set.sv $(RTL)/cic_var.sv $(RTL)/scope_burst.sv
SRC_tb_rx_scope = $(SRC_rx_scope) $(abspath tb_adc.sv) $(abspath tb_rx_scope.sv)
SRC_sport_in = $(RTL)/sport_in.sv
SRC_tx = $(RTL)/tx.sv $(RTL)/cic_interp.sv $(RTL)/tx_mix.sv
SRC_spi_probe = $(RTL)/spi_probe.sv
SRC_adc_spi = $(RTL)/adc_spi.sv
SRC_trx = $(SRC_rx_scope:$(RTL)/rx_scope.sv=$(RTL)/trx.sv) $(RTL)/sport_in.sv $(SRC_tx) \
    $(RTL)/adc_spi.sv

# the ROM tables (fpga/model/ddc.py makes them): $readmemh reads them from
# where the simulation runs
TABLES = nco_cos.hex fir_taps.hex wfm_chan.hex wfm_audio.hex wfm_mpx.hex

all: lint $(TESTS)

$(TABLES): %: $(RTL)/%
	cp $< $@

$(TESTS): $(TABLES)
	$(MAKE) -f $(shell cocotb-config --makefiles)/Makefile.sim \
	    SIM=$(SIM) TOPLEVEL_LANG=$(TOPLEVEL_LANG) VERILOG_SOURCES="$(SRC_$@)" COCOTB_TOPLEVEL=$@ \
	    COCOTB_TEST_MODULES=test_$@ SIM_BUILD=build/$@ \
	    COCOTB_RESULTS_FILE=build/$@.xml

# -Wno-PROCASSINIT: a register's initial value in its declaration is its
# power-up value, which the FPGA gets at configuration (Quartus keeps it)
lint: $(TABLES)
	@for t in $(LINT); do \
	    echo "lint $$t"; \
	    verilator --lint-only -Wall -Wno-PROCASSINIT --top-module $$t $(sort $(foreach t,$(LINT),$(SRC_$(t)))) || exit 1; \
	done

clean:
	rm -rf build results.xml __pycache__ $(TABLES)

.PHONY: all clean lint $(TESTS)
