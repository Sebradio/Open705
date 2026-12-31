/* The radio's main screen and what the controls do.
 *
 * The radio receives 30 kHz .. 30 MHz, 74.8 .. 200 and 400 .. 470 MHz in
 * LSB, USB, CW, RTTY, AM, FM and WFM (drivers/radio.c). The other VFO and
 * RIT are not there yet: those parts show "-". What works:
 *
 *   MAIN dial      a step a detent (4 counts): with TS on the mode's TS
 *                  (SSB, CW, RTTY, AM 1 kHz, FM 20 kHz, WFM 100 kHz at
 *                  first), with TS off 10 Hz (100 Hz turned fast). Past the
 *                  end of what the radio covers it goes on at the next part
 *                  it covers (30 MHz -> 74.8 MHz), and the front end follows.
 *   kHz digits     a touch: TS on/off; held: the TS popup, the mode's step
 *   RIT key        RIT on/off; while on, the MULTI knob moves it 10 Hz a
 *                  click (+-9.99 kHz) and holding MULTI 1 s clears it
 *   AF dial        AF gain, 4 a step; the AF GAIN box beside the knob
 *   AF push        RF GAIN / SQL on the knob, SQL first (a tap picks the other)
 *   MULTI          push: the MULTI column, as stock, the mode's settings;
 *                  touch one, turn to adjust; push again to close
 *   EXIT           closes a popup; with none open, takes the scope away
 *   M.SCOPE        the scope on / off (stock: its mini scope)
 *   MENU, QUICK    the MENU and QUICK MENU pages (menu_ui.h)
 *   mic UP / DN    a step, as a detent of the MAIN dial
 *   the others     a note that they are not there yet
 *   MHz digits     the band popup, as the stock band stacking register: each
 *                  key goes back to where that band was left
 *   MODE soft key, the band/mode chip: the mode popup
 *   FILTER soft key, the filter chip: the filter popup, the filters of the
 *                  mode (each mode keeps its filter); none in WFM. Both
 *                  stay open to try another, until return/EXIT
 *   AGC soft key   FAST -> MID -> SLOW (each mode keeps its own; FM: FAST)
 *   FUNCTION key   the FUNC popup (again: closes it): P.AMP1 -> P.AMP2 -> OFF -> ATT (per
 *                  band, HF only), NB, NR, NOTCH OFF/AUTO; in the digital
 *                  voice modes P.AMP, CALL OFF/LINE/CARD (who is calling,
 *                  call_ui.h) and the RX HISTORY
 *   SPAN soft key  the scope's next span; held: the SPAN popup (any width,
 *                  MULTI turns it; FIX edges by keypad), the key again closes it
 *   CENT/FIX soft key, the scope header's CENTER chip: the window on
 *                  the station, or fixed and moved a span at a time
 *
 * The scope shows the SHARC's sweeps (drivers/scope_rx.c) around the
 * station, a waterfall line per sweep; "ui demo" on the console draws
 * made-up lines instead, to check the drawing.
 *
 * Where things are on the screen is the layout file's (src/ui/layout):
 * this file gives it the values it may show, by name ("bind": "freq"),
 * and the things a tap may do ("tap": "mode"). */
#define LOG_TAG "ui"
#include "FreeRTOS.h"
#include "band_popup.h"
#include "call_log.h"
#include "call_ui.h"
#include "task.h"
#include "dials.h"
#include "dsp.h"
#include "entry.h"
#include "errors.h"
#include "freq.h"
#include "func_popup.h"
#include "gps.h"
#include "ts_popup.h"
#include "keys.h"
#include "lib.h"
#include "log.h"
#include "layout.h"
#include "level_box.h"
#include "meter.h"
#include "mem.h"
#include "menu_ui.h"
#include "ft8_panel.h"
#include "../modes/ft8.h"
#include "scan.h"
#include "mode_popup.h"
#include "filter_popup.h"
#include "span_popup.h"
#include "multi_popup.h"
#include "popup.h"
#include "radio.h"
#include "radio_ui.h"
#include "remote.h"
#include "settings.h"
#include "scope.h"
#include "scope_rx.h"
#include "smeter.h"
#include "ts990_meter.h"
#include "status_bar.h"
#include "theme.h"
#include "bt.h"
#include "charger.h"
#include "../modes/dmr.h"
#include "usb.h"
#include "warn.h"
#include "wifi.h"
#include "../modes/rds.h"     /* (no -Imodes here: not the VFP's) */
#include "../modes/pocsag.h"
#include "../modes/aprs.h"
#include "../modes/acars.h"
#include "../modes/vdl2.h"

#define FM_LO   76000000
#define FM_HI   108000000
/* The scope's spans, kHz across, as the stock SPAN key steps through them
 * (+-2.5k .. +-500k, then round again) [VM, WFM]; with our FPGA on (it
 * sees the whole 0 .. 32.256 MHz, drivers/radio.c) on to +-1M .. +-10M and
 * FULL, the whole of it */
#define SPAN_FULL 32256
static const int spans[] = { 5, 10, 20, 50, 100, 200, 500, 1000,
                             2000, 5000, 10000, 20000, SPAN_FULL };
#define N_SPANS ((int)(sizeof spans / sizeof spans[0]))

static lv_obj_t *screen, *scope;       /* the layout's screen; its scope, or 0 */
/* the one-line frequency (EXPD) and its dim leading zeros, a label of their
 * own just left of it, as the large digits' (freq.c) */
static lv_obj_t *freq_line, *freq_zeros, *freq_mark;   /* ... and its step mark */
static int demo;
static int span_shown = -1;             /* the span the scope shows, kHz across */
static int ready_shown = -1;            /* what the scope's note last said: */
static uint32_t dsp_seq_shown;          /* the receiver ready, the DSP start-up's step */

/* ------------------------------------------------------------ the bands */

/* The band keys, in the stock screen's order (ui/band_popup.h). Each
 * remembers where it was left, as the stock band stacking register: the
 * last frequency and mode inside its range (GENE: anything outside the
 * others). The defaults are where a first press goes. */
static const struct band_key {
    const char *key, *name;             /* on the key; on the band/mode chip */
    uint32_t lo, hi;                    /* its range */
    uint32_t hz;                        /* the default */
    uint8_t mode;
} keys[UI_BAND_KEYS] = {
    { "1.8",      "160M",  1800000,   2000000,   1840000, RADIO_LSB },
    { "3.5",      "80M",   3500000,   4000000,   3700000, RADIO_LSB },
    { "7",        "40M",   7000000,   7300000,   7100000, RADIO_LSB },
    { "FM RADIO", "BC",    FM_LO,     FM_HI,   RADIO_UI_START_HZ, RADIO_WFM },
    { "10",       "30M",  10100000,  10150000,  10120000, RADIO_CW },
    { "14",       "20M",  14000000,  14350000,  14200000, RADIO_USB },
    { "18",       "17M",  18068000,  18168000,  18130000, RADIO_USB },
    { "AIR BAND", "AIR", 108000000, 137000000, 118100000, RADIO_AM },
    { "21",       "15M",  21000000,  21450000,  21250000, RADIO_USB },
    { "24",       "12M",  24890000,  24990000,  24950000, RADIO_USB },
    { "28",       "10M",  28000000,  29700000,  28500000, RADIO_USB },
    { "GENE",     "GENE",        0,         0,   9500000, RADIO_AM },
    { "50",       "6M",   50000000,  54000000,  50100000, RADIO_USB },
    { "144",      "2M",  144000000, 148000000, 145000000, RADIO_FM },
    { "430",      "70CM", 430000000, 450000000, 433000000, RADIO_FM },
};
#define KEY_GENE 11

static const char *const mode_names[RADIO_MODES] = {
    "LSB", "USB", "CW", "CW-R", "RTTY", "AM", "FM", "WFM",
    "DV", "DMR", "YSF", "P25", "M17", "NXDN-N", "NXDN", "TETRA", "POCSAG", "APRS", "ACARS", "VDL2",
};

int radio_ui_band_key(uint32_t hz)
{
    for (int i = 0; i < UI_BAND_KEYS; i++)
        if (i != KEY_GENE && hz >= keys[i].lo && hz <= keys[i].hi)
            return i;
    return KEY_GENE;
}

/* the stock firmware's mode for a frequency the user did not choose one
 * for: WFM in the FM broadcast band, AM in the air band, FM on V/UHF, else
 * LSB below 10 MHz and USB above */
static int default_mode(uint32_t hz)
{
    if (hz >= FM_LO && hz <= FM_HI)
        return RADIO_WFM;
    if (hz >= 108000000 && hz < 137000000)
        return RADIO_AM;
    if (hz >= 30000000)
        return RADIO_FM;
    return hz < 10000000 ? RADIO_LSB : RADIO_USB;
}

/* ------------------------------------------------------------ the radio */

static uint32_t tuned(void)             /* what the radio is (about to be) on */
{
    return radio_want_hz ? radio_want_hz : radio.hz ? radio.hz : radio_ui_start_hz();
}

static int tuned_mode(void)
{
    return radio_want_mode >= 0 ? radio_want_mode : radio.rx ? radio.mode : radio_ui_start_mode();
}

uint32_t radio_ui_start_hz(void)
{
    struct settings s;

    settings_get(&s);
    return s.hz && radio_can_tune(s.hz) ? s.hz : RADIO_UI_START_HZ;
}

int radio_ui_start_mode(void)
{
    struct settings s;
    uint32_t hz = radio_ui_start_hz();

    settings_get(&s);
    return s.mode && radio_mode_ok(s.mode - 1, hz) ? s.mode - 1 : default_mode(hz);
}

void radio_ui_remember(struct settings *s)
{
    int k = radio_ui_band_key(radio.hz);

    s->hz = radio.hz;
    s->mode = (uint8_t)(radio.mode + 1);
    s->band_hz[k] = radio.hz;
    s->band_mode[k] = (uint8_t)(radio.mode + 1);
}

/* The AF gain the AF knob turns: the headset's own while the headset
 * alone has the audio, as stock's (radio_af_is_bt) */
static int volume(void)
{
    if (radio_af_is_bt())
        return radio_want_bt_volume >= 0 ? radio_want_bt_volume : radio.bt_volume;
    return radio_want_volume >= 0 ? radio_want_volume : radio.volume;
}

/* ------------------------------------------------------------ TS */

/* The stock TS steps (its TS screen) [VM]; 8.33 kHz is 25/3 kHz, the air
 * band's channels. Each mode keeps its own, in SETTINGS.BIN; at first 1 kHz,
 * but FM 20 kHz and WFM 100 kHz as stock's, and the digital voice modes
 * 12.5 kHz, their channels (kept only for the 8 stock modes). TS off: 10 Hz. */
static const struct { const char *name; uint32_t num, den; } ts_steps[] = {
    { "0.1k", 100, 1 },     { "0.5k", 500, 1 },     { "1k", 1000, 1 },      { "5k", 5000, 1 },
    { "6.25k", 6250, 1 },   { "8.33k", 25000, 3 },  { "9k", 9000, 1 },      { "10k", 10000, 1 },
    { "12.5k", 12500, 1 },  { "20k", 20000, 1 },    { "25k", 25000, 1 },    { "50k", 50000, 1 },
    { "100k", 100000, 1 },
};
#define N_TS ((int)(sizeof ts_steps / sizeof ts_steps[0]))
#define TS_1K   2
#define TS_5K   3
#define TS_12K5 8
#define TS_20K  9
#define TS_100K 12

static int ts_index(int mode)           /* the mode's TS */
{
    struct settings s;

    settings_get(&s);
    if (mode >= 0 && mode < 8 && s.ts[mode] && s.ts[mode] <= N_TS)
        return s.ts[mode] - 1;
    if (RADIO_MODE_DV(mode))
        return TS_12K5;
    return mode == RADIO_FM ? TS_20K : mode == RADIO_WFM ? TS_100K : TS_1K;
}

static int ts_on(void)
{
    struct settings s;

    settings_get(&s);
    return !s.ts_off;
}

/* the MAIN dial's step in @mode, Hz (8.33 kHz: 8333) */
static uint32_t step_of(int mode)
{
    int i = ts_index(mode);

    return ts_on() ? ts_steps[i].num / ts_steps[i].den : 10;
}

/* @hz moved @cycles steps of @mode's: onto the step's grid first, so 8.33
 * kHz lands on the air band's channels (118.008.33) */
static int64_t step_from(uint32_t hz, int cycles, int mode, int fast)
{
    uint32_t num = 10, den = 1;
    int64_t k;

    if (ts_on()) {
        num = ts_steps[ts_index(mode)].num;
        den = ts_steps[ts_index(mode)].den;
    } else if (fast) {
        num = 100;
    }
    k = ((int64_t)hz * den + num / 2) / num + cycles;   /* the nearest, then on */
    return (k * num + den / 2) / den;
}

static void ts_toggle(void)
{
    struct settings s;

    settings_get(&s);
    s.ts_off = !s.ts_off;
    settings_set(&s);
}

static void ts_chosen(int i)
{
    struct settings s;
    int mode = tuned_mode();

    settings_get(&s);
    if (mode >= 0 && mode < 8)
        s.ts[mode] = (uint8_t)(i + 1);
    s.ts_off = 0;                       /* choosing a step means using it */
    settings_set(&s);
}

static const char *where_text(void);

static void open_ts_popup(void)
{
    static const char *names[N_TS];
    static char title[16];
    int mode = tuned_mode();

    for (int i = 0; i < N_TS; i++)
        names[i] = ts_steps[i].name;
    format(title, sizeof title, "TS (%s)", mode_names[mode]);
    ui_ts_popup_open(title, names, N_TS, ts_index(mode), where_text(), ts_chosen);
}

/* ------------------------------------------------------------ RIT */

static int rit_on_now(void)
{
    return radio_want_rit_on >= 0 ? radio_want_rit_on : radio.rit_on;
}

static int rit_now(void)
{
    return radio_want_rit != RADIO_RIT_NONE ? radio_want_rit : radio.rit;
}

/* MULTI pressed with RIT on: when, and whether it is still to act on */
static TickType_t multi_down;
static int multi_held;

/* where the receiver is: the station plus RIT */
static uint32_t rx_hz(void)
{
    return rit_on_now() ? (uint32_t)((int32_t)tuned() + rit_now()) : tuned();
}

static void rit_by(int clicks)
{
    int v = rit_now() + clicks * 10;

    radio_want_rit = v > RADIO_RIT_MAX ? RADIO_RIT_MAX : v < -RADIO_RIT_MAX ? -RADIO_RIT_MAX : v;
}

/* The next frequency the receiver covers from @hz going up (@up) or down;
 * 0 at the ends. Between the parts it covers it jumps the gap: 30 MHz to
 * 74.8 (drivers/radio.c radio_can_tune). */
static uint32_t covered(uint32_t hz, int up)
{
    static const uint32_t gap[][2] = { { 30000000, 74800000 } };

    if (radio_can_tune(hz))
        return hz;
    for (unsigned i = 0; i < sizeof gap / sizeof gap[0]; i++)
        if (hz >= gap[i][0] && hz < gap[i][1])
            return up ? gap[i][1] : gap[i][0] - 1;
    return 0;                           /* below 30 kHz, above 470 MHz */
}

/* @cycles detents of the MAIN dial. SSB, CW and RTTY go ten times faster
 * when the detents come less than 40 ms apart. The frequency stays on the
 * step's grid, the mode the same (drivers/radio.c radio_mode_ok: every mode
 * anywhere; the band keys are what change it). */
static void apply_vfo_bandplan(uint32_t hz);
static void apply_vfo_ctcss(int mode);

static void tune_by(int cycles)
{
    static TickType_t last;
    TickType_t now = xTaskGetTickCount();
    int mode = tuned_mode();
    uint32_t step = step_of(mode), hz = tuned();
    int64_t to;

    if (!cycles || !radio.rx)
        return;
    to = step_from(hz, cycles, mode, step == 10 && now - last < pdMS_TO_TICKS(40));
    last = now;
    if (to < 0)
        return;
    hz = covered((uint32_t)to, cycles > 0);
    if (!hz)
        return;
    if (!radio_mode_ok(mode, hz))
        mode = default_mode(hz);
    radio_request(hz, mode);
    apply_vfo_bandplan(hz);
    apply_vfo_ctcss(mode);
}

static int rf_gain(void)
{
    return radio_want_rf_gain >= 0 ? radio_want_rf_gain : radio.rf_gain;
}

static int clamp255(int v)
{
    return v < 0 ? 0 : v > 255 ? 255 : v;
}

static void volume_by(int steps)
{
    int v = clamp255(volume() + steps * 4);

    if (radio_af_is_bt())
        radio_want_bt_volume = v;
    else
        radio_want_volume = v;
}

/* ------------------------------------------------------------ AF/RF-SQL knob */

/* As the stock firmware: turning the knob moves the AF gain, and a box
 * beside it (ui/level_box.h) shows AF GAIN. Pushing it brings up RF GAIN
 * and SQL, SQL selected (the stock firmware selects RF GAIN; here SQL, as
 * asked); turning then moves the selected one, a tap on the other selects
 * that. When the box goes (KNOB_RF_MS without a turn, or another push),
 * the knob is back on AF. */
#define KNOB_AF_MS  2000
#define KNOB_RF_MS  3000
enum { KNOB_RF, KNOB_SQL };             /* the cells of the RF/SQL box, top down */

static int knob_rf_sql;                 /* the knob is on RF GAIN / SQL */
static int knob_item = KNOB_SQL;        /* which of the two it moves */

static int percent(int v)               /* 0..255 as the stock screen shows it */
{
    return v * 100 / 255;
}

static void knob_rf_sql_show(void);

static void knob_tapped(int item)
{
    knob_item = item;
    knob_rf_sql_show();
}

static void knob_rf_sql_show(void)
{
    struct ui_level_item items[2] = {
        [KNOB_RF]  = { "RF GAIN", percent(rf_gain()) },
        [KNOB_SQL] = { "SQL",     percent(radio.sql) },
    };

    ui_level_box_show(items, 2, knob_item, KNOB_RF_MS, knob_tapped);
}

static void knob_af_show(void)
{
    struct ui_level_item item = { "AF GAIN", percent(volume()) };

    ui_level_box_show(&item, 1, 0, KNOB_AF_MS, 0);
}

static void knob_turn(int steps)
{
    if (knob_rf_sql && !ui_level_box_is_open())
        knob_rf_sql = 0;                /* the box timed out: AF again */
    if (!knob_rf_sql) {
        volume_by(steps);
        knob_af_show();
    } else {
        if (knob_item == KNOB_RF)
            radio_want_rf_gain = clamp255(rf_gain() + steps * 4);
        else
            radio_sql(radio.sql + steps * 4);
        knob_rf_sql_show();
    }
}

