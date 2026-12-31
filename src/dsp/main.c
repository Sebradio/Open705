/* Our own program for the IC-705's main DSP (the SHARC ADSP-21478): the
   common entry. It brings the board up, then runs the 48 kHz loop, which
   for every audio frame
     - takes the ARM's command words (arm.c) and applies them,
     - hands the FPGA's input frame to the current receive machine (rx.h),
     - writes the machine's audio to the USB codec at a fixed level, and to
       the speaker codec times the AF gain,
     - and passes the band scope's samples to scope.c, whose sweeps go to
       the ARM.

   Built with the SHARC toolchain (github.com/va3bpf/sharc-toolchain) and put
   behind src/dsp/kernel.s, the boot kernel, as DSPPROG.BIN:

       python3 build.py   (or tools/sharc/build_dsp.py)

   The files:
       main.c   this: the entry and the loop
       board.c  the hardware: clock, routing, codecs, SPORT DMA rings
       arm.c    the ARM's command words, on SPIB
       scope.c  the band scope: FFT of the FPGA's scope samples
       rf.c     the RF gain: the receiver's attenuators
       status.c the status words to the ARM: S-meter, versions
       fmath.c  small float helpers (log2)
       rx.h     the receive machines' interface
       wfm.c    the WFM machine
       ssb.c    the SSB machine: USB, LSB, CW, RTTY
       am.c     the AM machine
       nfm.c    the FM machine
       agc.c    the AGC, and the IQ as a baseband sample
       filt.c   low-pass filters designed at run time, oscillators
       armlink.c the digital voice modes: the FM discriminator to the ARM,
                the ARM's frequency to tx.c (their protocols and
                vocoders run on the ARM, src/modes)
       tx.c     the transmitter's modulators
       fcal.c   the carrier's IQ for the ARM's reference calibration
       rds.c    WFM's RDS subcarrier to baseband for the ARM (src/modes/rds.c)

   g21k's C: int and float are 32 bits, C89 (declarations first). */

#include "board.h"
#include "arm.h"
#include "rx.h"
#include "scope.h"
#include "rf.h"
#include "tx.h"
#include "keyer.h"
#include "filt.h"
#include "status.h"
#include "armlink.h"
#include "fcal.h"
#include "rds.h"

/* Read by tools/sharc/test_dsp_boot.py through the build's symbol dump:
   keep their names. */
volatile int frames;            /* audio frames done */
volatile int af_word;           /* the last AF gain word, 0: none yet */
volatile int cmd_words;         /* command words received */
/* Our FPGA (fpga/rtl/rx_scope.sv) is the one running: the ARM's word 1A 00
   00 01, after it has booted this program through it (stock's FPGA: 0, as
   at start). SPORT4B then carries wide FM's whole composite at 192 kHz
   (wfm.c) and the scope's samples are set by the 18 and 19 words (scope.c). */
int rx_ours;
/* How close the loop came to losing frames (board.h), for debugging:
   status.c answers DB000020 and DB000021 with them, DB0001F0 clears them */
volatile int backlog_max;       /* the most input words waiting */
/* ours, debugging: the most cycles a frame took, by part (DB00008k):
   0 the whole frame, 1 before the receiver (words, scope), 2 the
   receiver (as frame_max), 3 after it to the transmitter, 4 the
   transmitter and the rest */
volatile int prof_max[5];
volatile int prof_avg;          /* the whole frame's, averaged over about 64 (DB000085) */
volatile int frame_max;         /* the most cycles a machine took a frame */
volatile int resyncs;           /* times the loop jumped to the newest input */

