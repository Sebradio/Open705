/* The front-panel keys the sub-CPU reads (keys.c) */
#ifndef KEYS_H
#define KEYS_H

enum key {
    KEY_NONE,
    KEY_MENU, KEY_FUNCTION, KEY_MSCOPE, KEY_QUICK, KEY_EXIT, KEY_AUTO_TUNE,
    KEY_XFC, KEY_SPEECH, KEY_VOX, KEY_CALL, KEY_RIT, KEY_MPAD, KEY_SCAN,
    KEY_PBT_PUSH, KEY_MULTI_PUSH, KEY_AF_PUSH,      /* the knobs, pressed */
    KEY_MIC_UP, KEY_MIC_DN, KEY_MIC_VM, KEY_MIC_4,  /* the microphone's */
    KEY_COUNT
};

const char *key_name(enum key k);
/* The microphone's keys, from the ADC: call every few ms, from the task
 * that owns the ADC, before keys_event(). Returns the reading. */
unsigned keys_mic_sample(void);
/* After sublink_poll(): the next key that went down (>0) or up (<0, as
 * -key); 0 when there is none left. */
int keys_event(void);

#endif
