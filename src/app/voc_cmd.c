/* The vocoders on the ARM (src/vocoder): their task, and the console's
 * "voc" command.
 *
 * The task "voc" runs them: it has the VFP (portTASK_USES_FLOATING_POINT)
 * and a stack for the encoder (about 8 KB deep on the PC). Its work comes
 * in a queue:
 *   - the voice frames the DSP's digital voice machines pass on (callinfo
 *     CI_FRAME, drivers/call_rx.c): AMBE+2, D-STAR's AMBE, IMBE (P25) and
 *     Codec 2 (M17). The DSP decodes none of them any more: they are
 *     decoded here, timed and counted, and kept (the first RX_KEEP since
 *     "voc rx clear") for the PC to decode the same and compare. With
 *     "voc play on" (the default) the sound goes to the DSP (6 times up
 *     to 48 kHz, drivers/play_tx.c, DCR_PLAY), which plays it (its
 *     play_audio, DB000064, also on from its start);
 *   - the console's self-tests.
 *
 * "voc bench [N]": N frames (20 ms each; 250 by default) of a made-up
 * voice through the AMBE+2 encoder and decoder (vocoder/voc_bench.c).
 * The CRCs must be those of tests/voc_bench_pc.c on the PC for the same N
 * (N = 250: bits 344a0053, sound 0d2c807f): the ARM then computes what
 * was measured there. The times are a frame's, in microseconds; the task
 * shares the CPU with the others of its priority (the dsp task's), so the
 * longest can include theirs.
 *
 * "voc rx [clear]": the frames received: how many of each codec and kind,
 * the decoder's time, the CRC of all the sound since the last clear (the
 * decoder starts again there and when the codec changes).
 * "voc frames [FIRST [N]]": the frames kept, a line each (the codec's
 * digit first, then its bytes).
 * "voc test": IMBE and Codec 2 decode the three frames of the DSP's old
 * self-tests (dsp/dv imbe_play.c, c2_play.c); the sums of pcm[i] (i + 1)
 * must be what those gave on the SHARC and the PC: 000b60b9, 0050302f.
 * "voc play on|off": the sound to the DSP or not (on from the start).
 *
 * The modes on the ARM (src/modes, modes.h): the SHARC sends
 * their samples in the scope's link (drivers/scope_rx.c), the dsp task
 * hands them over (link_sample(), two rings); this task runs the mode's
 * receiver on the discriminator's, its transmitter on the transmit
 * audio's, and sends the transmitter's frequency to the SHARC
 * (play_tx_put()). The transmitter starts with the first audio sample
 * after a gap (TX_GAP_MS): the SHARC sends them only while it transmits.
 * It holds the transmitter on (radio.h radio_tx_hold) for the end: when
 * radio.c asks for it (radio_tx_end), the mode's tx_stop(); once the mode
 * has sent its terminator, the time play_tx.c's ring takes to send it on
 * and TX_DRAIN_MS more (the SHARC's own ring, txmod's filter), then the
 * hold is let go and radio.c switches the transmitter off.
 * "voc link [clear]": the samples, the mode's counters and its times. */
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "board.h"
#include "lib.h"
#include "remote.h"
#include "watchdog.h"
#include "call_rx.h"
#include "ambe.h"
#include "imbe.h"
#include "c2dec.h"
#include "c2enc.h"
#include "voc_bench.h"
#include "voc_up6.h"
#include "play_tx.h"
#include "dsp.h"
#include "voc_cmd.h"
#include "scope_rx.h"
#include "radio.h"
#include "modes.h"
#include "m17.h"
#include "dmr.h"
#include "dmr_l2.h"
#include "p25.h"
#include "ysf.h"
#include "ysf_core.h"
#include "nxdn.h"
#include "dstar.h"
#include "tetra.h"
#include "pocsag.h"
#include "aprs.h"
#include "acars.h"
#include "vdl2.h"
#include "ft8.h"

#define VOC_STACK   8192                /* words: 32 KB */
#define BENCH_MAX   3000                /* frames: 60 s of voice */
#define QUEUE_LEN   32                  /* jobs waiting: 0.6 s of frames */
#define RX_KEEP     1500                /* frames kept: 30 s */

enum { JOB_FRAME, JOB_BENCH, JOB_CLEAR, JOB_TEST, JOB_APRS_TEST, JOB_ACARS_TEST, JOB_VDL2_TEST,
       JOB_DMR_BURST, JOB_YSF_FRAME, JOB_P25_U88, JOB_NXDN_FRAME };

#define FRAME_MAX   18                  /* bytes: IMBE's */
#define JOB_MAX     120                 /* largest queued payload: YSF air frame */
#define PCM_N       160                 /* samples a frame, AMBE/IMBE/Codec2 */
#define DV_PCM_MAX  240                 /* largest direct PCM frame (TETRA ACELP: 30 ms @ 8 kHz) */

struct job {
    uint8_t what, codec, n;
    uint8_t bits[JOB_MAX];
};

static TaskHandle_t voc_handle;         /* the task */
static QueueHandle_t voc_queue;
static TaskHandle_t voc_waiter;         /* who waits for the bench's end */
static int bench_frames;
static struct voc_bench_result bench;
static int32_t test_sum[2];             /* "voc test": IMBE, Codec 2 */
static volatile int aprs_test_res;
static volatile int acars_test_res;
static volatile int vdl2_test_res;

