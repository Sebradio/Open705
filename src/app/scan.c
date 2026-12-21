/* Memory / Zone and VFO Range Scanner (scan.h). */
#define LOG_TAG "scan"
#include "FreeRTOS.h"
#include "task.h"
#include "call_rx.h"
#include "lib.h"
#include "log.h"
#include "mem.h"
#include "radio.h"
#include "scan.h"
#include "settings.h"
#include "../modes/tetra.h"

#define DWELL_ANALOG_MS  200
#define DWELL_DV_MS      480
#define SETTLE_MS        140

struct scan_state scan = {
    .kind = SCAN_OFF,
    .resume = SCAN_RES_2S,
    .zone = -1,
    .chan_idx = -1,
    .vfo_lo = 144000000u,
    .vfo_hi = 146000000u,
    .vfo_step = 12500u,
    .vfo_cur = 144000000u,
    .vfo_mode = RADIO_FM,
    .sq_db = -30,
};

static TickType_t step_at;      /* when we stepped to the current channel/freq */
static TickType_t drop_at;      /* when the signal dropped (0 while active) */
static int cfg_loaded;

static void load_cfg(void)
{
    struct settings s;

    if (cfg_loaded)
        return;
    cfg_loaded = 1;
    settings_get(&s);
    if (s.scan_resume < SCAN_RES_N)
        scan.resume = (enum scan_resume)s.scan_resume;
    if (s.scan_sq_db >= -54 && s.scan_sq_db <= 20 && s.scan_sq_db != 0)
        scan.sq_db = s.scan_sq_db;
}

const char *scan_resume_name(enum scan_resume r)
{
    static const char *const names[SCAN_RES_N] = { "2s", "5s", "Hold" };

    return (unsigned)r < SCAN_RES_N ? names[r] : "2s";
}

void scan_set_resume(enum scan_resume r)
{
    struct settings s;

    if ((unsigned)r >= SCAN_RES_N)
        return;
    load_cfg();
    scan.resume = r;
    settings_get(&s);
    s.scan_resume = (uint8_t)r;
    settings_set(&s);
}

void scan_set_sq_db(int db)
{
    struct settings s;

    if (db < -54)
        db = -54;
    if (db > 20)
        db = 20;
    load_cfg();
    scan.sq_db = db;
    settings_get(&s);
    s.scan_sq_db = (int8_t)(db == 0 ? 1 : db);
    settings_set(&s);
}

int scan_active(void)
{
    return scan.kind != SCAN_OFF;
}

/* Find next eligible memory channel after @start (-1 to start from 0). */
static int next_mem_chan(int start, int zone, int dv_only)
{
    int n = mem_count();
    struct mem_chan c;

    if (n <= 0)
        return -1;
    for (int step = 1; step <= n; step++) {
        int i = (start + step) % n;

        if (!mem_get(i, &c))
            continue;
        if (c.flags & MEM_F_SKIP)
            continue;
        if (zone >= 0 && (int)c.zone != zone)
            continue;
        if (dv_only && !RADIO_MODE_DV(c.mode))
            continue;
        if (!radio_can_tune(c.rx_hz) || !radio_mode_ok(c.mode, c.rx_hz))
            continue;
        return i;
    }
    return -1;
}

int scan_start_mem(int zone, int dv_only)
{
    int first;

    load_cfg();
    first = next_mem_chan(-1, zone, dv_only);
    if (first < 0)
        return -1;
    scan.kind = SCAN_MEM;
    scan.zone = zone;
    scan.dv_only = dv_only ? 1 : 0;
    scan.chan_idx = first;
    scan.paused = 0;
    scan.hits = 0;
    drop_at = 0;
    radio_scan_mute = 1;
    mem_apply(first);
    step_at = xTaskGetTickCount();
    LOGI("mem scan started (zone %d, dv %d, first #%d)", zone, dv_only, first + 1);
    return 0;
}

