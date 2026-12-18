/* TETRA TMO / DMO digital voice & signalling mode for Open705.
 *
 * Receives 48 kHz FM discriminator samples from the SHARC (RX_TETRA, 2 units/Hz),
 * runs TetraDemod (TMO) and TetraBurst (DMO) feeding libtetra, decodes clear
 * speech slots with OpenACELP (240 samples = 30 ms @ 8 kHz), follows calls
 * across TMO cell carriers via TetraFollow, and publishes cell/call/SDS/LIP
 * identification to Open705's call UI and console.
 */
#include <stdbool.h>
#include <stdint.h>
#include "board.h"
#include "lib.h"
#include "radio.h"
#include "dv_call.h"
#include "modes.h"
#include "tetra.h"
#include <tetra/tetra.h>
#include <openacelp.h>
#include "tetra_demod.h"
#include "tetra_burst.h"
#include "tetra_follow.h"

/* Exact radians per integrated 144 kHz sum unit for SHARC K_DISC_TETRA (2 units/Hz):
 * sum of 8 samples at 144 kHz = 8 * 2 * df = 16 * df;
 * symbol phase change = 2*pi * df / 18000 = (pi / 144000) * sum. */
#define TETRA_BURST_GAIN    2.18166156e-5f

#define MODE_HOLD_MS        2000u   /* keep single demod active while CRCs arrive */
#define SETTLE_SAMPLES      3840u   /* 80 ms @ 48 kHz after a user retune */
#define RETUNE_GRACE_MS     350u    /* ignore radio.hz mismatch while radio_request runs */
#define CALL_HOLD_MS        6000u   /* hold call display after last call/traffic event */
#define VOICE_HOLD_MS       1000u   /* active voice indicator & slot hold */
#define VOICE_RESET_MS      600u    /* reset ACELP state after a voice pause */
#define SDS_HOLD_MS         15000u  /* show SDS / GPS message on main card */
#define SYNC_LOSS_END_MS    3000u   /* end UI card after sync lost this long */
#define UI_MIN_INTERVAL_MS  200u    /* throttle routine UI posts (POST_N = 8) */

/* Direct 8 kHz PCM callback (set by voc_cmd.c). */
void (*dv_pcm)(const int16_t *pcm, int n);

/* Large protocol contexts live in static BSS (voc_task stack is 32 KB). */
static struct tetraDemod demod;
static struct tetraBurst burst;
static struct tetra_tmo_rx tmo;
static struct tetra_dmo_rx dmo;
static struct tetraFollow follower;
static struct tetra_speech_ws speech_ws;
static oa_dec_t oa_dec;
static int8_t soft_buf[TETRA_BURST_SOFT_MAX(256)];
static int16_t pcm_buf[OA_FRAME_SAMPLES];

/* Runtime state (owned by voc_task; snapshot copied under seq lock) */
static struct tetra_status st;
static volatile uint32_t st_seq = 2;

static volatile int opt_follow = 1;
static volatile int opt_dmo_only = 0;
static volatile int opt_reset_req = 0;

static bool tmo_runs, dmo_runs;
static uint8_t tmo_slots;
static uint32_t tmo_crc_seen, dmo_crc_seen;
static uint32_t tmo_last_crc_ms, dmo_last_crc_ms;
static uint32_t last_sync_ms;
static uint32_t last_call_ms;
static uint32_t last_voice_ms;
static uint32_t last_sds_ms;
static uint32_t last_retune_ms;
static uint32_t last_ui_ms;
static uint32_t settle_left;
static uint8_t voice_tn;
static bool ui_dirty;

/* Remembered TMO call metadata for call-follow late joins & traffic updates */
struct call_meta {
    bool used;
    uint16_t call_id;
    uint32_t dst;
    uint32_t talker;
    bool group;
    bool encrypted;
    uint8_t circuit;
};
static struct call_meta cmeta[TETRA_FOLLOW_MAX_CALLS];
static uint8_t cmeta_next;

/* Last UI strings sent to dv_call_* so we never spam the 8-slot queue */
static struct {
    int flags;
    uint32_t src, dst;
    int x1, x2;
    char t_src[25];
    char t_alias[25];
    char t_rpt1[25];
    char t_msg[25];
    char t_sfx[4];
    bool valid;
} ui_sent;

static uint32_t now_ms(void)
{
    return ticks() / TICKS_PER_MS;
}

static void st_begin(void)
{
    st_seq++;
    __asm__ volatile("dmb" ::: "memory");
}

static void st_end(void)
{
    __asm__ volatile("dmb" ::: "memory");
    st_seq++;
}