/* the frames received */
static struct {
    uint32_t frames[5];                 /* by codec (1 .. 4; 0 other) */
    uint32_t kinds[6];                  /* V R E T M, other */
    uint32_t dropped;                   /* the queue was full */
    uint32_t crc;                       /* of the sound since the clear */
    uint32_t dec_total, dec_max;        /* ticks */
    int codec;                          /* the decoder's now, 0 none */
    int kept;
} rx;
static uint8_t keep[RX_KEEP][1 + FRAME_MAX];   /* codec, its bytes */
static ambe_decoder dec;
static imbe_decoder idec;
static c2dec_t c2;
static struct voc_up6 up;
static volatile int play = 1;           /* "voc play on" */
static volatile int rf_mute;            /* 1 while Wi-Fi DV GW owns audio */
static volatile int voc_vu_lvl;         /* 0..18 smoothed RX audio VU level */
static volatile uint32_t voc_vu_ms;
static volatile int voc_tx_vu_lvl;      /* 0..18 smoothed TX mic VU level */
static volatile uint32_t voc_tx_vu_ms;
/* MMDVM network TX state (encoded inside voc_task, zero RF output) */
static volatile int net_tx_req;         /* 0 off, 1 active */
static volatile int net_tx_proto;       /* dvgw_proto */
static volatile int net_tx_dstar;       /* 1: D-STAR AMBE 3600x2400, 0: AMBE+2/C2/IMBE */
static void (*net_tx_cb)(int proto, const uint8_t *b, int n, int eot);
static int net_tx_running;
static int net_tx_run_proto;
static int net_tx_run_dstar;
static int16_t net_tx_pcm[160];
static int net_tx_pos;
static ambe_encoder net_aenc;
static imbe_encoder net_ienc;
static struct c2enc net_c2enc;
static ysf_rx gw_ysf;
static int gw_ysf_ready;
/* the vocoders' full scale to the DSP's audio, as the SHARC's vocoders
 * had it (DV_GAIN 0.7): 179 / 256 */
#define PLAY_GAIN 179

/* ---- the modes on the ARM: the samples, from the dsp task ---- */
#define LINK_RING 8192                  /* samples: 340 ms at 24 kHz */
#define TX_GAP_MS 100                   /* audio after a longer gap: a new transmission */
#define TX_DRAIN_MS 15                  /* after play_tx's ring: the SHARC's 5 ms, the filter's */
struct link_ring {
    int16_t x[LINK_RING];
    volatile uint32_t wr, rd;
};
static struct link_ring ring_rx, ring_mic;
static struct {
    uint32_t rx, mic, lost;             /* samples in; lost: a ring was full */
    uint32_t rx_busy, rx_max, tx_busy, tx_max;  /* ticks: a batch's time, the total and the most */
    uint32_t tx_out;                    /* frequency samples sent */
    const char *mode;
} link;
static const struct dv_mode *link_mode; /* the mode now on, 0 none */
static uint32_t mic_last;               /* ticks at the last audio sample */
static int transmitting;
static int tx_stopping;                 /* tx_stop() called */
static int tx_sent;                     /* the mode has sent all: 1 in this batch, 2 the hold let go at tx_off_at */
static uint32_t tx_off_at;

/* scope_rx.c's hook (the dsp task) */
static int16_t iq_hold_i;
static int     iq_hold_ok;

static void link_sample(int tag, int16_t s)
{
    if (tag == SCOPE_TAG_IQ_I) {
        iq_hold_i = s;
        iq_hold_ok = 1;
        return;
    }
    if (tag == SCOPE_TAG_IQ_Q) {
        if (!iq_hold_ok)
            return;
        iq_hold_ok = 0;
        if (LINK_RING - (ring_rx.wr - ring_rx.rd) < 2) {
            link.lost += 2;
            return;
        }
        ring_rx.x[ring_rx.wr & (LINK_RING - 1)] = iq_hold_i;
        ring_rx.x[(ring_rx.wr + 1u) & (LINK_RING - 1)] = s;
        __asm__ volatile("" ::: "memory");
        ring_rx.wr += 2;
        link.rx += 2;
        return;
    }

    struct link_ring *r = tag == SCOPE_TAG_RX ? &ring_rx : &ring_mic;

    if (r->wr - r->rd >= LINK_RING) {
        link.lost++;
        return;
    }
    r->x[r->wr & (LINK_RING - 1)] = s;
    __asm__ volatile("" ::: "memory");  /* the sample before the index */
    r->wr++;
    if (tag == SCOPE_TAG_RX)
        link.rx++;
    else
        link.mic++;
}

/* the mode for the radio's */
static const struct dv_mode *mode_of(int m)
{
    switch (m) {
    case RADIO_M17: return &dv_m17;
    case RADIO_DMR: return &dv_dmr;
    case RADIO_P25: return &dv_p25;
    case RADIO_YSF: return &dv_ysf;
    case RADIO_NXDN48: return &dv_nxdn48;
    case RADIO_NXDN96: return &dv_nxdn96;
    case RADIO_DV: return &dv_dstar;
    case RADIO_TETRA: return &dv_tetra;
    case RADIO_POCSAG: return &dv_pocsag;
    case RADIO_APRS: return &dv_aprs;
    case RADIO_ACARS: return &dv_acars;
    case RADIO_VDL2: return &dv_vdl2;
    case RADIO_USB: return ft8_is_active() ? &dv_ft8 : 0;
    default: return 0;
    }
}

