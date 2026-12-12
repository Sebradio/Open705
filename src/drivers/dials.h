/* The main dial and the three small encoders (dials.c) */
#ifndef DIALS_H
#define DIALS_H

enum dial {
    DIAL_MAIN,                          /* MAINDAK/MAINDBK, MTU2 channel 1 */
    DIAL_PBT,                           /* TWIN PBT, DIALAA/AB */
    DIAL_AF,                            /* AF/RF-SQL, DIALBA/BB */
    DIAL_MULTI,                         /* MULTI, DIALCA/CB */
    DIAL_COUNT
};

void dials_start(void);
void dials_sample(void);                /* the small encoders: call every 1 ms, from one task */
const char *dial_name(enum dial d);
int dials_take(enum dial d);            /* steps since the last call, + clockwise; one caller */

#endif