static void knob_push(void)
{
    if (knob_rf_sql && ui_level_box_is_open()) {
        ui_level_box_hide();            /* a second push: back to AF */
        knob_rf_sql = 0;
        return;
    }
    knob_rf_sql = 1;
    knob_item = KNOB_SQL;
    knob_rf_sql_show();
}

/* ------------------------------------------------------------ MULTI popup */

/* What stock puts in the MULTI column, mode by mode (the stock screens in
 * the emulator, 2026-12-10). Most are transmit settings: they are kept
 * and saved, but do nothing while transmit is locked. */
enum { M_NONE, M_RF_POWER, M_MIC_GAIN, M_COMP, M_MONITOR, M_KEY_SPEED, M_CW_PITCH, M_TPF, M_BKIN_DELAY };

static const uint8_t multi_places[RADIO_MODES][UI_MULTI_PLACES] = {
    [RADIO_LSB]  = { M_RF_POWER, M_MIC_GAIN, M_COMP, M_MONITOR },
    [RADIO_USB]  = { M_RF_POWER, M_MIC_GAIN, M_COMP, M_MONITOR },
    [RADIO_CW]   = { M_RF_POWER, M_KEY_SPEED, M_CW_PITCH, M_BKIN_DELAY },
    [RADIO_CWR]  = { M_RF_POWER, M_KEY_SPEED, M_CW_PITCH, M_BKIN_DELAY },
    [RADIO_RTTY] = { M_RF_POWER, M_TPF, M_NONE, M_MONITOR },
    [RADIO_AM]   = { M_RF_POWER, M_MIC_GAIN, M_NONE, M_MONITOR },
    [RADIO_FM]   = { M_RF_POWER, M_MIC_GAIN, M_NONE, M_MONITOR },
    [RADIO_WFM]  = { M_RF_POWER, M_MIC_GAIN, M_NONE, M_MONITOR },
    [RADIO_DV]     = { M_RF_POWER, M_MIC_GAIN, M_NONE, M_MONITOR },
    [RADIO_DMR]    = { M_RF_POWER, M_MIC_GAIN, M_NONE, M_MONITOR },
    [RADIO_YSF]    = { M_RF_POWER, M_MIC_GAIN, M_NONE, M_MONITOR },
    [RADIO_P25]    = { M_RF_POWER, M_MIC_GAIN, M_NONE, M_MONITOR },
    [RADIO_M17]    = { M_RF_POWER, M_MIC_GAIN, M_NONE, M_MONITOR },
    [RADIO_NXDN48]   = { M_RF_POWER, M_MIC_GAIN, M_NONE, M_MONITOR },
    [RADIO_NXDN96]   = { M_RF_POWER, M_MIC_GAIN, M_NONE, M_MONITOR },
    [RADIO_TETRA] = { M_NONE, M_NONE, M_NONE, M_MONITOR },
    [RADIO_POCSAG] = { M_NONE, M_NONE, M_NONE, M_MONITOR },
    [RADIO_APRS] = { M_RF_POWER, M_NONE, M_NONE, M_MONITOR },
    [RADIO_ACARS] = { M_NONE, M_NONE, M_NONE, M_MONITOR },
    [RADIO_VDL2] = { M_NONE, M_NONE, M_NONE, M_MONITOR },
};

static struct ui_multi_item multi[UI_MULTI_PLACES];
static int multi_mode;                  /* the mode the open popup's places are for */

/* the settings, with stock's defaults when none are saved */
static void multi_settings(struct settings *s)
{
    settings_get(s);
    if (!s->multi_saved) {
        s->rf_power = 100, s->mic_gain = 50, s->comp = 5, s->monitor = 50;
        s->key_wpm = 20, s->tpf = 0, s->cw_pitch = 600;
    }
}

/* the band group RF POWER is shown for, as stock's "144M" */
static const char *power_band(uint32_t hz)
{
    return hz < 30000000 ? "HF" : hz < 74800000 ? "50M" : hz < 200000000 ? "144M" : "430M";
}

static void multi_values(void)
{
    struct settings s;

    multi_settings(&s);
    for (int k = 0; k < UI_MULTI_PLACES; k++) {
        struct ui_multi_item *it = &multi[k];

        it->left[0] = it->value[0] = 0;
        it->level = -1;
        it->amber = false;
        switch (multi_places[multi_mode][k]) {
        case M_NONE:
            it->name = 0;
            break;
        case M_RF_POWER:
            it->name = "RF POWER";
            format(it->left, sizeof it->left, "%s", power_band(tuned()));
            format(it->value, sizeof it->value, "%d%%", s.rf_power);
            it->level = s.rf_power;
            it->amber = true;
            break;
        case M_MIC_GAIN:
            it->name = "MIC GAIN";
            format(it->value, sizeof it->value, "%d%%", s.mic_gain);
            it->level = s.mic_gain;
            break;
        case M_COMP:
            it->name = "COMP";
            format(it->left, sizeof it->left, "OFF");
            format(it->value, sizeof it->value, "%d", s.comp);
            it->level = s.comp * 10;
            break;
        case M_MONITOR:
            it->name = "MONITOR";
            format(it->left, sizeof it->left, "OFF");
            format(it->value, sizeof it->value, "%d%%", s.monitor);
            it->level = s.monitor;
            break;
        case M_KEY_SPEED:
            it->name = "KEY SPEED";
            format(it->value, sizeof it->value, "%dWPM", s.key_wpm);
            it->level = (s.key_wpm - 6) * 100 / (48 - 6);
            break;
        case M_CW_PITCH:
            it->name = "CW PITCH";
            format(it->value, sizeof it->value, "%dHz", s.cw_pitch);
            it->level = (s.cw_pitch - 300) * 100 / (900 - 300);
            break;
        case M_BKIN_DELAY:              /* the CW keyer's (radio_key), dots */
            it->name = "BK-IN DELAY";
            format(it->value, sizeof it->value, "%d.%d", radio_key.delay10 / 10, radio_key.delay10 % 10);
            it->level = (radio_key.delay10 - 20) * 100 / (130 - 20);
            break;
        case M_TPF:
            it->name = "TPF";
            format(it->value, sizeof it->value, "%s", s.tpf ? "ON" : "OFF");
            break;
        }
    }
}

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* MULTI turned with place @k selected: stock's steps, 1 % (COMP 1, KEY
 * SPEED 1 WPM, CW PITCH 5 Hz), saved */
static void multi_adjust(int k, int steps)
{
    struct settings s;

    multi_settings(&s);
    switch (multi_places[multi_mode][k]) {
    case M_RF_POWER:  s.rf_power = clamp(s.rf_power + steps, 0, 100); break;
    case M_MIC_GAIN:  s.mic_gain = clamp(s.mic_gain + steps, 0, 100); break;
    case M_COMP:      s.comp = clamp(s.comp + steps, 0, 10); break;
    case M_MONITOR:   s.monitor = clamp(s.monitor + steps, 0, 100); break;
    case M_KEY_SPEED: s.key_wpm = clamp(s.key_wpm + steps, 6, 48); break;
    case M_CW_PITCH:  s.cw_pitch = clamp(s.cw_pitch + steps * 5, 300, 900); break;
    case M_TPF:       s.tpf = !s.tpf; break;
    case M_BKIN_DELAY:
        radio_key.delay10 = clamp(radio_key.delay10 + steps, 20, 130);
        radio_ui_keyer_save();
        multi_values();
        return;
    default:          return;
    }
    s.multi_saved = 1;
    settings_set(&s);
    radio_mic_gain = s.mic_gain;        /* to the DSP (radio.c, mic_word) */
    radio_comp_level = s.comp;          /* and COMP's level (comp_word) */
    radio_tx_power = s.rf_power;        /* the drive (radio.c tx_drive_of, issue #14) */
    radio_key.wpm = s.key_wpm;          /* the keyer (radio.c radio_key_poll) */
    radio_key.pitch = s.cw_pitch;
    multi_values();
}

void radio_ui_keyer_save(void)
{
    struct settings s;

    settings_get(&s);
    s.keyer_saved = 1;
    s.key_type = (uint8_t)radio_key.type;
    s.key_reverse = (uint8_t)radio_key.reverse;
    s.key_iambic_a = (uint8_t)radio_key.iambic_a;
    s.key_ratio = (uint8_t)radio_key.ratio10;
    s.key_rise = (uint8_t)radio_key.rise_ms;
    s.key_side = (uint8_t)radio_key.side;
    s.key_bkin = (uint8_t)radio_key.bkin;
    s.key_delay = (uint8_t)radio_key.delay10;
    settings_set(&s);
}

static void open_multi_popup(void)
{
    multi_mode = tuned_mode();
    multi_values();
    ui_multi_popup_open(multi, multi_adjust);
}

/* ------------------------------------------------- mode and filter popups */

static struct ui_mode_item modes[RADIO_MODES + 4] = {
    { "LSB", "SSB", false }, { "USB", "SSB", false }, { "CW", 0, false }, { "CW-R", 0, false },
    { "RTTY", "FSK", false }, { "AM", 0, false }, { "FM", 0, false }, { "WFM", "BC", false },
    /* page 2: the digital voice modes (our DSP program's) */
    { "DV", "D-STAR", false }, { "DMR", 0, false }, { "YSF", "C4FM", false }, { "P25", 0, false },
    { "M17", 0, false }, { "NXDN-N", "4800", false }, { "NXDN", "9600", false }, { "TETRA", "TMO/DMO", false },
    /* page 3: data, aviation, Wi-Fi & HF FT8/FT4 USB-D modes */
    { "POCSAG", "ALPHANUM", false },
    { "APRS", "1200/OSM", false },
    { "ACARS", "131.725", false },
    { "VDL2", "136.975", false },
    { "MMDVM", "Wi-Fi", true },
    { "MESHCORE", "LoRa 868", true },
    { "FT8", "15s USB-D", true },
    { "FT4", "7.5s USB-D", true },
};
/* "2.4k", "2.65k", "500": a filter's width */
static const char *bw_text(int hz)
{
    static char text[8];

    if (hz >= 1000 && hz % 100 == 0)
        lv_snprintf(text, sizeof text, "%d.%dk", hz / 1000, hz % 1000 / 100);
    else if (hz >= 1000)
        lv_snprintf(text, sizeof text, "%d.%02dk", hz / 1000, hz % 1000 / 10);
    else
        lv_snprintf(text, sizeof text, "%d", hz);
    return text;
}

static int agc_now(void)
{
    return radio_want_agc >= 0 ? radio_want_agc : radio.agc;
}

/* "40M  7.100.000": the band and the frequency, top right in the popups */
static const char *where_text(void)
{
    static char where[32];
    uint32_t hz = tuned();

    format(where, sizeof where, "%s  %lu.%03lu.%03lu", keys[radio_ui_band_key(hz)].name,
           (unsigned long)(hz / 1000000), (unsigned long)(hz / 1000 % 1000),
           (unsigned long)(hz % 1000));
    return where;
}

static void mode_chosen(int mode)
{
    uint32_t hz = tuned();

    if (mode == RADIO_MODES) {
        ui_popup_close();
        menu_ui_open_dvgw();
        return;
    }
    if (mode == RADIO_MODES + 1) {
        ui_popup_close();
        menu_ui_open_meshcore();
        return;
    }
    if (mode == RADIO_MODES + 2 || mode == RADIO_MODES + 3) {
        ui_popup_close();
        ft8_panel_open(mode == RADIO_MODES + 3);
        ui_layout_update();
        return;
    }
    if (ft8_is_active())
        ft8_panel_close();
    if (mode == RADIO_APRS && tuned_mode() != RADIO_APRS) {
        hz = 144800000u;                /* EU APRS 144.800 MHz (freely tunable afterwards) */
        mem_clear_active();
    } else if (mode == RADIO_POCSAG && tuned_mode() != RADIO_POCSAG) {
        hz = 173525000u;                /* POCSAG 173.525 MHz (freely tunable afterwards) */
        mem_clear_active();
    } else if (mode == RADIO_ACARS && tuned_mode() != RADIO_ACARS) {
        hz = 131725000u;                /* EU ACARS primary 131.725 MHz */
        mem_clear_active();
    } else if (mode == RADIO_VDL2 && tuned_mode() != RADIO_VDL2) {
        hz = 136975000u;                /* Global VDL2 CSC 136.975 MHz */
        mem_clear_active();
    }
    radio_request(hz, mode);
    apply_vfo_ctcss(mode);
}

/* the modes: those the radio can do at this frequency */
static void open_mode_popup(void)
{
    for (int i = 0; i < RADIO_MODES; i++)
        modes[i].enabled = radio_mode_ok(i, tuned());
    modes[RADIO_MODES].enabled = true;
    modes[RADIO_MODES + 1].enabled = true;
    modes[RADIO_MODES + 2].enabled = dsp_from_sd != 0;
    modes[RADIO_MODES + 3].enabled = dsp_from_sd != 0;
    int cur_m = tuned_mode();
    if (ft8_is_active()) {
        struct ft8_state_snap fst;
        ft8_get_state(&fst);
        cur_m = fst.is_ft4 ? (RADIO_MODES + 3) : (RADIO_MODES + 2);
    }
    ui_mode_popup_open(modes, RADIO_MODES + 4, cur_m, where_text(), mode_chosen);
}

/* The filter popup (ui/filter_popup.h): the filter of the mode the radio
 * is in, as radio.c keeps it, and the graph's range for the mode */
static void filter_view(struct ui_filter_view *v)
{
    int mode = radio.mode;
    struct radio_filter_range r;
    struct radio_filter f, f0;

    radio_filter_range(mode, &r);
    radio_filter_get(mode, &f);
    f0 = f;
    f0.pbt1 = f0.pbt2 = 0;
    radio_filter_edges(mode, &f, &v->lo, &v->hi);
    radio_filter_edges(mode, &f0, &v->lo0, &v->hi0);
    v->mode = mode_names[mode];
    v->hz = f.hz;
    v->pbt[0] = f.pbt1;
    v->pbt[1] = f.pbt2;
    v->soft = f.soft;
    v->min_hz = r.min_hz;
    v->max_hz = r.max_hz;
    v->step_hz = r.step_hz;
    v->pbt_max = r.pbt_max;
    v->pbt_step = r.pbt_step;
    v->shape = r.shape;
    v->presets = r.presets < UI_FILTER_PRESETS ? r.presets : UI_FILTER_PRESETS;
    for (int i = 0; i < v->presets; i++)
        v->preset[i] = r.preset[i];
    /* the audio the passband can be in: SSB to 6 kHz, CW 4, RTTY 5; AM
     * and FM about the carrier, wider where the PBT or FM's width can
     * take it further (our DSP) */
    switch (mode) {
    case RADIO_CW: case RADIO_CWR: v->axis_lo = 0, v->axis_hi = 4000; break;
    case RADIO_RTTY: v->axis_lo = 0, v->axis_hi = 5000; break;
    case RADIO_AM: v->axis_hi = r.pbt_max ? 10000 : 6000, v->axis_lo = -v->axis_hi; break;
    case RADIO_FM: v->axis_hi = r.step_hz ? 20000 : 10000, v->axis_lo = -v->axis_hi; break;
    case RADIO_LSB: case RADIO_USB: v->axis_lo = 0, v->axis_hi = 6000; break;
    default: v->axis_lo = -10000, v->axis_hi = 10000; break;
    }
}

/* a change in the popup: to radio.c (which sends it), the settings, and
 * back to the popup as it now is */
static void filter_set(int hz, int pbt1, int pbt2, bool soft)
{
    int mode = radio.mode;
    struct radio_filter f = { (uint16_t)hz, (int16_t)pbt1, (int16_t)pbt2, (uint8_t)soft };
    struct ui_filter_view v;
    struct settings s;

    radio_filter_put(mode, &f);
    radio_filter_get(mode, &f);
    if (mode < 8) {
        settings_get(&s);
        s.filter_hz[mode] = f.hz;
        s.filter_pbt1[mode] = f.pbt1;
        s.filter_pbt2[mode] = f.pbt2;
        s.filter_soft[mode] = f.soft;
        settings_set(&s);
    }
    filter_view(&v);
    ui_filter_popup_refresh(&v);
}

/* none while the radio is not receiving, and none in WFM */
static void open_filter_popup(void)
{
    static const struct ui_filter_cbs cbs = { filter_set };
    struct ui_filter_view v;
    struct radio_filter f;

    if (!radio.rx || !radio_func_ok(RADIO_FUNC_FILTER, radio.mode) || !radio_filter_get(radio.mode, &f))
        return;
    filter_view(&v);
    ui_filter_popup_open(&v, where_text(), &cbs);
}

/* ------------------------------------------------------------ FUNC popup */

/* the tiles: in analog modes P.AMP, NB, NR, NOTCH, COMP/BK-IN, DUP, OFFSET;
 * in digital voice modes P.AMP, CALL, HISTORY, DUP, OFFSET, TX TG/DG-ID/CAN,
 * TX CC/NAC/RAN, and DMR GRP/PRV */
enum { F_PREAMP, F_NB, F_NR, F_NOTCH, F_COMP, F_CALL, F_HISTORY, F_BKIN,
       F_DUP, F_OFFSET, F_TONE, F_DV_TG, F_DV_OPT, F_DV_TYPE, F_COUNT };
static const char *const preamp_names[RADIO_PREAMPS] = { "P.AMP1", "P.AMP2", "OFF", "ATT" };
static int func_state[F_COUNT];         /* what the popup shows */
static int func_tiles[UI_FUNC_MAX], func_n;     /* the popup's tiles: F_* */

/* 50 standard EIA/TIA CTCSS sub-audible tones in 0.1 Hz */
static const uint16_t ctcss_tones[50] = {
     670,  693,  719,  744,  770,  797,  825,  854,  885,  915,
     948,  974, 1000, 1035, 1072, 1109, 1148, 1188, 1230, 1273,
    1318, 1365, 1413, 1462, 1514, 1567, 1598, 1622, 1655, 1679,
    1713, 1738, 1773, 1799, 1835, 1862, 1899, 1928, 1966, 1995,
    2035, 2065, 2107, 2181, 2257, 2291, 2336, 2418, 2503, 2541,
};

static void apply_vfo_ctcss(int mode)
{
    struct settings s;

    if (mem_active() >= 0)
        return;
    settings_get(&s);
    if (mode == RADIO_FM && s.fm_ctcss_mode) {
        uint16_t thz = s.fm_ctcss_hz ? s.fm_ctcss_hz : 885u;
        radio_set_ctcss((s.fm_ctcss_mode & 1) ? thz : 0, (s.fm_ctcss_mode & 2) ? thz : 0);
    } else {
        radio_set_ctcss(0, 0);
    }
}

