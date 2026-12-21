/* Memory channels and named zones (mem.h). */
#define LOG_TAG "mem"
#include "FreeRTOS.h"
#include "task.h"
#include "errors.h"
#include "fat.h"
#include "lib.h"
#include "log.h"
#include "mem.h"
#include "radio.h"
#include "remote.h"
#include "settings.h"
#include "../modes/dmr.h"
#include "../modes/ysf.h"
#include "../modes/p25.h"
#include "../modes/nxdn.h"
#include "../modes/m17.h"
#include "../modes/tetra.h"

#define DATE       0x5B87               /* 2025-12-07 */
#define SAVE_DELAY pdMS_TO_TICKS(2500)  /* coalesce rapid edits before writing SD */

static struct mem_zone zones[MEM_MAX_ZONES] = {
    { "General" },
};
static int n_zones = 1;
static struct mem_chan chans[MEM_MAX_CHANS];
static int n_chans;
static uint32_t seq = 1;
static int active_idx = -1;
static int dirty;
static TickType_t changed;
static int loaded;
static volatile int want_reload, want_save;

/* Serialisation buffer (~22.5 KB, used only by remote_task) */
static uint8_t file_buf[MEM_HEADER + MEM_MAX_ZONES * sizeof(struct mem_zone) +
                        MEM_MAX_CHANS * sizeof(struct mem_chan)] __attribute__((aligned(4)));

static const char *const mode_names[RADIO_MODES] = {
    "LSB", "USB", "CW", "CW-R", "RTTY", "AM", "FM", "WFM",
    "DV", "DMR", "YSF", "P25", "M17", "NXDN-N", "NXDN", "TETRA", "POCSAG", "APRS", "ACARS", "VDL2",
};

const char *mem_mode_name(int mode)
{
    return mode >= 0 && mode < RADIO_MODES ? mode_names[mode] : "?";
}

static void put_le(uint8_t *p, uint32_t v, int k)
{
    for (int i = 0; i < k; i++, v >>= 8)
        p[i] = (uint8_t)v;
}

static uint32_t get_le(const uint8_t *p, int k)
{
    uint32_t v = 0;

    while (k--)
        v = v << 8 | p[k];
    return v;
}

static void touched(void)               /* caller holds critical section */
{
    seq++;
    dirty = 1;
    changed = xTaskGetTickCount();
}

static void copy_str(char *dst, int dst_sz, const char *src)
{
    int i = 0;

    if (src) {
        while (src[i] && i < dst_sz - 1) {
            dst[i] = src[i];
            i++;
        }
    }
    while (i < dst_sz)
        dst[i++] = 0;
}

static void sanitise_chan(struct mem_chan *c)
{
    c->name[MEM_NAME_LEN - 1] = 0;
    c->dstar_ur[8] = 0;
    c->dstar_rpt1[8] = 0;
    c->dstar_rpt2[8] = 0;
    if (c->mode >= RADIO_MODES)
        c->mode = RADIO_FM;
    if (c->zone >= (uint8_t)n_zones)
        c->zone = 0;
    if (c->dup > MEM_DUP_SPLIT)
        c->dup = MEM_DUP_SIMPLEX;
    if (c->preamp > RADIO_PREAMPS)
        c->preamp = 0;
    if (c->tx_power > 100)
        c->tx_power = 100;
}

/* Parse a loaded MEMORY.BIN image in file_buf (size bytes). Returns 0 on ok. */
static int parse_file(uint32_t size)
{
    uint32_t nz, nc, payload_len;

    if (size < MEM_HEADER || memcmp(file_buf, "IC705MEM", 8) != 0)
        return E_VERIFY;
    if (file_buf[8] != MEM_VERSION)
        return E_VERIFY;
    nz = file_buf[9];
    nc = get_le(file_buf + 10, 2);
    if (nz < 1 || nz > MEM_MAX_ZONES || nc > MEM_MAX_CHANS)
        return E_VERIFY;
    payload_len = nz * sizeof(struct mem_zone) + nc * sizeof(struct mem_chan);
    if (size != MEM_HEADER + payload_len)
        return E_VERIFY;
    if (crc32(file_buf + MEM_HEADER, payload_len) != get_le(file_buf + 12, 4))
        return E_VERIFY;

    taskENTER_CRITICAL();
    n_zones = (int)nz;
    memcpy(zones, file_buf + MEM_HEADER, nz * sizeof(struct mem_zone));
    for (uint32_t i = 0; i < nz; i++) {
        zones[i].name[MEM_NAME_LEN - 1] = 0;
        if (!zones[i].name[0])
            format(zones[i].name, MEM_NAME_LEN, "Zone %lu", (unsigned long)(i + 1));
    }
    n_chans = (int)nc;
    if (nc)
        memcpy(chans, file_buf + MEM_HEADER + nz * sizeof(struct mem_zone),
               nc * sizeof(struct mem_chan));
    for (uint32_t i = 0; i < nc; i++)
        sanitise_chan(&chans[i]);
    if (active_idx >= n_chans)
        active_idx = -1;
    dirty = 0;
    seq++;
    taskEXIT_CRITICAL();
    LOGI("%s: %lu zones, %lu channels", MEM_FILE, (unsigned long)nz, (unsigned long)nc);
    return 0;
}

