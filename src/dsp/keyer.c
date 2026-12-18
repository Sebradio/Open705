/* The CW keyer (ours).

   The ARM samples the KEY jack every 2 ms (drivers/radio.c key_poll) and
   sends the paddle in the 69 word when it changes; the timing is done
   here, to the sample (48 kHz). What it makes:
   - the key's envelope, 0..1: raised-cosine edges over the rise time.
     CW's carrier follows it while transmitting (tx.c);
   - the side tone, at the CW pitch, the envelope times the side tone
     level: main.c adds it to the speaker's (and the headset's) sound,
     transmitting or not. With BK-IN off the paddle makes the side tone
     alone: practice, or a test of the keyer, with nothing on the air;
   - with BK-IN on, keyer_hold() for the ARM (status.c, subtype 2): the
     ARM starts the transmitter when the paddle is pressed and stops it
     when that goes to 0.

   Key types (68 01 000t):
   - 0 ELEC-KEY, an iambic keyer: dot paddle dots, dash paddle dashes,
     both together alternate. Iambic B (68 02 0001) remembers the other
     paddle pressed during an element (and the space after it) and sends
     it next: squeezed and let go, one more element. Iambic A sends what
     the paddles hold when the space ends, nothing more.
   - 1 BUG-KEY: the dot paddle dots by itself, the dash paddle keys by
     hand for as long as it is held.
   - 2 STRAIGHT: the tip (the dot input) keys for as long as it is down.
     A straight key's mono plug shorts the ring, so the dash input is
     not looked at.

   Timing, from KEY SPEED: a dot is 1.2 s / WPM (PARIS: 50 dots a word);
   the space between elements a dot; a dash ratio x a dot (68 03, x 10:
   30 is stock's 1:1:3.0).

   BK-IN (semi break-in, 68 07 0001): the transmitter takes about 60 ms
   to come up after the ARM is asked (radio.c tx_on: relays, the PA's
   bias last). Until the transmit bit is on and SETTLE_N more samples
   have gone by, the keyer only remembers what the paddles do, and starts
   then: the first element is late, never cut short. The transmitter is
   held until the keyer has been idle for the BK-IN delay (68 08, dots x
   10, as stock's BK-IN DELAY 2.0..13.0). */

#include "keyer.h"
#include "filt.h"
#include "fmath.h"

#define PI 3.14159265f
#define DOT_SAMPLES 57600       /* 48 kHz x 1.2 s: a dot at 1 WPM */
#define SETTLE_N 576            /* 12 ms after the transmit bit: the PA's bias */
#define SIDE_MAX 0.4f           /* the side tone at 100 % */

enum { IDLE, ELEMENT, SPACE };
enum { NONE, DOT, DASH };

static int on;                  /* 68 09: CW, the keyer in use */
static int type;                /* 68 01: 0 iambic, 1 bug, 2 straight */
static int mode_b = 1;          /* 68 02: 1 iambic B */
static int wpm = 20;            /* 68 00 */
static int ratio10 = 30;        /* 68 03: the dash, dots x 10 */
static int ramp_n = 192;        /* 68 04: the rise time, samples (4 ms) */
static float side_amp = 0.2f;   /* 68 05: the side tone's level */
static int bkin;                /* 68 07 */
static int delay10 = 75;        /* 68 08: BK-IN's delay, dots x 10 */
static struct nco tone = { 1.0f, 0.0f, 0.99691733f, 0.07845910f };  /* 600 Hz */

static int dot_in, dash_in;     /* the paddle (69) */
static int dot_mem, dash_mem;   /* pressed meanwhile, still to send */
static int state = IDLE, last = NONE, left;     /* left: samples of the element or space */
static int key;                 /* the key down now */
static int ramp;                /* 0..ramp_n */
static float env, side;
static int was_tx, settle;
static int idle_n;              /* samples since the key last went up */

static int dot_n(void)
{
  return DOT_SAMPLES / wpm;
}

