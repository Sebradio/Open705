/* The status words to the ARM (docs/ic705/DSP.md, "Status words").

   The ARM polls with 80000000, about every 2.4 ms; we answer each poll
   with one frame (arm_send()):
   - after a version request E000000k: the version word, type F;
   - else the S-meter in a type-1 word, bits 25..16.

   The S-meter. The stock program writes the field as a float truncated,
   clamped to 0..0x3FF (its function 0x1249FA); one of its callers makes
   it 103.68 log10(x) + 363.58, x an amplitude: 5.18 units per dB [stock].
   The ARM draws 0x100 as S9, and about 0x40 more for every 13 dB above
   [VM]. Here x is the RMS over 10 ms of the receive machine's signal:
   in WFM the whole IQ band (SPORT4A), in the other modes the IQ in the
   passband; as a fraction of full scale. The offset (SM_OFFSET) puts it
   where the stock program reads the same station in WFM.

   Bits 27..26 of the type-1 word are a subtype: the stock program sends
   3 in WFM [HW, 1C6A0000]; so do we. Ours: subtype 1 while transmitting
   with COMP, its meter in dB x 10 in bits 25..16 (tx.c) instead;
   subtype 2 while transmitting with BK-IN, bit 16 keyer_hold(): 1 the
   keyer still wants the transmitter, 0 done (keyer.c). In the S-meter's
   word, bit 15 (ours): WFM stereo, the pilot locked (wfm.c). */

#include "board.h"
#include "arm.h"
#include "fmath.h"
#include "status.h"
#include "rx.h"
#include "tx.h"
#include "keyer.h"

#define SM_FRAMES 480           /* frames per reading: 10 ms */
#define SM_PER_DB 5.184f        /* 103.68 per decade of amplitude [stock] */
/* The field at 0 dB full scale. Calibrated against the stock program on
   the radio, 98.1 MHz WFM, RF gain at the top and with the 30 dB pad in
   (23008203) [HW, 2026-12-10]:
       RF gain word   2300FF03   23008203   23000003
       stock          0xF5       0x60       0x23
       here           0xF8       0x5D       0x0A
   Both move about 5 units per dB. At the least gain stock stops at its
   floor; this reads lower. */
#define SM_OFFSET 575.0f

/* Our tag: "DSP1" "0000". A version word is F, the 4th character as a
   digit, then the first three characters ("3060" -> F0333036). */
#define TAG_LO 0xF1445350       /* "DSP1" */
#define TAG_HI 0xF0303030       /* "0000" */

static float p_iq;              /* the power summed over the reading */
static int n_frames;
static int smeter;              /* the field, 0..0x3FF */
static int version = -1;        /* the version word to send next, -1: none */
#define DBG_POLLS 2000          /* polls answered with a debug number */
static int dbg_left, dbg_word;  /* polls left answering dbg_word */
extern volatile int backlog_max, frame_max, resyncs;    /* main.c */
extern volatile int play_dbg[4];                /* main.c, experiment */
extern int play_echo, play_audio;
extern volatile int frames;

/* volatile int, for tools/sharc/test_dsp_boot.py */
volatile int status_frames;     /* frames sent */

/* 10 log10(p), p > 0 */
static float db(float p)
{
  return 3.0103f * log2f_(p + 1e-20f);
}