/* this task: the samples come in */
static void link_run(void)
{
    const struct dv_mode *m = mode_of(radio.mode);
    int16_t x[256];
    uint32_t t0;
    int n;

    if (m != link_mode) {               /* another mode: strictly isolate state & monitors */
        if (link_mode == &dv_aprs)
            aprs_audio_mon = 0;
        if (link_mode == &dv_acars)
            acars_audio_mon = 0;
        link_mode = m;
        transmitting = 0;
        radio_tx_hold = 0;
        iq_hold_ok = 0;
        ring_rx.rd = ring_rx.wr;
        ring_mic.rd = ring_mic.wr;
        call_rx_clear();
        if (m) {
            m->rx_start();
            link.mode = m->name;
        }
    }
    if (net_tx_req && !net_tx_running) {
        net_tx_running = 1;
        net_tx_run_proto = net_tx_proto;
        net_tx_run_dstar = net_tx_dstar;
        net_tx_pos = 0;
        ring_mic.rd = ring_mic.wr;
        if (net_tx_run_proto == 0) {            /* M17 Codec 2 */
            c2enc_init(&net_c2enc);
        } else if (net_tx_run_proto == 5) {     /* P25 IMBE */
            imbe_enc_init(&net_ienc);
        } else if (net_tx_run_dstar) {          /* D-STAR AMBE */
            ambe_enc_init_dstar(&net_aenc);
        } else {                                /* DMR / YSF / NXDN AMBE+2 */
            ambe_enc_init(&net_aenc);
        }
    }
    if (net_tx_running) {
        ring_rx.rd = ring_rx.wr;
        while (ring_mic.wr != ring_mic.rd) {
            int16_t s = ring_mic.x[ring_mic.rd & (LINK_RING - 1)];
            __asm__ volatile("" ::: "memory");
            ring_mic.rd++;
            net_tx_pcm[net_tx_pos++] = s;
            if (net_tx_pos >= 160) {
                int peak = 0;
                for (int i = 0; i < 160; i++) {
                    int v = net_tx_pcm[i] < 0 ? -net_tx_pcm[i] : net_tx_pcm[i];
                    if (v > peak)
                        peak = v;
                }
                int lvl = (peak * 18) / 14000;
                if (lvl > 18)
                    lvl = 18;
                voc_tx_vu_lvl = (voc_tx_vu_lvl + lvl * 2) / 3;
                voc_tx_vu_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;

                uint8_t out[18];
                if (net_tx_run_proto == 0) {
                    float f0[80], f1[80];
                    for (int i = 0; i < 80; i++) {
                        f0[i] = (float)net_tx_pcm[i];
                        f1[i] = (float)net_tx_pcm[80 + i];
                    }
                    c2enc_sub(&net_c2enc, f0, 0);
                    c2enc_sub(&net_c2enc, f1, 1);
                    c2enc_frame(&net_c2enc, out);
                    if (net_tx_cb)
                        net_tx_cb(net_tx_run_proto, out, 8, 0);
                } else if (net_tx_run_proto == 5) {
                    if (imbe_enc_frame18(&net_ienc, net_tx_pcm, out) && net_tx_cb)
                        net_tx_cb(net_tx_run_proto, out, 18, 0);
                } else {
                    if (ambe_enc_frame(&net_aenc, net_tx_pcm, out) && net_tx_cb)
                        net_tx_cb(net_tx_run_proto, out, 9, 0);
                }
                net_tx_pos = 0;
            }
        }
        if (!net_tx_req) {
            if (net_tx_cb)
                net_tx_cb(net_tx_run_proto, 0, 0, 1);
            net_tx_running = 0;
            voc_tx_vu_lvl = 0;
        }
        return;
    }

    if (!m || rf_mute) {
        ring_rx.rd = ring_rx.wr;
        ring_mic.rd = ring_mic.wr;
        return;
    }
    while ((n = (int)(ring_rx.wr - ring_rx.rd)) > 0) {
        if (n > 256)
            n = 256;
        if (m == &dv_vdl2) {
            n &= ~1;
            if (n <= 0)
                break;
        }
        for (int i = 0; i < n; i++)
            x[i] = ring_rx.x[(ring_rx.rd + (uint32_t)i) & (LINK_RING - 1)];
        __asm__ volatile("" ::: "memory");
        ring_rx.rd += (uint32_t)n;
        t0 = ticks();
        m->rx_samples(x, n);
        t0 = ticks() - t0;
        link.rx_busy += t0;
        if (t0 > link.rx_max)
            link.rx_max = t0;
    }
    if (radio_tx_finished) {
        ring_mic.rd = ring_mic.wr;
    } else if (ring_mic.wr != ring_mic.rd) {
        static int16_t out[256 * LINK_TX_PER];

        if (!transmitting || ticks() - mic_last > TX_GAP_MS * TICKS_PER_MS) {
            transmitting = 1;
            tx_stopping = tx_sent = 0;
            radio_tx_hold = 1;          /* the transmitter on until the terminator is out */
            m->tx_start();
            play_audio_start();
        }
        if (radio_tx_end && !tx_stopping) {     /* the end asked: the mode's terminator */
            tx_stopping = 1;
            m->tx_stop();
        }
        while ((n = (int)(ring_mic.wr - ring_mic.rd)) > 0) {
            if (n > 256)
                n = 256;
            t0 = ticks();
            for (int i = 0; i < n; i++)
                if (!m->tx_sample(ring_mic.x[(ring_mic.rd + (uint32_t)i) & (LINK_RING - 1)],
                                  out + i * LINK_TX_PER) && !tx_sent)
                    tx_sent = 1;
            ring_mic.rd += (uint32_t)n;
            t0 = ticks() - t0;
            link.tx_busy += t0;
            if (t0 > link.tx_max)
                link.tx_max = t0;
            play_tx_put(out, n * LINK_TX_PER, LINK_STEP);
            link.tx_out += (uint32_t)(n * LINK_TX_PER);
            if (tx_sent == 1) {         /* the terminator put: on the air once the rings pass it */
                tx_sent = 2;
                tx_off_at = ticks() + (uint32_t)(play_ahead_ms() + TX_DRAIN_MS) * TICKS_PER_MS;
            }
        }
        mic_last = ticks();
        if (tx_sent == 2 && (int32_t)(ticks() - tx_off_at) >= 0) {
            radio_tx_hold = 0;
            radio_tx_finished = 1;
            transmitting = 0;
            tx_sent = 0;
            ring_mic.rd = ring_mic.wr;
            m->rx_start();              /* ready immediately for repeater CACH RX */
        }
    } else if (transmitting && ticks() - mic_last > TX_GAP_MS * TICKS_PER_MS) {
        transmitting = 0;
        radio_tx_hold = 0;
        m->rx_start();                  /* receiving again */
    }
}

static uint32_t voc_ticks(void)
{
    return ticks();
}

/* a codec's frame, bytes */
static int frame_bytes(int codec)
{
    return codec == 3 ? 18 : codec == 4 ? 9 : 9;
}

