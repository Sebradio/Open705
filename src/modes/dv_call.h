/* A received call's information to drivers/call_rx.c (dv_call.c), in the
 * messages the SHARC's machines sent before the modes moved to the ARM
 * (call_rx_post()). */
#ifndef DV_CALL_H
#define DV_CALL_H
#include <stdint.h>

/* the modes (dsp/rx.h's codes, which call_rx.c knows) */
#define DV_MODE_DSTAR  0x20
#define DV_MODE_DMR    0x21
#define DV_MODE_YSF    0x22
#define DV_MODE_P25    0x23
#define DV_MODE_M17    0x24
#define DV_MODE_NXDN48   0x25
#define DV_MODE_NXDN96   0x26
#define DV_MODE_TETRA    0x27

/* CI_IDS's flags, CI_TEXT's fields (callinfo.h) */
#define DV_F_GROUP 1
#define DV_F_CRYPT 2
#define DV_F_ALL   4
#define DV_T_SRC   1
#define DV_T_DST   2
#define DV_T_SFX   3
#define DV_T_RPT1  4
#define DV_T_RPT2  5
#define DV_T_MSG   6
#define DV_T_ALIAS 7

void dv_call_begin(int mode);   /* a call starts (CI_ALIVE) */
void dv_call_end(void);         /* it is over (CI_END) */
int dv_call_active(void);
void dv_call_ids(int flags, uint32_t src, uint32_t dst, int x1, int x2);
void dv_call_text(int field, const char *s, int n);
/* every batch of samples: CI_ALIVE again every 0.5 s of a call (call_rx.c
 * ends one after 1.5 s without) */
void dv_call_tick(uint32_t ms_now);

#endif
