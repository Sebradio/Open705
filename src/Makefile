# The programs for the card:
#   build/BOOT.BIN          the boot stage
#   build/app/APP.BIN       the radio program (FreeRTOS, LVGL)
#
#   make                    both
#   make boot | app
#   make clean
# Copy BOOT.BIN and APP.BIN to \IC-705 on the card once (the hook, ../hook,
# loads BOOT.BIN); after that tools/ic705_update.py sends them over USB.
# FreeRTOS and LVGL are fetched into third_party/ at fixed tags.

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

fetch = git -c advice.detachedHead=false clone -q --depth 1 --branch $(1) $(2) $(3)
$(if $(wildcard $(FREERTOS)/tasks.c),,$(shell $(call fetch,$(FREERTOS_TAG),https://github.com/FreeRTOS/FreeRTOS-Kernel.git,$(FREERTOS)) >&2))
$(if $(wildcard $(LVGL)/lvgl.h),,$(shell $(call fetch,$(LVGL_TAG),https://github.com/lvgl/lvgl.git,$(LVGL)) >&2))

# -mno-unaligned-access: with the MMU off every access is strongly ordered
# and an unaligned one faults, so GCC must not merge byte loads
CFLAGS := -mcpu=cortex-a9 -marm -O2 -ffreestanding -nostdlib \
          -fno-tree-loop-distribute-patterns -mno-unaligned-access \
          -ffunction-sections -fdata-sections \
          -Wall -Wextra -Wno-unused-parameter -MMD -MP \
          -Iinclude -Ilib -Idrivers -Ifs -Iremote \
          -Irtos -I$(FREERTOS)/include -I$(PORT) \
          -Igui -Iui -I$(LVGL) -DLV_CONF_INCLUDE_SIMPLE
LDLIBS := -Wl,--gc-sections -lgcc

LIB     := lib/lib.c lib/draw.c lib/log.c lib/mmu.c lib/json.c lib/mmu_off.S
DRIVERS := drivers/sd.c drivers/usb.c drivers/lcd.c drivers/power.c drivers/sublink.c \
           drivers/keys.c drivers/dials.c drivers/adc.c drivers/touch.c \
           drivers/eeprom.c drivers/input.c drivers/dsp.c drivers/rf.c drivers/radio.c \
           drivers/scope_rx.c drivers/call_rx.c drivers/bt.c drivers/gps.c \
           drivers/play_tx.c
FS      := fs/fat.c
REMOTE  := remote/console.c remote/transfer.c remote/debug.c remote/card.c \
           remote/restart.c remote/dsp_cmd.c remote/tramp.S
COMMON  := $(REMOTE) $(LIB) $(DRIVERS) $(FS)
RTOS    := rtos/start.S rtos/irq.c rtos/tick.c rtos/hooks.c rtos/locks.c rtos/watchdog.c \
           rtos/remote_task.c rtos/settings.c \
           $(FREERTOS)/tasks.c $(FREERTOS)/list.c $(FREERTOS)/queue.c \
           $(FREERTOS)/timers.c $(FREERTOS)/portable/MemMang/heap_4.c \
           $(PORT)/port.c $(PORT)/portASM.S
GUI     := gui/lv_port.c $(wildcard ui/*.c ui/fonts/*.c) ui/layout_default.S \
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
              modes/dstar.c modes/dstar_core.c modes/dstar_demod.c
APP_SRC    := app/main.c app/radio_ui.c app/ui_cmd.c app/dsp_files.c app/ids.c app/call_log.c app/call_ui.c app/menu_ui.c app/gps_ui.c app/refcal.c app/refcal_ui.c app/voc_cmd.c $(VOCODER) $(MODES) $(GUI) $(RTOS) $(COMMON)

objs = $(patsubst %,$(OUT)/obj/%.o,$(basename $(1)))

all: boot app
boot: $(OUT)/BOOT.BIN
app: $(OUT)/app/APP.BIN

# image NAME, objects, link script, load address
define image
$(OUT)/$(1): $(2) $(3)
	@mkdir -p $$(dir $$@)
	$(CC) $(CFLAGS) -T $(3) $(2) $(LDLIBS) -o $$(basename $$@).elf
	$(OBJCOPY) -O binary $$(basename $$@).elf $$(basename $$@).raw
	$(MKBOOT) $$(basename $$@).raw $$@ --load $(4)
endef
$(eval $(call image,BOOT.BIN,$(call objs,$(BOOT_SRC)),boot/link.ld,0x20700000))
$(eval $(call image,app/APP.BIN,$(call objs,$(APP_SRC)),rtos/app.ld,0x20100000))

# others' code as it is, without our warnings
$(OUT)/obj/third_party/%.o: CFLAGS += -w
# the port saves the VFP registers of tasks that ask for it
$(OUT)/obj/$(PORT)/port.o: CFLAGS += -mfloat-abi=softfp -mfpu=vfpv3-d16
# The VFP for the vocoders: the soft-float calling convention, as the rest
# of the program (which does not touch the VFP), and no fused or contracted
# multiply-adds, so that the results are those of the PC
# (tests/voc_bench_pc.c). Their tasks call portTASK_USES_FLOATING_POINT().
FPU_CFLAGS := -mfloat-abi=softfp -mfpu=neon -ffp-contract=off -fsingle-precision-constant -Ivocoder
$(patsubst %,$(OUT)/obj/%.o,$(basename $(VOCODER) $(MODES)) app/voc_cmd app/refcal): CFLAGS += $(FPU_CFLAGS) -Imodes
$(OUT)/obj/rtos/start.o: CFLAGS += -mfloat-abi=softfp -mfpu=neon
$(OUT)/obj/$(PORT)/portASM.o: CFLAGS += -mfloat-abi=softfp -mfpu=neon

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
TESTS  := lib fat settings touch sublink dials keys json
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
-include $(shell find $(OUT) -name '*.d' 2>/dev/null)
