/* The vocoder's self-test on the PC (vocoder/voc_bench.c), to compare
 * with the radio's "voc bench N": the same CRCs mean the ARM computes
 * what the PC does.
 *
 *   cd src; gcc -O2 -ffp-contract=off -Ivocoder tests/voc_bench_pc.c \
 *       vocoder/ambe_*.c vocoder/vmath.c vocoder/voc_bench.c -o voc_bench_pc
 *   ./voc_bench_pc [N]          N frames (default 250, 5 s)
 */
#define _POSIX_C_SOURCE 199309L
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "voc_bench.h"

static uint32_t ticks_us(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000000 + t.tv_nsec / 1000);
}

int main(int argc, char **argv)
{
    struct voc_bench_result r;
    int n = argc > 1 ? atoi(argv[1]) : 250;

    voc_bench(n, ticks_us, &r);
    printf("%d frames: bits %08x, sound %08x; encoder %u us a frame (most %u), decoder %u (most %u)\n",
           r.frames, r.crc_bits, r.crc_pcm, r.enc_total / r.frames, r.enc_max,
           r.dec_total / r.frames, r.dec_max);
    return 0;
}