static uint32_t vfo_offset_for_hz(const struct settings *s, uint32_t hz)
{
    if (hz >= 400000000u)
        return s->vfo_dup_uhf_hz ? s->vfo_dup_uhf_hz : 7600000u;
    if (hz >= 140000000u && hz < 200000000u)
        return s->vfo_dup_vhf_hz ? s->vfo_dup_vhf_hz : 600000u;
    if (s->vfo_dup_hz)
        return s->vfo_dup_hz;
    return radio_default_offset(hz);
}

static uint32_t vfo_offset_now(const struct settings *s)
{
    if (mem_active() >= 0 && radio.dup_offset_hz)
        return radio.dup_offset_hz;
    return vfo_offset_for_hz(s, tuned());
}

/* VHF 2 m auto band-plan (144..145.575 simplex, 145.600..145.775 DUP- 600 kHz,
 * >145.775 simplex); UHF keeps manual DUP with 7.6 MHz default offset. */
static void apply_vfo_bandplan(uint32_t hz)
{
    struct settings s;
    uint32_t off;
    int dup;

    if (mem_active() >= 0)
        return;
    settings_get(&s);
    off = vfo_offset_for_hz(&s, hz);
    if (hz >= 144000000u && hz <= 148000000u) {
        dup = (hz >= 145600000u && hz <= 145775000u) ? RADIO_DUP_MINUS : RADIO_DUP_OFF;
    } else {
        dup = s.vfo_dup <= RADIO_DUP_PLUS ? s.vfo_dup : RADIO_DUP_OFF;
    }
    radio_set_dup(dup, off, 0);
}

static void fmt_offset(char *out, int sz, uint32_t hz)
{
    if (hz >= 1000000u)
        lv_snprintf(out, (size_t)sz, "%lu.%02luM", (unsigned long)(hz / 1000000u),
                    (unsigned long)(hz % 1000000u / 10000u));
    else
        lv_snprintf(out, (size_t)sz, "%luk", (unsigned long)(hz / 1000u));
}

static uint32_t parse_uint(const char *t)
{
    uint32_t v = 0;

    if (!t)
        return 0;
    while (*t >= '0' && *t <= '9') {
        v = v * 10u + (uint32_t)(*t - '0');
        t++;
    }
    return v;
}

static void on_offset_done(const char *t)
{
    struct settings s;
    uint32_t khz = parse_uint(t);
    uint32_t hz = khz ? khz * 1000u : 0u;
    uint32_t f = tuned();

    if (hz > 50000000u)
        hz = 50000000u;
    mem_clear_active();
    settings_get(&s);
    if (f >= 400000000u)
        s.vfo_dup_uhf_hz = hz;
    else if (f >= 140000000u && f < 200000000u)
        s.vfo_dup_vhf_hz = hz;
    else
        s.vfo_dup_hz = hz;
    settings_set(&s);
    radio_set_dup(radio.dup == RADIO_DUP_SPLIT ? RADIO_DUP_OFF : radio.dup,
                  hz ? hz : radio_default_offset(f), 0);
    if (hz) {
        char msg[32], ob[12];
        fmt_offset(ob, sizeof ob, hz);
        lv_snprintf(msg, sizeof msg, "Decalage VFO: %s", ob);
        menu_ui_note(msg);
    } else {
        menu_ui_note("Decalage VFO: AUTO bande");
    }
    radio_ui_update();
}

static void on_dv_tg_done(const char *t)
{
    struct settings s;
    uint32_t v = parse_uint(t);
    int m = tuned_mode();
    char msg[32];

    mem_clear_active();
    settings_get(&s);
    if (m == RADIO_DMR) {
        if (v < 1 || v > 16777215u)
            v = 91u;
        s.dmr_tx_tg = v;
        lv_snprintf(msg, sizeof msg, "DMR TX TG: %lu", (unsigned long)v);
    } else if (m == RADIO_P25) {
        if (v < 1 || v > 65535u)
            v = 1u;
        s.p25_tx_tg = (uint16_t)v;
        lv_snprintf(msg, sizeof msg, "P25 TX TG: %lu", (unsigned long)v);
    } else if (m == RADIO_NXDN48 || m == RADIO_NXDN96) {
        if (v < 1 || v > 65535u)
            v = 1u;
        s.nxdn_tx_tg = (uint16_t)v;
        lv_snprintf(msg, sizeof msg, "NXDN TX TG: %lu", (unsigned long)v);
    } else if (m == RADIO_YSF) {
        if (v > 99u)
            v = 0u;
        s.ysf_tx_dgid = (uint8_t)v;
        lv_snprintf(msg, sizeof msg, "YSF TX DG-ID: %02lu", (unsigned long)v);
    } else if (m == RADIO_M17) {
        if (v > 15u)
            v = 0u;
        s.m17_tx_can = (uint8_t)v;
        lv_snprintf(msg, sizeof msg, "M17 TX CAN: %lu", (unsigned long)v);
    } else {
        return;
    }
    settings_set(&s);
    menu_ui_note(msg);
    radio_ui_update();
}

static void on_dv_opt_done(const char *t)
{
    struct settings s;
    uint32_t v = parse_uint(t);
    int m = tuned_mode();
    char msg[32];

    mem_clear_active();
    settings_get(&s);
    if (m == RADIO_DMR) {
        if (v > 15u)
            v = 1u;
        s.dmr_tx_cc = (uint8_t)(v + 1u);
        lv_snprintf(msg, sizeof msg, "DMR TX CC: %lu", (unsigned long)v);
    } else if (m == RADIO_NXDN48 || m == RADIO_NXDN96) {
        if (v > 63u)
            v = 1u;
        s.nxdn_tx_ran = (uint8_t)(v + 1u);
        lv_snprintf(msg, sizeof msg, "NXDN TX RAN: %lu", (unsigned long)v);
    } else {
        return;
    }
    settings_set(&s);
    menu_ui_note(msg);
    radio_ui_update();
}

static void func_item(int i, struct ui_func_item *it)
{
    static const char *const names[F_COUNT] = {
        "P.AMP", "NB", "NR", "NOTCH", "COMP", "CALL", "HISTORY", "BK-IN",
        "DUP", "OFFSET", "TONE", "TX TG", "TX CC", "TYPE"
    };
    static char comp[8], dup_v[12], off_v[12], tone_v[12], tg_v[12], opt_v[12];
    static const int func[F_NOTCH + 1] = { RADIO_FUNC_PREAMP, RADIO_FUNC_NB, RADIO_FUNC_NR,
                                           RADIO_FUNC_NOTCH };
    static char count[8];
    int v = func_state[i];
    int m = tuned_mode();

    it->name = i == F_PREAMP && v == RADIO_ATT ? "ATT" : names[i];
    if (i == F_DUP) {
        static const char *const dn[4] = { "OFF", "DUP-", "DUP+", "SPLIT" };
        int d = radio.dup >= 0 && radio.dup <= 3 ? radio.dup : 0;

        it->enabled = radio.rx && m != RADIO_TETRA && m != RADIO_WFM;
        lv_snprintf(dup_v, sizeof dup_v, "%s", dn[d]);
        it->value = dup_v;
        it->on = d != RADIO_DUP_OFF;
        return;
    }
    if (i == F_OFFSET) {
        struct settings s;

        settings_get(&s);
        it->enabled = radio.rx && m != RADIO_TETRA && m != RADIO_WFM;
        fmt_offset(off_v, sizeof off_v, vfo_offset_now(&s));
        it->value = off_v;
        it->on = radio.dup == RADIO_DUP_MINUS || radio.dup == RADIO_DUP_PLUS;
        return;
    }
    if (i == F_TONE) {
        struct settings s;
        uint16_t thz;
        int cm;

        settings_get(&s);
        if (mem_active() >= 0) {
            cm = (radio.ctcss_tx_hz ? 1 : 0) | (radio.ctcss_rx_hz ? 2 : 0);
            thz = radio.ctcss_tx_hz ? radio.ctcss_tx_hz : (radio.ctcss_rx_hz ? radio.ctcss_rx_hz : 885u);
        } else {
            cm = s.fm_ctcss_mode & 3;
            thz = s.fm_ctcss_hz ? s.fm_ctcss_hz : 885u;
        }
        it->enabled = radio.rx && m == RADIO_FM && dsp_from_sd;
        it->on = cm != 0;
        if (cm == 0)
            lv_snprintf(tone_v, sizeof tone_v, "OFF");
        else
            lv_snprintf(tone_v, sizeof tone_v, "%s %u.%u",
                        cm == 1 ? "TX" : cm == 2 ? "RX" : "TS",
                        (unsigned)(thz / 10u), (unsigned)(thz % 10u));
        it->value = tone_v;
        return;
    }
    if (i == F_DV_TG) {
        struct settings s;

        settings_get(&s);
        it->enabled = true;
        it->on = true;
        if (m == RADIO_DMR) {
            uint32_t tg = s.dmr_tx_tg ? s.dmr_tx_tg : 91u;
            it->name = "TX TG";
            lv_snprintf(tg_v, sizeof tg_v, "%lu", (unsigned long)tg);
        } else if (m == RADIO_P25) {
            uint32_t tg = s.p25_tx_tg ? s.p25_tx_tg : 1u;
            it->name = "TX TG";
            lv_snprintf(tg_v, sizeof tg_v, "%lu", (unsigned long)tg);
        } else if (m == RADIO_NXDN48 || m == RADIO_NXDN96) {
            uint32_t tg = s.nxdn_tx_tg ? s.nxdn_tx_tg : 1u;
            it->name = "TX TG";
            lv_snprintf(tg_v, sizeof tg_v, "%lu", (unsigned long)tg);
        } else if (m == RADIO_YSF) {
            it->name = "DG-ID";
            lv_snprintf(tg_v, sizeof tg_v, "%02u", (unsigned)(s.ysf_tx_dgid <= 99 ? s.ysf_tx_dgid : 0));
        } else {                        /* M17 */
            it->name = "TX CAN";
            lv_snprintf(tg_v, sizeof tg_v, "%u", (unsigned)(s.m17_tx_can & 15));
        }
        it->value = tg_v;
        return;
    }
    if (i == F_DV_OPT) {
        struct settings s;

        settings_get(&s);
        it->enabled = true;
        it->on = true;
        if (m == RADIO_DMR) {
            unsigned cc = s.dmr_tx_cc ? (unsigned)((s.dmr_tx_cc - 1) & 15) : 1u;
            it->name = "TX CC";
            lv_snprintf(opt_v, sizeof opt_v, "CC %u", cc);
        } else if (m == RADIO_P25) {
            unsigned nac = s.p25_tx_nac ? (unsigned)(s.p25_tx_nac & 0x0FFFu) : 0x293u;
            it->name = "TX NAC";
            lv_snprintf(opt_v, sizeof opt_v, "%03X", nac);
        } else {                        /* NXDN */
            unsigned ran = s.nxdn_tx_ran ? (unsigned)((s.nxdn_tx_ran - 1) & 63) : 1u;
            it->name = "TX RAN";
            lv_snprintf(opt_v, sizeof opt_v, "RAN %u", ran);
        }
        it->value = opt_v;
        return;
    }
    if (i == F_DV_TYPE) {
        struct settings s;
        static char ts_v[12];

        settings_get(&s);
        it->name = "TS/APP";
        lv_snprintf(ts_v, sizeof ts_v, "TS%d %s", s.dmr_tx_ts ? 2 : 1,
                    s.dmr_tx_priv ? "PRV" : "GRP");
        it->value = ts_v;
        it->on = (s.dmr_tx_ts != 0) || (s.dmr_tx_priv != 0);
        it->enabled = true;
        return;
    }
    if (i == F_CALL) {
        it->enabled = true;
        it->value = call_ui_show_name(v);
        it->on = v != CALL_SHOW_OFF;
        return;
    }
    if (i == F_COMP) {                  /* SSB's, with our DSP (as stock's: SSB only) */
        struct settings s;

        settings_get(&s);
        it->enabled = radio.rx && dsp_from_sd && (radio.mode == RADIO_LSB || radio.mode == RADIO_USB);
        if (v)
            lv_snprintf(comp, sizeof comp, "ON %d", s.comp);
        it->value = v ? comp : "OFF";
        it->on = v;
        return;
    }
    if (i == F_BKIN) {                  /* CW, our DSP's keyer: semi break-in */
        it->enabled = radio.rx && dsp_from_sd;
        it->value = v ? "BK-IN" : "OFF";
        it->on = v;
        return;
    }
    if (i == F_HISTORY) {
        lv_snprintf(count, sizeof count, "%d", call_log_count());
        it->enabled = true;
        it->value = count;
        it->on = false;
        return;
    }
    it->enabled = radio.rx && radio_func_ok(func[i], radio.mode);
    if (i == F_PREAMP) {
        if (radio_band_is_vuhf()) {
            it->name = "P.AMP";
            it->value = v <= RADIO_PAMP2 ? "ON" : "OFF";
            it->on = v <= RADIO_PAMP2;
        } else {
            it->value = preamp_names[v];
            it->on = v != RADIO_PAMP_OFF;
        }
    } else {
        it->value = v ? (i == F_NOTCH ? "AUTO" : "ON") : "OFF";
        it->on = v;
    }
}

/* a touch steps the function on; the radio task carries it out */
static void func_tapped(int tile)
{
    struct ui_func_item it;
    int i = func_tiles[tile];

    if (i == F_HISTORY) {
        call_ui_history_open();         /* closes the popup */
        return;
    }
    if (i == F_DUP) {
        struct settings s;
        int next = radio.dup == RADIO_DUP_OFF ? RADIO_DUP_MINUS
                 : radio.dup == RADIO_DUP_MINUS ? RADIO_DUP_PLUS : RADIO_DUP_OFF;

        mem_clear_active();
        settings_get(&s);
        s.vfo_dup = (uint8_t)next;
        settings_set(&s);
        radio_set_dup(next, vfo_offset_for_hz(&s, tuned()), 0);
        func_item(i, &it);
        ui_func_popup_set(tile, &it);
        for (int t = 0; t < func_n; t++)
            if (func_tiles[t] == F_OFFSET) {
                func_item(F_OFFSET, &it);
                ui_func_popup_set(t, &it);
            }
        radio_ui_update();
        return;
    }
    if (i == F_OFFSET) {
        struct settings s;
        char init[12];

        settings_get(&s);
        lv_snprintf(init, sizeof init, "%lu", (unsigned long)(vfo_offset_now(&s) / 1000u));
        ui_popup_close();
        ui_entry_open("DECALAGE kHz (0=AUTO)", UI_ENTRY_DIGITS, init, 5, on_offset_done);
        return;
    }
    if (i == F_TONE) {
        struct settings s;
        uint16_t thz;

        mem_clear_active();
        settings_get(&s);
        s.fm_ctcss_mode = (uint8_t)((s.fm_ctcss_mode + 1) & 3);
        thz = s.fm_ctcss_hz ? s.fm_ctcss_hz : 885u;
        if (!s.fm_ctcss_hz)
            s.fm_ctcss_hz = thz;
        settings_set(&s);
        apply_vfo_ctcss(RADIO_FM);
        func_item(i, &it);
        ui_func_popup_set(tile, &it);
        radio_ui_update();
        return;
    }
    if (i == F_DV_TG) {
        struct settings s;
        char init[12];
        int m = tuned_mode();
        const char *title = "TX TG";
        int maxd = 8;

        settings_get(&s);
        if (m == RADIO_DMR) {
            title = "DMR TX TG (1..16777215)";
            lv_snprintf(init, sizeof init, "%lu", (unsigned long)(s.dmr_tx_tg ? s.dmr_tx_tg : 91u));
            maxd = 8;
        } else if (m == RADIO_P25) {
            title = "P25 TX TG (1..65535)";
            lv_snprintf(init, sizeof init, "%u", (unsigned)(s.p25_tx_tg ? s.p25_tx_tg : 1u));
            maxd = 5;
        } else if (m == RADIO_NXDN48 || m == RADIO_NXDN96) {
            title = "NXDN TX TG (1..65535)";
            lv_snprintf(init, sizeof init, "%u", (unsigned)(s.nxdn_tx_tg ? s.nxdn_tx_tg : 1u));
            maxd = 5;
        } else if (m == RADIO_YSF) {
            title = "YSF TX DG-ID (0..99)";
            lv_snprintf(init, sizeof init, "%u", (unsigned)(s.ysf_tx_dgid <= 99 ? s.ysf_tx_dgid : 0));
            maxd = 2;
        } else {
            title = "M17 TX CAN (0..15)";
            lv_snprintf(init, sizeof init, "%u", (unsigned)(s.m17_tx_can & 15));
            maxd = 2;
        }
        ui_popup_close();
        ui_entry_open(title, UI_ENTRY_DIGITS, init, maxd, on_dv_tg_done);
        return;
    }
    if (i == F_DV_OPT) {
        struct settings s;
        int m = tuned_mode();

        settings_get(&s);
        if (m == RADIO_P25) {
            static const uint16_t nacs[] = { 0x293, 0x001, 0x100, 0x200, 0x300, 0xF7E };
            uint16_t cur = s.p25_tx_nac ? (s.p25_tx_nac & 0x0FFFu) : 0x293u;
            int idx = 0;

            for (unsigned k = 0; k < sizeof nacs / sizeof nacs[0]; k++)
                if (nacs[k] == cur)
                    idx = (int)((k + 1) % (sizeof nacs / sizeof nacs[0]));
            mem_clear_active();
            s.p25_tx_nac = nacs[idx];
            settings_set(&s);
            func_item(i, &it);
            ui_func_popup_set(tile, &it);
            return;
        } else {
            char init[8];
            const char *title = m == RADIO_DMR ? "DMR TX CC (0..15)" : "NXDN TX RAN (0..63)";
            unsigned cur = m == RADIO_DMR
                ? (s.dmr_tx_cc ? (unsigned)((s.dmr_tx_cc - 1) & 15) : 1u)
                : (s.nxdn_tx_ran ? (unsigned)((s.nxdn_tx_ran - 1) & 63) : 1u);

            lv_snprintf(init, sizeof init, "%u", cur);
            ui_popup_close();
            ui_entry_open(title, UI_ENTRY_DIGITS, init, 2, on_dv_opt_done);
            return;
        }
    }
    if (i == F_DV_TYPE) {
        struct settings s;
        int st;

        mem_clear_active();
        settings_get(&s);
        /* Cycle: TS1 GRP -> TS2 GRP -> TS1 PRV -> TS2 PRV */
        st = ((s.dmr_tx_priv ? 2 : 0) | (s.dmr_tx_ts ? 1 : 0));
        st = (st + 1) & 3;
        s.dmr_tx_ts = (uint8_t)(st & 1);
        s.dmr_tx_priv = (uint8_t)((st >> 1) & 1);
        settings_set(&s);
        func_item(i, &it);
        ui_func_popup_set(tile, &it);
        radio_ui_update();
        return;
    }
    if (i == F_CALL) {
        func_state[i] = (func_state[i] + 1) % CALL_SHOW_N;
        call_ui_set_show(func_state[i]);
    } else if (i == F_PREAMP) {
        if (radio_band_is_vuhf())
            func_state[i] = func_state[i] <= RADIO_PAMP2 ? RADIO_PAMP_OFF : RADIO_PAMP1;
        else
            func_state[i] = (func_state[i] + 1) % RADIO_PREAMPS;
        radio_want_preamp = func_state[i];
    } else {
        func_state[i] = !func_state[i];
        if (i == F_NB)
            radio_want_nb = func_state[i];
        else if (i == F_NR)
            radio_want_nr = func_state[i];
        else if (i == F_NOTCH)
            radio_want_notch = func_state[i];
        else if (i == F_COMP) {
            struct settings s;

            settings_get(&s);
            s.comp_on = (uint8_t)func_state[i];
            settings_set(&s);
            radio_comp_on = func_state[i];      /* to the DSP (radio.c comp_word) */
        } else if (i == F_BKIN) {
            radio_key.bkin = func_state[i];     /* radio.c radio_key_poll */
            radio_ui_keyer_save();
        }
    }
    func_item(i, &it);
    ui_func_popup_set(tile, &it);
}