int mem_reload(void)
{
    uint32_t cluster, size;
    int r;

    if (!ic705_dir && (r = card_open()))
        return r;
    loaded = 1;
    if ((r = fat_find_in(ic705_dir, MEM_FILE, 0, &cluster, &size)))
        return r;
    if (size > sizeof file_buf)
        return E_TOOBIG;
    if ((r = fat_load(cluster, size, file_buf, sizeof file_buf)))
        return r;
    return parse_file(size);
}

void mem_load(void)
{
    int r = mem_reload();

    if (r && r != E_NOFILE)
        LOGW("%s: load failed (%s); starting empty", MEM_FILE, error_name(r));
}

int mem_save(void)
{
    uint32_t nz, nc, zlen, clen, payload_len;
    int r;

    if (!ic705_dir && (r = card_open()))
        return r;
    loaded = 1;
    taskENTER_CRITICAL();
    nz = (uint32_t)n_zones;
    nc = (uint32_t)n_chans;
    zlen = nz * sizeof(struct mem_zone);
    clen = nc * sizeof(struct mem_chan);
    memcpy(file_buf + MEM_HEADER, zones, zlen);
    if (clen)
        memcpy(file_buf + MEM_HEADER + zlen, chans, clen);
    dirty = 0;
    taskEXIT_CRITICAL();

    payload_len = zlen + clen;
    memcpy(file_buf, "IC705MEM", 8);
    file_buf[8] = MEM_VERSION;
    file_buf[9] = (uint8_t)nz;
    put_le(file_buf + 10, nc, 2);
    put_le(file_buf + 12, crc32(file_buf + MEM_HEADER, payload_len), 4);
    if ((r = fat_write(ic705_dir, MEM_FILE, file_buf, MEM_HEADER + payload_len, DATE, 0))) {
        LOGW("%s: write failed: %s", MEM_FILE, error_name(r));
        taskENTER_CRITICAL();
        touched();
        taskEXIT_CRITICAL();
        return r;
    }
    LOGI("%s: saved %lu zones, %lu channels (%lu B)", MEM_FILE, (unsigned long)nz,
         (unsigned long)nc, (unsigned long)(MEM_HEADER + payload_len));
    return 0;
}

void mem_request_reload(void)
{
    want_reload = 1;
}

void mem_request_save(void)
{
    want_save = 1;
}

void mem_poll(void)
{
    if (want_reload) {
        want_reload = 0;
        mem_reload();
        return;
    }
    if (want_save) {
        want_save = 0;
        mem_save();
        return;
    }
    if (!loaded || !dirty || xTaskGetTickCount() - changed < SAVE_DELAY)
        return;
    mem_save();
}

int mem_count(void)
{
    return n_chans;
}

int mem_zone_count(void)
{
    return n_zones;
}

uint32_t mem_seq(void)
{
    return seq;
}

int mem_get(int idx, struct mem_chan *out)
{
    int ok;

    taskENTER_CRITICAL();
    ok = idx >= 0 && idx < n_chans;
    if (ok && out)
        *out = chans[idx];
    taskEXIT_CRITICAL();
    return ok;
}

int mem_set(int idx, const struct mem_chan *ch)
{
    struct mem_chan c = *ch;

    if (!ch)
        return 0;
    taskENTER_CRITICAL();
    if (idx < 0 || idx >= n_chans) {
        taskEXIT_CRITICAL();
        return 0;
    }
    sanitise_chan(&c);
    chans[idx] = c;
    touched();
    taskEXIT_CRITICAL();
    return 1;
}

int mem_add(const struct mem_chan *ch)
{
    struct mem_chan c;
    int idx = -1;

    if (!ch)
        return -1;
    c = *ch;
    taskENTER_CRITICAL();
    if (n_chans < MEM_MAX_CHANS) {
        sanitise_chan(&c);
        idx = n_chans++;
        chans[idx] = c;
        touched();
    }
    taskEXIT_CRITICAL();
    return idx;
}

