/* The main dial and the three small encoders (service manual p85, IC701):
 *
 *   P10_0/1   MAINDAK/MAINDBK  the main dial; the stock firmware puts them on
 *                              function 2, MTU2 TCLKA/TCLKB, and counts them
 *                              with channel 1 in phase counting mode 1
 *   P8_0/1    DIALAA/DIALAB    TWIN PBT   } the small encoders, GPIO inputs
 *   P8_8/9    DIALBA/DIALBB    AF/RF-SQL  } in the stock firmware; pressed,
 *   P8_10/11  DIALCA/DIALCB    MULTI      } they are keys (keys.c)
 *
 * The main dial is counted by MTU2 itself. The small encoders are sampled
 * by dials_sample() and decoded here. Only the sampler writes counts[] and
 * only dials_take() writes taken[], so the two may run in different tasks.
 * The sign of each, and the steps per click, are as found on the radio. */
#include "board.h"
#include "dials.h"
#include "pins.h"

#define STBCR3      REG8(0xFCFE0420)        /* bit 3: MTU2 */
#define MTU2_TSTR   REG8(0xFCFF0280)        /* bit 1: channel 1 counts */
#define MTU2_TCR_1  REG8(0xFCFF0380)
#define MTU2_TMDR_1 REG8(0xFCFF0381)
#define MTU2_TIOR_1 REG8(0xFCFF0382)
#define MTU2_TCNT_1 REG16(0xFCFF0386)

#define MAIND       0x0003u                 /* P10_0, P10_1 */
#define ENCODERS    0x0F03u                 /* P8_0/1, P8_8/9, P8_10/11 */

static const unsigned char pin_a[3] = { 0, 8, 10 };     /* the B line is the next bit */

static volatile int counts[DIAL_COUNT];
static int taken[DIAL_COUNT];
static unsigned char state[DIAL_COUNT];

void dials_start(void)
{
    STBCR3 &= ~0x08;                        /* MTU2 clock on */
    (void)STBCR3;
    MTU2_TSTR &= ~0x02;
    MTU2_TCR_1 = 0;
    MTU2_TIOR_1 = 0;
    MTU2_TMDR_1 = 0x04;                     /* phase counting mode 1 */
    MTU2_TCNT_1 = 0;
    pins_function(10, MAIND, 2);            /* TCLKA, TCLKB */
    MTU2_TSTR |= 0x02;
    taken[DIAL_MAIN] = 0;

    pins_gpio(8, ENCODERS);
    pins_input(8, ENCODERS);
    for (int i = 0; i < 3; i++)
        state[DIAL_PBT + i] = PPR(8) >> pin_a[i] & 3;
}

void dials_sample(void)
{
    /* the step from the last state (2 bits, A low) to this one, Gray code;
     * + is clockwise, as found on the radio */
    static const signed char step[16] = {
        0, 1, -1, 0,  -1, 0, 0, 1,  1, 0, 0, -1,  0, -1, 1, 0,
    };
    unsigned levels = PPR(8);

    for (int i = 0; i < 3; i++) {
        unsigned d = DIAL_PBT + i, now = levels >> pin_a[i] & 3;

        counts[d] += step[state[d] << 2 | now];
        state[d] = now;
    }
}

const char *dial_name(enum dial d)
{
    static const char *const names[DIAL_COUNT] = { "MAIN", "PBT", "AF", "MULTI" };

    return d < DIAL_COUNT ? names[d] : "?";
}

int dials_take(enum dial d)
{
    int now, delta;

    if (d == DIAL_MAIN) {
        now = MTU2_TCNT_1;
        delta = (int16_t)(now - taken[d]);
    } else {
        now = counts[d];
        delta = now - taken[d];
    }
    taken[d] = now;
    return delta;
}