static void rx_frame_bp(const struct job *j, uint8_t bp_key)
{
    static const char kinds[] = "VRETM";
    int16_t pcm[PCM_N];
    uint32_t t0, t;
    int k;

    if (j->n < frame_bytes(j->codec))
        return;
    if (j->codec != rx.codec) {         /* another codec: from the start */
        ambe_dec_init(&dec);
        imbe_dec_init(&idec);
        c2dec_init(&c2);
        rx.codec = j->codec;
    }
    t0 = ticks();
    switch (j->codec) {
    case 1:
        k = ambe_dec_frame_bp(&dec, j->bits, bp_key, pcm);
        break;
    case 2:
        k = ambe_dec_frame_dstar(&dec, j->bits, pcm);
        break;
    case 3:
        k = imbe_dec_frame(&idec, j->bits, pcm);
        break;
    case 4:                             /* 8 bytes, then 1: play it */
        if (j->bits[C2DEC_BYTES]) {
            c2dec_decode(&c2, j->bits, pcm);
            k = 'V';
        } else {
            memset(pcm, 0, sizeof pcm);
            k = 'M';
        }
        break;
    default:
        return;
    }
    t = ticks() - t0;
    rx.dec_total += t;
    if (t > rx.dec_max)
        rx.dec_max = t;
    rx.frames[j->codec <= 4 ? j->codec : 0]++;
    {
        int i = 0;

        while (kinds[i] && kinds[i] != k)
            i++;
        rx.kinds[i]++;                  /* 5: none of them */
    }
    rx.crc = crc32_more(rx.crc, pcm, sizeof pcm);
    {
        int peak = 0;

        for (int i = 0; i < PCM_N; i++) {
            int v = pcm[i] < 0 ? -pcm[i] : pcm[i];
            if (v > peak)
                peak = v;
        }
        int lvl = (peak * 18) / 14000;
        if (lvl > 18)
            lvl = 18;
        voc_vu_lvl = (voc_vu_lvl + lvl * 2) / 3;
        voc_vu_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
    }
    if (play) {
        static int16_t s48[PCM_N * UP6];

        for (int i = 0; i < PCM_N; i++)
            pcm[i] = (int16_t)(pcm[i] * PLAY_GAIN >> 8);
        play_audio_start();             /* once */
        voc_up6(&up, pcm, PCM_N, s48);
        play_audio_put(s48, PCM_N * UP6);
    }
    if (rx.kept < RX_KEEP) {
        keep[rx.kept][0] = j->codec;
        memcpy(&keep[rx.kept][1], j->bits, (size_t)frame_bytes(j->codec));
        rx.kept++;
    }
}

static void rx_frame(const struct job *j)
{
    rx_frame_bp(j, 0);
}

/* "voc test": the DSP's old self-tests' frames (dsp/dv imbe_play.c,
 * c2_play.c), from fresh decoders; the sums of pcm[i] (i + 1) */
static void voc_test(void)
{
    static const uint8_t im[3][18] = {
        {0x4B, 0xC7, 0x1B, 0xA8, 0x4C, 0x56, 0xD0, 0xDB, 0x0B, 0x5A, 0x99, 0x17, 0xD0, 0x91, 0x55, 0x8D, 0xCF, 0xA6},
        {0x4B, 0xC7, 0x1B, 0xA8, 0x7D, 0x83, 0x64, 0xCA, 0xD1, 0x85, 0x12, 0xC7, 0xD0, 0x85, 0xCB, 0xA2, 0x37, 0x46},
        {0x4B, 0xC7, 0x1B, 0xA8, 0x4C, 0x57, 0xDF, 0xC8, 0x0B, 0xDA, 0xA4, 0xB7, 0xD0, 0x92, 0x50, 0x9D, 0xC8, 0xB6},
    };
    static const uint8_t c2f[3][C2DEC_BYTES] = {
        {0xD4, 0x45, 0xEE, 0x7B, 0x5A, 0xE4, 0xE3, 0x3B},
        {0xD5, 0xCD, 0xEE, 0x63, 0x5A, 0xAC, 0xA3, 0x09},
        {0xD7, 0xC5, 0xCD, 0x7B, 0xD8, 0xEF, 0xA5, 0x5E},
    };
    static imbe_decoder d1;
    static c2dec_t d2;
    int16_t pcm[PCM_N];

    imbe_dec_init(&d1);
    c2dec_init(&d2);
    test_sum[0] = test_sum[1] = 0;
    for (int f = 0; f < 3; f++) {
        imbe_dec_frame(&d1, im[f], pcm);
        for (int i = 0; i < PCM_N; i++)
            test_sum[0] += pcm[i] * (i + 1);
        c2dec_decode(&d2, c2f[f], pcm);
        for (int i = 0; i < PCM_N; i++)
            test_sum[1] += pcm[i] * (i + 1);
    }
}