int scan_start_vfo(uint32_t lo_hz, uint32_t hi_hz, uint32_t step_hz, int mode)
{
    load_cfg();
    if (lo_hz >= hi_hz || step_hz < 100 || !radio_can_tune(lo_hz) || !radio_can_tune(hi_hz))
        return -1;
    if (mode < 0 || mode >= RADIO_MODES || !radio_mode_ok(mode, lo_hz))
        mode = RADIO_FM;
    scan.kind = SCAN_VFO;
    scan.vfo_lo = lo_hz;
    scan.vfo_hi = hi_hz;
    scan.vfo_step = step_hz;
    scan.vfo_cur = lo_hz;
    scan.vfo_mode = mode;
    scan.paused = 0;
    scan.hits = 0;
    drop_at = 0;
    radio_scan_mute = 1;
    mem_clear_active();
    radio_request(lo_hz, mode);
    step_at = xTaskGetTickCount();
    LOGI("vfo scan started (%lu..%lu Hz, step %lu, %s)", (unsigned long)lo_hz,
         (unsigned long)hi_hz, (unsigned long)step_hz, mem_mode_name(mode));
    return 0;
}

void scan_stop(void)
{
    radio_scan_mute = 0;
    if (scan.kind != SCAN_OFF) {
        LOGI("scan stopped (%lu hits)", (unsigned long)scan.hits);
        scan.kind = SCAN_OFF;
        scan.paused = 0;
    }
}

static void advance(void)
{
    radio_scan_mute = 1;
    if (scan.kind == SCAN_MEM) {
        int next = next_mem_chan(scan.chan_idx, scan.zone, scan.dv_only);

        if (next < 0) {
            scan_stop();
            return;
        }
        scan.chan_idx = next;
        mem_apply(next);
    } else if (scan.kind == SCAN_VFO) {
        uint32_t next = scan.vfo_cur + scan.vfo_step;

        if (next > scan.vfo_hi || next < scan.vfo_lo)
            next = scan.vfo_lo;
        scan.vfo_cur = next;
        radio_request(next, scan.vfo_mode);
    }
    scan.paused = 0;
    drop_at = 0;
    step_at = xTaskGetTickCount();
}

void scan_skip_current(void)
{
    if (scan.kind != SCAN_OFF)
        advance();
}

static int signal_detected(void)
{
    int sm_hit = radio.smeter >= 0 && radio_smeter_db(radio.smeter) >= scan.sq_db;

    if (!radio.rx)
        return 0;
    if (RADIO_MODE_DV(radio.mode)) {
        if (call_rx_active())
            return 1;
        if (radio.mode == RADIO_TETRA) {
            struct tetra_status st;

            tetra_mode_get_status(&st);
            if (st.sync || st.in_call)
                return 1;
        }
        return sm_hit;
    }
    if (radio.sql >= 127) {
        int t = ((radio.sql - 127) * 16383 >> 7) + (scan.paused ? 0 : 364);

        return radio.smeter >= 0 && radio_smeter_scaled(radio.smeter) > t;
    }
    return sm_hit;
}

void scan_poll(void)
{
    TickType_t now;
    uint32_t elapsed_ms, dwell_ms;
    int sig;

    if (scan.kind == SCAN_OFF)
        return;
    if (radio_tx.on) {
        scan_stop();
        return;
    }
    now = xTaskGetTickCount();
    elapsed_ms = (now - step_at) * portTICK_PERIOD_MS;
    if (elapsed_ms < SETTLE_MS)
        return;

    sig = signal_detected();
    if (sig) {
        if (!scan.paused) {
            scan.paused = 1;
            scan.hits++;
            radio_scan_mute = 0;
        }
        drop_at = 0;
        return;
    }

    if (scan.paused) {
        if (scan.resume == SCAN_RES_HOLD)
            return;
        if (!drop_at) {
            drop_at = now;
            return;
        }
        uint32_t hold_ms = scan.resume == SCAN_RES_5S ? 5000u : 2000u;

        if ((now - drop_at) * portTICK_PERIOD_MS >= hold_ms)
            advance();
        return;
    }

    dwell_ms = RADIO_MODE_DV(radio.mode) ? DWELL_DV_MS : DWELL_ANALOG_MS;
    if (elapsed_ms >= dwell_ms)
        advance();
}
