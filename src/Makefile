# The programs for the card:
#   build/BOOT.BIN          the boot stage
#   build/app/APP.BIN       the radio program (FreeRTOS, LVGL)
#
#   make                    both
#   make boot | app
#   make clean
# Copy BOOT.BIN and APP.BIN to \IC-705 on the card once (the hook, ../hook,
# loads BOOT.BIN); after that tools/ic705_update.py sends them over USB.
# FreeRTOS and LVGL are fetched into third_party/ at fixed tags, TI's
# SimpleLink Wi-Fi host driver (BSD-3) from Zephyr's hal_ti at a fixed
# commit.
#
#   make BOARD=NAME         for another radio: board/NAME/build.mk (the
#                           default, ic705, is the only one here so far)

BOARD ?= ic705
ifeq ($(wildcard board/$(BOARD)/build.mk),)
$(error unknown BOARD '$(BOARD)': there is no board/$(BOARD)/build.mk)
endif
.DEFAULT_GOAL := all

CROSS   ?= arm-none-eabi-
CC      := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
MKBOOT  := python3 ../tools/mkboot.py
OUT     := build

FREERTOS_TAG := V11.1.0
FREERTOS     := third_party/FreeRTOS-Kernel
PORT         := $(FREERTOS)/portable/GCC/ARM_CA9
LVGL_TAG     := v9.2.2
LVGL         := third_party/lvgl

SIMPLELINK_SHA := ea2fbe6f88d702191df43b2f42f3a6b674bdcb17
SIMPLELINK     := third_party/simplelink
SL_SRC         := $(SIMPLELINK)/ti/drivers/net/wifi/source