int mem_delete(int idx)
{
    taskENTER_CRITICAL();
    if (idx < 0 || idx >= n_chans) {
        taskEXIT_CRITICAL();
        return 0;
    }
    if (idx < n_chans - 1)
        memmove(&chans[idx], &chans[idx + 1], (size_t)(n_chans - 1 - idx) * sizeof chans[0]);
    n_chans--;
    if (active_idx == idx)
        active_idx = -1;
    else if (active_idx > idx)
        active_idx--;
    touched();
    taskEXIT_CRITICAL();
    return 1;
}

int mem_toggle_skip(int idx)
{
    int skipped = -1;

    taskENTER_CRITICAL();
    if (idx >= 0 && idx < n_chans) {
        chans[idx].flags ^= MEM_F_SKIP;
        skipped = (chans[idx].flags & MEM_F_SKIP) != 0;
        touched();
    }
    taskEXIT_CRITICAL();
    return skipped;
}

void mem_clear(void)
{
    taskENTER_CRITICAL();
    n_chans = 0;
    n_zones = 1;
    copy_str(zones[0].name, MEM_NAME_LEN, "General");
    active_idx = -1;
    touched();
    taskEXIT_CRITICAL();
}

int mem_zone_get(int z, char *name, int size)
{
    int ok;

    taskENTER_CRITICAL();
    ok = z >= 0 && z < n_zones;
    if (ok && name && size > 0)
        copy_str(name, size, zones[z].name);
    taskEXIT_CRITICAL();
    return ok;
}

int mem_zone_set(int z, const char *name)
{
    taskENTER_CRITICAL();
    if (z < 0 || z >= n_zones) {
        taskEXIT_CRITICAL();
        return 0;
    }
    copy_str(zones[z].name, MEM_NAME_LEN, name && name[0] ? name : "Zone");
    touched();
    taskEXIT_CRITICAL();
    return 1;
}

int mem_zone_add(const char *name)
{
    int z = -1;

    taskENTER_CRITICAL();
    if (n_zones < MEM_MAX_ZONES) {
        z = n_zones++;
        copy_str(zones[z].name, MEM_NAME_LEN, name && name[0] ? name : "Zone");
        touched();
    }
    taskEXIT_CRITICAL();
    return z;
}

static void clear_mode_overrides(void)
{
    dmr_clear_mem_cfg();
    ysf_clear_mem_cfg();
    p25_clear_mem_cfg();
    nxdn_clear_mem_cfg();
    m17_clear_mem_cfg();
}

int mem_apply(int idx)
{
    struct mem_chan c;

    if (!mem_get(idx, &c))
        return -1;
    if (!radio_can_tune(c.rx_hz) || !radio_mode_ok(c.mode, c.rx_hz))
        return -1;
    clear_mode_overrides();
    if (c.dup == MEM_DUP_SPLIT && c.tx_hz)
        radio_set_dup(RADIO_DUP_SPLIT, 0, c.tx_hz);
    else if (c.dup == MEM_DUP_MINUS)
        radio_set_dup(RADIO_DUP_MINUS,
                      (c.tx_hz && c.tx_hz < c.rx_hz) ? (c.rx_hz - c.tx_hz) : radio_default_offset(c.rx_hz), 0);
    else if (c.dup == MEM_DUP_PLUS)
        radio_set_dup(RADIO_DUP_PLUS,
                      (c.tx_hz && c.tx_hz > c.rx_hz) ? (c.tx_hz - c.rx_hz) : radio_default_offset(c.rx_hz), 0);
    else
        radio_set_dup(RADIO_DUP_OFF, 0, 0);

    radio_request(c.rx_hz, c.mode);
    if (c.filter_hz && c.mode < RADIO_DV) {
        struct radio_filter f;

        if (radio_filter_get(c.mode, &f)) {
            f.hz = c.filter_hz;
            f.soft = (c.flags & MEM_F_FILT_SOFT) ? 1 : 0;
            radio_filter_put(c.mode, &f);
        }
    }
    if (c.preamp >= 1 && c.preamp <= RADIO_PREAMPS)
        radio_want_preamp = c.preamp - 1;
    if (c.tx_power >= 1 && c.tx_power <= 100)
        radio_tx_power = c.tx_power;
    if (c.mode == RADIO_FM)
        radio_set_ctcss(c.ctcss_tx, c.ctcss_rx);
    else
        radio_set_ctcss(0, 0);
    if (c.mode == RADIO_DMR) {
        dmr_set_mem_cfg(c.tg, c.dm_cc, c.dm_ts, (c.flags & MEM_F_GROUP) ? 0 : (c.tg ? 1 : 0), c.dmr_bp_key);
    } else if (c.mode == RADIO_YSF) {
        ysf_set_mem_dgid(c.dm_cc);
    } else if (c.mode == RADIO_P25) {
        p25_set_mem_cfg((uint16_t)c.tg, c.p25_nac);
    } else if (c.mode == RADIO_NXDN48 || c.mode == RADIO_NXDN96) {
        nxdn_set_mem_cfg((uint16_t)c.tg, c.dm_cc);
    } else if (c.mode == RADIO_M17) {
        m17_set_mem_can(c.dm_cc);
    } else if (c.mode == RADIO_TETRA) {
        tetra_mode_set_dmo_only((c.flags & MEM_F_TETRA_DMO) != 0);
        tetra_mode_set_follow((c.flags & MEM_F_TETRA_NOFOLLOW) == 0);
    }
    active_idx = idx;
    return 0;
}