void keyer_config(int w)
{
  int k = (w >> 16) & 0xF, v = w & 0xFFFF;

  switch (k) {
  case 0:
    wpm = v < 6 ? 6 : v > 60 ? 60 : v;
    break;
  case 1:
    type = v > 2 ? 0 : v;
    break;
  case 2:
    mode_b = v & 1;
    break;
  case 3:
    ratio10 = v < 28 ? 28 : v > 45 ? 45 : v;
    break;
  case 4:
    ramp_n = 48 * (v < 1 ? 1 : v > 10 ? 10 : v);
    if (ramp > ramp_n)
      ramp = ramp_n;
    break;
  case 5:
    side_amp = SIDE_MAX * (float)(v > 100 ? 100 : v) * 0.01f;
    break;
  case 6:
    nco_set(&tone, (float)(v < 200 ? 200 : v > 1200 ? 1200 : v));
    break;
  case 7:
    bkin = v & 1;
    break;
  case 8:
    delay10 = v < 20 ? 20 : v > 130 ? 130 : v;
    break;
  case 9:
    on = v & 1;
    break;
  }
}

void keyer_paddle(int w)
{
  dot_in = w & 1;
  dash_in = (w >> 1) & 1;
}

int keyer_on(void)
{
  return on;
}

float keyer_env(void)
{
  return env;
}

float keyer_side(void)
{
  return side;
}

/* an element starts: @e DOT or DASH */
static void element(int e)
{
  last = e;
  state = ELEMENT;
  key = 1;
  left = e == DOT ? dot_n() : dot_n() * ratio10 / 10;
  if (e == DOT)
    dot_mem = 0;
  else
    dash_mem = 0;
}

/* the paddle keyer, one sample: @dashes 0 for the bug (dots only) */
static void paddles(int dashes)
{
  int d, h;

  /* Iambic B: the other paddle pressed during an element, or either
     during the space, is remembered */
  if (mode_b && state != IDLE) {
    if (dot_in && (state == SPACE || last == DASH))
      dot_mem = 1;
    if (dash_in && dashes && (state == SPACE || last == DOT))
      dash_mem = 1;
  }
  if (state == ELEMENT && --left <= 0) {
    key = 0;
    state = SPACE;
    left = dot_n();
  } else if (state == SPACE && --left <= 0) {
    state = IDLE;
  }
  if (state != IDLE)
    return;
  d = dot_in || dot_mem;
  h = dashes && (dash_in || dash_mem);
  if (d && h)
    element(last == DOT ? DASH : DOT);  /* squeezed: the other one */
  else if (d)
    element(DOT);
  else if (h)
    element(DASH);
  else
    last = NONE;                /* from rest, squeezed: a dot first */
}

float keyer_frame(int transmitting)
{
  int waiting;

  if (transmitting && !was_tx) {
    settle = SETTLE_N;
    idle_n = 0;
  }
  was_tx = transmitting;
  if (transmitting && settle > 0)
    settle--;
  waiting = on && bkin && (!transmitting || settle > 0);

  if (!on) {
    key = 0;
    state = IDLE;
    dot_mem = dash_mem = 0;
  } else if (waiting) {         /* the transmitter coming up: remember */
    key = 0;
    if (dot_in)
      dot_mem = 1;
    if (dash_in && type == 0)
      dash_mem = 1;
  } else if (type == 2) {       /* straight: the tip */
    key = dot_in || dot_mem;
    dot_mem = dash_mem = 0;
  } else if (type == 1 && dash_in) {  /* bug: the dash paddle by hand */
    key = 1;
    state = IDLE;
    dot_mem = dash_mem = 0;
  } else {
    if (type == 1 && key && state == IDLE)
      key = 0;                  /* the bug's hand-keyed dash let go */
    paddles(type == 0);
  }

  if (key ? ramp < ramp_n : ramp > 0) {
    ramp += key ? 1 : -1;
    env = 0.5f - 0.5f * cos_(PI * (float)ramp / (float)ramp_n);
  }
  if (key || state != IDLE || ramp > 0)
    idle_n = 0;
  else if (idle_n < 0x40000000)
    idle_n++;

  if (env > 0.0f) {
    nco_step(&tone);
    side = side_amp * env * tone.c;
  } else {
    side = 0.0f;
  }
  return env;
}

int keyer_hold(void)
{
  if (!on || !bkin || !was_tx)
    return -1;
  return settle > 0 || key || state != IDLE || ramp > 0 || dot_in || dash_in ||
         dot_mem || dash_mem || idle_n < dot_n() * delay10 / 10;
}