int status_command(int w)
{
  if ((w & 0xFFFFFFF8) == 0xE0000000) {
    /* bits 2..1 the tag (0 the program, 1 the FPGA, 2 data), bit 0 the
       half. The FPGA's tag is in the flash, which this program does not
       read: it answers with its own for every tag. */
    version = (w & 1) ? TAG_HI : TAG_LO;
    return 1;
  }
  if ((w & 0xFFFFFF00) == 0xDB000000) {
    /* ours, for debugging: the next DBG_POLLS polls (about 6 s) answer
       with a number instead of the S-meter, so that the console's "fm"
       lists it among the last status words (an answer of 0 is not
       listed):
         DB000020  main.c's backlog_max, DB000021 its frame_max,
         DB000022  board.c's twi_err + 0x10000
         DB000025  board.c's codec_ak + 0x10000: bit 0 the speaker codec,
                   bit 1 the USB codec, an AK4951
         DB000024  main.c's resyncs + 0x10000
         DB00005k  play_dbg[k], the words from the ARM on DCR_PLAY (main.c,
                   experiment)
         DB000060  (answers 1) main.c's play_echo on: the last word from
                   DCR_PLAY back in SSIF3's slot 0; DB000061 off (answers
                   0x10000)
         DB000062  where SPORT6A reads buf_a (the IQ to the ARM) less
                   where SPORT4A writes it, in words, + 0x10000
         DB000063  main.c's frames (frames done) + 0x10000000, low 28
                   bits: two readings give the loop's frame rate
         DB000064  (answers 1) main.c's play_audio on: the digital modes
                   play the ARM's sound from DCR_PLAY; DB000065 off
         DB000066  where SPORT5B writes buf_p (the ARM's sound) less where
                   SPORT4A writes buf_a, in words, + 0x10000: steady if
                   their frame clocks are one (main.c play_take())
         DB000067  the core's cycles over 128 input frames, >> 4: 0xA000
                   at 245.76 MHz, 0x800 with the PLL in bypass (CLKIN)
         DB00008k  main.c's prof_max[k], the most cycles a frame took by
                   part (k 0..4, main.c), + 0x10000; DB000085 the whole
                   frame's average: under 5120 or the input falls behind
         DB000069  main.c's audio_state() + 0x40000000: audio_out (bits
                   1..0), squelch open (bit 4), speaker gain x 1000
                   (bits 23..8)
         DB000068  PMCTL (low 20 bits) + pll_bypass << 24 + 0x40000000:
                   0x40020014 (CRAT 2, PLLM 20, PLLD 2) once board.c's
                   pll_init() has the PLL running; bit 15 or 24: still in
                   bypass
         DB000070  rf.c's rf_rd: the last register read back (6B word)
         DB000071  SPORT4A's DMA index (IISP4A) + 0x40000000
         DB000072  SPORT4B's (IISP4B) + 0x40000000
         DB000073  SPCTL4 (SPORT4's control) + 0x40000000, low 30 bits
         DB0001F0  (no answer) main.c's maxima cleared */
    int k = w & 0xFF;

    if (k == 0x71) {
      dbg_word = (REG(0x0840) & 0xFFFFF) | 0x40000000;
    } else if (k == 0x72) {
      dbg_word = (REG(0x0844) & 0xFFFFF) | 0x40000000;
    } else if (k == 0x73) {
      dbg_word = (REG(0x0800) & 0x3FFFFFFF) | 0x40000000;
    } else if (k == 0x70) {
      extern volatile int rf_rd;        /* rf.c */
      dbg_word = rf_rd;
    } else if (k == 0x20) {
      dbg_word = backlog_max;
    } else if (k == 0x21) {
      dbg_word = frame_max;
    } else if (k == 0x24) {
      dbg_word = resyncs | 0x10000;
    } else if (k == 0x23) {
      dbg_word = twi_last | 0x40000000;
    } else if (k == 0x22) {
      dbg_word = twi_err | 0x10000; /* codec writes that timed out (+0x10000) */
    } else if (k == 0x25) {
      dbg_word = codec_ak | 0x10000; /* board.c: which codecs are AK4951s (+0x10000) */
    } else if (k >= 0x50 && k < 0x54) {
      dbg_word = play_dbg[k & 7];
    } else if (k == 0x60 || k == 0x61) {
      play_echo = k == 0x60;
      dbg_word = play_echo ? 1 : 0x10000;
    } else if (k == 0x64 || k == 0x65) {
      play_audio = k == 0x64;
      dbg_word = play_audio ? 1 : 0x10000;
    } else if (k == 0x85) {       /* main.c's prof_avg */
      extern volatile int prof_avg;
      dbg_word = prof_avg | 0x10000;
    } else if (k >= 0x80 && k <= 0x84) {   /* main.c's prof_max[k - 0x80] */
      extern volatile int prof_max[5];
      dbg_word = prof_max[k - 0x80] | 0x10000;
    } else if (k == 0x63) {
      dbg_word = (frames & 0x0FFFFFFF) | 0x10000000;
    } else if (k == 0x69) {
      extern int audio_state(void);     /* main.c */
      dbg_word = audio_state() | 0x40000000;
    } else if (k == 0x68) {
      extern volatile int pll_bypass;   /* board.c */
      dbg_word = (REG(0x2000) & 0xFFFFF) | pll_bypass << 24 | 0x40000000;
    } else if (k == 0x67) {       /* core cycles over 128 input frames, >> 4 */
      int i0 = REG(0x0840), c0, n = 0, last = i0;
      int c = cycles();

      while (REG(0x0840) == i0 && cycles() - c < 50000000)
        ;
      c0 = cycles();
      last = REG(0x0840);
      while (n < 256 && cycles() - c0 < 50000000) {
        int now = REG(0x0840);

        n += (now - last) & 511;
        last = now;
      }
      dbg_word = (cycles() - c0) >> 4;
    } else if (k == 0x66) {
      extern int play_skew(void);         /* main.c */
      dbg_word = play_skew() | 0x10000;
    } else if (k == 0x62) {
      int in = REG(0x0840), out = REG(0x4840);  /* IISP4A, IISP6A */
      dbg_word = (out - in) + 0x10000;
    } else {
      return 1;
    }
    dbg_left = DBG_POLLS;
    return 1;
  }
  if (w == (int)0xDB0001F0) {
    extern volatile int prof_max[5];
    int i;

    for (i = 0; i < 5; i++)
      prof_max[i] = 0;
    backlog_max = frame_max = 0;
    return 1;
  }
  if (w == (int)0x80000000) {
    int f[3];

    if (arm_sending())
      return 1;                 /* the last frame is still there */
    if (version != -1) {
      f[0] = version;
      version = -1;
      arm_send(f, 1);
    } else if (dbg_left) {
      dbg_left--;
      f[0] = dbg_word;
      arm_send(f, 1);
    } else if (keyer_hold() >= 0) {
      f[0] = 0x18000000 | keyer_hold() << 16;
      arm_send(f, 1);
    } else if (tx_comp_meter() >= 0) {
      f[0] = 0x14000000 | tx_comp_meter() << 16;
      arm_send(f, 1);
    } else {
      f[0] = 0x1C000000 | smeter << 16 | (wfm_stereo() ? 0x8000 : 0) | (nfm_ctcss_ok() ? 0x4000 : 0);
      arm_send(f, 1);
    }
    status_frames++;
    return 1;
  }
  return 0;
}

void status_frame(float p)
{
  float d, s;

  p_iq += p;
  if (++n_frames < SM_FRAMES)
    return;
  d = db(p_iq * (1.0f / SM_FRAMES));
  s = SM_PER_DB * d + SM_OFFSET;        /* d is a power ratio: amplitude dB */
  smeter = s < 0.0f ? 0 : s > 1023.0f ? 1023 : (int)s;
  p_iq = 0.0f;
  n_frames = 0;
}