const char *tetra_mcc_country(uint16_t mcc)
{
    switch (mcc) {
    case 202: return "GR";
    case 204: return "NL";
    case 206: return "BE";
    case 208: return "FR";
    case 212: return "MC";
    case 213: return "AD";
    case 214: return "ES";
    case 216: return "HU";
    case 218: return "BA";
    case 219: return "HR";
    case 220: return "RS";
    case 222: return "IT";
    case 226: return "RO";
    case 228: return "CH";
    case 230: return "CZ";
    case 231: return "SK";
    case 232: return "AT";
    case 234:
    case 235: return "UK";
    case 238: return "DK";
    case 240: return "SE";
    case 242: return "NO";
    case 244: return "FI";
    case 246: return "LT";
    case 247: return "LV";
    case 248: return "EE";
    case 250: return "RU";
    case 255: return "UA";
    case 260: return "PL";
    case 262: return "DE";
    case 268: return "PT";
    case 270: return "LU";
    case 272: return "IE";
    case 274: return "IS";
    case 280: return "CY";
    case 284: return "BG";
    case 286: return "TR";
    case 293: return "SI";
    case 302: return "CA";
    case 310:
    case 311: return "US";
    case 440: return "JP";
    case 505: return "AU";
    case 901: return "HAM";
    default:  return "";
    }
}

static const char *dmo_comm_short(uint8_t comm)
{
    switch (comm) {
    case TETRA_DMO_REP:      return "Rep";
    case TETRA_DMO_GATE:     return "Gate";
    case TETRA_DMO_REP_GATE: return "R+G";
    default:                 return "Dir";
    }
}

/* Format frequency as "422.100M" (8 chars) using integer math only. */
static void fmt_mhz(char *out, int size, uint32_t hz)
{
    uint32_t mhz = hz / 1000000u;
    uint32_t khz = (hz % 1000000u) / 1000u;

    format(out, size, "%lu.%03luM", (unsigned long)mhz, (unsigned long)khz);
}

/* Copy UTF-8 into clean printable ASCII, collapsing whitespace. */
static void clean_ascii(char *dst, int size, const char *src)
{
    int n = 0;
    int prev_sp = 1;

    while (*src && n + 1 < size) {
        unsigned char c = (unsigned char)*src++;
        if (c >= 0x80) {
            while (((unsigned char)*src & 0xC0) == 0x80)
                src++;
            c = '?';
        } else if (c < 0x20 || c == 0x7F) {
            c = ' ';
        }
        if (c == ' ') {
            if (prev_sp)
                continue;
            prev_sp = 1;
        } else {
            prev_sp = 0;
        }
        dst[n++] = (char)c;
    }
    while (n > 0 && dst[n - 1] == ' ')
        n--;
    dst[n] = '\0';
}

/* ---- Call metadata helper ---- */

static struct call_meta *find_cmeta(uint16_t call_id)
{
    if (!call_id)
        return 0;
    for (int i = 0; i < TETRA_FOLLOW_MAX_CALLS; i++)
        if (cmeta[i].used && cmeta[i].call_id == call_id)
            return &cmeta[i];
    return 0;
}

static void note_cmeta(const struct tetra_call *c)
{
    struct call_meta *m;

    if (!c->call_id)
        return;
    m = find_cmeta(c->call_id);
    if (c->what == TETRA_CALL_RELEASE) {
        if (m)
            m->used = false;
        return;
    }
    if (!m) {
        for (int i = 0; i < TETRA_FOLLOW_MAX_CALLS; i++) {
            if (!cmeta[i].used) {
                m = &cmeta[i];
                break;
            }
        }
        if (!m) {
            m = &cmeta[cmeta_next];
            cmeta_next = (uint8_t)((cmeta_next + 1) % TETRA_FOLLOW_MAX_CALLS);
        }
        memset(m, 0, sizeof *m);
        m->used = true;
        m->call_id = c->call_id;
        m->group = true;
    }
    if (c->dst_ssi) {
        m->dst = c->dst_ssi;
        m->group = c->group;
    }
    if (c->what == TETRA_CALL_TX_CEASED)
        m->talker = 0;
    else if (c->src_ssi)
        m->talker = c->src_ssi;
    if (c->encrypted)
        m->encrypted = true;
    m->circuit = c->circuit_type;
}

/* ---- Call follower tuning ---- */

static void apply_follow_target(uint32_t ms)
{
    struct tetraFollowTarget t = tetraFollow_target(&follower);

    if (!t.freq)
        return;
    if (t.slots != tmo_slots) {
        tetra_tmo_set_slots(&tmo, t.slots);
        tmo_slots = t.slots;
    }
    st.following = t.away;
    if (t.freq != st.cur_hz && radio_can_tune(t.freq)) {
        st.cur_hz = t.freq;
        st.retunes++;
        last_retune_ms = ms;
        radio_request(t.freq, -1);
        ui_dirty = true;
    }
}

