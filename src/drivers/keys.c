/* The front-panel keys. The sub-CPU reads them and reports a bitmap in its
 * registers 0x33 and 0x34 (sublink.c), one bit a key, set while it is held.
 * Found on the radio, each key pressed in turn:
 *
 *   0x33  bit 0 TWIN PBT pressed, 1 MULTI pressed, 2 RIT/dTX, 3 MENU,
 *         4 AF/RF-SQL pressed, 5 CALL, 6 VOX, 7 FUNCTION
 *   0x34  bit 0 M.SCOPE, 1 QUICK, 2 EXIT, 3 SPEECH, 4 AUTO TUNE, 5 SCAN,
 *         6 MPAD, 7 XFC
 *
 * The microphone's keys are a resistor ladder on the main CPU's AN6 (MUDL),
 * 10 bits; the stock firmware's windows (docs/ic705/BOARD.md), with the
 * keys as the emulator's panel has them, to be confirmed on the radio:
 *
 *   56..124 V/M, 160..236 a fourth level, 312..397 UP, 509..597 DN,
 *   836 and more: none
 *
 * They go into the same bitmap from bit 16 on, taken when two readings in a
 * row agree. keys_event() compares the bitmap with the one it last reported. */
#include "adc.h"
#include "keys.h"
#include "sublink.h"

#define MUDL 6                              /* AN6 */

#define KEY_REG 0x33

static const struct { unsigned char bit; const char *name; } keys[KEY_COUNT] = {
    [KEY_MENU]      = {  3, "MENU" },
    [KEY_FUNCTION]  = {  7, "FUNCTION" },
    [KEY_MSCOPE]    = {  8, "M.SCOPE" },
    [KEY_QUICK]     = {  9, "QUICK" },
    [KEY_EXIT]      = { 10, "EXIT" },
    [KEY_AUTO_TUNE] = { 12, "AUTO TUNE" },
    [KEY_XFC]       = { 15, "XFC" },
    [KEY_SPEECH]    = { 11, "SPEECH" },
    [KEY_VOX]       = {  6, "VOX" },
    [KEY_CALL]      = {  5, "CALL" },
    [KEY_RIT]       = {  2, "RIT/dTX" },
    [KEY_MPAD]      = { 14, "MPAD" },
    [KEY_SCAN]      = { 13, "SCAN" },
    [KEY_PBT_PUSH]  = {  0, "TWIN PBT push" },
    [KEY_MULTI_PUSH] = { 1, "MULTI push" },
    [KEY_AF_PUSH]   = {  4, "AF/RF-SQL push" },
    [KEY_MIC_UP]    = { 16, "MIC UP" },
    [KEY_MIC_DN]    = { 17, "MIC DN" },
    [KEY_MIC_VM]    = { 18, "MIC V/M" },
    [KEY_MIC_4]     = { 19, "MIC 4th level" },
};

static unsigned reported;                   /* the bitmap as last reported */
static unsigned mic;                        /* the microphone's bit, as taken */

unsigned keys_mic_sample(void)
{
    static const struct { unsigned short from, to; unsigned char key; } level[] = {
        { 56, 124, KEY_MIC_VM }, { 160, 236, KEY_MIC_4 },
        { 312, 397, KEY_MIC_UP }, { 509, 597, KEY_MIC_DN },
    };
    static unsigned last;
    unsigned v = adc_read(MUDL), now = 0;

    for (unsigned i = 0; i < sizeof level / sizeof level[0]; i++)
        if (v >= level[i].from && v <= level[i].to)
            now = 1u << keys[level[i].key].bit;
    if (v < 836 && !now)                    /* between the windows: as it was */
        now = last;
    if (now == last)
        mic = now;
    last = now;
    return v;
}

const char *key_name(enum key k)
{
    return k > KEY_NONE && k < KEY_COUNT ? keys[k].name : "?";
}

int keys_event(void)
{
    const unsigned char *r = sublink_regs();
    unsigned now = r[KEY_REG] | r[KEY_REG + 1] << 8 | mic;

    for (int k = KEY_NONE + 1; k < KEY_COUNT; k++) {
        unsigned m = 1u << keys[k].bit;

        if ((now ^ reported) & m) {
            reported ^= m;
            return now & m ? k : -k;
        }
    }
    return 0;
}