static void voc_task(void *arg)
{
    struct job j;

    portTASK_USES_FLOATING_POINT();
    voc_up6_init(&up);
    for (;;) {
        /* the frames and jobs, and every 5 ms the modes' samples */
        int got = xQueueReceive(voc_queue, &j, pdMS_TO_TICKS(5)) == pdTRUE;

        link_run();
        if (!got)
            continue;
        switch (j.what) {
        case JOB_FRAME:
            rx_frame(&j);
            break;
        case JOB_DMR_BURST: {
            uint8_t vf[3][DMR_AMBE_BYTES];
            struct job fj;

            dmr_voice_frames(j.bits, vf);
            fj.what = JOB_FRAME;
            fj.codec = 1;
            fj.n = DMR_AMBE_BYTES;
            for (int k = 0; k < 3; k++) {
                memcpy(fj.bits, vf[k], DMR_AMBE_BYTES);
                rx_frame(&fj);
            }
            break;
        }
        case JOB_YSF_FRAME: {
            struct job fj;

            if (!gw_ysf_ready || j.codec) {
                ysf_rx_init(&gw_ysf);
                gw_ysf_ready = 1;
            }
            fj.what = JOB_FRAME;
            fj.codec = 1;
            fj.n = 9;
            for (int bi = 0; bi < 120; bi++) {
                uint8_t byte = j.bits[bi];

                for (int sh = 6; sh >= 0; sh -= 2) {
                    ysf_rx_event_t ev = ysf_rx_dibit(&gw_ysf, (byte >> sh) & 3);

                    if (ev == YSF_RX_VOICE) {
                        memcpy(fj.bits, gw_ysf.voice[gw_ysf.voice_j], 9);
                        rx_frame(&fj);
                    } else if (ev == YSF_RX_FRAME && gw_ysf.vd && gw_ysf.voices >= 5) {
                        memcpy(fj.bits, gw_ysf.voice[4], 9);
                        rx_frame(&fj);
                    }
                }
            }
            break;
        }
        case JOB_P25_U88: {
            uint8_t u88[88];
            struct job fj;

            for (int i = 0; i < 88; i++)
                u88[i] = (j.bits[i >> 3] >> (7 - (i & 7))) & 1;
            fj.what = JOB_FRAME;
            fj.codec = 3;
            fj.n = 18;
            imbe_encode_frame(u88, fj.bits);
            rx_frame(&fj);
            break;
        }
        case JOB_NXDN_FRAME: {
            /* NXDND 33-byte payload (after 5-byte LICH+SACCH, 4 x 49-bit AMBE+2 frames) */
            struct job fj;
            uint8_t d49[49];
            int bit_off[4] = { 48, 97, 152, 201 };

            fj.what = JOB_FRAME;
            fj.codec = 1;
            fj.n = 9;
            for (int k = 0; k < 4; k++) {
                int base = bit_off[k];
                for (int i = 0; i < 49; i++) {
                    int b = base + i;
                    d49[i] = (j.bits[b >> 3] >> (7 - (b & 7))) & 1;
                }
                ambe_encode_frame(d49, fj.bits);
                rx_frame(&fj);
            }
            break;
        }
        case JOB_CLEAR:
            memset(&rx, 0, sizeof rx);
            break;
        case JOB_BENCH:
            voc_bench(bench_frames, voc_ticks, &bench);
            xTaskNotifyGive(voc_waiter);
            break;
        case JOB_TEST:
            voc_test();
            xTaskNotifyGive(voc_waiter);
            break;
        case JOB_APRS_TEST:
            aprs_test_res = aprs_self_test();
            xTaskNotifyGive(voc_waiter);
            break;
        case JOB_ACARS_TEST:
            acars_test_res = acars_self_test();
            xTaskNotifyGive(voc_waiter);
            break;
        case JOB_VDL2_TEST:
            vdl2_test_res = vdl2_self_test();
            xTaskNotifyGive(voc_waiter);
            break;
        }
    }
}

/* a mode's voice frame (modes.h dv_voice): this task's, decoded at once */
static void voice_in(int codec, const uint8_t *b, int n)
{
    struct job j = { JOB_FRAME, (uint8_t)codec, 0, { 0 } };
    uint8_t bp = (codec == 1 && radio.mode == RADIO_DMR) ? dmr_active_bp_key() : 0;

    if (n > FRAME_MAX)
        n = FRAME_MAX;
    j.n = (uint8_t)n;
    memcpy(j.bits, b, (size_t)n);
    rx_frame_bp(&j, bp);
}

/* direct 8 kHz signed 16-bit PCM frame (modes.h dv_pcm): upsample and play */
static void pcm_in(const int16_t *pcm, int n)
{
    if (!play || !pcm || n <= 0)
        return;
    if (n > DV_PCM_MAX)
        n = DV_PCM_MAX;
    static int16_t scaled[DV_PCM_MAX];
    static int16_t s48[DV_PCM_MAX * UP6];

    for (int i = 0; i < n; i++)
        scaled[i] = (int16_t)(pcm[i] * PLAY_GAIN >> 8);
    play_audio_start();
    voc_up6(&up, scaled, n, s48);
    play_audio_put(s48, n * UP6);
}

/* call_rx.c's hook (the dsp task): a frame from the DSP */
static void frame_in(int codec, const uint8_t *b, int n)
{
    struct job j = { JOB_FRAME, (uint8_t)codec, 0, { 0 } };

    if (!voc_queue)
        return;
    if (n > FRAME_MAX)
        n = FRAME_MAX;
    j.n = (uint8_t)n;
    memcpy(j.bits, b, (size_t)n);
    if (xQueueSend(voc_queue, &j, 0) != pdTRUE)
        rx.dropped++;
}

void voc_feed_frame(int codec, const uint8_t *b, int n)
{
    frame_in(codec, b, n);
}

void voc_feed_dmr_burst(const uint8_t burst[33])
{
    struct job j;

    if (!voc_queue || !burst)
        return;
    j.what = JOB_DMR_BURST;
    j.codec = 1;
    j.n = DMR_BURST_BYTES;
    memcpy(j.bits, burst, DMR_BURST_BYTES);
    if (xQueueSend(voc_queue, &j, 0) != pdTRUE)
        rx.dropped++;
}

void voc_feed_ysf_frame(const uint8_t frame[120], int reset)
{
    struct job j;

    if (!voc_queue || !frame)
        return;
    j.what = JOB_YSF_FRAME;
    j.codec = (uint8_t)(reset ? 1 : 0);
    j.n = 120;
    memcpy(j.bits, frame, 120);
    if (xQueueSend(voc_queue, &j, 0) != pdTRUE)
        rx.dropped++;
}

void voc_feed_p25_u88(const uint8_t u11[11])
{
    struct job j;

    if (!voc_queue || !u11)
        return;
    j.what = JOB_P25_U88;
    j.codec = 3;
    j.n = 11;
    memcpy(j.bits, u11, 11);
    if (xQueueSend(voc_queue, &j, 0) != pdTRUE)
        rx.dropped++;
}

void voc_feed_nxdn_frame(const uint8_t f33[33])
{
    struct job j;

    if (!voc_queue || !f33)
        return;
    j.what = JOB_NXDN_FRAME;
    j.codec = 1;
    j.n = 33;
    memcpy(j.bits, f33, 33);
    if (xQueueSend(voc_queue, &j, 0) != pdTRUE)
        rx.dropped++;
}

void voc_set_rf_mute(int on)
{
    int v = on ? 1 : 0;

    if (v != rf_mute) {
        rf_mute = v;
        iq_hold_ok = 0;
        ring_rx.rd = ring_rx.wr;
        ring_mic.rd = ring_mic.wr;
        if (v) {
            aprs_audio_mon = 0;
            acars_audio_mon = 0;
        }
    }
}

int voc_audio_level(void)
{
    uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;

    if (now - voc_vu_ms > 250u)
        return 0;
    return voc_vu_lvl;
}