static bool on_retune(void *user, const struct tetra_retune *r)
{
    struct tetraFollowRetune fr;
    uint32_t ms = now_ms();
    const struct tetra_cell *cell;

    (void)user;
    if (!opt_follow || opt_dmo_only)
        return false;

    cell = tetra_tmo_cell(&tmo);
    memset(&fr, 0, sizeof fr);
    fr.main = (r->reason == TETRA_RETUNE_MAIN);
    fr.callId = r->call_id;
    fr.carrier = r->carrier;
    fr.freq = r->freq_hz;
    fr.mainFreq = (cell && cell->have_sysinfo) ? cell->dl_freq_hz : 0;
    fr.slots = r->timeslots;
    fr.priority = 0;

    if (!tetraFollow_retune(&follower, &fr, (long long)ms))
        return false;

    /* Never accept a retune outside the IC-705's tunable bands */
    {
        struct tetraFollowTarget tgt = tetraFollow_target(&follower);
        if (!tgt.freq || !radio_can_tune(tgt.freq)) {
            tetraFollow_home(&follower);
            return false;
        }
    }

    apply_follow_target(ms);
    return true;
}

/* ---- libtetra event handlers ---- */

static uint8_t first_slot(uint8_t mask)
{
    for (uint8_t i = 0; i < 4; i++)
        if (mask & (1u << i))
            return (uint8_t)(i + 1u);
    return 0;
}

static void handle_sds(const struct tetra_sds *s, uint32_t ms)
{
    char raw[128];
    char clean[48];

    raw[0] = '\0';
    if (s->type == TETRA_SDS_STATUS) {
        format(raw, sizeof raw, "ST %u", (unsigned)s->status);
    } else if (s->type == TETRA_SDS_UDD4) {
        struct tetra_sds_text txt;
        struct tetra_lip lip;
        struct tetra_sds_location loc;

        if (tetra_sds_parse_text(s, &txt) == 0) {
            if (tetra_sds_text_utf8(&txt, raw, sizeof raw) <= 0)
                raw[0] = '\0';
        } else if (tetra_sds_parse_lip(s, &lip) == 0 && lip.has_position) {
            int32_t la = lip.lat_e7;
            int32_t lo = lip.lon_e7;
            char ns = la < 0 ? 'S' : 'N';
            char ew = lo < 0 ? 'W' : 'E';
            uint32_t ala = (uint32_t)(la < 0 ? -la : la);
            uint32_t alo = (uint32_t)(lo < 0 ? -lo : lo);

            format(raw, sizeof raw, "GPS %lu.%04lu%c %lu.%04lu%c",
                   (unsigned long)(ala / 10000000u),
                   (unsigned long)((ala % 10000000u) / 1000u), ns,
                   (unsigned long)(alo / 10000000u),
                   (unsigned long)((alo % 10000000u) / 1000u), ew);
        } else if (tetra_sds_parse_location(s, &loc) == 0) {
            char nmea[64];
            if (tetra_sds_location_ascii(&loc, nmea, sizeof nmea) > 0)
                format(raw, sizeof raw, "LOC %s", nmea);
        }
    }

    if (!raw[0])
        return;

    clean_ascii(clean, sizeof clean, raw);
    if (!clean[0])
        return;

    st.sds_src = s->src_ssi;
    st.sds_dst = s->dst_ssi;
    st.sds_count++;
    memcpy(st.sds_text, clean, sizeof st.sds_text);
    last_sds_ms = ms;
    ui_dirty = true;
}

static void handle_traffic(const struct tetra_traffic *t, uint32_t ms)
{
    bool speech = (t->circuit_type == 0);
    bool enc = t->encrypted;
    uint8_t tn = t->time.tn;

    if (!st.dmo)
        tetraFollow_traffic(&follower, t->call_id, speech, enc, (long long)ms);

    /* Update active call state from traffic metadata */
    if (!st.in_call || (t->call_id && t->call_id == st.call_id)) {
        st.in_call = true;
        if (t->call_id)
            st.call_id = t->call_id;
        if (t->talker_ssi)
            st.call_talker = t->talker_ssi;
        if (enc)
            st.call_encrypted = true;
        st.call_circuit = t->circuit_type;
        if (tn >= 1 && tn <= 4)
            st.call_ts = tn;
        /* Pull dst/group from metadata if call event was seen earlier */
        if (!st.call_dst && t->call_id) {
            const struct call_meta *m = find_cmeta(t->call_id);
            if (m) {
                st.call_dst = m->dst;
                st.call_group = m->group;
                if (!st.call_talker)
                    st.call_talker = m->talker;
            }
        }
        last_call_ms = ms;
    }

    if (enc || !speech)
        return;

    /* Hold onto one active timeslot at a time so simultaneous slots don't mix */
    if (voice_tn && tn != voice_tn && ms - last_voice_ms < VOICE_HOLD_MS)
        return;
    voice_tn = tn;
    st.call_ts = tn;

    if (ms - last_voice_ms > VOICE_RESET_MS)
        oa_dec_init(&oa_dec, &oa_tables_tetra);

    last_voice_ms = ms;
    st.voice = true;

    {
        struct tetra_speech sp;
        int ok = tetra_speech_decode(&speech_ws, t, &sp);

        st.speech_ok += (uint32_t)ok;
        st.speech_bad += (uint32_t)(2 - ok);

        for (int i = 0; i < 2; i++) {
            oa_dec_frame(&oa_dec, sp.bits[i], sp.bfi[i] ? 1 : 0, pcm_buf);
            if (dv_pcm)
                dv_pcm(pcm_buf, OA_FRAME_SAMPLES);
        }
    }
}

