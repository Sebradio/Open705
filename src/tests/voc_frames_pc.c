/* Decodes voice frames on the PC as the radio's vocoder does (vocoder/),
 * to compare with "voc rx" (the CRC of the sound) and to listen:
 *
 *   voc_frames_pc dstar|ambe2 FRAMES.bin OUT.raw
 *
 * FRAMES.bin: 9 bytes a frame, as "voc frames" lists them; OUT.raw: 16-bit
 * 8 kHz sound. Prints the frames' kinds and the sound's CRC-32. Build:
 *   cd src; gcc -O2 -ffp-contract=off -fsingle-precision-constant -Ivocoder \
 *       tests/voc_frames_pc.c vocoder/ambe_*.c vocoder/vmath.c -o voc_frames_pc */
#include <stdio.h>
#include <string.h>

#include "ambe.h"

static uint32_t crc_more(uint32_t crc, const void *data, unsigned n)
{
    const uint8_t *p = data;

    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = crc >> 1 ^ (0xEDB88320u & -(crc & 1));
    }
    return ~crc;
}

int main(int argc, char **argv)
{
    static ambe_decoder dec;
    uint8_t in[9];
    int16_t pcm[AMBE_N];
    uint32_t crc = 0;
    int n = 0, kinds[128] = {0};

    if (argc != 4) {
        fprintf(stderr, "usage: voc_frames_pc dstar|ambe2 frames.bin out.raw\n");
        return 2;
    }
    int dstar = !strcmp(argv[1], "dstar");
    FILE *fi = fopen(argv[2], "rb"), *fo = fopen(argv[3], "wb");
    if (!fi || !fo) {
        fprintf(stderr, "cannot open files\n");
        return 1;
    }
    ambe_dec_init(&dec);
    while (fread(in, 1, 9, fi) == 9) {
        int k = dstar ? ambe_dec_frame_dstar(&dec, in, pcm) : ambe_dec_frame(&dec, in, pcm);
        kinds[k & 127]++;
        crc = crc_more(crc, pcm, sizeof pcm);
        fwrite(pcm, 2, AMBE_N, fo);
        n++;
    }
    printf("%d frames: V %d R %d E %d T %d M %d; sound CRC %08x\n", n, kinds['V'], kinds['R'], kinds['E'],
           kinds['T'], kinds['M'], crc);
    return 0;
}