void voc_net_tx_set_cb(void (*cb)(int proto, const uint8_t *b, int n, int eot))
{
    net_tx_cb = cb;
}

void voc_net_tx_start(int proto, int dstar_codec)
{
    net_tx_proto = proto;
    net_tx_dstar = dstar_codec;
    net_tx_req = 1;
    radio_want_net_mic = 1;
}

void voc_net_tx_stop(void)
{
    net_tx_req = 0;
    radio_want_net_mic = 0;
}

int voc_tx_audio_level(void)
{
    uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;

    if (!net_tx_running || now - voc_tx_vu_ms > 250u)
        return 0;
    return voc_tx_vu_lvl;
}

static void dmr_rep_set_mode(int rep_mode)
{
    dmr_tx_repeater = rep_mode;
}

static int dmr_rep_downlink_ok(uint32_t max_age_ms, int min_run)
{
    return dmr_bs_downlink_ok(max_age_ms, dmr_tx_cc(), min_run);
}

static uint32_t dmr_rep_slot_wait_ticks(void)
{
    return dmr_bs_slot_wait_ticks(dmr_tx_timeslot(), dmr_tx_lead_ms);
}

static const struct radio_dmr_repeater_ops dmr_rep_ops = {
    dmr_rep_set_mode,
    dmr_rep_downlink_ok,
    dmr_bs_cc,
    dmr_tx_cc,
    dmr_rep_slot_wait_ticks,
};

void voc_start(void)
{
    radio_dmr_rep = &dmr_rep_ops;
    voc_queue = xQueueCreate(QUEUE_LEN, sizeof(struct job));
    xTaskCreate(voc_task, "voc", VOC_STACK, 0, 1, &voc_handle);
    call_rx_frame = frame_in;
    dv_voice = voice_in;
    dv_pcm = pcm_in;
    scope_rx_sample = link_sample;
}

/* ticks (6 MHz) to microseconds */
static unsigned long us(uint32_t t)
{
    return (unsigned long)(t / (TICKS_PER_MS / 1000));
}

static int cmd_bench(int argc, char **argv)
{
    int ok = 1, n = 250;
    struct job j = { JOB_BENCH, 0, 0, { 0 } };

    if (argc >= 2)
        n = parse_number(argv[1], 10, &ok);
    if (!ok || n < 1 || n > BENCH_MAX)
        return CMD_USAGE;
    bench_frames = n;
    voc_waiter = xTaskGetCurrentTaskHandle();
    xQueueSend(voc_queue, &j, portMAX_DELAY);
    /* the watchdog wants food every 5 s (watchdog.h): wait in steps */
    for (int i = 0; ; i++) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000)))
            break;
        watchdog_feed();
        if (i == 60) {
            say("no answer from the voc task\n");
            return CMD_OK;
        }
    }
    say("%d frames: bits %08lx, sound %08lx; encoder %lu us a frame (most %lu), decoder %lu (most %lu)\n",
        bench.frames, (unsigned long)bench.crc_bits, (unsigned long)bench.crc_pcm,
        us(bench.enc_total / bench.frames), us(bench.enc_max),
        us(bench.dec_total / bench.frames), us(bench.dec_max));
    return CMD_OK;
}

static int cmd_rx(int argc, char **argv)
{
    uint32_t n = rx.frames[0] + rx.frames[1] + rx.frames[2] + rx.frames[3] + rx.frames[4];

    if (argc >= 2 && same_text(argv[1], "clear")) {
        struct job j = { JOB_CLEAR, 0, 0, { 0 } };

        xQueueSend(voc_queue, &j, portMAX_DELAY);
        say("cleared\n");
        return CMD_OK;
    }
    say("frames: %lu AMBE+2, %lu D-STAR, %lu IMBE, %lu Codec 2, %lu other; %lu dropped; kept %d\n",
        (unsigned long)rx.frames[1], (unsigned long)rx.frames[2], (unsigned long)rx.frames[3],
        (unsigned long)rx.frames[4], (unsigned long)rx.frames[0], (unsigned long)rx.dropped, rx.kept);
    say("kinds: V %lu, R %lu, E %lu, T %lu, M %lu, ? %lu\n",
        (unsigned long)rx.kinds[0], (unsigned long)rx.kinds[1], (unsigned long)rx.kinds[2],
        (unsigned long)rx.kinds[3], (unsigned long)rx.kinds[4], (unsigned long)rx.kinds[5]);
    say("decoder %lu us a frame (most %lu); sound CRC %08lx\n",
        n ? us(rx.dec_total / n) : 0, us(rx.dec_max), (unsigned long)rx.crc);
    return CMD_OK;
}

static int cmd_frames(int argc, char **argv)
{
    int ok = 1, first = 0, n = 50;

    if (argc >= 2)
        first = parse_number(argv[1], 10, &ok);
    if (argc >= 3 && ok)
        n = parse_number(argv[2], 10, &ok);
    if (!ok || first < 0 || n < 0)
        return CMD_USAGE;
    for (int i = first; i < first + n && i < rx.kept; i++) {
        say("%d", keep[i][0]);
        for (int b = 1; b <= frame_bytes(keep[i][0]); b++)
            say(" %02x", keep[i][b]);
        say("\n");
        if (i % 100 == 99)
            watchdog_feed();
    }
    return CMD_OK;
}