static void on_event(void *user, const struct tetra_event *ev)
{
    uint32_t ms = now_ms();

    (void)user;
    if (ev->uplink)
        return;

    st_begin();
    switch (ev->type) {
    case TETRA_EV_SYNC:
        if (ev->mode == TETRA_MODE_DMO) {
            if (ev->u.sync.locked) {
                st.sync = true;
                st.dmo = true;
                last_sync_ms = ms;
            } else if (st.dmo) {
                st.sync = false;
            }
        } else {
            if (ev->u.sync.locked) {
                st.sync = true;
                st.dmo = false;
                last_sync_ms = ms;
            } else if (!st.dmo) {
                st.sync = false;
            }
        }
        ui_dirty = true;
        break;

    case TETRA_EV_CELL: {
        const struct tetra_cell *c = ev->u.cell;
        st.sync = true;
        st.dmo = false;
        st.have_cell = true;
        st.mcc = c->mcc;
        st.mnc = c->mnc;
        st.colour_code = c->colour_code;
        st.system_code = c->system_code;
        if (c->have_sysinfo) {
            st.have_sysinfo = true;
            st.la = c->location_area;
            st.main_carrier = c->main_carrier;
            st.dl_freq_hz = c->dl_freq_hz;
            st.ul_freq_hz = c->ul_freq_hz;
            st.air_encryption = c->air_encryption;
        }
        last_sync_ms = ms;
        ui_dirty = true;
        break;
    }

    case TETRA_EV_NETWORK: {
        const struct tetra_network *nw = ev->u.network;
        uint8_t n = 0;
        st.load = nw->load;
        for (unsigned i = 0; i < nw->nneighbours && n < TETRA_UI_NEIGHBOURS; i++) {
            const struct tetra_neighbour *nb = &nw->neighbour[i];
            st.neighbour[n].freq_hz = nb->dl_freq_hz;
            st.neighbour[n].carrier = nb->main_carrier;
            st.neighbour[n].la = nb->la;
            st.neighbour[n].load = nb->load;
            n++;
        }
        if (n)
            st.n_neighbours = n;
        ui_dirty = true;
        break;
    }

    case TETRA_EV_CHANNEL: {
        const struct tetra_channel *ch = &ev->u.channel;
        st.sync = true;
        st.dmo = true;
        st.dmo_chan = (uint8_t)ch->state;
        st.dmo_comm = (uint8_t)ch->comm;
        st.dmo_relay = ch->relay_addr;
        st.dmo_master_ssi = ch->master_ssi;
        if (ch->mni) {
            st.have_cell = true;
            st.mcc = (uint16_t)(ch->mni >> 14);
            st.mnc = (uint16_t)(ch->mni & 0x3FFFu);
        }
        last_sync_ms = ms;
        ui_dirty = true;
        break;
    }

    case TETRA_EV_PRESENCE: {
        const struct tetra_presence *pr = &ev->u.presence;
        st.sync = true;
        st.dmo = true;
        st.dmo_chan = (uint8_t)pr->state;
        st.dmo_comm = (uint8_t)pr->comm;
        st.dmo_relay = pr->relay_addr;
        if (pr->mni) {
            st.have_cell = true;
            st.mcc = (uint16_t)(pr->mni >> 14);
            st.mnc = (uint16_t)(pr->mni & 0x3FFFu);
        }
        last_sync_ms = ms;
        ui_dirty = true;
        break;
    }

    case TETRA_EV_CALL: {
        const struct tetra_call *c = &ev->u.call;
        if (ev->mode == TETRA_MODE_TMO) {
            const struct tetra_cell *cell = tetra_tmo_cell(&tmo);
            struct tetraFollowCall fc;

            note_cmeta(c);
            memset(&fc, 0, sizeof fc);
            if (c->what == TETRA_CALL_RELEASE)
                fc.event = TETRA_FOLLOW_RELEASE;
            else if (c->what == TETRA_CALL_TX_CEASED)
                fc.event = TETRA_FOLLOW_CEASED;
            else
                fc.event = TETRA_FOLLOW_UPDATE;
            fc.callId = c->call_id;
            fc.carrier = c->carrier;
            fc.slots = c->timeslots;
            fc.speech = (c->circuit_type == 0);
            fc.encrypted = c->encrypted;
            fc.priority = c->priority;
            if (cell && cell->have_sysinfo) {
                fc.mainFreq = cell->dl_freq_hz;
                if (c->carrier != 0xFFFFu)
                    fc.freq = tetra_carrier_hz(cell->band, c->carrier, cell->offset);
            }
            tetraFollow_call(&follower, &fc, (long long)ms);
        } else {
            st.dmo = true;
            st.dmo_comm = (uint8_t)c->comm;
            st.dmo_relay = c->relay_addr;
            if (c->mni) {
                st.have_cell = true;
                st.mcc = (uint16_t)(c->mni >> 14);
                st.mnc = (uint16_t)(c->mni & 0x3FFFu);
            }
        }

        if (c->what == TETRA_CALL_RELEASE) {
            if (!c->call_id || c->call_id == st.call_id) {
                st.in_call = false;
                st.voice = false;
                st.call_talker = 0;
                st.call_dst = 0;
                st.call_id = 0;
                st.call_ts = 0;
                st.call_encrypted = false;
                voice_tn = 0;
            }
        } else {
            bool same = st.in_call && c->call_id && c->call_id == st.call_id;
            bool replace = !st.in_call || same
                        || (follower.selected && c->call_id == follower.callId)
                        || (ms - last_voice_ms >= VOICE_HOLD_MS);
            if (replace) {
                if (!same) {
                    st.call_dst = 0;
                    st.call_talker = 0;
                    st.call_encrypted = false;
                    st.call_ts = 0;
                }
                st.in_call = true;
                st.call_id = c->call_id;
                if (c->dst_ssi) {
                    st.call_dst = c->dst_ssi;
                    st.call_group = c->group;
                }
                if (c->what == TETRA_CALL_TX_CEASED)
                    st.call_talker = 0;
                else if (c->src_ssi)
                    st.call_talker = c->src_ssi;
                if (c->encrypted)
                    st.call_encrypted = true;
                st.call_circuit = c->circuit_type;
                if (c->timeslots) {
                    st.call_slots = c->timeslots;
                    if (!st.call_ts)
                        st.call_ts = first_slot(c->timeslots);
                }
                if (c->carrier != 0xFFFFu)
                    st.call_carrier = c->carrier;
                last_call_ms = ms;
            }
        }
        last_sync_ms = ms;
        ui_dirty = true;
        break;
    }

    case TETRA_EV_TRAFFIC:
        handle_traffic(&ev->u.traffic, ms);
        last_sync_ms = ms;
        ui_dirty = true;
        break;

    case TETRA_EV_SDS:
        handle_sds(&ev->u.sds, ms);
        last_sync_ms = ms;
        break;

    default:
        break;
    }
    st_end();
}