int mem_add_current(int zone)
{
    struct mem_chan c;
    struct radio_filter f;
    struct settings s;

    memset(&c, 0, sizeof c);
    settings_get(&s);
    c.rx_hz = radio.hz ? radio.hz : 145500000u;
    c.mode = (uint8_t)radio.mode;
    c.zone = (uint8_t)(zone >= 0 && zone < n_zones ? zone : 0);
    if (radio.dup == RADIO_DUP_MINUS || radio.dup == RADIO_DUP_PLUS || radio.dup == RADIO_DUP_SPLIT) {
        c.dup = (uint8_t)radio.dup;
        c.tx_hz = radio_tx_hz();
    }
    format(c.name, MEM_NAME_LEN, "%lu.%03lu %s",
           (unsigned long)(c.rx_hz / 1000000u),
           (unsigned long)(c.rx_hz / 1000u % 1000u),
           mem_mode_name(c.mode));
    if (c.mode < RADIO_DV && radio_filter_get(c.mode, &f)) {
        c.filter_hz = f.hz;
        if (f.soft)
            c.flags |= MEM_F_FILT_SOFT;
    }
    if (c.mode == RADIO_FM) {
        c.ctcss_tx = radio.ctcss_tx_hz;
        c.ctcss_rx = radio.ctcss_rx_hz;
    }
    if (c.mode == RADIO_DMR) {
        c.tg = s.dmr_tx_tg ? s.dmr_tx_tg : 91u;
        c.dm_cc = (uint8_t)(s.dmr_tx_cc ? (s.dmr_tx_cc - 1) & 15 : 1);
        c.dm_ts = 1;
        if (!s.dmr_tx_priv)
            c.flags |= MEM_F_GROUP;
    } else if (c.mode == RADIO_YSF) {
        c.dm_cc = s.ysf_tx_dgid <= 99 ? s.ysf_tx_dgid : 0;
    } else if (c.mode == RADIO_P25) {
        c.tg = s.p25_tx_tg ? s.p25_tx_tg : 1u;
        c.p25_nac = s.p25_tx_nac ? (s.p25_tx_nac & 0x0FFFu) : 0x293u;
    } else if (c.mode == RADIO_NXDN48 || c.mode == RADIO_NXDN96) {
        c.tg = s.nxdn_tx_tg ? s.nxdn_tx_tg : 1u;
        c.dm_cc = (uint8_t)(s.nxdn_tx_ran ? (s.nxdn_tx_ran - 1) & 63 : 1);
    } else if (c.mode == RADIO_M17) {
        c.dm_cc = s.m17_tx_can & 15u;
    } else if (c.mode == RADIO_TETRA) {
        struct tetra_status st;

        tetra_mode_get_status(&st);
        if (st.dmo_only)
            c.flags |= MEM_F_TETRA_DMO;
        if (!st.follow_en)
            c.flags |= MEM_F_TETRA_NOFOLLOW;
        c.flags |= MEM_F_RX_ONLY;
    }
    c.preamp = (uint8_t)(radio.preamp + 1);
    c.tx_power = (uint8_t)(radio_tx_power > 0 && radio_tx_power <= 100 ? radio_tx_power : 0);
    return mem_add(&c);
}

int mem_active(void)
{
    return active_idx;
}

void mem_clear_active(void)
{
    struct settings s;

    if (active_idx >= 0) {
        active_idx = -1;
        clear_mode_overrides();
        settings_get(&s);
        radio_set_dup(s.vfo_dup, s.vfo_dup_hz ? s.vfo_dup_hz : radio_default_offset(radio.hz), 0);
    }
}
