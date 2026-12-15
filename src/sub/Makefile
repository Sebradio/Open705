# Our sub-CPU program (STM32L051R8). Build in WSL (tools/wsl_build.ps1 sub).
#   sub.bin       the program, 0x08002000..0x0800FFFF (what gets flashed)
#   sub_full.bin  Icom's loader (from STOCK_SUB, Icom's aux2 image) + sub.bin,
#                 the whole 64 KiB, for the emulator
CROSS   ?= arm-none-eabi-
CC      := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
SIZE    := $(CROSS)size
STOCK_SUB ?= aux2.application.bin

CFLAGS  := -mcpu=cortex-m0plus -mthumb -Os -g -Wall -Wextra -ffreestanding \
           -ffunction-sections -fdata-sections -std=c11
LDFLAGS := -nostdlib -T link.ld -Wl,--gc-sections -Wl,-Map,sub.map

OBJS := start.o main.o

all: sub.bin

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@
%.o: %.S
	$(CC) $(CFLAGS) -c $< -o $@

sub.elf: $(OBJS) link.ld
	$(CC) $(CFLAGS) $(LDFLAGS) $(OBJS) -o $@ -lgcc
	$(SIZE) $@

# --gap-fill 0: erased STM32L0 flash reads 0
sub.bin: sub.elf
	$(OBJCOPY) -O binary --gap-fill 0 -j .vectors -j .text -j .data -j .tail $< $@
	test $$(stat -c %s $@) -eq 57344

sub_full.bin: sub.bin $(STOCK_SUB)
	head -c 8192 $(STOCK_SUB) > $@
	cat sub.bin >> $@
	test $$(stat -c %s $@) -eq 65536

clean:
	rm -f *.o sub.elf sub.bin sub_full.bin sub.map

.PHONY: all clean