/* ---- Publish TETRA state to Open705's call UI ---- */

static void send_text_if_changed(int field, char *cached, const char *val)
{
    if (!strcmp(cached, val))
        return;
    int len = (int)strlen(val);
    if (len > 24)
        len = 24;
    memcpy(cached, val, (unsigned)len);
    cached[len] = '\0';
    dv_call_text(field, cached, len);
}

static void push_ui(uint32_t ms)
{
    bool show_card = st.sync || st.in_call || (st.sds_text[0] && ms - last_sds_ms < SDS_HOLD_MS);

    if (!show_card) {
        if (dv_call_active() && ms - last_sync_ms >= SYNC_LOSS_END_MS) {
            dv_call_end();
            ui_sent.valid = false;
        }
        return;
    }

    if (ui_sent.valid && !ui_dirty && ms - last_ui_ms < 500u)
        return;
    if (ui_sent.valid && ms - last_ui_ms < UI_MIN_INTERVAL_MS)
        return;

    ui_dirty = false;
    last_ui_ms = ms;

    if (!dv_call_active()) {
        dv_call_begin(DV_MODE_TETRA);
        memset(&ui_sent, 0, sizeof ui_sent);
    }

    /* Build formatted display strings (max 24 chars each = CALL_TEXT_MAX) */
    char t_src[25] = "";
    char t_alias[25] = "";
    char t_rpt1[25] = "";
    char t_msg[25] = "";
    char t_sfx[4] = "";

    const char *cc_str = st.have_cell ? tetra_mcc_country(st.mcc) : "";

    /* 1) Primary caller / network ID (big text on card & line) */
    if (st.in_call && st.call_talker) {
        format(t_src, sizeof t_src, "%lu", (unsigned long)st.call_talker);
    } else if (st.dmo) {
        if (st.dmo_master_ssi)
            format(t_src, sizeof t_src, "%lu", (unsigned long)st.dmo_master_ssi);
        else if (st.dmo_comm == TETRA_DMO_REP)
            format(t_src, sizeof t_src, "DMO-REP");
        else if (st.dmo_comm == TETRA_DMO_GATE)
            format(t_src, sizeof t_src, "DMO-GATE");
        else
            format(t_src, sizeof t_src, "DMO");
    } else if (st.have_cell) {
        format(t_src, sizeof t_src, "%u-%u", (unsigned)st.mcc, (unsigned)st.mnc);
    } else {
        format(t_src, sizeof t_src, "TETRA");
    }

    /* 2) Alias / Network + Country + LA (card.name / line.name) */
    if (st.dmo) {
        if (st.dmo_comm != TETRA_DMO_DIRECT && st.dmo_relay)
            format(t_alias, sizeof t_alias, "DMO %s #%u",
                   dmo_comm_short(st.dmo_comm), (unsigned)st.dmo_relay);
        else if (st.have_cell)
            format(t_alias, sizeof t_alias, "DMO %s%s%u-%u",
                   cc_str, cc_str[0] ? " " : "", (unsigned)st.mcc, (unsigned)st.mnc);
        else
            format(t_alias, sizeof t_alias, "DMO Direct");
    } else if (st.have_cell) {
        bool src_is_talker = (st.in_call && st.call_talker != 0);
        if (src_is_talker) {
            if (st.have_sysinfo)
                format(t_alias, sizeof t_alias, "%s%s%u-%u LA%u",
                       cc_str, cc_str[0] ? " " : "",
                       (unsigned)st.mcc, (unsigned)st.mnc, (unsigned)st.la);
            else
                format(t_alias, sizeof t_alias, "%s%s%u-%u",
                       cc_str, cc_str[0] ? " " : "",
                       (unsigned)st.mcc, (unsigned)st.mnc);
        } else {
            if (st.have_sysinfo)
                format(t_alias, sizeof t_alias, "%s%sLA %u",
                       cc_str, cc_str[0] ? " " : "", (unsigned)st.la);
            else if (cc_str[0])
                format(t_alias, sizeof t_alias, "%s TMO", cc_str);
            else
                format(t_alias, sizeof t_alias, "TMO SYNC");
        }
    }

    /* 3) Cell / Carrier / Follow sub-line (card.sub) */
    if (st.dmo) {
        char fbuf[12];
        fmt_mhz(fbuf, sizeof fbuf, st.cur_hz);
        if (st.have_cell)
            format(t_rpt1, sizeof t_rpt1, "%s MNI %u-%u",
                   fbuf, (unsigned)st.mcc, (unsigned)st.mnc);
        else
            format(t_rpt1, sizeof t_rpt1, "%s %s",
                   fbuf, dmo_comm_short(st.dmo_comm));
    } else if (st.following) {
        char fbuf[12];
        fmt_mhz(fbuf, sizeof fbuf, st.cur_hz);
        format(t_rpt1, sizeof t_rpt1, "TCH %s C%u",
               fbuf, (unsigned)st.call_carrier);
    } else if (st.have_sysinfo && st.dl_freq_hz) {
        char fbuf[12];
        fmt_mhz(fbuf, sizeof fbuf, st.dl_freq_hz);
        if (st.n_neighbours)
            format(t_rpt1, sizeof t_rpt1, "%s NB%u",
                   fbuf, (unsigned)st.n_neighbours);
        else
            format(t_rpt1, sizeof t_rpt1, "%s MCCH", fbuf);
    } else if (st.have_cell) {
        format(t_rpt1, sizeof t_rpt1, "TMO CC%u", (unsigned)st.colour_code);
    }

    /* 4) Message / Status line (card.place; amber when SDS/GPS or VOICE) */
    if (st.sds_text[0] && ms - last_sds_ms < SDS_HOLD_MS) {
        format(t_msg, sizeof t_msg, "%s", st.sds_text);
        t_sfx[0] = '1';
        t_sfx[1] = '\0';
    } else if (st.voice) {
        format(t_msg, sizeof t_msg, "VOICE CLR");
        t_sfx[0] = '1';
        t_sfx[1] = '\0';
    } else if (st.in_call) {
        if (st.call_encrypted)
            format(t_msg, sizeof t_msg, "CALL ENC");
        else if (st.call_circuit != 0)
            format(t_msg, sizeof t_msg, "DATA CALL");
        else
            format(t_msg, sizeof t_msg, "CALL ACTIVE");
    } else if (st.dmo) {
        format(t_msg, sizeof t_msg, st.dmo_chan == TETRA_DMO_OCCUPIED ? "DMO BUSY" : "DMO SYNC");
    } else if (st.have_cell) {
        format(t_msg, sizeof t_msg, st.air_encryption ? "MCCH (AIE)" : "MCCH CLEAR");
    }

    /* 5) Numeric IDs, flags, CC/DMO, timeslot */
    int flags = 0;
    if (st.in_call && st.call_group)
        flags |= DV_F_GROUP;
    if ((st.in_call && st.call_encrypted) || (!st.in_call && st.air_encryption))
        flags |= DV_F_CRYPT;

    uint32_t id_src = st.in_call ? st.call_talker : 0;
    uint32_t id_dst = st.in_call ? st.call_dst : 0;
    int x1 = (st.dmo ? 0x80 : 0) | (st.colour_code & 0x3F);
    int x2 = st.in_call ? st.call_ts : 0;

    if (!ui_sent.valid || ui_sent.flags != flags || ui_sent.src != id_src
        || ui_sent.dst != id_dst || ui_sent.x1 != x1 || ui_sent.x2 != x2) {
        ui_sent.flags = flags;
        ui_sent.src = id_src;
        ui_sent.dst = id_dst;
        ui_sent.x1 = x1;
        ui_sent.x2 = x2;
        dv_call_ids(flags, id_src, id_dst, x1, x2);
    }

    send_text_if_changed(DV_T_SRC, ui_sent.t_src, t_src);
    send_text_if_changed(DV_T_ALIAS, ui_sent.t_alias, t_alias);
    send_text_if_changed(DV_T_RPT1, ui_sent.t_rpt1, t_rpt1);
    send_text_if_changed(DV_T_MSG, ui_sent.t_msg, t_msg);
    send_text_if_changed(DV_T_SFX, ui_sent.t_sfx, t_sfx);
    ui_sent.valid = true;
}

