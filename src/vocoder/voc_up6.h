/* 8 kHz to 48 kHz (voc_up6.c). */
#ifndef VOC_UP6_H
#define VOC_UP6_H

#include <stdint.h>

#define UP6       6
#define UP6_TAPS  12

struct voc_up6 {
    float x[UP6_TAPS];                  /* the last inputs, the newest first */
};

void voc_up6_init(struct voc_up6 *u);
/* n inputs to 6 n outputs */
void voc_up6(struct voc_up6 *u, const int16_t *in, int n, int16_t *out);

#endif