static int cmd_link(int argc, char **argv)
{
    if (argc >= 2 && same_text(argv[1], "clear")) {
        memset(&link, 0, sizeof link);
        memset(&m17_stats, 0, sizeof m17_stats);
        memset(&dmr_stats, 0, sizeof dmr_stats);
        memset(&p25_stats, 0, sizeof p25_stats);
        memset(&ysf_stats, 0, sizeof ysf_stats);
        memset(&nxdn_stats, 0, sizeof nxdn_stats);
        memset(&dstar_stats, 0, sizeof dstar_stats);
        memset(&pocsag_stats, 0, sizeof pocsag_stats);
        memset(&aprs_stats, 0, sizeof aprs_stats);
        say("cleared\n");
        return CMD_OK;
    }
    say("mode %s%s; samples: %lu received, %lu audio, %lu lost; %lu sent\n",
        link_mode ? link_mode->name : "none", transmitting ? ", transmitting" : "",
        (unsigned long)link.rx, (unsigned long)link.mic, (unsigned long)link.lost,
        (unsigned long)link.tx_out);
    say("receiver %lu us a second of samples (batch most %lu), transmitter %lu (most %lu)\n",
        link.rx ? us((uint32_t)((uint64_t)link.rx_busy * LINK_RATE / link.rx)) : 0, us(link.rx_max),
        link.mic ? us((uint32_t)((uint64_t)link.tx_busy * LINK_AUDIO_RATE / link.mic)) : 0, us(link.tx_max));
    say("M17: syncs %lu, LSFs %lu, stream frames %lu (%lu bad), calls %lu; tx %lu starts, %lu frames, "
        "%lu underruns, audio peak %d\n",
        (unsigned long)m17_stats.syncs, (unsigned long)m17_stats.lsfs, (unsigned long)m17_stats.streams,
        (unsigned long)m17_stats.stream_bad, (unsigned long)m17_stats.calls, (unsigned long)m17_stats.tx_starts,
        (unsigned long)m17_stats.tx_frames, (unsigned long)m17_stats.underruns, m17_stats.tx_peak);
    say("DMR: syncs %lu, bursts %lu, lost %lu, headers %lu, voice %lu (bad EMB %lu, last mse %ld), calls %lu; "
        "tx %lu starts, %lu bursts, %lu underruns, audio peak %d\n",
        (unsigned long)dmr_stats.syncs, (unsigned long)dmr_stats.bursts, (unsigned long)dmr_stats.lost,
        (unsigned long)dmr_stats.headers, (unsigned long)dmr_stats.voice, (unsigned long)dmr_stats.bad_emb,
        (long)dmr_stats.last_mse, (unsigned long)dmr_stats.calls, (unsigned long)dmr_stats.tx_starts,
        (unsigned long)dmr_stats.tx_bursts, (unsigned long)dmr_stats.underruns, dmr_stats.tx_peak);
    say("P25: syncs %lu, lost %lu, units %lu, LDUs %lu (LC bad %lu), voice %lu, calls %lu, NAC %03lx; "
        "tx %lu starts, %lu LDUs, %lu underruns, audio peak %d\n",
        (unsigned long)p25_stats.syncs, (unsigned long)p25_stats.lost, (unsigned long)p25_stats.units,
        (unsigned long)p25_stats.ldus, (unsigned long)p25_stats.lc_bad, (unsigned long)p25_stats.voice,
        (unsigned long)p25_stats.calls, (unsigned long)p25_stats.last_nac, (unsigned long)p25_stats.tx_starts,
        (unsigned long)p25_stats.tx_ldus, (unsigned long)p25_stats.underruns, p25_stats.tx_peak);
    say("YSF: syncs %lu, lost %lu, FICHs %lu (%lu bad, last %03lx), voice %lu (%lu bad), calls %lu; "
        "tx %lu starts, %lu frames, %lu underruns, audio peak %d\n",
        (unsigned long)ysf_stats.syncs, (unsigned long)ysf_stats.lost, (unsigned long)ysf_stats.fichs,
        (unsigned long)ysf_stats.fich_bad, (unsigned long)ysf_stats.last_fich, (unsigned long)ysf_stats.voice,
        (unsigned long)ysf_stats.voice_bad, (unsigned long)ysf_stats.calls, (unsigned long)ysf_stats.tx_starts,
        (unsigned long)ysf_stats.tx_frames, (unsigned long)ysf_stats.underruns, ysf_stats.tx_peak);
    say("NXDN: frames %lu (LICH bad %lu), SACCHs %lu, FACCH1s %lu, voice %lu, calls %lu, lost %lu, hunts %lu; "
        "tx %lu starts, %lu frames, %lu underruns, audio peak %d\n",
        (unsigned long)nxdn_stats.frames, (unsigned long)nxdn_stats.lich_bad, (unsigned long)nxdn_stats.sacchs,
        (unsigned long)nxdn_stats.facchs, (unsigned long)nxdn_stats.voice, (unsigned long)nxdn_stats.calls,
        (unsigned long)nxdn_stats.lost, (unsigned long)nxdn_stats.hunts, (unsigned long)nxdn_stats.tx_starts,
        (unsigned long)nxdn_stats.tx_frames, (unsigned long)nxdn_stats.underruns, nxdn_stats.tx_peak);
    say("D-STAR: syncs %lu, lost %lu, headers %lu (%lu bad), data syncs missed %lu, voice %lu, calls %lu; "
        "tx %lu starts, %lu frames, %lu underruns, audio peak %d\n",
        (unsigned long)dstar_stats.syncs, (unsigned long)dstar_stats.lost, (unsigned long)dstar_stats.headers,
        (unsigned long)dstar_stats.headers_bad, (unsigned long)dstar_stats.syncs_missed,
        (unsigned long)dstar_stats.voice, (unsigned long)dstar_stats.calls, (unsigned long)dstar_stats.tx_starts,
        (unsigned long)dstar_stats.tx_frames, (unsigned long)dstar_stats.underruns, dstar_stats.tx_peak);
    say("POCSAG: syncs %lu, words %lu (bad %lu), alpha %lu, dropped %lu\n",
        (unsigned long)pocsag_stats.syncs, (unsigned long)pocsag_stats.words,
        (unsigned long)pocsag_stats.bad_bch, (unsigned long)pocsag_stats.msgs_alpha,
        (unsigned long)pocsag_stats.msgs_dropped);
    say("APRS: rx %lu (crc_bad %lu, pos %lu), stations %d, tx_beacons %lu\n",
        (unsigned long)aprs_stats.rx_frames, (unsigned long)aprs_stats.rx_crc_bad,
        (unsigned long)aprs_stats.rx_pos, aprs_station_count(),
        (unsigned long)aprs_stats.tx_beacons);
    { char fb[128]; ft8_diag_str(fb, sizeof fb); say("%s\n", fb); }
    m17_stats.tx_peak = 0;
    dmr_stats.tx_peak = 0;
    p25_stats.tx_peak = 0;
    ysf_stats.tx_peak = 0;
    nxdn_stats.tx_peak = 0;
    dstar_stats.tx_peak = 0;
    return CMD_OK;
}