/* ---- 50-tone CTCSS frequency selector popup (opened by long-press on TONE) ---- */
static lv_obj_t *ctcss_card, *ctcss_tabs[4], *ctcss_btns[15];
static int ctcss_page, ctcss_nbtns;

static void ctcss_closed(void)
{
    ctcss_card = 0;
    ctcss_nbtns = 0;
    for (int i = 0; i < 4; i++)
        ctcss_tabs[i] = 0;
}

static void ctcss_pick(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    struct settings s;
    char msg[32];

    if (idx < 0 || idx >= 50)
        return;
    mem_clear_active();
    settings_get(&s);
    s.fm_ctcss_hz = ctcss_tones[idx];
    if (!s.fm_ctcss_mode)
        s.fm_ctcss_mode = 1;            /* activate TX CTCSS if previously OFF */
    settings_set(&s);
    apply_vfo_ctcss(RADIO_FM);
    ui_popup_close();
    lv_snprintf(msg, sizeof msg, "CTCSS %u.%u Hz (%s)",
                (unsigned)(s.fm_ctcss_hz / 10u), (unsigned)(s.fm_ctcss_hz % 10u),
                s.fm_ctcss_mode == 1 ? "TX" : s.fm_ctcss_mode == 2 ? "RX" : "TX+RX");
    menu_ui_note(msg);
    radio_ui_update();
}

static void ctcss_show_page(int p)
{
    struct settings s;
    uint16_t cur;
    int start = p * 14, cnt = 50 - start;

    if (cnt > 14)
        cnt = 14;
    settings_get(&s);
    cur = s.fm_ctcss_hz ? s.fm_ctcss_hz : 885u;
    for (int i = 0; i < ctcss_nbtns; i++)
        lv_obj_delete(ctcss_btns[i]);
    ctcss_nbtns = 0;
    ctcss_page = p;
    for (int i = 0; i < cnt; i++) {
        int idx = start + i;
        int col = i % 5, row = i / 5;
        lv_obj_t *b = ui_box(ctcss_card, 12 + col * 88, 46 + row * 40, 82, 34);
        char lbl[10];

        ui_tile_style(b, ctcss_tones[idx] == cur ? UI_TILE_CYAN : UI_TILE_NORMAL);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(b, ctcss_pick, LV_EVENT_CLICKED, (void *)(intptr_t)idx);
        lv_snprintf(lbl, sizeof lbl, "%u.%u", (unsigned)(ctcss_tones[idx] / 10u),
                    (unsigned)(ctcss_tones[idx] % 10u));
        lv_obj_center(ui_text(b, &ui_font_bold_16, UI_FG, lbl));
        ctcss_btns[ctcss_nbtns++] = b;
    }
    for (int i = 0; i < 4; i++)
        ui_tile_style(ctcss_tabs[i], i == p ? UI_TILE_CYAN : UI_TILE_NORMAL);
}

static void ctcss_on_tab(lv_event_t *e)
{
    int p = (int)(intptr_t)lv_event_get_user_data(e);

    if (p != ctcss_page)
        ctcss_show_page(p);
}

static void open_ctcss_popup(void)
{
    struct settings s;
    uint16_t cur;
    int cur_page = 0;

    settings_get(&s);
    cur = s.fm_ctcss_hz ? s.fm_ctcss_hz : 885u;
    for (int i = 0; i < 50; i++)
        if (ctcss_tones[i] == cur)
            cur_page = i / 14;
    ui_popup_close();
    ctcss_card = ui_popup_open(8, 268 - 172, 464, 172, "CTCSS Hz", ctcss_closed);
    for (int i = 0; i < 4; i++) {
        lv_obj_t *t = ui_box(ctcss_card, 120 + i * 56, 6, 48, 32);
        char lbl[4];

        lv_snprintf(lbl, sizeof lbl, "%d", i + 1);
        lv_obj_set_ext_click_area(t, 6);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t, ctcss_on_tab, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_center(ui_text(t, &ui_font_bold_16, UI_FG, lbl));
        ctcss_tabs[i] = t;
    }
    ctcss_nbtns = 0;
    ctcss_show_page(cur_page);
}

static void func_held(int tile)
{
    if (tile >= 0 && tile < func_n && func_tiles[tile] == F_TONE)
        open_ctcss_popup();
}

static void open_func_popup(void)
{
    struct ui_func_item items[UI_FUNC_MAX];

    func_state[F_PREAMP] = radio.preamp;
    func_state[F_NB] = radio.nb;
    func_state[F_NR] = radio.nr;
    func_state[F_NOTCH] = radio.notch;
    func_state[F_COMP] = radio_comp_on;
    func_state[F_BKIN] = radio_key.bkin;
    func_state[F_CALL] = call_ui_show();
    func_n = 0;
    if (RADIO_MODE_DV(tuned_mode())) {
        int m = tuned_mode();

        func_tiles[func_n++] = F_PREAMP;
        func_tiles[func_n++] = F_CALL;
        func_tiles[func_n++] = F_HISTORY;
        if (m != RADIO_TETRA && m != RADIO_POCSAG) {
            func_tiles[func_n++] = F_DUP;
            func_tiles[func_n++] = F_OFFSET;
        }
        if (m == RADIO_DMR || m == RADIO_P25 || m == RADIO_NXDN48 || m == RADIO_NXDN96 ||
            m == RADIO_YSF || m == RADIO_M17)
            func_tiles[func_n++] = F_DV_TG;
        if (m == RADIO_DMR || m == RADIO_P25 || m == RADIO_NXDN48 || m == RADIO_NXDN96)
            func_tiles[func_n++] = F_DV_OPT;
        if (m == RADIO_DMR)
            func_tiles[func_n++] = F_DV_TYPE;
    } else {
        for (int i = F_PREAMP; i <= F_COMP; i++)
            func_tiles[func_n++] = i == F_COMP && (tuned_mode() == RADIO_CW || tuned_mode() == RADIO_CWR)
                                   ? F_BKIN : i;
        func_tiles[func_n++] = F_DUP;
        func_tiles[func_n++] = F_OFFSET;
        if (tuned_mode() == RADIO_FM)
            func_tiles[func_n++] = F_TONE;
    }
    for (int t = 0; t < func_n; t++)
        func_item(func_tiles[t], &items[t]);
    ui_func_popup_open(items, func_n, where_text(), func_tapped);
    ui_func_popup_on_hold(func_held);
}

/* the AGC key: FAST -> MID -> SLOW -> FAST */
static void next_agc(void)
{
    if (radio.rx && radio_func_ok(RADIO_FUNC_AGC, radio.mode))
        radio_want_agc = (agc_now() + 1) % 3;
}

/* ------------------------------------------------------------ band popup */

/* a band key: where it was left (SETTINGS.BIN), else its default */
static void band_chosen(int k)
{
    struct settings s;
    uint32_t hz = keys[k].hz;
    int mode = keys[k].mode;

    settings_get(&s);
    if (s.band_hz[k] && radio_can_tune(s.band_hz[k])) {
        hz = s.band_hz[k];
        if (s.band_mode[k])
            mode = s.band_mode[k] - 1;
    }
    if (!radio_mode_ok(mode, hz))
        mode = default_mode(hz);
    mem_clear_active();
    radio_request(hz, mode);
    apply_vfo_bandplan(hz);
    apply_vfo_ctcss(mode);
}

/* F-INP: a frequency typed in, the mode kept as it is */
static bool band_typed(uint32_t hz)
{
    if (!radio_can_tune(hz))
        return false;
    mem_clear_active();
    radio_request(hz, -1);
    apply_vfo_bandplan(hz);
    return true;
}

static void open_band_popup(void)
{
    static const struct ui_band_cbs cbs = { band_chosen, band_typed };
    struct ui_band_item items[UI_BAND_KEYS];

    for (int i = 0; i < UI_BAND_KEYS; i++) {
        items[i].name = keys[i].key;
        items[i].enabled = radio_can_tune(keys[i].hz);
    }
    ui_band_popup_open(items, radio_ui_band_key(tuned()), where_text(), &cbs);
}

/* a touch on the frequency, as stock: the MHz digits, the band popup; the
 * kHz digits, TS on/off, and held, the TS popup */
static void on_freq(lv_event_t *e)
{
    lv_obj_t *f = lv_event_get_target(e);
    lv_point_t p;
    lv_area_t a;
    int x, held = lv_event_get_code(e) == LV_EVENT_LONG_PRESSED;

    lv_indev_get_point(lv_indev_active(), &p);
    lv_obj_get_coords(f, &a);
    x = p.x - a.x1;
    if (x < ui_freq_mhz_width(f) + 4) {
        if (!held)
            open_band_popup();
    } else if (x < ui_freq_khz_end(f) + 4) {
        if (held) {
            open_ts_popup();
        } else {
            ts_toggle();
            radio_ui_update();
        }
    }
}

/* in "7.074.00", the index of the digit a tuning step of @step Hz moves
 * (its highest: 8.33 kHz the 1 kHz digit), as freq.c; -1 none (under 10 Hz) */
static int step_digit(const char *text, uint32_t step)
{
    static const uint32_t steps[] = { 1000000, 100000, 10000, 1000, 100, 10 };
    int k = -1, dot1, dot2;

    for (int i = 5; i >= 0; i--)
        if (step >= steps[i])
            k = i;
    if (k < 0 || step > 9999999)
        return -1;
    for (dot1 = 0; text[dot1] && text[dot1] != '.'; dot1++)
        ;
    for (dot2 = dot1 + 1; text[dot2] && text[dot2] != '.'; dot2++)
        ;
    return k == 0 ? dot1 - 1 : k <= 3 ? dot1 + k : dot2 + k - 3;
}

/* "1.1 W" from mW */
static void watts(char *t, int size, int mw)
{
    lv_snprintf(t, size, "%d.%d W", mw / 1000, mw % 1000 / 100);
}

/* The PA's protection on the screen (ui/warn.c): while it holds the power
 * under RF POWER's, a bubble says why and what is left ("SWR 3.2: power
 * reduced", "10 W -> 1.1 W") and a tag says "SWR" or "PA", until a second
 * after it lets go; a transmission it ended, three seconds. A high SWR at
 * a power too low to fold back (SWR_WARN for 0.3 s, until under
 * SWR_CLEAR) is said too: the antenna may be off. */
#define SWR_WARN  30
#define SWR_CLEAR 25
volatile int radio_ui_warn_test;

/* an SWR x 10 as shown: "3.2", "23" from 10 up, ">99" for a total
 * reflection (radio_tx_swr_x10's 999: too much to work out), "?" none */
static const char *swr_text(int swr)
{
    static char t[8];

    if (swr < 0)
        return "?";
    if (swr >= 999)
        return ">99";
    if (swr >= 100)
        lv_snprintf(t, sizeof t, "%d", (swr + 5) / 10);
    else
        lv_snprintf(t, sizeof t, "%d.%d", swr / 10, swr % 10);
    return t;
}

/* the warning's tag: "SWR 3.2" (@swr x 10), or with @swr -2 the PA's
 * current, "PA 2.8A" */
static const char *swr_tag(int swr, int ma)
{
    static char t[16];

    if (swr == -2)
        lv_snprintf(t, sizeof t, "PA %d.%dA", ma / 1000, ma % 1000 / 100);
    else
        lv_snprintf(t, sizeof t, "SWR %s", swr_text(swr));
    return t;
}

static void tx_warning(void)
{
    static unsigned trips;
    static TickType_t until;            /* the bubble stays till then */
    static TickType_t high_since;       /* the SWR over SWR_WARN since, 0 not */
    static int high;                    /* ... said */
    TickType_t now = xTaskGetTickCount();
    char a[40], b[40], w1[12], w2[12];
    int swr = radio_tx.on ? radio_tx_swr : -1;

    if (swr >= SWR_WARN) {
        if (!high_since)
            high_since = now;
        if (now - high_since >= pdMS_TO_TICKS(300))
            high = 1;
    } else {
        high_since = 0;
        if (swr < SWR_CLEAR)
            high = 0;
    }

    if (radio_ui_warn_test) {           /* "ui warn": made-up figures */
        radio_ui_warn_test = 0;
        ui_warn_show("SWR 3.2: power reduced", "10.0 W  ->  1.1 W", "SWR 3.2");
        until = now + pdMS_TO_TICKS(5000);
        return;
    }
    if (radio_tx_trips != trips) {
        trips = radio_tx_trips;
        lv_snprintf(a, sizeof a, "TX stopped: %s", (const char *)radio_tx_tripped);
        ui_warn_show(a, "the PA drew too much", "PA");
        until = now + pdMS_TO_TICKS(3000);
        return;
    }
    if (radio_tx_fold != RADIO_FOLD_NONE && radio_tx.on) {
        int swr = radio_tx_fold_swr, ma = radio_tx_fold_ma, po = radio_tx_po_mw(radio.band, radio_tx.now[0]);

        if (radio_tx_fold == RADIO_FOLD_SWR) {
            lv_snprintf(a, sizeof a, "SWR %s: power reduced", swr_text(swr));
        } else {
            lv_snprintf(a, sizeof a, "PA %d.%d A: power reduced", ma / 1000, ma % 1000 / 100);
        }
        watts(w1, sizeof w1, radio_tx_power * 100);         /* RF POWER of 10 W */
        if (po >= 0) {
            watts(w2, sizeof w2, po);
            lv_snprintf(b, sizeof b, "%s  ->  %s", w1, w2);
        } else {
            lv_snprintf(b, sizeof b, "under the %s asked for", w1);
        }
        ui_warn_show(a, b, swr_tag(radio_tx_fold == RADIO_FOLD_SWR ? swr : -2, ma));
        until = now + pdMS_TO_TICKS(1000);
        return;
    }
    if (high) {                         /* high, but the power too low to fold back */
        int po = radio_tx_po_mw(radio.band, radio_tx.now[0]);

        lv_snprintf(a, sizeof a, "SWR %s: check the antenna", swr_text(swr));
        if (po >= 0) {
            watts(w2, sizeof w2, po);
            lv_snprintf(b, sizeof b, "%s: low enough, not reduced", w2);
        } else {
            lv_snprintf(b, sizeof b, "low power: not reduced");
        }
        ui_warn_show(a, b, swr_tag(swr, 0));
        until = now + pdMS_TO_TICKS(1000);
        return;
    }
    if (until && (int32_t)(now - until) >= 0) {
        until = 0;
        ui_warn_hide();
    }
}

/* the filter chip's picture: a passband (a trapezoid) at its left, in
 * the chip's text colour */
static void draw_filter_icon(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_draw_line_dsc_t d;
    lv_area_t a;
    int x, y;
    static const int8_t pt[4][2] = { { 0, 9 }, { 4, 0 }, { 12, 0 }, { 16, 9 } };

    lv_obj_get_coords(o, &a);
    x = a.x1 + 8;
    y = (a.y1 + a.y2) / 2 - 4;
    lv_draw_line_dsc_init(&d);
    d.color = lv_obj_get_style_text_color(o, 0);
    d.width = 2;
    d.round_start = d.round_end = 1;
    for (int i = 0; i < 3; i++) {
        d.p1.x = x + pt[i][0], d.p1.y = y + pt[i][1];
        d.p2.x = x + pt[i + 1][0], d.p2.y = y + pt[i + 1][1];
        lv_draw_line(lv_event_get_layer(e), &d);
    }
}

/* the same on the one-line frequency (EXPD), "438.500.00": up to the
 * first dot the MHz, up to the second the kHz */
static void on_freq_line(lv_event_t *e)
{
    lv_obj_t *l = lv_event_get_target(e);
    const char *text = lv_label_get_text(l);
    int held = lv_event_get_code(e) == LV_EVENT_LONG_PRESSED, dots = 0;
    lv_point_t p;
    uint32_t at;

    lv_area_t a;

    lv_indev_get_point(lv_indev_active(), &p);
    lv_obj_get_coords(l, &a);
    p.x -= a.x1;                        /* the label's own coordinates */
    p.y = lv_area_get_height(&a) / 2;   /* its line, though touched just above or below */
    at = lv_label_get_letter_on(l, &p, false);
    for (uint32_t i = 0; text[i] && i < at; i++)
        dots += text[i] == '.';
    if (dots == 0) {
        if (!held)
            open_band_popup();
    } else if (dots == 1) {
        if (held) {
            open_ts_popup();
        } else {
            ts_toggle();
            radio_ui_update();
        }
    }
}

/* the CENT/FIX key or the scope's CENTER chip: the other one (from what
 * was just asked, if the radio task has not taken it yet) */
static void scope_mode_tapped(void)
{
    int fix = radio_want_scope_fix >= 0 ? radio_want_scope_fix : radio.scope_fix;

    radio_want_scope_fix = !fix;
}

/* The scope on the main screen or not, as stock: M.SCOPE turns it on and
 * off, EXIT (nothing else open) takes it away. Off, the screen shows the
 * frequency and the meter alone. */
static int scope_on = 1;