/* ---- Reset helpers ---- */

static void reset_dmo(uint32_t ms)
{
    struct tetra_rx_config cfg;

    memset(&burst, 0, sizeof burst);
    memset(&dmo, 0, sizeof dmo);
    tetraBurst_init(&burst, TETRA_BURST_GAIN, 0);
    memset(&cfg, 0, sizeof cfg);
    cfg.cb = on_event;
    cfg.promiscuous = true;
    tetra_dmo_init(&dmo, &cfg);
    dmo_crc_seen = 0;
    dmo_last_crc_ms = ms - MODE_HOLD_MS;
}

static void reset_tmo(uint32_t ms)
{
    struct tetra_rx_config cfg;

    memset(&demod, 0, sizeof demod);
    memset(&tmo, 0, sizeof tmo);
    tetraDemod_init(&demod);
    memset(&cfg, 0, sizeof cfg);
    cfg.cb = on_event;
    cfg.promiscuous = true;
    cfg.retune = on_retune;
    tetra_tmo_init(&tmo, &cfg);
    tmo_slots = TETRA_TS_ALL;
    tetra_tmo_set_slots(&tmo, tmo_slots);
    tmo_crc_seen = 0;
    tmo_last_crc_ms = ms - MODE_HOLD_MS;
}

static void reset_all(uint32_t home_hz)
{
    uint32_t ms = now_ms();

    dv_call_end();
    memset(&ui_sent, 0, sizeof ui_sent);
    memset(cmeta, 0, sizeof cmeta);
    cmeta_next = 0;

    st_begin();
    memset(&st, 0, sizeof st);
    st.home_hz = home_hz;
    st.cur_hz = home_hz;
    st.follow_en = (opt_follow != 0);
    st.dmo_only = (opt_dmo_only != 0);
    st_end();

    tetraFollow_init(&follower, home_hz);
    oa_dec_init(&oa_dec, &oa_tables_tetra);
    reset_tmo(ms);
    reset_dmo(ms);

    tmo_runs = !opt_dmo_only;
    dmo_runs = true;
    voice_tn = 0;
    last_sync_ms = ms;
    last_call_ms = 0;
    last_voice_ms = 0;
    last_sds_ms = 0;
    last_retune_ms = ms;
    last_ui_ms = 0;
    settle_left = SETTLE_SAMPLES;
    ui_dirty = false;
}