static int cmd_play(int argc, char **argv)
{
    if (argc >= 2 && (same_text(argv[1], "on") || same_text(argv[1], "off"))) {
        play = same_text(argv[1], "on");
        dsp_word(play ? 0xDB000064 : 0xDB000065);       /* the DSP's play_audio */
        if (!play)
            play_stop();
    }
    say("play %s: %lu samples, %lu overs, %lu writer resets, %lu DMA restarts\n", play ? "on" : "off",
        (unsigned long)play_stats.samples, (unsigned long)play_stats.overs,
        (unsigned long)play_stats.resets, (unsigned long)play_stats.restarts);
    return CMD_OK;
}

/* the voc task's job @what, waited for (feeding the watchdog) */
static int run_job(int what)
{
    struct job j = { (uint8_t)what, 0, 0, { 0 } };

    voc_waiter = xTaskGetCurrentTaskHandle();
    xQueueSend(voc_queue, &j, portMAX_DELAY);
    for (int i = 0; i <= 60; i++) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000)))
            return 1;
        watchdog_feed();
    }
    say("no answer from the voc task\n");
    return 0;
}

static int cmd_test(void)
{
    if (run_job(JOB_TEST))
        say("IMBE %08lx (000b60b9), Codec 2 %08lx (0050302f)\n",
            (unsigned long)(uint32_t)test_sum[0], (unsigned long)(uint32_t)test_sum[1]);
    return CMD_OK;
}

int voc_aprs_self_test(void)
{
    if (!voc_handle)
        return 0;
    return run_job(JOB_APRS_TEST) ? aprs_test_res : 0;
}

int voc_acars_self_test(void)
{
    if (!voc_handle)
        return -99;
    return run_job(JOB_ACARS_TEST) ? acars_test_res : -98;
}

int voc_vdl2_self_test(void)
{
    if (!voc_handle)
        return -99;
    return run_job(JOB_VDL2_TEST) ? vdl2_test_res : -98;
}

static int cmd_tetra(int argc, char **argv)
{
    struct tetra_status st;

    if (argc >= 2 && same_text(argv[1], "follow")) {
        if (argc >= 3 && (same_text(argv[2], "on") || same_text(argv[2], "off")))
            tetra_mode_set_follow(same_text(argv[2], "on"));
    } else if (argc >= 2 && same_text(argv[1], "dmo")) {
        if (argc >= 3 && (same_text(argv[2], "on") || same_text(argv[2], "off")))
            tetra_mode_set_dmo_only(same_text(argv[2], "on"));
    } else if (argc >= 2 && same_text(argv[1], "reset")) {
        tetra_mode_reset();
    }
    tetra_mode_get_status(&st);
    say("tetra: %s sync %d fol %d/%d dmo_only %d err %u%% off %d Hz clk %d ppm\n",
        st.dmo ? "DMO" : "TMO", st.sync, st.following, st.follow_en, st.dmo_only,
        st.phase_err, st.carrier_hz, st.clock_ppm);
    if (st.have_cell) {
        const char *cc = tetra_mcc_country(st.mcc);
        say("  cell: %s%s%u-%u CC%u LA%u car %u dl %lu.%06lu ul %lu.%06lu aie %d load %u nb %u\n",
            cc, cc[0] ? " " : "", (unsigned)st.mcc, (unsigned)st.mnc,
            (unsigned)st.colour_code, (unsigned)st.la, (unsigned)st.main_carrier,
            (unsigned long)(st.dl_freq_hz / 1000000u), (unsigned long)(st.dl_freq_hz % 1000000u),
            (unsigned long)(st.ul_freq_hz / 1000000u), (unsigned long)(st.ul_freq_hz % 1000000u),
            st.air_encryption, (unsigned)st.load, (unsigned)st.n_neighbours);
    }
    if (st.n_neighbours) {
        say("  nb:");
        for (uint8_t i = 0; i < st.n_neighbours; i++)
            say(" %lu.%03luM(LA%u)",
                (unsigned long)(st.neighbour[i].freq_hz / 1000000u),
                (unsigned long)((st.neighbour[i].freq_hz % 1000000u) / 1000u),
                (unsigned)st.neighbour[i].la);
        say("\n");
    }
    say("  call %d voice %d id %u %s %lu src %lu ts %u enc %d crc %lu dmo_crc %lu bursts %lu\n",
        st.in_call, st.voice, (unsigned)st.call_id, st.call_group ? "TG" : "SSI",
        (unsigned long)st.call_dst, (unsigned long)st.call_talker, (unsigned)st.call_ts,
        st.call_encrypted, (unsigned long)st.crc_ok, (unsigned long)st.dmo_crc_ok,
        (unsigned long)st.dmo_bursts);
    say("  speech ok %lu bad %lu reacq %lu realign %lu retunes %lu smp %lu\n",
        (unsigned long)st.speech_ok, (unsigned long)st.speech_bad,
        (unsigned long)st.reacquired, (unsigned long)st.realigned,
        (unsigned long)st.retunes, (unsigned long)st.samples);
    if (st.sds_count)
        say("  sds #%lu src %lu dst %lu: '%s'\n", (unsigned long)st.sds_count,
            (unsigned long)st.sds_src, (unsigned long)st.sds_dst, st.sds_text);
    return CMD_OK;
}

int cmd_voc(int argc, char **argv)
{
    if (!voc_handle) {
        say("no voc task\n");
        return CMD_OK;
    }
    if (same_text(argv[0], "bench"))
        return cmd_bench(argc, argv);
    if (same_text(argv[0], "rx"))
        return cmd_rx(argc, argv);
    if (same_text(argv[0], "frames"))
        return cmd_frames(argc, argv);
    if (same_text(argv[0], "play"))
        return cmd_play(argc, argv);
    if (same_text(argv[0], "test"))
        return cmd_test();
    if (same_text(argv[0], "link"))
        return cmd_link(argc, argv);
    if (same_text(argv[0], "tetra"))
        return cmd_tetra(argc, argv);
    return CMD_USAGE;
}