static void scope_show(int on)
{
    scope_on = on;
    if (!scope)
        return;
    if (on)
        lv_obj_remove_flag(scope, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(scope, LV_OBJ_FLAG_HIDDEN);
    ui_layout_update();                 /* the panels that go with its size */
}

/* The scope's size and pictures, kept in the settings: the SCOPE soft key
 * switches normal / enlarged (EXPD, the scope up over the meter, the
 * frequency on one line); held, it goes round both pictures -> the
 * spectrum alone -> the waterfall alone */
static int scope_expd(void)
{
    struct settings s;

    settings_get(&s);
    return s.scope_expd != 0;
}

static enum ui_scope_show scope_view(void)
{
    struct settings s;

    settings_get(&s);
    return s.scope_view < UI_SCOPE_SHOWS ? (enum ui_scope_show)s.scope_view : UI_SCOPE_BOTH;
}

static void scope_apply(void)
{
    if (scope) {
        struct settings s;
        struct ui_scope_cfg cfg;

        settings_get(&s);
        ui_scope_set_view(scope, scope_expd(), scope_view());
        cfg.wf_pal    = s.scope_wf_pal;
        cfg.spec_col  = s.scope_spec_col;
        cfg.spec_line = s.scope_spec_line;
        cfg.peak_off  = s.scope_peak_off;
        cfg.wf_speed  = s.scope_wf_speed;
        cfg.ref_db    = s.scope_ref_db;
        cfg.wf_ratio  = s.scope_wf_ratio;
        ui_scope_set_config(scope, &cfg);
    }
}

static void scope_toggle_expd(void)
{
    struct settings s;

    settings_get(&s);
    s.scope_expd = !s.scope_expd;
    settings_set(&s);
    if (!scope_on)                      /* EXPD wants the scope there */
        scope_show(1);
    scope_apply();
}

static void scope_next_view(void)
{
    struct settings s;

    settings_get(&s);
    s.scope_view = (uint8_t)((scope_view() + 1) % UI_SCOPE_SHOWS);
    settings_set(&s);
    scope_apply();
}

/* ------------------------------------------------------------ RDS */

/* the station's name (@ps) or its text, trimmed, into @buf; "" when not
 * in WFM, none yet, or SET > Function > RDS is OFF. The RDS task writes
 * them as groups come: a copy, so that a line is not read half-written. */
static const char *rds_text(int ps, char *buf, int size)
{
    struct settings s;
    const char *src = ps ? rds.ps : rds.rt;
    int a = 0, z, n;

    settings_get(&s);
    if (s.rds_off || radio.mode != RADIO_WFM || !radio.rx || (ps && !rds.ps_have))
        return "";
    for (n = 0; n < (ps ? 8 : 64) && src[n]; n++)
        ;
    while (a < n && src[a] == ' ')
        a++;
    z = n;
    while (z > a && src[z - 1] == ' ')
        z--;
    if (z - a > size - 1)
        z = a + size - 1;
    memcpy(buf, src + a, (size_t)(z - a));
    buf[z - a] = 0;
    return buf;
}

/* the text, where the layout puts it (after the name's fixed width),
 * ending before RIT when that shows */
static void rds_place(void)
{
    lv_obj_t *rt = ui_layout_find("rds_rt");
    int x, w;

    if (!rt)
        return;
    x = lv_obj_get_x(rt);
    w = (rit_on_now() ? 392 : 474) - x;
    if (w < 20)
        w = 20;
    if (lv_obj_get_width(rt) != w)
        lv_obj_set_width(rt, w);
}

/* ------------------------------------------------------------ the layout's names */

/* what "bind" may name: the values shown */
enum { B_STATUS, B_SMETER, B_FREQ, B_BAND_MODE, B_FILTER, B_OTHER_VFO, B_OTHER, B_STEP, B_RIT,
       B_KEY_MODE, B_KEY_FILTER, B_KEY_AGC, B_KEY_NBNR, B_KEY_SPAN, B_KEY_VFO, B_KEY_SCOPE,
       B_METER, B_TX_ROW, B_M_PO, B_M_SWR, B_M_ID, B_M_VD, B_M_ALC,
       B_VFO, B_TAG_PAMP, B_TAG_NB, B_TAG_NR, B_TAG_ATT, B_TAG_AGC, B_TAG_SPLIT,
       B_FREQ_TEXT, B_S_TEXT, B_SCOPE_NORMAL, B_SCOPE_EXPD, B_KEY_SCOPE_VIEW, B_BAND, B_MODE_NAME,
       B_RDS_PS, B_RDS_RT, B_COUNT };
static const char *const binds[B_COUNT] = {
    "status", "smeter", "freq", "band_mode", "filter", "other_vfo", "other", "step", "rit",
    "key_mode", "key_filter", "key_agc", "key_nbnr", "key_span", "key_vfo", "key_scope",
    "meter", "tx_row", "m_po", "m_swr", "m_id", "m_vd", "m_alc",
    "vfo", "tag_pamp", "tag_nb", "tag_nr", "tag_att", "tag_agc", "tag_split",
    "freq_text", "s_text", "scope_normal", "scope_expd", "key_scope_view", "band", "mode_name",
    "rds_ps", "rds_rt",
};

/* what "tap" (and a soft key's "hold") may name */
enum { A_MODE, A_FILTER, A_SPAN, A_AGC, A_FUNC, A_SCOPE_MODE, A_SCOPE_EXPD, A_SCOPE_VIEW,
       A_SPAN_PANEL, A_COUNT };
static const char *const actions[A_COUNT] = { "mode", "filter", "span", "agc", "func", "scope_mode",
                                              "scope_expd", "scope_view", "span_panel" };

/* the scope's span, kHz across: the one asked for, else the one sent */
static int span_khz(void)
{
    return radio_want_scope_khz > 0 ? radio_want_scope_khz : radio.scope_khz;
}

/* "±2.5k", "±500k", "±2.5M", "FULL": half the span, as the stock key and
 * scope show it */
static const char *span_text(int khz)
{
    static char text[12];

    if (khz >= SPAN_FULL)
        lv_snprintf(text, sizeof text, "FULL");
    else if (khz >= 2000 && khz % 2000)
        lv_snprintf(text, sizeof text, "\xC2\xB1%d.%dM", khz / 2000, khz % 2000 / 200);
    else if (khz >= 2000)
        lv_snprintf(text, sizeof text, "\xC2\xB1%dM", khz / 2000);
    else if (khz % 2)
        lv_snprintf(text, sizeof text, "\xC2\xB1%d.5k", khz / 2);
    else
        lv_snprintf(text, sizeof text, "\xC2\xB1%dk", khz / 2);
    return text;
}

/* the SPAN key: the next span, after the widest the narrowest */
static void next_span(void)
{
    int khz = span_khz(), i, n = 0;

    while (n < N_SPANS && spans[n] <= radio_scope_max_khz())
        n++;                            /* the spans there are now */

    for (i = 0; i < n && spans[i] != khz; i++)
        ;
    radio_want_scope_khz = spans[i < n - 1 ? i + 1 : 0];
}

/* ------------------------------------------------------------- SPAN popup */

/* what the SPAN popup shows: the span, the widest there is, CENTER/FIX,
 * and in FIX the window's edges (set by hand, else where it is) */
static struct ui_span_view span_view(void)
{
    struct ui_span_view v;
    uint32_t c = radio_scope_centre(rx_hz()), half;

    v.khz = span_khz();
    v.max_khz = radio_scope_max_khz();
    v.fix = (radio_want_scope_fix >= 0 ? radio_want_scope_fix : radio.scope_fix) != 0;
    half = (uint32_t)v.khz * 500;
    v.lo = radio.scope_hi ? radio.scope_lo : c > half ? c - half : 0;
    v.hi = radio.scope_hi ? radio.scope_hi : c + half;
    return v;
}

static void span_chosen(int khz)
{
    radio_want_scope_khz = khz;
}

static void span_fix(bool on)
{
    radio_want_scope_fix = on;
}

/* an edge from the keypad: with the other one as it is, the window */
static void span_edge(int which, uint32_t hz)
{
    struct ui_span_view v = span_view();

    if (which)
        v.hi = hz;
    else
        v.lo = hz;
    if (v.hi > v.lo) {
        radio_want_scope_lo = v.lo;
        radio_want_scope_hi = v.hi;     /* last: radio_poll() takes both */
    }
}

static void open_span_popup(void)
{
    static const struct ui_span_cbs cbs = { span_chosen, span_fix, span_edge };
    struct ui_span_view v = span_view();

    ui_span_popup_open(spans, SPAN_FULL, &v, &cbs);
}

/* the meters now: while transmitting what the ADC and the sub-CPU read
 * (radio.c), the supply always; -1 what is not known (COMP) */
static struct ui_meter meter_now(void)
{
    int tx_now = radio_tx.on && !radio_tx_waking;
    struct ui_meter m = { tx_now, UI_METER_S_NONE, -1, -1, -1, -1, -1, radio_vd_mv, -1 };

    if (m.tx) {
        m.po_mw = radio_tx_po_mw(radio.band, radio_tx.now[0]);
        m.id_ma = radio_tx_id_ma(radio_tx.now[2]);
        m.swr_g = radio_tx_gamma(radio.band, radio_tx.now[0], radio_tx.now[1]);
        m.swr_x10 = radio_tx_swr_x10(m.swr_g);
        m.alc = radio_tx_alc_pct(radio.band, radio_tx.alcl);
        if (radio_tx.comp_db10 >= 0)    /* our DSP's, with COMP on in SSB */
            m.comp_db = (radio_tx.comp_db10 + 5) / 10;
    } else if (radio.rx && radio.smeter >= 0) {
        m.s_db = radio_smeter_db(radio.smeter);
    }
    return m;
}

/* "1.15 W", "8.1 V": @milli thousandths, with @decimals figures after
 * the point; "--" when not known */
static const char *milli_text(char *text, int size, int milli, int decimals, const char *unit)
{
    if (milli < 0)
        return "--";
    if (decimals == 1) {
        milli = (milli + 50) / 100;     /* tenths, rounded */
        lv_snprintf(text, size, "%d.%d %s", milli / 10, milli % 10, unit);
    } else {
        milli = (milli + 5) / 10;       /* hundredths */
        lv_snprintf(text, size, "%d.%02d %s", milli / 100, milli % 100, unit);
    }
    return text;
}

/* the status bar's clock: the GPS's UTC with SET > Time Set's offset */
static int local_minutes(void)
{
    struct settings s;
    int m = gps_utc_minutes();

    if (m < 0)
        return -1;
    settings_get(&s);
    return ((m + s.utc_offset_q * 15) % 1440 + 1440) % 1440;
}

/* the status bar's icons (status_bar.h) */
/* the battery and the source for the status bar (charger.c, which
 * charger_poll() reads once a second) */
static void battery_state(struct ui_status *st)
{
    struct settings s;
    int p = charger_percent(), pw = charger_power();

    settings_get(&s);
    st->batt_pct = p;
    st->batt_none = charger_no_battery();
    st->batt_charging = charger.charging;
    st->batt_bars = s.batt_bars;
    st->batt_dim = p >= 0 && p <= 5 && !charger.charging && (xTaskGetTickCount() / pdMS_TO_TICKS(500)) % 2;
    st->power = pw == CHARGER_ON_DC ? UI_PWR_DC : pw == CHARGER_ON_USB ? UI_PWR_USB : UI_PWR_BATTERY;
}

/* Notes when the source comes or goes, and when the battery runs low:
 * BATTERY LOW once under 15 %, BATTERY EMPTY once under 5 % (again
 * after it has been charged over 20 %) */
static void battery_notes(void)
{
    static int power = -1, warned;      /* warned: 15 or 5, the last note's */
    static int low_run, empty_run;      /* consecutive RX polls under threshold */
    static unsigned polls;
    int p = charger_percent(), pw = charger_power();
    char t[40];

    if (charger.polls == polls || charger.polls < 3)
        return;                         /* a new reading, once it has settled */
    polls = charger.polls;
    if (power >= 0 && pw != power)
        menu_ui_note(pw == CHARGER_ON_DC ? "DC POWER" : pw == CHARGER_ON_USB ? "USB POWER" : "ON BATTERY");
    power = pw;
    if (p < 0 || charger.charging || pw == CHARGER_ON_DC) {
        low_run = empty_run = 0;
        if (p > 20)
            warned = 0;
        return;
    }
    /* Never trigger LOW/EMPTY banners from momentary TX load sag */
    if (radio_tx.on || radio_tx_waking || charger.idchg_ma >= 1024)
        return;
    if (p <= 5) {
        if (++empty_run >= 3 && warned != 5) {
            warned = 5;
            menu_ui_note_in("BATTERY EMPTY: charge it", UI_RED);
        }
    } else {
        empty_run = 0;
    }
    if (p <= 15) {
        if (++low_run >= 3 && !warned) {
            warned = 15;
            lv_snprintf(t, sizeof t, "BATTERY LOW  %d%%", p);
            menu_ui_note_in(t, UI_AMBER);
        }
    } else {
        low_run = 0;
        if (p > 20)
            warned = 0;
    }
}

static void icon_states(struct ui_status *st)
{
    static struct wifi_status w;        /* static: it holds the scan list */
    enum usb_state u = usb_state();

    st->phones = radio_phones() != 0;
    st->stereo = radio.rx && radio.mode == RADIO_WFM && radio.stereo;
    st->gps = !gps.on ? UI_GPS_OFF : gps.fix ? UI_GPS_FIX : UI_GPS_NO_FIX;
    st->bt = !bt.on ? UI_BT_OFF : bt.connected ? UI_BT_CONNECTED : UI_BT_ON;
    wifi_status(&w);
    switch (w.state) {
    case WIFI_OFF:       st->wifi = UI_WIFI_OFF; break;
    case WIFI_CONNECTED: st->wifi = UI_WIFI_CONNECTED; break;
    case WIFI_FAILED:    st->wifi = UI_WIFI_FAILED; break;
    default:             st->wifi = UI_WIFI_JOINING; break;
    }
    st->wifi_bars = w.rssi >= -60 ? 3 : w.rssi >= -75 ? 2 : 1;
    st->usb = u == USB_NO_CABLE ? UI_USB_NONE :
              u >= USB_CONFIGURED ? UI_USB_CONNECTED : UI_USB_ATTACHING;
    if (ic705_dir)
        st->sd = remote_busy() ? UI_SD_BUSY : UI_SD_OK;
    else
        st->sd = card_result > 0 || card_result == E_NOCARD ? UI_SD_NONE : UI_SD_ERROR;
}

static void get(int bind, struct ui_value *v)
{
    static char text[32];               /* shown (copied) before the next call */
    static struct ui_status status;

    switch (bind) {
    case B_STATUS:
        status = (struct ui_status){
            .tx = radio_tx.on && !radio_tx_waking,
            .tx_ok = radio_tx_possible() != 0,
            .minutes = local_minutes(),
        };
        battery_state(&status);
        icon_states(&status);
        v->ptr = &status;
        break;
    /* the functions' tags, as stock: each its text while on, else nothing */
    case B_TAG_PAMP: case B_TAG_NB: case B_TAG_NR: case B_TAG_ATT: case B_TAG_AGC: case B_TAG_SPLIT: {
        static const char *const agc_tags[3] = { "AGC-F", "AGC-M", "AGC-S" };
        int hf = radio.rx && radio_func_ok(RADIO_FUNC_PREAMP, radio.mode);

        switch (bind) {
        case B_TAG_PAMP: v->text = !hf || radio.preamp > RADIO_PAMP2 ? ""
                                   : radio_band_is_vuhf() ? "P.AMP"
                                   : radio.preamp == RADIO_PAMP2 ? "P.AMP2" : "P.AMP1"; break;
        case B_TAG_NB:   v->text = radio.nb && radio_func_ok(RADIO_FUNC_NB, radio.mode) ? "NB" : ""; break;
        case B_TAG_NR:   v->text = radio.nr && radio_func_ok(RADIO_FUNC_NR, radio.mode) ? "NR" : ""; break;
        case B_TAG_ATT:  v->text = hf && !radio_band_is_vuhf() && radio.preamp == RADIO_ATT ? "ATT" : ""; break;
        case B_TAG_AGC:  v->text = radio.rx && radio_func_ok(RADIO_FUNC_AGC, radio.mode)
                                   ? agc_tags[agc_now()] : ""; break;
        default:         v->text = !rit_on_now() ? ""
                                 : radio.dup == RADIO_DUP_MINUS ? "DUP-"
                                 : radio.dup == RADIO_DUP_PLUS  ? "DUP+"
                                 : radio.dup == RADIO_DUP_SPLIT ? "SPLIT" : ""; break;
        }
        break;
    }
    case B_VFO:
        if (scan_active()) {
            v->text = scan.paused ? "SCAN *" : "SCAN";
        } else if (mem_active() >= 0) {
            struct mem_chan mc;

            if (mem_get(mem_active(), &mc) && mc.name[0])
                lv_snprintf(text, sizeof text, "M%02d %s", mem_active() + 1, mc.name);
            else
                lv_snprintf(text, sizeof text, "MEM %02d", mem_active() + 1);
            v->text = text;
        } else {
            v->text = "VFO A";
        }
        break;
    case B_BAND:     v->text = keys[radio_ui_band_key(tuned())].name; break;
    case B_RDS_PS: case B_RDS_RT:       /* WFM's RDS (modes/rds.c), unless SET > Function says OFF */
        v->text = rds_text(bind == B_RDS_PS, text, sizeof text);
        break;
    case B_MODE_NAME: v->text = mode_names[tuned_mode()]; break;
    case B_FREQ_TEXT: {                 /* the one-line frequency (EXPD): "438.500.00" */
        uint32_t hz = (radio_tx.on && !radio_tx_waking) && radio_tx.tx_hz ? radio_tx.tx_hz : tuned();

        lv_snprintf(text, sizeof text, "%lu.%03lu.%02lu", (unsigned long)(hz / 1000000),
                    (unsigned long)(hz / 1000 % 1000), (unsigned long)(hz % 1000 / 10));
        v->text = text;
        if (freq_zeros) {               /* "0" / "00" before it, up to three MHz digits */
            const lv_font_t *f = lv_obj_get_style_text_font(freq_line, 0);
            const char *z = hz >= 100000000 ? "" : hz >= 10000000 ? "0" : "00";

            if (lv_strcmp(lv_label_get_text(freq_zeros), z))
                lv_label_set_text(freq_zeros, z);
            /* the line's right end does not move (top_right in the layout),
             * even before its new text is laid out: from there back over
             * the figures, then the zeros */
            int x = lv_obj_get_x(freq_line) + lv_obj_get_width(freq_line)
                    - lv_text_get_width(text, lv_strlen(text), f, 0);
            int at = step_digit(text, step_of(tuned_mode()));

            lv_obj_set_pos(freq_zeros, x - lv_text_get_width(z, lv_strlen(z), f, 0),
                           lv_obj_get_y(freq_line));
            /* the step mark over its digit, as on the large frequency */
            if (at < 0) {
                lv_obj_add_flag(freq_mark, LV_OBJ_FLAG_HIDDEN);
            } else {
                x += lv_text_get_width(text, at, f, 0) + ui_freq_digit_middle(f, text[at])
                     - UI_FREQ_MARK_W / 2;      /* over the digit's middle as drawn */
                lv_obj_set_pos(freq_mark, x, lv_obj_get_y(freq_line) + ui_freq_digit_top(f)
                               - UI_FREQ_MARK_H - UI_FREQ_MARK_GAP);
                lv_obj_remove_flag(freq_mark, LV_OBJ_FLAG_HIDDEN);
            }
        }
        break;
    }
    case B_S_TEXT: {                    /* the signal in figures (EXPD): "S7", "S9+20" */
        int db = radio.rx && radio.smeter >= 0 ? radio_smeter_db(radio.smeter) : UI_SMETER_NONE;

        if (db == UI_SMETER_NONE)
            v->text = "";
        else if (db > 0)
            lv_snprintf(text, sizeof text, "S9+%d", (db + 5) / 10 * 10), v->text = text;
        else
            lv_snprintf(text, sizeof text, "S%d", db <= -48 ? 1 : 9 + (db - 3) / 6), v->text = text;
        break;
    }
    case B_SCOPE_NORMAL: {
        struct settings ss;

        settings_get(&ss);
        v->enabled = !(scope_on && scope_expd()) && !(scope_on && (ss.smeter_style & 3) != 0) && !ft8_is_active();
        break;
    }
    case B_SCOPE_EXPD:   v->enabled = (scope_on && scope_expd()) || ft8_is_active(); break;
    case B_KEY_SCOPE_VIEW: {
        static const char *const views[UI_SCOPE_SHOWS] = { "SP+WF", "SPEC", "WF" };

        v->text = views[scope_view()];
        v->active = scope_on && scope_expd();
        break;
    }
    case B_SMETER:   v->num = radio.rx && radio.smeter >= 0 ? radio_smeter_db(radio.smeter) : UI_SMETER_NONE;
                     break;
    case B_FREQ:     v->num = (radio_tx.on && !radio_tx_waking) && radio_tx.tx_hz ? radio_tx.tx_hz : tuned();
                     v->num2 = step_of(tuned_mode()); break;
    case B_BAND_MODE: {
        int m = tuned_mode();
        const char *ds = radio.dup == RADIO_DUP_MINUS ? " DUP-"
                       : radio.dup == RADIO_DUP_PLUS  ? " DUP+"
                       : radio.dup == RADIO_DUP_SPLIT ? " SPL" : "";
        uint8_t bp = m == RADIO_DMR ? dmr_active_bp_key() : 0;

        if (bp)
            lv_snprintf(text, sizeof text, "%s \xC2\xB7 %s%s TS%d BP%u",
                        keys[radio_ui_band_key(tuned())].name, mode_names[m], ds,
                        dmr_tx_timeslot() + 1, (unsigned)bp);
        else if (m == RADIO_DMR) {
            struct settings s;
            struct mem_chan mc;
            uint32_t tg;

            settings_get(&s);
            if (mem_active() >= 0 && mem_get(mem_active(), &mc) && mc.mode == RADIO_DMR && mc.tg)
                tg = mc.tg;
            else
                tg = s.dmr_tx_tg ? s.dmr_tx_tg : 91u;
            lv_snprintf(text, sizeof text, "%s \xC2\xB7 DMR%s TS%d TG%lu",
                        keys[radio_ui_band_key(tuned())].name, ds,
                        dmr_tx_timeslot() + 1, (unsigned long)tg);
        } else {
            lv_snprintf(text, sizeof text, "%s \xC2\xB7 %s%s",
                        keys[radio_ui_band_key(tuned())].name, mode_names[m], ds);
        }
        v->text = text;
        break;
    }
    case B_STEP: {
        uint32_t st = step_of(tuned_mode());

        if (st >= 1000)
            lv_snprintf(text, sizeof text, "TS %lukHz", (unsigned long)(st / 1000));
        else
            lv_snprintf(text, sizeof text, "TS %luHz", (unsigned long)st);
        v->text = text;
        break;
    }
    case B_KEY_MODE: v->text = ft8_is_active() ? "USB-D" : mode_names[tuned_mode()]; break;
    case B_FILTER:
    case B_KEY_FILTER:
        if (!radio.rx || radio.filter < 0) {
            v->text = bind == B_FILTER ? "" : "-";      /* the chip: hidden */
            v->enabled = false;
            break;
        }
        /* its width: "2.4k" (the chip draws a passband before it) */
        v->text = bw_text(radio.filter);
        break;
    case B_KEY_AGC: {
        static const char *const agc_names[3] = { "FAST", "MID", "SLOW" };

        v->text = radio.rx ? agc_names[agc_now()] : "-";
        v->enabled = radio.rx && radio_func_ok(RADIO_FUNC_AGC, radio.mode);
        break;
    }
    case B_KEY_NBNR: {                  /* the FUNC key: what is on */
        int n = 0;

        if (radio.rx && RADIO_MODE_DV(radio.mode)) {    /* the digital modes: CALL */
            v->text = call_ui_show() ? call_ui_show_name(call_ui_show()) : "OFF";
            v->enabled = true;
            break;
        }
        text[0] = 0;
        if (radio.nb && radio_func_ok(RADIO_FUNC_NB, radio.mode))
            n += lv_snprintf(text + n, sizeof text - n, "NB ");
        if (radio.nr && radio_func_ok(RADIO_FUNC_NR, radio.mode))
            n += lv_snprintf(text + n, sizeof text - n, "NR ");
        if (radio.notch && radio_func_ok(RADIO_FUNC_NOTCH, radio.mode))
            n += lv_snprintf(text + n, sizeof text - n, "AN ");
        if (n)
            text[n - 1] = 0;
        v->text = n ? text : "OFF";
        v->enabled = radio.rx;
        break;
    }
    case B_KEY_SPAN: v->text = span_khz() ? span_text(span_khz()) : "-", v->enabled = radio.rx; break;
    case B_KEY_VFO:  v->text = "A", v->enabled = false; break;
    case B_RIT:                         /* "RIT +0.02", DMR wake status, or repeater offset */
        if (radio_tx_waking) {
            v->text = "REVEIL RELAIS...";
        } else if (rit_on_now()) {
            int r = rit_now(), a = r < 0 ? -r : r;

            lv_snprintf(text, sizeof text, "RIT %c%d.%02d", r < 0 ? '-' : '+', a / 1000, a % 1000 / 10);
            v->text = text;
        } else if (radio.dup == RADIO_DUP_MINUS || radio.dup == RADIO_DUP_PLUS) {
            char ob[12];

            fmt_offset(ob, sizeof ob, radio.dup_offset_hz ? radio.dup_offset_hz : radio_default_offset(tuned()));
            if (radio.mode == RADIO_FM && (radio.ctcss_tx_hz || radio.ctcss_rx_hz)) {
                uint16_t th = radio.ctcss_tx_hz ? radio.ctcss_tx_hz : radio.ctcss_rx_hz;
                const char *tp = (radio.ctcss_tx_hz && radio.ctcss_rx_hz) ? "TS"
                               : radio.ctcss_tx_hz ? "T" : "R";
                lv_snprintf(text, sizeof text, "%c%s %s%u.%u",
                            radio.dup == RADIO_DUP_MINUS ? '-' : '+', ob,
                            tp, (unsigned)(th / 10u), (unsigned)(th % 10u));
            } else {
                lv_snprintf(text, sizeof text, "DUP %c%s", radio.dup == RADIO_DUP_MINUS ? '-' : '+', ob);
            }
            v->text = text;
        } else if (radio.dup == RADIO_DUP_SPLIT && radio.split_tx_hz) {
            lv_snprintf(text, sizeof text, "TX %lu.%03lu",
                        (unsigned long)(radio.split_tx_hz / 1000000u),
                        (unsigned long)(radio.split_tx_hz / 1000u % 1000u));
            v->text = text;
        } else if (radio.mode == RADIO_FM && (radio.ctcss_tx_hz || radio.ctcss_rx_hz)) {
            uint16_t th = radio.ctcss_tx_hz ? radio.ctcss_tx_hz : radio.ctcss_rx_hz;
            const char *tp = (radio.ctcss_tx_hz && radio.ctcss_rx_hz) ? "TSQL"
                           : radio.ctcss_tx_hz ? "TONE" : "RXT";
            lv_snprintf(text, sizeof text, "%s %u.%u", tp, (unsigned)(th / 10u), (unsigned)(th % 10u));
            v->text = text;
        }
        break;
    case B_KEY_SCOPE: {                 /* what it is now, or was just asked */
        int fix = radio_want_scope_fix >= 0 ? radio_want_scope_fix : radio.scope_fix;

        v->text = fix ? "FIX" : "CENTER";
        v->enabled = radio.rx;
        break;
    }
    case B_METER: {
        static struct ui_meter m;

        m = meter_now();
        v->ptr = &m;
        break;
    }
    case B_TX_ROW:   v->enabled = radio_tx.on && !radio_tx_waking; break;     /* the meters in figures: transmitting */
    case B_M_PO: case B_M_SWR: case B_M_ID: case B_M_VD: case B_M_ALC: {
        struct ui_meter m = meter_now();

        if (bind == B_M_PO)
            v->text = milli_text(text, sizeof text, m.po_mw, 2, "W");
        else if (bind == B_M_ID)
            v->text = milli_text(text, sizeof text, m.id_ma, 2, "A");
        else if (bind == B_M_VD)
            v->text = milli_text(text, sizeof text, m.vd_mv, 1, "V");
        else if (bind == B_M_SWR && m.swr_x10 >= 999)
            v->text = ">9.9";                   /* total reflection */
        else if (bind == B_M_SWR && m.swr_x10 >= 0)
            lv_snprintf(text, sizeof text, "%d.%d", m.swr_x10 / 10, m.swr_x10 % 10), v->text = text;
        else if (bind == B_M_ALC && m.alc >= 0)
            lv_snprintf(text, sizeof text, "%d%%", m.alc), v->text = text;
        else
            v->text = "--";
        break;
    }
    default:         break;             /* other VFO: none, hidden */
    }
}

static void act(int action)
{
    if (action == A_SPAN) {
        if (ui_span_popup_is_open())    /* the key again: the popup closed */
            ui_popup_close();
        else
            next_span();
        radio_ui_update();              /* the key and the scope now, not at the next tenth */
    } else if (action == A_SPAN_PANEL) {
        open_span_popup();
    } else if (action == A_AGC) {
        next_agc();
        radio_ui_update();
    } else if (action == A_FUNC) {
        open_func_popup();
    } else if (action == A_SCOPE_MODE) {
        scope_mode_tapped();
        radio_ui_update();
    } else if (action == A_SCOPE_EXPD) {
        scope_toggle_expd();
        radio_ui_update();
    } else if (action == A_SCOPE_VIEW) {
        scope_next_view();
        radio_ui_update();
    } else if (action == A_FILTER) {
        open_filter_popup();
    } else {
        open_mode_popup();
    }
}

static const struct ui_layout_app app = {
    binds, B_COUNT, actions, A_COUNT, get, act,
};


/* Vintage TS-990S analog S-meter overlay (coexists with stock Icom bargraph) */
static lv_obj_t *main_meter, *normal_panel, *vfo_lbl, *step_lbl;
static lv_obj_t *ts_compact_box, *ts_compact_meter, *ts_compact_freq, *ts_compact_sub, *ts_compact_sub2;
static lv_obj_t *ts_large_meter;
static uint8_t ts_last_style = 1;       /* remembered TS-990S theme (1..3) when toggling back from Icom */

static void on_meter_toggle(lv_event_t *e)
{
    struct settings s;

    (void)e;
    settings_get(&s);
    if (s.smeter_style == 0) {
        s.smeter_style = ts_last_style >= 1 && ts_last_style <= 3 ? ts_last_style : 1;
        menu_ui_note("S-Metre: TS-990S Vintage");
    } else {
        ts_last_style = s.smeter_style;
        s.smeter_style = 0;
        menu_ui_note("S-Metre: Bargraphe Icom");
    }
    settings_set(&s);
    radio_ui_update();
}

static void on_ts_meter_tap(lv_event_t *e)
{
    static const char *const names[3] = { "TS-990S Ivoire", "TS-990S Ambre", "TS-990S Nuit" };
    struct settings s;

    (void)e;
    settings_get(&s);
    if (s.smeter_style == 0)
        return;
    s.smeter_style = (uint8_t)((s.smeter_style % 3) + 1);
    ts_last_style = s.smeter_style;
    settings_set(&s);
    menu_ui_note(names[s.smeter_style - 1]);
    radio_ui_update();
}

static void ts990_sync(void)
{
    struct settings s;
    int style, needle, expd;

    if (!ts_compact_box || !ts_large_meter)
        return;
    settings_get(&s);
    style = s.smeter_style <= 3 ? s.smeter_style : 0;
    needle = s.smeter_needle < TS990_NEEDLE_N ? s.smeter_needle : 0;
    expd = (scope_on && scope_expd()) || ft8_is_active();

    if (style == 0 || expd) {
        lv_obj_add_flag(ts_compact_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(ts_large_meter, LV_OBJ_FLAG_HIDDEN);
        if (main_meter)
            lv_obj_remove_flag(main_meter, LV_OBJ_FLAG_HIDDEN);
        if (vfo_lbl)
            lv_obj_remove_flag(vfo_lbl, LV_OBJ_FLAG_HIDDEN);
        if (step_lbl)
            lv_obj_remove_flag(step_lbl, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    struct ui_meter m = meter_now();
    int theme = style - 1;              /* 0 Ivory, 1 Amber, 2 Night */

    if (scope_on) {
        /* Compact TS-990S on left + frequency/info on right, spectrum/waterfall below */
        if (normal_panel)
            lv_obj_add_flag(normal_panel, LV_OBJ_FLAG_HIDDEN);
        if (vfo_lbl)
            lv_obj_add_flag(vfo_lbl, LV_OBJ_FLAG_HIDDEN);
        if (step_lbl)
            lv_obj_add_flag(step_lbl, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(ts_large_meter, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(ts_compact_box, LV_OBJ_FLAG_HIDDEN);

        ui_ts990_meter_set_style(ts_compact_meter, theme, needle);
        ui_ts990_meter_set(ts_compact_meter, &m);

        uint32_t hz = (radio_tx.on && !radio_tx_waking) && radio_tx.tx_hz ? radio_tx.tx_hz : tuned();
        char t[48];
        lv_snprintf(t, sizeof t, "%lu.%03lu.%02lu",
                    (unsigned long)(hz / 1000000u), (unsigned long)(hz / 1000u % 1000u),
                    (unsigned long)(hz % 1000u / 10u));
        lv_label_set_text(ts_compact_freq, t);

        if (radio_tx_waking) {
            lv_snprintf(t, sizeof t, "REVEIL RELAIS DMR...");
            lv_obj_set_style_text_color(ts_compact_sub, ui_c(UI_AMBER), 0);
        } else if (radio_tx.on) {
            int po = m.po_mw >= 0 ? m.po_mw : 0;
            lv_snprintf(t, sizeof t, "TX %d.%02dW  SWR %d.%d",
                        po / 1000, po % 1000 / 10,
                        m.swr_x10 >= 0 ? m.swr_x10 / 10 : 1,
                        m.swr_x10 >= 0 ? m.swr_x10 % 10 : 0);
            lv_obj_set_style_text_color(ts_compact_sub, ui_c(UI_RED), 0);
        } else if (scan_active()) {
            lv_snprintf(t, sizeof t, "%s  %s", keys[radio_ui_band_key(hz)].name,
                        scan.paused ? "SCAN [SIG]" : "SCAN...");
            lv_obj_set_style_text_color(ts_compact_sub, ui_c(UI_CYAN), 0);
        } else if (mem_active() >= 0) {
            struct mem_chan mc;
            if (mem_get(mem_active(), &mc) && mc.name[0])
                lv_snprintf(t, sizeof t, "M%02d %s", mem_active() + 1, mc.name);
            else
                lv_snprintf(t, sizeof t, "MEM %02d  %s", mem_active() + 1, keys[radio_ui_band_key(hz)].name);
            lv_obj_set_style_text_color(ts_compact_sub, ui_c(UI_GREEN), 0);
        } else {
            lv_snprintf(t, sizeof t, "%s  VFO A", keys[radio_ui_band_key(hz)].name);
            lv_obj_set_style_text_color(ts_compact_sub, ui_c(UI_GREEN), 0);
        }
        lv_label_set_text(ts_compact_sub, t);

        uint32_t st = step_of(tuned_mode());
        char sstr[12];
        if (!radio.rx || radio.smeter < 0)
            lv_snprintf(sstr, sizeof sstr, "S--");
        else if (m.s_db > 0)
            lv_snprintf(sstr, sizeof sstr, "S9+%ddB", m.s_db);
        else
            lv_snprintf(sstr, sizeof sstr, "S%d", m.s_db <= -48 ? 1 : 9 + (m.s_db - 3) / 6);
        if (st >= 1000)
            lv_snprintf(t, sizeof t, "%s   TS %lukHz", sstr, (unsigned long)(st / 1000));
        else
            lv_snprintf(t, sizeof t, "%s   TS %luHz", sstr, (unsigned long)st);
        lv_label_set_text(ts_compact_sub2, t);
    } else {
        /* Large full-width vintage TS-990S meter when scope is hidden (M.SCOPE OFF) */
        if (normal_panel)
            lv_obj_remove_flag(normal_panel, LV_OBJ_FLAG_HIDDEN);
        if (vfo_lbl)
            lv_obj_remove_flag(vfo_lbl, LV_OBJ_FLAG_HIDDEN);
        if (step_lbl)
            lv_obj_remove_flag(step_lbl, LV_OBJ_FLAG_HIDDEN);
        if (main_meter)
            lv_obj_add_flag(main_meter, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(ts_compact_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(ts_large_meter, LV_OBJ_FLAG_HIDDEN);

        ui_ts990_meter_set_style(ts_large_meter, theme, needle);
        ui_ts990_meter_set(ts_large_meter, &m);
    }
}

/* what the layout does not show by "bind": the scope's touch, the
 * frequency's */
/* VFO A <-> Memory quick toggle (tap on VFO A / M01 label) + dial memory stepping */
static uint32_t saved_vfo_hz;
static int saved_vfo_mode = RADIO_FM;
static int last_mem_idx;

static void vfo_mem_toggle(void)
{
    int cur = mem_active();

    if (scan_active())
        scan_stop();
    if (cur >= 0) {
        last_mem_idx = cur;
        mem_clear_active();
        if (saved_vfo_hz && radio_can_tune(saved_vfo_hz)) {
            int m = radio_mode_ok(saved_vfo_mode, saved_vfo_hz) ? saved_vfo_mode : default_mode(saved_vfo_hz);
            radio_request(saved_vfo_hz, m);
            apply_vfo_bandplan(saved_vfo_hz);
            apply_vfo_ctcss(m);
        } else {
            apply_vfo_bandplan(tuned());
            apply_vfo_ctcss(tuned_mode());
        }
    } else {
        int n = mem_count();
        if (n <= 0) {
            menu_ui_note("Aucune memoire");
            return;
        }
        saved_vfo_hz = tuned();
        saved_vfo_mode = tuned_mode();
        if (last_mem_idx < 0 || last_mem_idx >= n)
            last_mem_idx = 0;
        mem_apply(last_mem_idx);
    }
    radio_ui_update();
}

static void mem_step_by(int delta)
{
    int cur = mem_active(), n = mem_count();

    if (cur < 0 || n <= 0 || !delta)
        return;
    int next = (cur + delta) % n;
    if (next < 0)
        next += n;
    last_mem_idx = next;
    mem_apply(next);
    radio_ui_update();
}

static void on_vfo_tap(lv_event_t *e)
{
    (void)e;
    vfo_mem_toggle();
}

static void setup_scope(void)
{
    lv_obj_t *f;

    ready_shown = -1;                   /* a new scope: its note again */
    freq_line = freq_zeros = freq_mark = 0;    /* the old screen's are gone */
    main_meter = ui_layout_find("main_meter");
    normal_panel = ui_layout_find("scope_normal_panel");
    vfo_lbl = ui_layout_find("vfo_lbl");
    step_lbl = ui_layout_find("step_lbl");
    if (vfo_lbl) {
        lv_obj_add_flag(vfo_lbl, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(vfo_lbl, 12);
        lv_obj_add_event_cb(vfo_lbl, on_vfo_tap, LV_EVENT_SHORT_CLICKED, 0);
    }
    if (main_meter)
        lv_obj_add_event_cb(main_meter, on_meter_toggle, LV_EVENT_LONG_PRESSED, 0);

    /* Vintage TS-990S compact panel & large meter (children of screen, deleted on layout reload) */
    ts_compact_box = ui_box(screen, 0, 52, LV_HOR_RES, 88);
    lv_obj_add_flag(ts_compact_box, LV_OBJ_FLAG_HIDDEN);
    ts_compact_meter = ui_ts990_meter_create(ts_compact_box, 4, 2, 0);
    lv_obj_add_event_cb(ts_compact_meter, on_ts_meter_tap, LV_EVENT_SHORT_CLICKED, 0);
    lv_obj_add_event_cb(ts_compact_meter, on_meter_toggle, LV_EVENT_LONG_PRESSED, 0);

    ts_compact_freq = ui_text(ts_compact_box, &ui_font_freq_36, UI_FG, "0.000.00");
    lv_obj_align(ts_compact_freq, LV_ALIGN_TOP_RIGHT, -6, 6);
    lv_obj_add_flag(ts_compact_freq, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(ts_compact_freq, 6);
    lv_obj_add_event_cb(ts_compact_freq, on_freq_line, LV_EVENT_SHORT_CLICKED, 0);
    lv_obj_add_event_cb(ts_compact_freq, on_freq_line, LV_EVENT_LONG_PRESSED, 0);

    ts_compact_sub = ui_text(ts_compact_box, &ui_font_bold_16, UI_GREEN, "");
    lv_obj_set_pos(ts_compact_sub, 228, 48);
    lv_obj_set_width(ts_compact_sub, 246);
    lv_label_set_long_mode(ts_compact_sub, LV_LABEL_LONG_CLIP);
    lv_obj_add_flag(ts_compact_sub, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(ts_compact_sub, 8);
    lv_obj_add_event_cb(ts_compact_sub, on_vfo_tap, LV_EVENT_SHORT_CLICKED, 0);

    ts_compact_sub2 = ui_text(ts_compact_box, &ui_font_semi_14, UI_DIM, "");
    lv_obj_set_pos(ts_compact_sub2, 228, 68);

    ts_large_meter = ui_ts990_meter_create(screen, 12, 102, 1);
    lv_obj_add_flag(ts_large_meter, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(ts_large_meter, on_ts_meter_tap, LV_EVENT_SHORT_CLICKED, 0);
    lv_obj_add_event_cb(ts_large_meter, on_meter_toggle, LV_EVENT_LONG_PRESSED, 0);
    if ((f = ui_layout_find("filter_chip"))) {     /* a passband before the width */
        lv_obj_set_style_pad_left(f, 20, 0);
        lv_obj_add_event_cb(f, draw_filter_icon, LV_EVENT_DRAW_MAIN_END, 0);
    }
    if ((f = ui_layout_find("freq"))) {
        lv_obj_add_flag(f, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(f, on_freq, LV_EVENT_SHORT_CLICKED, 0);    /* not after a hold */
        lv_obj_add_event_cb(f, on_freq, LV_EVENT_LONG_PRESSED, 0);
    }
    if ((f = ui_layout_find("freq_line"))) {   /* the scope enlarged: the same */
        freq_line = f;
        freq_zeros = ui_text(lv_obj_get_parent(f), lv_obj_get_style_text_font(f, 0), 0x343E4E, "");
        freq_mark = ui_freq_mark_create(lv_obj_get_parent(f));
        lv_obj_add_flag(f, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(f, 6);
        lv_obj_add_event_cb(f, on_freq_line, LV_EVENT_SHORT_CLICKED, 0);
        lv_obj_add_event_cb(f, on_freq_line, LV_EVENT_LONG_PRESSED, 0);
    }
    if (!(scope = ui_layout_find("scope")))
        return;
    ui_scope_on_mode_tap(scope, scope_mode_tapped);
    span_shown = -1;                    /* its window: radio_ui_update */
    scope_apply();                      /* its size and pictures, as last chosen */
    scope_show(scope_on);               /* as M.SCOPE / EXIT left it */
}

/* what the layout does not have: who is calling (call_ui.c) */
/* ---- Live POCSAG clear-alphanumeric message feed overlay (shown in RADIO_POCSAG) ---- */
static lv_obj_t *pocsag_box, *pocsag_hdr, *pocsag_row[4];
static uint32_t pocsag_seq_shown;

static void on_pocsag_clear(lv_event_t *e)
{
    (void)e;
    pocsag_msg_clear();
}

static void pocsag_overlay_create(void)
{
    lv_obj_t *btn;

    pocsag_box = ui_box(screen, 4, 142, 472, 96);
    ui_panel_style(pocsag_box, 6, 0x0A1018, 0x101A26, UI_CYAN);
    lv_obj_add_flag(pocsag_box, LV_OBJ_FLAG_HIDDEN);

    pocsag_hdr = ui_text(pocsag_box, &ui_font_semi_12, UI_CYAN, "POCSAG 512/1200/2400  ALPHANUM");
    lv_obj_set_pos(pocsag_hdr, 8, 4);

    btn = ui_box(pocsag_box, 404, 2, 62, 18);
    ui_tile_style(btn, UI_TILE_NORMAL);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(btn, 6);
    lv_obj_add_event_cb(btn, on_pocsag_clear, LV_EVENT_CLICKED, 0);
    lv_obj_center(ui_text(btn, &ui_font_semi_12, UI_FG, "EFFACER"));

    for (int i = 0; i < 4; i++) {
        pocsag_row[i] = ui_text(pocsag_box, &ui_font_semi_14, i == 0 ? UI_FG : UI_DIM, "");
        lv_obj_set_pos(pocsag_row[i], 8, 22 + i * 18);
        lv_obj_set_width(pocsag_row[i], 456);
        lv_label_set_long_mode(pocsag_row[i], LV_LABEL_LONG_CLIP);
    }
    pocsag_seq_shown = 0xFFFFFFFFu;
}

static void pocsag_overlay_sync(void)
{
    static uint32_t last_syncs;

    if (!pocsag_box)
        return;
    if (tuned_mode() != RADIO_POCSAG) {
        lv_obj_add_flag(pocsag_box, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(pocsag_box, LV_OBJ_FLAG_HIDDEN);
    uint32_t seq = pocsag_msg_seq(), sy = pocsag_stats.syncs;
    if (seq == pocsag_seq_shown && sy == last_syncs)
        return;
    pocsag_seq_shown = seq;
    last_syncs = sy;
    lv_label_set_text_fmt(pocsag_hdr, "POCSAG ALPHANUM   Sync:%lu  Msg:%lu",
                          (unsigned long)sy, (unsigned long)pocsag_stats.msgs_alpha);
    int n = pocsag_msg_count();
    if (n == 0) {
        lv_label_set_text(pocsag_row[0], "En ecoute 512/1200/2400 bps (messages clairs uniquement)...");
        lv_obj_set_style_text_color(pocsag_row[0], ui_c(UI_DIM), 0);
        for (int i = 1; i < 4; i++)
            lv_label_set_text(pocsag_row[i], "");
    } else {
        for (int i = 0; i < 4; i++) {
            struct pocsag_msg m;
            if (i < n && pocsag_msg_get(i, &m)) {
                char line[120];
                lv_snprintf(line, sizeof line, "[%07lu %u] %s",
                            (unsigned long)m.ric, (unsigned)m.baud, m.text);
                lv_label_set_text(pocsag_row[i], line);
                lv_obj_set_style_text_color(pocsag_row[i], ui_c(i == 0 ? UI_GREEN : UI_FG), 0);
            } else {
                lv_label_set_text(pocsag_row[i], "");
            }
        }
    }
}

/* ---- Live APRS overlay over scope area (shown in RADIO_APRS) ---- */
static lv_obj_t *aprs_box, *aprs_hdr, *aprs_row[3], *aprs_son_btn, *aprs_son_lbl;
static uint32_t aprs_seq_shown;

static void on_aprs_open_map(lv_event_t *e)
{
    (void)e;
    menu_ui_open_aprs();
}

static void on_aprs_son(lv_event_t *e)
{
    (void)e;
    aprs_audio_mon = !aprs_audio_mon;
    if (aprs_son_btn)
        ui_tile_style(aprs_son_btn, aprs_audio_mon ? UI_TILE_CYAN : UI_TILE_NORMAL);
    if (aprs_son_lbl)
        lv_label_set_text(aprs_son_lbl, aprs_audio_mon ? "SON ON" : "SON");
}

static void on_aprs_tx_beacon(lv_event_t *e)
{
    (void)e;
    if (!radio_tx_possible()) {
        menu_ui_note_in("TX refuse (verifier My Call / Freq)", UI_RED);
        return;
    }
    radio_want_tx = 3;
    menu_ui_note("Emission balise APRS...");
}

static void aprs_overlay_create(void)
{
    lv_obj_t *b1, *b2;

    aprs_box = ui_box(screen, 4, 142, 472, 96);
    ui_panel_style(aprs_box, 6, 0x0A1018, 0x101A26, UI_GREEN);
    lv_obj_add_flag(aprs_box, LV_OBJ_FLAG_HIDDEN);

    aprs_hdr = ui_text(aprs_box, &ui_font_semi_12, UI_GREEN, "APRS 1200   RX:0  TX:0");
    lv_obj_set_pos(aprs_hdr, 8, 5);

    aprs_son_btn = ui_box(aprs_box, 224, 3, 62, 22);
    ui_tile_style(aprs_son_btn, aprs_audio_mon ? UI_TILE_CYAN : UI_TILE_NORMAL);
    lv_obj_add_flag(aprs_son_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(aprs_son_btn, 4);
    lv_obj_add_event_cb(aprs_son_btn, on_aprs_son, LV_EVENT_CLICKED, 0);
    aprs_son_lbl = ui_text(aprs_son_btn, &ui_font_semi_12, UI_FG, aprs_audio_mon ? "SON ON" : "SON");
    lv_obj_center(aprs_son_lbl);

    b1 = ui_box(aprs_box, 290, 3, 94, 22);
    ui_tile_style(b1, UI_TILE_CYAN);
    lv_obj_add_flag(b1, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(b1, 4);
    lv_obj_add_event_cb(b1, on_aprs_open_map, LV_EVENT_CLICKED, 0);
    lv_obj_center(ui_text(b1, &ui_font_bold_16, UI_FG, "CARTE OSM"));

    b2 = ui_box(aprs_box, 388, 3, 78, 22);
    ui_tile_style(b2, UI_TILE_NORMAL);
    lv_obj_add_flag(b2, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(b2, 4);
    lv_obj_add_event_cb(b2, on_aprs_tx_beacon, LV_EVENT_CLICKED, 0);
    lv_obj_center(ui_text(b2, &ui_font_bold_16, UI_FG, "BALISE"));

    for (int i = 0; i < 3; i++) {
        aprs_row[i] = ui_text(aprs_box, &ui_font_semi_14, i == 0 ? UI_FG : UI_DIM, "");
        lv_obj_set_pos(aprs_row[i], 8, 28 + i * 21);
        lv_obj_set_width(aprs_row[i], 456);
        lv_label_set_long_mode(aprs_row[i], LV_LABEL_LONG_CLIP);
    }
    aprs_seq_shown = 0xFFFFFFFFu;
}

static void aprs_overlay_sync(void)
{
    static uint32_t last_tx;

    if (!aprs_box)
        return;
    if (tuned_mode() != RADIO_APRS) {
        lv_obj_add_flag(aprs_box, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(aprs_box, LV_OBJ_FLAG_HIDDEN);
    {
        static int last_son = -1;
        if (aprs_audio_mon != last_son) {
            last_son = aprs_audio_mon;
            if (aprs_son_btn)
                ui_tile_style(aprs_son_btn, aprs_audio_mon ? UI_TILE_CYAN : UI_TILE_NORMAL);
            if (aprs_son_lbl)
                lv_label_set_text(aprs_son_lbl, aprs_audio_mon ? "SON ON" : "SON");
        }
    }
    uint32_t seq = aprs_seq(), txb = aprs_stats.tx_beacons;
    if (seq == aprs_seq_shown && txb == last_tx)
        return;
    aprs_seq_shown = seq;
    last_tx = txb;
    lv_label_set_text_fmt(aprs_hdr, "APRS 1200   RX:%lu  TX:%lu  %s",
                          (unsigned long)aprs_stats.rx_frames, (unsigned long)txb,
                          gps.fix ? "GPS OK" : "GPS...");
    int n = aprs_station_count();
    if (n == 0) {
        lv_label_set_text(aprs_row[0], "Ecoute APRS 1200 bauds (144.800 MHz EU) - PTT/BALISE pour emettre");
        lv_obj_set_style_text_color(aprs_row[0], ui_c(UI_DIM), 0);
        lv_label_set_text(aprs_row[1], "");
        lv_label_set_text(aprs_row[2], "");
    } else {
        for (int i = 0; i < 3; i++) {
            struct aprs_station st;
            if (i < n && aprs_station_get(i, &st)) {
                char line[112];
                if (st.has_pos)
                    lv_snprintf(line, sizeof line, "%s  %d.%02d%c %d.%02d%c  %s",
                                st.call,
                                (int)((st.lat_e6 < 0 ? -st.lat_e6 : st.lat_e6) / 1000000),
                                (int)((st.lat_e6 < 0 ? -st.lat_e6 : st.lat_e6) / 10000 % 100),
                                st.lat_e6 >= 0 ? 'N' : 'S',
                                (int)((st.lon_e6 < 0 ? -st.lon_e6 : st.lon_e6) / 1000000),
                                (int)((st.lon_e6 < 0 ? -st.lon_e6 : st.lon_e6) / 10000 % 100),
                                st.lon_e6 >= 0 ? 'E' : 'W',
                                st.comment);
                else
                    lv_snprintf(line, sizeof line, "%s  %s", st.call, st.comment);
                lv_label_set_text(aprs_row[i], line);
                lv_obj_set_style_text_color(aprs_row[i], ui_c(i == 0 ? UI_AMBER : UI_FG), 0);
            } else {
                lv_label_set_text(aprs_row[i], "");
            }
        }
    }
}

/* ---- Live ACARS / VDL2 Aviation overlay over scope area ---- */
static lv_obj_t *avia_box, *avia_hdr, *avia_row[3], *avia_son_btn, *avia_son_lbl;
static uint32_t avia_seq_shown;
static int avia_af_i, avia_vf_i;

static void on_avia_open_map(lv_event_t *e)
{
    (void)e;
    menu_ui_open_acars();
}

static void on_avia_son(lv_event_t *e)
{
    (void)e;
    if (tuned_mode() == RADIO_ACARS)
        acars_audio_mon = !acars_audio_mon;
}

static void on_avia_freq(lv_event_t *e)
{
    static const uint32_t af[] = { 131725000u, 131525000u, 131825000u, 136900000u };
    static const uint32_t vf[] = { 136975000u, 136725000u, 136775000u, 136875000u };
    (void)e;
    if (tuned_mode() == RADIO_VDL2) {
        avia_vf_i = (avia_vf_i + 1) & 3;
        radio_request(vf[avia_vf_i], RADIO_VDL2);
    } else {
        avia_af_i = (avia_af_i + 1) & 3;
        radio_request(af[avia_af_i], RADIO_ACARS);
    }
}

static void avia_overlay_create(void)
{
    lv_obj_t *b1, *b2;

    avia_box = ui_box(screen, 4, 142, 472, 96);
    ui_panel_style(avia_box, 6, 0x0A1018, 0x101A26, UI_CYAN);
    lv_obj_add_flag(avia_box, LV_OBJ_FLAG_HIDDEN);

    avia_hdr = ui_text(avia_box, &ui_font_semi_12, UI_CYAN, "ACARS / VDL2");
    lv_obj_set_pos(avia_hdr, 8, 5);

    avia_son_btn = ui_box(avia_box, 224, 3, 62, 22);
    ui_tile_style(avia_son_btn, UI_TILE_NORMAL);
    lv_obj_add_flag(avia_son_btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(avia_son_btn, 4);
    lv_obj_add_event_cb(avia_son_btn, on_avia_son, LV_EVENT_CLICKED, 0);
    avia_son_lbl = ui_text(avia_son_btn, &ui_font_semi_12, UI_FG, "SON");
    lv_obj_center(avia_son_lbl);

    b1 = ui_box(avia_box, 290, 3, 84, 22);
    ui_tile_style(b1, UI_TILE_NORMAL);
    lv_obj_add_flag(b1, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(b1, 4);
    lv_obj_add_event_cb(b1, on_avia_freq, LV_EVENT_CLICKED, 0);
    lv_obj_center(ui_text(b1, &ui_font_semi_12, UI_FG, "FREQ EU"));

    b2 = ui_box(avia_box, 378, 3, 88, 22);
    ui_tile_style(b2, UI_TILE_CYAN);
    lv_obj_add_flag(b2, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(b2, 4);
    lv_obj_add_event_cb(b2, on_avia_open_map, LV_EVENT_CLICKED, 0);
    lv_obj_center(ui_text(b2, &ui_font_semi_12, UI_FG, "CARTE/LOG"));

    for (int i = 0; i < 3; i++) {
        avia_row[i] = ui_text(avia_box, &ui_font_semi_12, i == 0 ? UI_FG : UI_DIM, "");
        lv_obj_set_pos(avia_row[i], 8, 28 + i * 21);
        lv_obj_set_width(avia_row[i], 456);
        lv_label_set_long_mode(avia_row[i], LV_LABEL_LONG_CLIP);
    }
    avia_seq_shown = 0xFFFFFFFFu;
}

static void avia_overlay_sync(void)
{
    static int last_mode = -1, last_son = -1;
    static uint32_t last_vdl;
    int m = tuned_mode();

    if (!avia_box)
        return;
    if (m != RADIO_ACARS && m != RADIO_VDL2) {
        lv_obj_add_flag(avia_box, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_remove_flag(avia_box, LV_OBJ_FLAG_HIDDEN);
    int is_vdl = (m == RADIO_VDL2);
    if (m != last_mode || acars_audio_mon != last_son) {
        last_mode = m;
        last_son = acars_audio_mon;
        int on = !is_vdl && acars_audio_mon;
        ui_tile_style(avia_son_btn, on ? UI_TILE_CYAN : UI_TILE_NORMAL);
        lv_label_set_text(avia_son_lbl, is_vdl ? "D8PSK" : (on ? "SON ON" : "SON"));
        avia_seq_shown = 0xFFFFFFFFu;
    }
    uint32_t seq = acars_seq(), vok = vdl2_stats.avlc_ok;
    if (seq == avia_seq_shown && vok == last_vdl)
        return;
    avia_seq_shown = seq;
    last_vdl = vok;
    if (is_vdl)
        lv_label_set_text_fmt(avia_hdr, "VDL2 31.5k  AVLC:%lu  ACARS:%lu",
                              (unsigned long)vok, (unsigned long)vdl2_stats.acars_ok);
    else
        lv_label_set_text_fmt(avia_hdr, "ACARS 2400  RX:%lu  Avions:%d",
                              (unsigned long)acars_stats.rx_frames, acars_craft_count());
    int nm = acars_msg_count();
    if (nm == 0) {
        lv_label_set_text(avia_row[0], is_vdl ?
            "Ecoute VDL2 D8PSK (136.975 / 136.725 / 136.775 MHz EU) - FREQ EU" :
            "Ecoute ACARS AM MSK (131.725 / 131.525 / 131.825 MHz EU) - FREQ EU");
        lv_obj_set_style_text_color(avia_row[0], ui_c(UI_DIM), 0);
        lv_label_set_text(avia_row[1], "");
        lv_label_set_text(avia_row[2], "");
    } else {
        for (int i = 0; i < 3; i++) {
            struct acars_msg msg;
            if (i < nm && acars_msg_get(i, &msg)) {
                char line[128], who[20];
                const char *tag = msg.src == AV_SRC_VDL2 ? "V2" : (msg.src == AV_SRC_GSIF ? "GS" : "AC");
                if (msg.reg[0] && msg.flight[0])
                    lv_snprintf(who, sizeof who, "%s/%s", msg.reg, msg.flight);
                else if (msg.reg[0])
                    lv_snprintf(who, sizeof who, "%s", msg.reg);
                else
                    lv_snprintf(who, sizeof who, "%06lX", (unsigned long)msg.icao);
                lv_snprintf(line, sizeof line, "[%s] %s (%s): %s", tag, who, msg.label, msg.text);
                lv_label_set_text(avia_row[i], line);
                lv_obj_set_style_text_color(avia_row[i], ui_c(i == 0 ? UI_AMBER : UI_FG), 0);
            } else {
                lv_label_set_text(avia_row[i], "");
            }
        }
    }
}

static void setup_call(void)
{
    call_ui_attach(screen);
    pocsag_overlay_create();
    aprs_overlay_create();
    avia_overlay_create();
    ft8_panel_create(screen);
}

/* a few seconds of a message at the bottom of the screen */
static void toast(const char *text)
{
    lv_obj_t *l = ui_text(lv_layer_top(), &ui_font_semi_14, UI_FG, text);

    lv_obj_set_width(l, LV_HOR_RES - 40);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(l, ui_c(0x5A1814), 0);
    lv_obj_set_style_border_width(l, 1, 0);
    lv_obj_set_style_border_color(l, ui_c(UI_RED), 0);
    lv_obj_set_style_radius(l, 6, 0);
    lv_obj_set_style_pad_all(l, 6, 0);
    lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -40);
    lv_obj_delete_delayed(l, 8000);
}

/* ------------------------------------------------------------ public */

void radio_ui_create(void)
{
    char err[96];

    if (radio_ui_layout(0, err, sizeof err))
        LOGE("layout: built-in: %s", err);     /* a mistake in main.jsonc */
}

int radio_ui_layout(const char *text, char *result, int size)
{
    const char *name = text ? "LAYOUT.JSN" : "built-in";
    char err[80];
    lv_obj_t *scr = ui_layout_build(text ? text : ui_layout_default, &app, err, sizeof err);

    if (!scr) {
        format(result, size, "%s: %s; the layout shown stays", name, err);
        LOGW("layout: %s", result);
        toast(result);
        return -1;
    }
    if (screen) {
        if (lv_screen_active() == screen)
            lv_screen_load(scr);
        lv_obj_delete(screen);
    }
    screen = scr;
    setup_scope();
    setup_call();
    radio_ui_update();
    format(result, size, "%s layout: ok", name);
    return 0;
}

void radio_ui_show(void)
{
    if (screen)
        lv_screen_load(screen);
}

int radio_ui_shown(void)
{
    return screen && lv_screen_active() == screen;
}

/* ------------------------------------------------------------ the physical keys
 *
 * One function a key, called when it goes down (MULTI with RIT on: when it
 * comes up, see radio_ui_input), with the main screen shown and no MENU or
 * history page open (those take their keys first). Each returns 1 when it
 * used the key. A key without its function yet says so (not_yet); its code
 * goes into its function here. */

static int not_yet(enum key k)
{
    char t[32];

    lv_snprintf(t, sizeof t, "%s: not yet", key_name(k));
    menu_ui_note(t);
    return 1;
}

static int no_transmit(void)           /* transmit is locked for now */
{
    menu_ui_note("No transmit yet");
    return 1;
}

/* -- the keys under the screen: MENU FUNCTION M.SCOPE QUICK EXIT */
static int key_menu(void)               /* the MENU screen (menu_ui.h) */
{
    menu_ui_open();
    return 1;
}

static int key_function(void)           /* the FUNC popup, or closed */
{
    if (ui_popup_is_open())
        ui_popup_close();
    else
        open_func_popup();
    return 1;
}

static int key_mscope(void)             /* the scope on / off */
{
    scope_show(!scope_on);
    return 1;
}

static int key_quick(void)              /* the QUICK MENU */
{
    menu_ui_quick();
    return 1;
}

static int key_exit(void)               /* a popup closed; scan stopped; else scope off */
{
    if (ui_popup_is_open())
        ui_popup_close();
    else if (scan_active()) {
        scan_stop();
        menu_ui_note("Scan arrete");
    } else if (ft8_panel_key_exit()) {
        ui_layout_update();
    } else
        scope_show(0);
    return 1;
}

/* -- the keys beside the screen and on top */
static int key_auto_tune(void) { return no_transmit(); }        /* an external tuner's tuning */
static int key_xfc(void) { return no_transmit(); }              /* listening on the TX frequency */
static int key_vox(void) { return no_transmit(); }              /* VOX on / off */
static int key_speech(void) { return not_yet(KEY_SPEECH); }     /* the frequency and mode spoken */
static int key_call(void) { return not_yet(KEY_CALL); }         /* the call channel */
static int key_mpad(void) { menu_ui_open_mpad(); return 1; }    /* Memo Pad */
static int key_scan(void) { menu_ui_open_scan(); return 1; }    /* SCAN screen */

static int key_rit(void)                /* RIT on / off */
{
    radio_want_rit_on = !rit_on_now();
    radio_ui_update();
    return 1;
}

/* -- the knobs, pushed */
static int key_pbt_push(void) { return not_yet(KEY_PBT_PUSH); }  /* TWIN PBT: held clears it */

static int key_multi_push(void)         /* the MULTI column; a second push closes it */
{
    if (ui_multi_popup_is_open())
        ui_multi_popup_push();
    else
        open_multi_popup();
    return 1;
}

static int key_af_push(void)            /* RF GAIN / SQL on the knob */
{
    knob_push();
    return 1;
}

/* -- the microphone's */
static int key_mic_up(void)             /* a step up, as a detent of the MAIN dial */
{
    tune_by(1);
    return 1;
}

static int key_mic_dn(void)
{
    tune_by(-1);
    return 1;
}

static int key_mic_vm(void) { menu_ui_open_mem(); return 1; }   /* VFO / memory */
static int key_mic_4(void) { return not_yet(KEY_MIC_4); }       /* the fourth level (HM-243: none) */

static int (*const key_fn[KEY_COUNT])(void) = {
    [KEY_MENU] = key_menu,         [KEY_FUNCTION] = key_function, [KEY_MSCOPE] = key_mscope,
    [KEY_QUICK] = key_quick,       [KEY_EXIT] = key_exit,         [KEY_AUTO_TUNE] = key_auto_tune,
    [KEY_XFC] = key_xfc,           [KEY_SPEECH] = key_speech,     [KEY_VOX] = key_vox,
    [KEY_CALL] = key_call,         [KEY_RIT] = key_rit,           [KEY_MPAD] = key_mpad,
    [KEY_SCAN] = key_scan,         [KEY_PBT_PUSH] = key_pbt_push, [KEY_MULTI_PUSH] = key_multi_push,
    [KEY_AF_PUSH] = key_af_push,   [KEY_MIC_UP] = key_mic_up,     [KEY_MIC_DN] = key_mic_dn,
    [KEY_MIC_VM] = key_mic_vm,     [KEY_MIC_4] = key_mic_4,
};

static int on_key(enum key k)
{
    return k > KEY_NONE && k < KEY_COUNT && key_fn[k] ? key_fn[k]() : 0;
}

int radio_ui_input(const struct input_event *e)
{
    static int counts;                  /* main dial counts short of a cycle */

    if (!radio_ui_shown())
        return 0;
    if (menu_ui_input(e))               /* a MENU / SET / QUICK page open: its keys */
        return 1;
    if (call_ui_input(e))               /* a history page open: the dial and EXIT are its */
        return 1;
    switch (e->type) {
    case INPUT_DIAL:
        if (e->id == DIAL_MAIN) {
            if (scan_active())
                scan_stop();
            counts += e->value;
            if (counts / 4) {
                if (ft8_panel_dial(counts / 4))
                    ;
                else if (mem_active() >= 0)
                    mem_step_by(counts / 4);
                else
                    tune_by(counts / 4);
            }
            counts %= 4;
        } else if (e->id == DIAL_AF) {
            knob_turn(e->value);
        } else if (e->id == DIAL_MULTI && ui_span_popup_is_open()) {
            ui_span_popup_turn(e->value);       /* the SPAN popup's width */
        } else if (e->id == DIAL_MULTI && ui_filter_popup_is_open()) {
            ui_filter_popup_turn(e->value);     /* the filter's width or a PBT */
        } else if (e->id == DIAL_MULTI && rit_on_now() && !ui_multi_popup_is_open()) {
            rit_by(e->value);           /* RIT on: the knob is RIT's, as stock */
        } else if (e->id == DIAL_MULTI && ui_multi_popup_is_open()) {
            ui_multi_popup_turn(e->value);
        } else if (e->id == DIAL_MULTI) {
            if (scan_active())
                scan_stop();
            if (mem_active() >= 0)
                mem_step_by(e->value);
            else
                tune_by(e->value);
        } else {
            return 0;
        }
        return 1;
    case INPUT_KEY:
        if (e->id == KEY_MULTI_PUSH && ui_span_popup_is_open()) {
            if (e->value)
                ui_span_popup_push();   /* the width: 1-2-5 or fine */
            return 1;
        }
        if (e->id == KEY_MULTI_PUSH && ui_filter_popup_is_open()) {
            if (e->value)
                ui_filter_popup_push(); /* the width, PBT1, PBT2 */
            return 1;
        }
        /* MULTI with RIT on: held 1 s clears RIT (stock's CLR, done in
         * radio_ui_update while it is held); shorter, on release, as below */
        if (e->id == KEY_MULTI_PUSH && rit_on_now() && !ui_multi_popup_is_open()) {
            if (e->value) {
                multi_down = xTaskGetTickCount();
                multi_held = 1;
                return 1;
            }
            if (!multi_held)            /* the hold cleared RIT: nothing more */
                return 1;
            multi_held = 0;
        } else if (!e->value) {         /* act on the key going down */
            return 0;
        }
        return on_key((enum key)e->id);
    default:
        return 0;
    }
}

/* made-up scope data: noise and a few stations, moving a little */
static void demo_line(uint32_t centre)
{
    static uint8_t line[240];
    static uint32_t seed = 1;
    static unsigned t;
    static const struct { int at, width, level; } st[] = {
        { 40, 10, 150 }, { 96, 14, 120 }, { 120, 16, 210 }, { 168, 12, 170 }, { 214, 9, 90 },
    };

    t++;
    for (int i = 0; i < 240; i++) {
        int v;

        seed = seed * 1103515245 + 12345;
        v = 40 + (seed >> 16 & 31);
        for (unsigned k = 0; k < sizeof st / sizeof st[0]; k++) {
            int d = i - st[k].at, w = st[k].width;

            if (d > -w && d < w) {
                int lvl = st[k].level - (int)((t * 7 + k * 40) % 60);

                v += lvl * (w * w - d * d) / (w * w);
            }
        }
        line[i] = v > 255 ? 255 : v;
    }
    ui_scope_push(scope, line, 240);
}

void radio_ui_update(void)
{
    uint32_t hz = tuned();

    {                                   /* another station: RDS starts again */
        static uint32_t rds_hz;

        if (radio.hz != rds_hz) {
            rds_hz = radio.hz;
            rds_clear();
        }
    }
    /* the scope's size as the settings say, like the panels round it
     * (B_SCOPE_NORMAL / B_SCOPE_EXPD): set once at start-up only, it kept
     * the normal size when the settings came in after it, and the
     * enlarged view had a gap over the scope until EXPD was pressed twice
     * [HW]. Nothing happens while it is right (ui_scope_set_view). */
    scope_apply();

    if (!screen)
        return;
    {                                   /* a transmission refused: who we are not set, or the band */
        static unsigned refusals;

        if (radio_tx_refusals != refusals) {
            char t[48];

            refusals = radio_tx_refusals;
            if (radio_tx_refused_band)
                lv_snprintf(t, sizeof t, "%s", (const char *)radio_tx_refused);
            else
                lv_snprintf(t, sizeof t, "No %s: SET > My Station", (const char *)radio_tx_refused);
            menu_ui_note_in(t, radio_tx_refused_band ? UI_RED : UI_CYAN);
        }
    }
    tx_warning();
    battery_notes();
    if (ui_span_popup_is_open()) {      /* the span and edges as they are now */
        struct ui_span_view v = span_view();

        ui_span_popup_refresh(&v);
    }
    if (multi_held && xTaskGetTickCount() - multi_down >= pdMS_TO_TICKS(1000)) {
        multi_held = 0;                 /* CLR: RIT to 0 */
        radio_want_rit = 0;
    }
    ui_layout_update();
    ts990_sync();
    pocsag_overlay_sync();
    aprs_overlay_sync();
    avia_overlay_sync();
    ft8_panel_sync();
    rds_place();
    /* until the receiver is set up, the scope says how the DSP's start-up
     * goes: the step under way, or the one that failed */
    if (scope && !demo && (radio.rx != ready_shown ||
                           (!radio.rx && dsp_status.seq != dsp_seq_shown))) {
        char note[72] = "DSP starting ...";

        ready_shown = radio.rx;
        dsp_seq_shown = dsp_status.seq;
        for (int i = 0; i < DSP_LINES; i++)
            if (dsp_status.state[i] == DSP_BAD)
                format(note, sizeof note, "DSP: %s", dsp_status.line[i]);
        ui_scope_clear(scope, radio.rx ? 0 : note);
    }
    /* a new span: its label, and the waterfall cleared (its lines were
     * another width) */
    /* the window: in CENTER on the station; in FIX where radio.c puts it
     * (radio_scope_centre). A new span, mode or FIX window clears the
     * waterfall: its lines were of another window. */
    if (scope) {
        static uint32_t centre_shown;
        static int fix_shown = -1;
        int khz = span_khz() ? span_khz() : 1000, fix = radio.scope_fix;
        uint32_t rx = rx_hz();          /* the marker and the window: the receiver's (RIT) */
        uint32_t centre = radio_scope_centre(rx);   /* CENTER: rx, unless pushed in */

        if (khz != span_shown || fix != fix_shown || (fix && centre != centre_shown)) {
            if (span_shown > 0 && !demo && radio.rx)
                ui_scope_clear(scope, 0);
            span_shown = khz;
            fix_shown = fix;
            centre_shown = centre;
        }
        ui_scope_set_span(scope, centre, (uint32_t)khz * 1000, fix);
        ui_scope_set_tuning(scope, rx);
    }
    /* each new sweep: the spectrum, and a waterfall line */
    if (scope && !demo && radio.rx) {
        static uint32_t seen;
        uint32_t n = scope_sweeps;

        if (n != seen) {
            seen = n;
            ui_scope_push(scope, scope_line(), SCOPE_BINS);
        }
    }
    if (scope && demo) {
        static const struct ui_spot spots[] = {
            { 0, "DEMO", UI_AMBER },
        };
        struct ui_spot sp = spots[0];

        sp.hz = hz;
        ui_scope_set_spots(scope, &sp, 1);
        demo_line(hz);
    }
    if (ui_multi_popup_is_open()) {
        multi_values();
        ui_multi_popup_refresh();
    }
    menu_ui_update(RADIO_MODE_DV(radio.mode));
    call_ui_update(rx_hz(), radio.rx && RADIO_MODE_DV(radio.mode),
                   radio.rx && radio.smeter >= 0 ? radio_smeter_db(radio.smeter) : -128);
}

void radio_ui_demo(int on)
{
    if (on == demo)
        return;
    demo = on;
    if (!on && scope) {
        ui_scope_set_spots(scope, 0, 0);
        ui_scope_clear(scope, 0);
        ready_shown = -1;               /* the start-up note, if it is still on */
    }
}