/* ---- Open705 dv_mode interface ---- */

static void tetra_rx_start(void)
{
    opt_reset_req = 0;
    reset_all(radio.hz);
}

static void tetra_rx_samples(const int16_t *x, int n)
{
    uint32_t ms = now_ms();

    if (n <= 0)
        return;

    if (opt_reset_req) {
        opt_reset_req = 0;
        reset_all(radio.hz);
        return;
    }

    /* Detect a manual VFO tune by the user (outside our own retune grace window) */
    if (radio.hz && radio.hz != st.cur_hz && ms - last_retune_ms >= RETUNE_GRACE_MS) {
        reset_all(radio.hz);
        return;
    }

    st.samples += (uint32_t)n;
    st.follow_en = (opt_follow != 0);
    st.dmo_only = (opt_dmo_only != 0);

    if (settle_left > 0) {
        if ((uint32_t)n >= settle_left)
            settle_left = 0;
        else
            settle_left -= (uint32_t)n;
        dv_call_tick(ms);
        return;
    }

    /* TMO + DMO auto-detect (matching C62 OpMode_TETRA):
     * both run until one locks and decodes CRCs, then only that one runs. */
    bool dmo_only = (opt_dmo_only != 0);
    bool away = !dmo_only && tetraFollow_target(&follower).away;
    bool run_tmo = !dmo_only && (away || !tetra_dmo_locked(&dmo)
                                 || ms - dmo_last_crc_ms >= MODE_HOLD_MS);
    bool run_dmo = dmo_only || (!away
                                && (!tetra_tmo_locked(&tmo)
                                    || ms - tmo_last_crc_ms >= MODE_HOLD_MS));

    if (run_tmo) {
        size_t nb = tetraDemod_process(&demod, x, (size_t)n, soft_buf);
        if (nb)
            tetra_tmo_push_soft(&tmo, soft_buf, nb);
        uint32_t c = tetra_tmo_crc_ok(&tmo);
        if (c != tmo_crc_seen) {
            tmo_crc_seen = c;
            tmo_last_crc_ms = ms;
            last_sync_ms = ms;
            tetraDemod_signalOk(&demod);
        }
    } else if (tmo_runs) {
        reset_tmo(ms);
    }
    tmo_runs = run_tmo;

    if (run_dmo) {
        size_t nb = tetraBurst_process(&burst, x, (size_t)n, soft_buf);
        if (nb)
            tetra_dmo_push_soft(&dmo, soft_buf, nb);
        uint32_t c = tetra_dmo_crc_ok(&dmo);
        if (c != dmo_crc_seen) {
            dmo_crc_seen = c;
            dmo_last_crc_ms = ms;
            last_sync_ms = ms;
            tetraBurst_signalOk(&burst);
        }
    } else if (dmo_runs) {
        reset_dmo(ms);
    }
    dmo_runs = run_dmo;

    /* TMO call-follower housekeeping */
    if (!dmo_only) {
        if (!opt_follow && follower.selected)
            tetraFollow_drop(&follower);
        if (tetraFollow_tick(&follower, (long long)ms)) {
            tetra_tmo_resync(&tmo);
            apply_follow_target(ms);
        } else if (opt_follow && tetra_tmo_locked(&tmo)
                   && tetraFollow_join(&follower, 0, (long long)ms)) {
            const struct call_meta *m = find_cmeta(follower.callId);
            if (m) {
                st.in_call = true;
                st.call_id = m->call_id;
                st.call_dst = m->dst;
                st.call_talker = m->talker;
                st.call_group = m->group;
                st.call_encrypted = m->encrypted;
                last_call_ms = ms;
            }
            tetra_tmo_resync(&tmo);
            apply_follow_target(ms);
        } else {
            apply_follow_target(ms);
        }
    }

    /* Timeouts & diagnostic snapshot update */
    st_begin();
    if (st.voice && ms - last_voice_ms >= VOICE_HOLD_MS) {
        st.voice = false;
        ui_dirty = true;
    }
    if (st.in_call && ms - last_call_ms >= CALL_HOLD_MS) {
        st.in_call = false;
        st.voice = false;
        st.call_talker = 0;
        st.call_dst = 0;
        st.call_ts = 0;
        st.call_encrypted = false;
        voice_tn = 0;
        ui_dirty = true;
    }
    st.crc_ok = tetra_tmo_crc_ok(&tmo);
    st.dmo_crc_ok = tetra_dmo_crc_ok(&dmo);
    st.dmo_bursts = burst.bursts;
    st.reacquired = tetraDemod_reacquisitions(&demod);
    st.realigned = tetra_tmo_realigned(&tmo, 0);
    if (st.dmo && tetra_dmo_locked(&dmo)) {
        st.phase_err = tetraBurst_phaseError(&burst);
        st.carrier_hz = tetraBurst_carrierOffset(&burst);
        st.clock_ppm = 0;
    } else {
        st.phase_err = tetraDemod_phaseError(&demod);
        st.carrier_hz = tetraDemod_carrierOffset(&demod);
        st.clock_ppm = tetraDemod_clockOffset(&demod);
    }
    st_end();

    push_ui(ms);
    dv_call_tick(ms);
}

static void tetra_tx_start(void) { }

static int tetra_tx_sample(int16_t mic, int16_t out[LINK_TX_PER])
{
    (void)mic;
    for (int i = 0; i < LINK_TX_PER; i++)
        out[i] = 0;
    return 0;
}

static void tetra_tx_stop(void) { }

/* ---- Console & external control API ---- */

void tetra_mode_get_status(struct tetra_status *out)
{
    uint32_t s1, s2;

    if (!out)
        return;
    do {
        s1 = st_seq;
        __asm__ volatile("dmb" ::: "memory");
        *out = st;
        __asm__ volatile("dmb" ::: "memory");
        s2 = st_seq;
    } while ((s1 & 1u) || s1 != s2);
}

void tetra_mode_set_follow(int on)
{
    opt_follow = on ? 1 : 0;
}

void tetra_mode_set_dmo_only(int on)
{
    opt_dmo_only = on ? 1 : 0;
}

void tetra_mode_reset(void)
{
    opt_reset_req = 1;
}

const struct dv_mode dv_tetra = {
    "TETRA",
    tetra_rx_start,
    tetra_rx_samples,
    tetra_tx_start,
    tetra_tx_sample,
    tetra_tx_stop,
};
