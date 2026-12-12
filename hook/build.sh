#!/bin/sh
# Build hook.bin (the SD-boot hook) and, given an official package, the
# patched package:
#   sh hook/build.sh [firmware/705E140.dat]
# DIAG=1 builds the diagnostic hook instead, which blinks the reason on the
# POWER LED when it does not start the card's program: hook_diag.bin and
# 705SDB4D.dat.
set -e
cd "$(dirname "$0")"
CFLAGS="-mcpu=cortex-a9 -marm -O2 -ffreestanding -nostdlib -fno-tree-loop-distribute-patterns
        -mno-unaligned-access -Wall -I."
HOOK=hook DAT=705SDB40.dat
if [ -n "$DIAG" ]; then
    CFLAGS="$CFLAGS -DSDHOOK_DIAG" HOOK=hook_diag DAT=705SDB4D.dat
fi

arm-none-eabi-gcc $CFLAGS -DSDBOOT_PMU_TICKS -fstack-usage -T link.ld hook.S hook.c sd.c fat.c lib.c \
    -lgcc -o $HOOK.elf
arm-none-eabi-objcopy -O binary -j .text $HOOK.elf $HOOK.bin
ls -l $HOOK.bin

if [ -n "$1" ]; then
    python3 make_dat.py "../$1" $HOOK.bin $DAT
fi