static const struct rx_machine *rx = &rx_wfm;   /* the machine running */
static struct rx_setup setup = { RX_WFM, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
static int setup_changed = 1;   /* the machine to pick and reset */
static int squelch_open = 1;    /* the 01 word's bit 11 */
static float sq_env = 0.0f;     /* smooth 0..1 audio ramp (no click/pop) */
static int tune_mute;           /* brief anti-pop blanking on VFO step (0x13) */
static int last_freq_word;      /* last 0x13 frequency word seen */
static int net_mic;             /* 65 word: stream mic at 8 kHz to ARM with 0W RF */
static float speaker_gain;      /* 0 (off) until the ARM's AF word */

/* The 23 word's AGC byte: the time constant's index in Icom's list,
   radio.c [VM] */
static const float agc_seconds[14] = {
  0.1f, 0.2f, 0.3f, 0.5f, 0.8f, 1.2f, 1.6f, 2.0f, 2.5f, 3.0f, 4.0f, 5.0f,
  6.0f, 7.0f
};

/* The speaker's gain at the AF knob's top: +12 dB. The receive machines
   leave headroom (wfm.c's K_GAIN), which the USB audio needs; without
   these 12 dB the speaker was too quiet [HW, the user]. Loud passages
   near the top of the knob are clipped (the clamp in main). */
#define SPK_MAX 4.0f

/* The AF gain word 50 80 80 vv: the speaker's gain SPK_MAX (vv / 255)^2,
   an audio taper (vv = 255: +12 dB, 128: 0 dB, 64: -12 dB, 0: off). The
   ARM sends it at the start and whenever the AF knob turns. */
static void af_gain(int w)
{
  float g = (float)(w & 0xFF) * (1.0f / 255.0f);

  af_word = w;
  speaker_gain = SPK_MAX * g * g;
}

/* The Bluetooth headset's own AF gain, the word 52 80 80 vv (stock's:
   docs/ic705/DSP.md, "Audio levels"), with the same taper. The ARM sends
   it at the start (stock's 0x33) and when the AF knob turns while the
   headset alone has the audio. With the speaker on as well (77 word 3)
   the headset follows the AF gain, as stock's "headset and speaker". */
static float bt_af_gain;

static void bt_af(int w)
{
  float g = (float)(w & 0xFF) * (1.0f / 255.0f);

  bt_af_gain = SPK_MAX * g * g;
}

/* MIC GAIN, byte 0 of the word 58 xx xx vv (stock's: 0..100 % as
   0..255), on every transmit source: stock has no gain of its own for
   the headset's microphone. The taper of the AF gain, about the middle:
   (vv / 128)^2, 50 % 1 (tx.c's MIC_GAIN alone), 100 % +12 dB, 0 off. The
   ARM sends it before each transmission and when MIC GAIN turns during
   one (radio.c, mic_word); stock's 58000000 after one it leaves out for
   this program. */
static float mic_level = 1.0f;

static void mic_gain(int w)
{
  float g = (float)(w & 0xFF) * (1.0f / 128.0f);

  mic_level = g * g;
}

/* x into [-1, 1): the float just below 1 at the top */
static float clamp(float x)
{
  if (x > 0.99999994f)
    return 0.99999994f;
  if (x < -1.0f)
    return -1.0f;
  return x;
}

/* v into *field; note a change */
static void set(float *field, float v)
{
  if (*field != v) {
    *field = v;
    setup_changed = 1;
  }
}

/* The words that set the receiver (docs/ic705/DSP.md, "What the words
   do", "Filter passband"):
     22 aa aa tt   the mode code (rx.h's RX_...), twice; tt TX bandwidth
     20 ff LL HH   the passband: low edge ((ff & 3) << 8 | LL) - 0x280
                   in 12.5 Hz (signed), high edge HH in 25 Hz
     21 0c cc ww   a narrow one: centre ccc in 0.625 Hz, width ww in
                   50 Hz; with ccc = 0 FM's, (ww - 9) in 500 Hz wide
     11 00 bb bb   the BFO: CW pitch, RTTY mark, Hz
     23 00 RR AA   AA the AGC (agc_seconds); RR the RF gain (rf.c)
     70 00 00 0s   ours: the filter's shape, s 0 SHARP, 1 SOFT (filt.h);
                   stock's ARM program does not send it
     71 LL LH HH   ours: the passband's edges, lo LLL and hi HHH, each
                   12 bits signed in 12.5 Hz steps (+-25.6 kHz); after
                   the 20 / 21 word, which cannot carry FM's wide ones
                   or an AM or FM passband moved by the PBT */
static void receiver_word(int w)
{
  int top = (w >> 24) & 0xFF;

  if (top == 0x22) {
    int mode = (w >> 8) & 0xFF;

    if (mode != setup.mode) {
      setup.mode = mode;
      setup_changed = 1;
    }
  } else if (top == 0x20) {
    int l = ((w >> 16) & 3) << 8 | ((w >> 8) & 0xFF);

    set(&setup.lo, (float)(l - 0x280) * 12.5f);
    set(&setup.hi, (float)(w & 0xFF) * 25.0f);
  } else if (top == 0x21) {
    int c = (w >> 8) & 0xFFF, ww = w & 0xFF;
    float centre = (float)c * 0.625f;
    float width = c ? (float)ww * 50.0f : (float)(ww - 9) * 500.0f;

    set(&setup.lo, centre - 0.5f * width);
    set(&setup.hi, centre + 0.5f * width);
  } else if (top == 0x71) {
    int l = (w >> 12) & 0xFFF, h = w & 0xFFF;

    set(&setup.lo, (float)(l >= 0x800 ? l - 0x1000 : l) * 12.5f);
    set(&setup.hi, (float)(h >= 0x800 ? h - 0x1000 : h) * 12.5f);
  } else if (top == 0x70) {
    set(&setup.shape, (float)(w & 1));   /* filt.h LP_SHARP 0, LP_SOFT 1 */
  } else if (top == 0x11) {
    set(&setup.bfo, (float)(w & 0xFFFF));
  } else if (top == 0x23) {
    int a = w & 0xFF;

    set(&setup.agc_s, a < 14 ? agc_seconds[a] : 0.0f);
    rf_gain(w);                 /* the RF gain knob */
  }
}

/* The machine for setup's mode, reset with the set-up. */
static void pick_machine(void)
{
  switch (setup.mode) {
  case RX_USB: case RX_LSB: case RX_CW: case RX_CWR:
  case RX_RTTY: case RX_RTTYR:
    rx = &rx_ssb;
    break;
  case RX_AM:
    rx = &rx_am;
    break;
  case RX_FM: case RX_FMN:
    rx = &rx_nfm;
    break;
  case RX_DSTAR: case RX_DMR: case RX_YSF: case RX_P25: case RX_M17:
  case RX_NXDN48: case RX_NXDN96: case RX_TETRA: case RX_POCSAG: case RX_APRS:
  case RX_ACARS: case RX_VDL2:
    rx = &rx_link;
    break;
  default:
    rx = &rx_wfm;
    break;
  }
  rx->reset(&setup);
  setup_changed = 0;
}

/* Transmit: the ARM's 00 word bit 23 (docs/ic705/DSP.md, "Transmit");
   the samples, tx.c. */
static int transmitting;

/* Debugging, by hand from the ARM ("dsp w"): 7A aaaa hh, then 79 vvvvvv
   writes hh vvvvvv to the IOP register aaaa; 7C 01 0001 sends the
   transmit audio's source (7B), 7C 00 0001 the microphone's slot 0, a
   sample a frame, in SSIF3's slot 0 ("scope dv N" shows the top 16
   bits); 7C000000 stops it. With PROBE_WFM 1, 7C 02 0001 and 7C 03 0001
   send SPORT4B's slot 0 and 1 (the FPGA's wide-FM output; DSP.md, "What
   SPORT4B carries in WFM"). */
#define PROBE_WFM 0
static int iop_addr, iop_hi, probe, probe_slot;
#if PROBE_WFM
static int probe_b[2];          /* this frame's SPORT4B slots */
#endif
/* The word 75 00 00 0L (ours, a test of the digital modes' transmitters):
   L = 1, the transmitter runs while receiving, its IQ the receiver's
   input instead of the FPGA's (nothing goes to the FPGA): the mode's own
   receiver decodes what the transmitter makes. */
static int loopback;
static int mic_at;              /* the frame now in buf_m and buf_u */

/* The transmit audio's source, the word 7B 00 00 ss: 0 the microphone
   (buf_m slot 1), 2 and 3 the USB codec's ADC (buf_u slot 0, 1: the
   Bluetooth headset and the PC). The 7C probe shows the same choice. */
static int tx_src;

static int src_word(void)
{
  return tx_src >= 2 ? buf_u[mic_at + (tx_src & 1)] : buf_m[mic_at + 1];
}

/* The source's level, before tx.c's MIC_GAIN: MIC GAIN (mic_level), and
   for the Bluetooth headset the word 76 00 gg gg against the microphone,
   gggg / 256 (0.1 gave FM too little deviation [HW, the user]; the ARM
   does not send it: 1, as stock's one MIC GAIN for both) */
static float bt_gain = 1.0f;

static float src_gain(void)
{
  return (tx_src >= 2 ? bt_gain : 1.0f) * mic_level;
}

/* Where the receive audio goes, the word 77 00 00 0o: bit 0 the speaker,
   bit 1 the Bluetooth headset (the USB codec's left slot, its BT_AF
   output [inferred]). The USB codec's right slot, the PC's, always. */
static int audio_out = 3;

/* The word 67 00 00 0m (ours, a test): a 1 kHz tone, at the AF gain (a
   fifth of full scale was too loud in headphones [HW]), on the web page
   too, in place of the speaker codec's sound in its first slot (m bit 0)
   and its second (bit 1); 0 the sound again. To hear the headphones'
   left and right channels apart: slot 0 the left ear (and the speaker),
   slot 1 the right ear [HW]. */
static int side_test;

/* The word 66 00 00 0m (ours): bit 0 headphones in the [SP] jack (the
   sub-CPU's EXTSPK, as the ARM reads it), bit 1 WFM in mono only. With
   headphones the speaker codec's slots are L and R; without, its left
   slot, the speaker's, is the sum (L+R)/2: the speaker plays only that
   slot, and L alone would lose what is only on the right. */
static int phones;
static struct nco test_tone = { 1.0f, 0.0f, 0.99144486f, 0.13052619f }; /* 1 kHz */

static int probe_word(void)
{
  static int n;

  n++;
  return (int)0xC0000000 | (n & 0x3F) << 24
#if PROBE_WFM
    | (((probe_slot >= 2 ? probe_b[probe_slot & 1]
         : probe_slot ? src_word() : buf_m[mic_at]) >> 16) & 0xFFFF) << 8;
#else
    | (((probe_slot ? src_word() : buf_m[mic_at]) >> 16) & 0xFFFF) << 8;
#endif
}

/* One command word from the ARM: its polls and version requests
   (status.c), the AF gain, the receiver's set-up and RF gain, the
   squelch, the scope's span, and our debugging words (7x, 6E). The
   others (NB, NR, notch, ... in docs/ic705/DSP.md) are not used yet. */
static void command(int w)
{
  int top = (w >> 24) & 0xFF;

  cmd_words++;
  if (status_command(w))
    return;
  if (((w >> 8) & 0xFFFFFF) == 0x508080)
    af_gain(w);
  else if (((w >> 8) & 0xFFFFFF) == 0x528080)
    bt_af(w);
  else if (top == 0x58)
    mic_gain(w);
  else if (top == 0x01)
    squelch_open = (w >> 11) & 1;   /* the ARM's squelch: closed, muted */
  else if (top == 0x30 || top == 0x31 || top == 0x18 || top == 0x19)
    scope_command(w);           /* the scope's span (18, 19: ours) */
  else if (top == 0x1A)
    rx_ours = w & 1;            /* ours: our FPGA's formats */
  else if (top == 0x7A) {       /* ours, debugging: an IOP address */
    iop_addr = (w >> 8) & 0xFFFF;
    iop_hi = w & 0xFF;
  } else if (top == 0x79)       /* and a write there: hi << 24 | value */
    REG(iop_addr) = iop_hi << 24 | (w & 0xFFFFFF);
  else if (top == 0x78)
    board_codec(w & 0xFFFF);    /* ours, debugging: a codec register */
  else if (top == 0x7B)
    tx_src = w & 3;             /* ours: the transmit audio's source */
  else if (top == 0x74)
    tx_force(w);                /* ours, a test (tx.h) */
  else if (top == 0x75)
    loopback = w & 1;           /* ours, a test: the transmitter into the receiver */
  else if (top == 0x76)
    bt_gain = (float)(w & 0xFFFF) * (1.0f / 256.0f);
  else if (top == 0x77)
    audio_out = w & 3;          /* ours: speaker, Bluetooth, both */
  else if (top == 0x72)
    fcal_command(w);            /* ours: the calibration's IQ (fcal.c) */
  else if (top == 0x73)
    link_rate_word = w;         /* ours: the rates of the modes on the ARM (armlink.h) */
  else if (top == 0x13) {       /* frequency step: brief soft anti-pop blanking */
    if (w != last_freq_word) {
      last_freq_word = w;
      tune_mute = 384;          /* ~8 ms at 48 kHz */
    }
  } else if (top == 0x63) {     /* ours: USB FT8/FT4 digital audio tap & TX (USB-D) */
    link_usb_ft = w & 1;
  } else if (top == 0x65) {     /* ours: MMDVM net TX mic stream (0 W RF) */
    int on = w & 1;
    if (on && !net_mic)
      link_tx_start();
    net_mic = on;
  } else if (top == 0x64) {     /* ours: FM CTCSS (bit 16: 0=TX, 1=RX; low 16: 0.1 Hz) */
    if (w & 0x10000)
      nfm_ctcss(w);
    else
      tx_ctcss(w);
  } else if (top == 0x7C) {     /* stream the microphone to the ARM */
    probe = w & 0xFFFF;
    probe_slot = (w >> 16) & (PROBE_WFM ? 3 : 1);
  } else if (top == 0x7E)
    tx_test(w);                 /* ours: the transmit test signal (tx.c) */
  else if (top == 0x7D)
    tx_tone(w);                 /* and its tone */
  else if (top == 0x7F)
    link_audio_word(w);         /* ours: the remote audio (armlink.h) */
  else if (top == 0x6A)
    tx_comp(w);                 /* ours: COMP (tx.c) */
  else if (top == 0x6F)
    tx_peak(w);
  else if (top == 0x67)
    side_test = w & 3;          /* ours, a test: the speaker codec's slots */
  else if (top == 0x66) {       /* ours: headphones in; WFM mono */
    phones = w & 1;
    wfm_mono = (w >> 1) & 1;
  }
  else if (top == 0x68)
    keyer_config(w);            /* ours: the CW keyer's settings (keyer.c) */
  else if (top == 0x69)
    keyer_paddle(w);            /* ours: the paddle (keyer.c) */                 /* ours: SSB's and AM's peak, the ALC (tx.c) */
  else if (top == 0x6E)
    rf_adc(w);                  /* ours, debugging: an ADC register (rf.h) */
  else if (top == 0x6D)
    rf_dac(w);                  /* ours, debugging: a DAC register (rf.h) */
  else if (top == 0x6C)
    rf_dac3(w);                 /* ours, debugging: three bytes to the DAC (rf.h) */
  else if (top == 0x6B)
    rf_read(w);                 /* ours, debugging: a register read back (rf.h) */
  else if (top == 0x00) {
    transmitting = (w >> 23) & 1;
    rf_txrx(w);
  }
  else
    receiver_word(w);
}

/* The link from the ARM (experiment, branch arm-dv-link; DSP.md, "Links
   between the ARM and the SHARC"): the ARM's SSIF0 sends on DCR_PLAY (its
   P2_11) to our DAI P09, which the SRU already routes to SPORT5B (stock's
   routing, board.c). SPORT5B's DMA writes buf_p, a ring as long as the
   input's (NBUF words) chained to itself (board.c).

   buf_p is read in step with the input: the word written when buf_a's
   word rd was, play_off further on (play_sync(), at the start; SPORT5B
   and SPORT4A run on the same frame clock), less PLAY_BACK words to be
   sure the DMA has written it. The loop can stall a few ms (a long
   frame; once the DSP's own vocoder's, some 3 ms) and then catches up
   with its input: the ARM's sound catches up with it, sample by sample.
   [HW: with an 8-word ring read up to the DMA's index, the newest sample
   played, every stall broke the sound: it shook.]

   SPORT5B must have its DMA. Read by the core instead, its receive buffer
   was full nearly all the time, and while it was the loop ran at 1/8 of
   the frame rate: 6.2k frames a second, some 240 resyncs a second, even
   when the core did not read SPORT5B at all [HW, 2026-12-12]. With the
   DMA: 48k frames a second, no resyncs.

   What the ARM sends (drivers/play_tx.c), in both slots:
     - sound: bits 31..16 a 16-bit sample, bits 15..8 1: the ARM's
       vocoders' output at 48 kHz (app/voc_cmd.c). With play_audio
       on (the default; status.c DB000064, off DB000065) the digital modes
       play it: their vocoders run on the ARM;
     - 0 where the ARM has nothing (silence);
     - or a test pattern: bits 31..24 0xA5, bits 21..8 a count that goes
       up by one a word, modulo 16384.
   play_take() keeps:
     play_dbg[0] the words read, [1] the frame's sound sample (16 bits; 0
     without), [2] the sound's words, [3] the word
   status.c answers DB00005k with play_dbg[k], DB000066 with where
   SPORT5B writes less where SPORT4A does (play_off and PLAY_BACK's
   start: it must stay). [HW: about 96k words a second; the pattern's
   count unbroken after the start (counted then).] */
#define IISP4A 0x0840           /* SPORT4A DMA index (offset from 0x80000) */
#define IISP5B 0x084C           /* SPORT5B DMA index */
#define PLAY_BACK 8             /* words (4 frames) behind SPORT5B's word */
volatile int play_dbg[4];
static int play_off;            /* buf_p's index less buf_a's (play_sync) */
/* The loop-back for the delay (status.c DB000060/61): the word from the
   ARM sent back in SSIF3's slot 0, in place of the modes' samples. The
   ARM ("scope play lag") compares it with where its DMA reads. [HW, with
   the 8-word ring: 4.78 ms round trip, steady: 4.67 ms of it is wr, 7/8
   of a ring ahead of the input; the links themselves about 0.1 ms.] */
int play_echo;
int play_audio = 1;             /* the ARM's sound in the digital modes */
/* the modes on the ARM (armlink.h): their words */
int link_rate_word = 0x73020602, link_play_word, link_out;
static int fcal_out;            /* fcal.c's word, when link_out has none */

/* where SPORT5B writes less where SPORT4A does, words */
int play_skew(void)
{
  int in = ((REG(IISP4A) | 0x80000) - (int)buf_a) & (NBUF - 1);
  int p = ((REG(IISP5B) | 0x80000) - (int)buf_p) & (NBUF - 1);

  return (p - in) & (NBUF - 1);
}

static void play_sync(void)
{
  play_off = (play_skew() - PLAY_BACK) & (NBUF - 1) & ~1;
}

/* the ARM's word for input frame rd */
static void play_take(int rd)
{
  int w = buf_p[(rd + play_off) & (NBUF - 1)];

  play_dbg[0]++;
  play_dbg[3] = w;
  link_play_word = w;           /* a transmitter's frequency (armlink.c) */
  if (((w >> 8) & 0xFF) == 1) {
    play_dbg[1] = w >> 16;
    play_dbg[2]++;
  } else {
    play_dbg[1] = 0;
  }
}

/* The audio a frame plays: the machine's (a), or in a digital mode with
   play_audio on, the ARM's vocoders' sample. */
static float play_out(float a, int mode)
{
  if (play_audio && mode >= RX_DSTAR)
    return (float)play_dbg[1] * (1.0f / 32768.0f);
  return a;
}

/* x in [-1, 1) to a 32-bit codec word */
static int to_word(float x)
{
  return (int)(x * 2147483648.0f);
}

/* where the audio goes, for status.c's DB000069: audio_out (bits 1..0:
   speaker, headset), the squelch open (bit 4), the speaker's gain x 1000
   (bits 23..8) */
int audio_state(void)
{
  return audio_out | squelch_open << 4 | ((int)(speaker_gain * 1000.0f) & 0xFFFF) << 8;
}

int main(void)
{
  int rd = 0;                   /* the next input frame, in buf_a and buf_b */
  int wr = NBUF / 8 * 7;        /* where its audio goes, in buf_o and buf_s:
                                   7/8 of a ring ahead of the input
                                   (board.h) */
  int w;

  board_start();
  arm_start();
  pick_machine();
  scope_start();
  rf_start();                   /* before board_running(): its SPI writes
                                   take a while, and the ARM asks for our
                                   version as soon as P7_7 is high. The
                                   FLAGs board_running() sets at once are
                                   the state rf_start() leaves. */
  board_running();              /* the ARM sees P7_7 high: we run */
  play_sync();

  for (;;) {
    struct rx_frame f;
    float a, side, d, l, r;
    int t, t0, t1, t2, t3;

    while (arm_word(frames, &w))
      command(w);
    if (setup_changed)
      pick_machine();           /* after all the words of a change */
    if (board_rx_ready(rd) < 2)
      continue;                 /* no whole frame yet */

    t0 = cycles();
    f.i = buf_a[rd];
    f.q = buf_a[rd + 1];
    f.fm = buf_b[rd];
    f.fm1 = buf_b[rd + 1];
#if PROBE_WFM
    probe_b[0] = f.fm;
    probe_b[1] = f.fm1;
#endif
    /* to the ARM (SSIF3): the band scope's words in slot 1; in slot 0 a
       digital mode's sample (armlink.h), a debugging word, or 0.
       Not the WFM signal there, as before: the ARM takes the scope's slot
       from the first word with bits 31..30 = 01, which loud audio has
       too [HW: no sweep was drawn]. SPORT3A is
       read 4 frames behind: its DMA started after SPORT4B's and is up to
       a frame behind it; read at rd, its slot 1 could still hold the
       word of a ring earlier [HW: the scope's marker got lost so]. */
    mic_at = (rd - 8) & (NBUF_M - 1);   /* as buf_sc */
    play_take(rd);
    t = link_out;               /* a mode on the ARM: its sample */
    if (!t)
      t = fcal_out;             /* or the calibration's IQ */
    link_out = fcal_out = 0;
    if (!t)
      t = rds_word();             /* or RDS's baseband (rds.c), in WFM */
    if (!t)
      t = link_audio_take();    /* or the remote audio, in a frame they left free */
    buf_t[wr] = play_echo ? play_dbg[3] : probe ? probe_word() : t;
    buf_t[wr + 1] = scope_frame(buf_sc[(rd - 8) & (NBUF - 1)],
                                buf_sc[(rd - 7) & (NBUF - 1)]);
    rd = (rd + 2) & (NBUF - 1);
    t = t1 = cycles();
    /* while a digital mode transmits, its transmitter has the time
       (tx.c): no receiving */
    if (loopback && !transmitting) {
      float li, lq;

      tx_frame(1, setup.mode,  /* the transmit audio's source, as on air */
               (float)src_word() * (src_gain() / 2147483648.0f), &li, &lq);
      f.i = to_word(clamp(li));
      f.q = to_word(clamp(lq));
    }
    a = (transmitting || net_mic) && (setup.mode >= RX_DSTAR || link_usb_ft) ? 0.0f : clamp(rx->frame(&f));
    if (link_usb_ft && setup.mode == RX_USB && !transmitting && !tune_mute)
      link_ssb_rx(a);
    d = setup.mode == RX_WFM && !transmitting ? wfm_side() : 0.0f;   /* stereo's L-R */
    l = a;
    a = play_out(a, setup.mode);
    if (a != l)
      d = 0.0f;                 /* a recording plays: mono */
    if (!transmitting)
      fcal_out = fcal_frame(&f);
    t2 = cycles();
    t = t2 - t;
    if (t > frame_max)
      frame_max = t;
    status_frame(rx->power());  /* the S-meter */
    {
      float target = (squelch_open && !tune_mute) ? 1.0f : 0.0f;

      if (tune_mute > 0)
        tune_mute--;
      if (sq_env < target) {
        sq_env += (1.0f / 240.0f);    /* ~5 ms smooth fade-in */
        if (sq_env > 1.0f)
          sq_env = 1.0f;
      } else if (sq_env > target) {
        sq_env -= (1.0f / 160.0f);    /* ~3.3 ms smooth fade-out */
        if (sq_env < 0.0f)
          sq_env = 0.0f;
      }
      a *= sq_env;
      d *= sq_env;
    }
    l = clamp(a + d);           /* stereo's left and right; both a in mono */
    r = clamp(a - d);
    if (side_test) {            /* the test tone (the 67 word) in their place */
      nco_step(&test_tone);
      if (side_test & 1)
        l = 0.1f * test_tone.c;
      if (side_test & 2)
        r = 0.1f * test_tone.c;
    }
    link_audio(l, r, (setup.mode == RX_WFM && wfm_stereo()) || side_test);  /* the web page's (armlink.h) */
    keyer_frame(transmitting);  /* the CW key (keyer.c): tx.c's envelope, the side tone */
    side = keyer_side();

    /* the USB codec: both slots the same, mono (its right one is the
       PC's, its left the headset's; neither can be stereo, board.c) */
    /* the headset at its own AF gain (bt_af), or the AF gain with the
       speaker on too: at the USB codec's fixed level it was too quiet
       [HW, the user] */
    /* the side tone into both, not the PC's */
    buf_o[wr] = to_word(audio_out & 2 ? clamp(a * (audio_out & 1 ? speaker_gain : bt_af_gain) + side)
                        : 0.0f);
    buf_o[wr + 1] = to_word(a);
    /* the speaker codec: L and R with headphones; the sum on the left,
       the speaker's, without (the 66 word) */
    if (!phones)
      l = 0.5f * (l + r);
    buf_s[wr] = to_word(audio_out & 1 ? clamp(l * speaker_gain + side) : 0.0f);
    buf_s[wr + 1] = to_word(audio_out & 1 ? clamp(r * speaker_gain + side) : 0.0f);
    t3 = cycles();
    {
      float xi, xq;

      if (net_mic && !transmitting) {
        link_tx(clamp((float)src_word() * (src_gain() * 10.0f / 2147483648.0f)));
        xi = xq = 0.0f;           /* MMDVM network TX: ZERO RF output, PA never keyed */
      } else if (loopback && !transmitting)
        xi = xq = 0.0f;           /* made above, for the receiver */
      else
        tx_frame(transmitting, setup.mode,
                 (float)src_word() * (src_gain() / 2147483648.0f), &xi, &xq);
      buf_x[wr & (NBUF_X - 1)] = to_word(clamp(xi));
      buf_x[(wr + 1) & (NBUF_X - 1)] = to_word(clamp(xq));
    }
    wr = (wr + 2) & (NBUF - 1);
    frames++;
    t = cycles();
    if (t - t0 > prof_max[0]) prof_max[0] = t - t0;
    if (t1 - t0 > prof_max[1]) prof_max[1] = t1 - t0;
    if (t2 - t1 > prof_max[2]) prof_max[2] = t2 - t1;
    if (t3 - t2 > prof_max[3]) prof_max[3] = t3 - t2;
    if (t - t3 > prof_max[4]) prof_max[4] = t - t3;
    prof_avg += ((t - t0) - prof_avg) >> 6;
    t = board_rx_ready(rd);
    if (t > backlog_max)
      backlog_max = t;
    /* Fallen most of a ring behind (a stall: a codec write's pause, a
       long frame): on from the newest input, the output as far ahead as
       before. Left alone the lag stays for good, and wr, 7/8 of a ring
       ahead of rd, lands where the output DMAs read: a burst of garbage
       once a ring, a 187.5 Hz buzz on every signal [HW, 2026-12-11]. */
    if (t > NBUF * 3 / 4) {
      t &= ~1;
      rd = (rd + t) & (NBUF - 1);
      wr = (wr + t) & (NBUF - 1);
      resyncs++;
    }
  }
}
