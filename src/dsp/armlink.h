/* The digital voice modes (armlink.c): their protocols and vocoders run
   on the ARM (src/modes); the SHARC is only their modem's front end, and
   changes the rates.

   Receiving: the channel's FM discriminator (as dvfront.c's: 5 units a
   Hz), low-passed and decimated to the receive rate, a sample a word to
   the ARM. Transmitting: the transmit audio decimated to the audio rate
   the same way, to the ARM; the ARM's frequency, at the transmit rate,
   interpolated to 48 kHz for tx.c's FM.

   The rates, 48000 / k for k = 1..6 (48, 24, 16, 12, 9.6, 8 kHz), are
   the ARM's choice for its mode: the word 73 rr mm tt (ours), rr the
   receive k, mm the transmit audio's, tt the transmitter's; 0 none.

   The words, in SSIF3's slot 0 to the ARM (main.c), bits 23..8 the
   sample (16 bits):
       1D......  the discriminator
       1E......  the transmit audio, Q15
   and from the ARM on DCR_PLAY (main.c play_take()), bits 31..16 the
   sample, bits 15..8 2: the transmitter's frequency, full scale
   LINK_DEV_FULL Hz; the ARM puts one every k words (drivers/play_tx.c),
   0 between.

   One receive machine for all of them (rx_link): the channel 12.5 kHz
   wide, NXDN48's 6.25. One transmitter: link_tx_start(), link_tx().

   Remote audio (ours, for the web page): the word 7F 00 00 kk has the
   receive audio as the speaker gets it before its gain (squelched; a
   digital mode's the ARM's own) decimated by k and sent as
       1A......  the receive audio, Q15 (in stereo its left channel)
       17......  in stereo only, after each 1A: its right channel
   in slot 0's frames the others leave free; kk 0 stops it. The words
   wait in a short queue (link_audio_take) so that a pair stays a pair
   when RDS's words take frames. */
#ifndef ARMLINK_H
#define ARMLINK_H

#include "rx.h"

#define LINK_TAG_IQ_I 0x15
#define LINK_TAG_IQ_Q 0x16
#define LINK_TAG_RX  0x1D
#define LINK_TAG_MIC 0x1E
#define LINK_TAG_AUDIO 0x1A
#define LINK_TAG_AUDIO_R 0x17
#define LINK_PLAY_TX 2          /* the DCR_PLAY word's bits 15..8 */
#define LINK_DEV_FULL 4000.0f   /* Hz at full scale (src/modes/m17.h M17_DEV_FULL) */

extern int link_rate_word;              /* the 73 word (main.c) */
extern int link_play_word;              /* this frame's word from the ARM */
extern int link_out;                    /* the word for the ARM, 0 none: main.c sends it next frame */
extern int link_usb_ft;                 /* 1: USB FT8/FT4 digital audio tap & TX modulator active */

extern const struct rx_machine rx_link; /* RX_DSTAR .. RX_NXDN96 */

void link_audio_word(int w);            /* the 7F word */
/* every frame: the receive audio, -1..1, left and right (the same in
   mono); stereo: whether the right goes too */
void link_audio(float l, float r, int stereo);
int link_audio_take(void);              /* the next word for a free frame, 0 none */

void link_tx_start(void);
/* 1 during active burst, 0 during DMR TDMA inactive timeslot (sentinel 0x8000) */
int link_tx_rf_on(void);
/* every frame while transmitting: a 48 kHz sample of the transmit audio
   (about -1..1) in, link_play_word taken; the frequency, Hz, out */
float link_tx(float mic);
void link_ssb_rx(float a);

#endif