fetch = git -c advice.detachedHead=false clone -q --depth 1 --branch $(1) $(2) $(3)
$(if $(wildcard $(FREERTOS)/tasks.c),,$(shell $(call fetch,$(FREERTOS_TAG),https://github.com/FreeRTOS/FreeRTOS-Kernel.git,$(FREERTOS)) >&2))
$(if $(wildcard $(LVGL)/lvgl.h),,$(shell $(call fetch,$(LVGL_TAG),https://github.com/lvgl/lvgl.git,$(LVGL)) >&2))
# only the driver's folder; TI's porting/ goes: ours is wifi/port
fetch_sl = rm -rf $(SIMPLELINK) $(SIMPLELINK).tmp && \
    git clone -q --filter=blob:none --no-checkout https://github.com/zephyrproject-rtos/hal_ti.git $(SIMPLELINK).tmp && \
    git -C $(SIMPLELINK).tmp sparse-checkout set simplelink/source/ti/drivers/net/wifi && \
    git -C $(SIMPLELINK).tmp -c advice.detachedHead=false checkout -q $(SIMPLELINK_SHA) && \
    mkdir -p $(SIMPLELINK) && cp -r $(SIMPLELINK).tmp/simplelink/source/ti $(SIMPLELINK)/ && \
    rm -rf $(SIMPLELINK)/ti/drivers/net/wifi/porting $(SIMPLELINK).tmp
$(if $(wildcard $(SL_SRC)/driver.c),,$(shell $(fetch_sl) >&2))

# -mno-unaligned-access: with the MMU off every access is strongly ordered
# and an unaligned one faults, so GCC must not merge byte loads
CFLAGS := -mcpu=cortex-a9 -marm -O2 -ffreestanding -nostdlib \
          -fno-tree-loop-distribute-patterns -mno-unaligned-access \
          -ffunction-sections -fdata-sections \
          -Wall -Wextra -Wno-unused-parameter -MMD -MP \
          -Iinclude -Ilib -Idrivers -Ifs -Iremote \
          -Irtos -I$(FREERTOS)/include -I$(PORT) \
          -Igui -Iui -I$(LVGL) -DLV_CONF_INCLUDE_SIMPLE -Iwifi
LDLIBS := -Wl,--gc-sections -lgcc

LIB     := lib/lib.c lib/draw.c lib/log.c lib/mmu.c lib/json.c lib/mmu_off.S
DRIVERS := drivers/sd.c drivers/usb.c drivers/lcd.c drivers/power.c drivers/sublink.c \
           drivers/keys.c drivers/dials.c drivers/adc.c drivers/touch.c \
           drivers/eeprom.c drivers/i2c.c drivers/charger.c drivers/input.c drivers/dsp.c drivers/rf.c drivers/radio.c \
           drivers/scope_rx.c drivers/call_rx.c drivers/bt.c drivers/gps.c \
           drivers/play_tx.c drivers/fpga_test.c
FS      := fs/fat.c
REMOTE  := remote/console.c remote/transfer.c remote/debug.c remote/card.c \
           remote/restart.c remote/dsp_cmd.c remote/guard.c remote/tramp.S
COMMON  := $(REMOTE) $(LIB) $(DRIVERS) $(FS)
RTOS    := rtos/start.S rtos/irq.c rtos/tick.c rtos/hooks.c rtos/locks.c rtos/watchdog.c \
           rtos/remote_task.c rtos/settings.c \
           $(FREERTOS)/tasks.c $(FREERTOS)/list.c $(FREERTOS)/queue.c \
           $(FREERTOS)/timers.c $(FREERTOS)/portable/MemMang/heap_4.c \
           $(PORT)/port.c $(PORT)/portASM.S
GUI     := gui/lv_port.c gui/tiles.c $(wildcard ui/*.c ui/fonts/*.c) ui/layout_default.S \
           $(shell find $(LVGL)/src -name '*.c' 2>/dev/null)

BOOT_SRC   := boot/start.S boot/main.c boot/screen.c $(COMMON)
# the vocoders, in float on the VFP (start.S switches it on; FPU_CFLAGS below)
VOCODER    := vocoder/ambe_enc.c vocoder/ambe_dec.c vocoder/ambe_frame.c vocoder/ambe_parms.c \
              vocoder/ambe_tables.c vocoder/ambe_dstar_tables.c vocoder/vmath.c vocoder/voc_bench.c \
              vocoder/voc_up6.c vocoder/imbe_dec.c vocoder/imbe_frame.c vocoder/imbe_parms.c \
              vocoder/imbe_tables.c vocoder/c2dec.c vocoder/imbe_enc.c vocoder/imbe_ana.c vocoder/imbe_ana_tables.c
# the digital modes on the ARM (modes/modes.h): float too
MODES      := modes/m17.c modes/m17_core.c modes/m17_demod.c modes/fsk4.c modes/crc.c modes/txmod.c \
              modes/c2enc.c modes/dsp_math.c modes/dv_call.c modes/dmr.c modes/dmr_demod.c modes/dmr_l2.c \
              modes/p25.c modes/p25_demod.c modes/p25_frame.c modes/p25_fec.c modes/p25_tsbk.c \
              modes/ysf.c modes/ysf_core.c modes/nxdn.c modes/nxdn_core.c \
              modes/dstar.c modes/dstar_core.c modes/dstar_demod.c modes/rds.c \
              modes/tetra.c modes/tetra/tetra_demod.c modes/tetra/tetra_burst.c modes/tetra/tetra_follow.c \
              modes/tetra/libtetra/common.c modes/tetra/libtetra/dmo_rx.c modes/tetra/libtetra/tmo_rx.c \
              modes/tetra/libtetra/l1/burst.c modes/tetra/libtetra/l1/l1.c \
              modes/tetra/libtetra/l2/coding.c modes/tetra/libtetra/l2/conv.c \
              modes/tetra/libtetra/l2/dmo_mac.c modes/tetra/libtetra/l2/lmac.c \
              modes/tetra/libtetra/l2/speech.c modes/tetra/libtetra/l2/tmo_mac.c \
              modes/tetra/libtetra/l2/tmo_ul_mac.c \
              modes/tetra/libtetra/l3/dmo_cc.c modes/tetra/libtetra/l3/lip.c \
              modes/tetra/libtetra/l3/sds.c modes/tetra/libtetra/l3/tmo_l3.c \
              modes/tetra/libtetra/l3/tmo_mle.c modes/tetra/libtetra/util/bits.c \
              modes/tetra/openacelp/oa_bits.c modes/tetra/openacelp/oa_dec.c \
              modes/tetra/openacelp/oa_dsp.c modes/tetra/openacelp/oa_tables_tetra.c \
              modes/pocsag.c modes/aprs.c modes/acars.c modes/vdl2.c \
              modes/ft8.c modes/ft_dxcc.c \
              third_party/ft8_lib/ft8/constants.c third_party/ft8_lib/ft8/crc.c \
              third_party/ft8_lib/ft8/decode.c third_party/ft8_lib/ft8/encode.c \
              third_party/ft8_lib/ft8/ldpc.c third_party/ft8_lib/ft8/message.c \
              third_party/ft8_lib/ft8/text.c \
              third_party/ft8_lib/fft/kiss_fft.c third_party/ft8_lib/fft/kiss_fftr.c
# Wi-Fi: the module's port and task, and TI's host driver
WIFI       := wifi/nwp.c wifi/wifi.c wifi/netcon.c wifi/web.c wifi/web_page.S wifi/tci.c wifi/tci_server.c wifi/dvgw.c wifi/meshcore.c \
              $(addprefix $(SL_SRC)/,device.c driver.c flowcont.c fs.c netapp.c netcfg.c netutil.c nonos.c \
                                     sl_socket.c wlan.c)
APP_SRC    := app/main.c app/radio_ui.c app/ui_cmd.c app/dsp_files.c app/ids.c app/call_log.c app/call_ui.c app/mem.c app/scan.c app/mem_ui.c app/scan_ui.c app/meter_ui.c app/swr_ui.c app/map_sd.c app/aprs_ui.c app/acars_ui.c app/ft8_panel.c app/meshcore_ui.c app/dvgw_ui.c app/menu_ui.c app/gps_ui.c app/refcal.c app/refcal_ui.c app/wifi_ui.c app/battery_ui.c app/voc_cmd.c $(WIFI) $(VOCODER) $(MODES) $(GUI) $(RTOS) $(COMMON)

# the board's link scripts and load addresses; it may change the lists above
include board/$(BOARD)/build.mk

objs = $(patsubst %,$(OUT)/obj/%.o,$(basename $(1)))

all: boot app
boot: $(OUT)/BOOT.BIN
app: $(OUT)/app/APP.BIN

# image NAME, objects, link script, load address, and the board's own
# packer when its loader does not read mkboot.py's header
define image
$(OUT)/$(1): $(2) $(3)
	@mkdir -p $$(dir $$@)
	$(CC) $(CFLAGS) -T $(3) $(2) $(LDLIBS) -o $$(basename $$@).elf
	$(OBJCOPY) -O binary $$(basename $$@).elf $$(basename $$@).raw
	$(if $(5),$(5),$(MKBOOT)) $$(basename $$@).raw $$@ --load $(4)
endef
$(eval $(call image,BOOT.BIN,$(call objs,$(BOOT_SRC)),$(BOOT_LINK),$(BOOT_LOAD),$(BOOT_PACK)))
$(eval $(call image,app/APP.BIN,$(call objs,$(APP_SRC)),$(APP_LINK),$(APP_LOAD),$(APP_PACK)))

# others' code as it is, without our warnings
$(OUT)/obj/third_party/%.o: CFLAGS += -w -Wno-implicit-function-declaration
$(OUT)/obj/modes/tetra/libtetra/%.o: CFLAGS += -w -Imodes/tetra/libtetra
$(OUT)/obj/modes/tetra/openacelp/%.o: CFLAGS += -w -Imodes/tetra/openacelp
# the host driver's headers, with our porting/user.h before TI's tree
$(call objs,$(WIFI)): CFLAGS += -Iwifi/port -I$(SIMPLELINK)
# the port saves the VFP registers of tasks that ask for it
$(OUT)/obj/$(PORT)/port.o: CFLAGS += -mfloat-abi=softfp -mfpu=vfpv3-d16
# The VFP for the vocoders: the soft-float calling convention, as the rest
# of the program (which does not touch the VFP), and no fused or contracted
# multiply-adds, so that the results are those of the PC
# (tests/voc_bench_pc.c). Their tasks call portTASK_USES_FLOATING_POINT().
FPU_CFLAGS := -mfloat-abi=softfp -mfpu=neon -ffp-contract=off -fsingle-precision-constant -Ivocoder
$(patsubst %,$(OUT)/obj/%.o,$(basename $(VOCODER) $(MODES)) app/voc_cmd app/refcal): CFLAGS += $(FPU_CFLAGS) -Imodes -Imodes/tetra/include -Imodes/tetra -Ithird_party/ft8_lib
$(OUT)/obj/third_party/ft8_lib/%.o: CFLAGS += $(FPU_CFLAGS) -Imodes -Ithird_party/ft8_lib -include modes/ft8_compat.h
$(OUT)/obj/modes/ft8.o: CFLAGS += -include modes/ft8_compat.h
$(patsubst %,$(OUT)/obj/%.o,app/main app/mem app/scan app/menu_ui): CFLAGS += -Imodes
$(OUT)/obj/rtos/start.o: CFLAGS += -mfloat-abi=softfp -mfpu=neon
$(OUT)/obj/$(PORT)/portASM.o: CFLAGS += -mfloat-abi=softfp -mfpu=neon

$(OUT)/obj/ui/layout_default.o: ui/layout/main.jsonc

$(OUT)/obj/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(OUT)/obj/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# host tests (docs/card.md, Tests): each tests/test_NAME.c with the stubs
# and lib.c, built with the host's gcc and run in build/test; our lib's
# names kept apart from the C library's; no format checks, as uint32_t is
# unsigned long on ARM (%lu) and unsigned int here
HOSTCC ?= gcc
TESTS  := lib fat settings touch sublink dials keys json guard tci board
TEST_CFLAGS := -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-format -fno-builtin \
               -fno-tree-loop-distribute-patterns \
               -Dmemset=lib_memset -Dmemcpy=lib_memcpy -Dmemmove=lib_memmove \
               -Dmemcmp=lib_memcmp -Dstrlen=lib_strlen \
               -Itests/host -Iinclude -Ilib -Idrivers -Ifs -Iremote -Irtos

test:
	@mkdir -p $(OUT)/test
	@for t in $(TESTS); do \
	    if $(HOSTCC) $(TEST_CFLAGS) tests/test_$$t.c tests/host/host.c lib/lib.c lib/json.c \
	            -o $(OUT)/test/test_$$t; then \
	        (cd $(OUT)/test && ./test_$$t); s=$$?; \
	        [ $$s -le 1 ] || echo "test_$$t: stopped (status $$s), 1 checks, 1 failed"; \
	    else \
	        echo "test_$$t: did not build, 1 checks, 1 failed"; \
	    fi; \
	done | awk '{ print } / checks, / { n += $$(NF-3); m += $$(NF-1) } \
	    END { printf "all: %d checks, %d failed\n", n, m; exit m != 0 }'

clean:
	rm -rf $(OUT)

.PHONY: all boot app clean test

# the default layout file goes in by .incbin, which -MMD does not see
$(OUT)/obj/ui/layout_default.o: ui/layout/main.jsonc
$(OUT)/obj/wifi/web_page.o: wifi/web_page.html
-include $(shell find $(OUT) -name '*.d' 2>/dev/null)
