/* Charging while the radio is on (charger.h), as the stock firmware does it
 * (E140, its charger code at 0x20019c00..0x2001a540, its table of limits
 * at 0x202d7cf2; found 2026-12-13):
 *
 * - At power-on stock's boot writes the charger's registers with charging
 *   inhibited (ChargeOption0 0x860F: CHRG_INHIBIT, low-power mode, no
 *   watchdog), 192 mA, 8.384 V, input 500 mA. That is what we find.
 * - The detector (MAX14656) says what the source is: its register 3, low
 *   four bits, mapped to a kind 0..5 (DETECT[]). Stock only reads it.
 * - Per kind, a limit on the input current and, with the radio on, the
 *   charge current (INPUT_MA[], CHARGE_MA[]: stock's table, the column it
 *   uses while on). Stock charges with more while off; we keep the
 *   small current then too (the radio's power_off leaves the charger as
 *   it is, nothing watches it).
 * - Charging on: ChargeOption0 0x060E (inhibit off, low-power mode off so
 *   the ADC works, watchdog off), MaxChargeVoltage 8.384 V (2 cells).
 *   Off: 0x060F. The chip ends the charge itself when full.
 *
 * BQ25713 registers (TI SLUSD83C): 0x00 ChargeOption0, 0x02 ChargeCurrent
 * (bits 12:6, 64 mA), 0x04 MaxChargeVoltage (bits 14:3, 8 mV), 0x0E
 * IIN_HOST (bits 14:8, 50 mA), 0x20 ChargerStatus (15 AC_STAT, 10
 * IN_FCHRG, 9 IN_PCHRG), 0x26 ADCVBUS (high byte, 64 mV from 3.2 V), 0x28
 * ADCIBAT (high byte ICHG 64 mA, low IDCHG 256 mA), 0x2C ADCVSYSVBAT
 * (64 mV from 2.88 V each), 0x2A ADCIINCMPIN (high byte IIN, 50 mA),
 * 0x3A ADCOption (bit 14 starts a conversion; low byte the channels:
 * stock 0x0D, we measure them all). */
#include "charger.h"
#include "i2c.h"
#include "pins.h"

#define CHARGER   0x6B                  /* 7-bit device addresses */
#define DETECTOR  0x35

#define OPTION0_CHARGE  0x060E
#define OPTION0_INHIBIT 0x060F
#define MAX_VOLTAGE     0x20C0          /* 8384 mV */
#define ADC_ONE_SHOT    0x60FF          /* ADC_START, full scale as stock's, every channel (stock: 0x0D) */

#define ST_SOURCE   (1u << 15)
#define ST_CHARGING (3u << 9)           /* IN_FCHRG, IN_PCHRG */

#define BATTDS (1u << 5)                /* P10_5: the CHARGE LED, high = on */

/* the detector's code -> the kind of source (stock's 0x202da1d8) */
static const uint8_t DETECT[16] = { 0, 1, 3, 3, 1, 2, 4, 1, 0, 0, 0, 0, 4, 0, 0, 0 };
/* each kind's input limit and, with the radio on, charge current (mA) */
static const uint16_t INPUT_MA[6] = { 500, 500, 1000, 1500, 2000, 2800 };
static const uint16_t CHARGE_MA[6] = { 64, 64, 64, 192, 192, 192 };

static struct i2c_bus bus = { 1u << 2, 1u << 3, 0 };     /* P1_2 SCL, P1_3 SDA */

struct charger_state charger = { .enabled = 1 };
uint16_t charger_regs[32];
uint8_t charger_detector_regs[16];
volatile int charger_dump_wanted;

static int charger_reg(uint8_t reg, uint16_t *v)
{
    uint8_t b[2];

    if (i2c_read(&bus, CHARGER, &reg, 1, b, 2))
        return -1;
    *v = b[0] | b[1] << 8;
    return 0;
}

static int charger_detector_reg(uint8_t reg, uint8_t *v)
{
    return i2c_read(&bus, DETECTOR, &reg, 1, v, 1);
}

static int charger_write(uint8_t reg, uint16_t v)
{
    uint8_t b[3] = { reg, (uint8_t)v, (uint8_t)(v >> 8) };

    return i2c_write(&bus, CHARGER, b, 3);
}

/* register @reg to @v if it is not already */
static void set_reg(uint8_t reg, uint16_t v)
{
    uint16_t now;

    if (charger_reg(reg, &now) || now != v)
        charger_write(reg, v);
}

static void led(int on)
{
    pins_output(10, BATTDS, on);
}

static void dump(void)
{
    for (int i = 0; i < 32; i++)
        if (charger_reg((uint8_t)(2 * i), &charger_regs[i]))
            charger_regs[i] = 0xFFFF;
    for (int i = 0; i < 16; i++)
        if (charger_detector_reg((uint8_t)i, &charger_detector_regs[i]))
            charger_detector_regs[i] = 0xFF;
}

void charger_switch_off(void)
{
    led(0);
}

static int vbat_idle_mv;                /* RX / low-load battery voltage (immune to TX sag) */

void charger_poll(void)
{
    uint16_t st, v;
    uint8_t code;
    int want;

    if (charger_dump_wanted) {
        dump();
        charger_dump_wanted = 0;
    }

    if (charger_reg(0x20, &st)) {
        charger.ok = 0;
        led(0);
        return;
    }
    /* read the ADC's last one-shot first so vbus_mv is fresh for DC detection */
    if (!charger_reg(0x28, &v)) {
        charger.ichg_ma = (v >> 8 & 0x7F) * 64;
        charger.idchg_ma = (v & 0x7F) * 256;
    }
    if (!charger_reg(0x2C, &v)) {
        charger.vbat_mv = (v & 0xFF) * 64 + 2880;
        charger.vsys_mv = (v >> 8) * 64 + 2880;
        /* Ignore temporary TX voltage sag (idchg >= 1024 mA) unless critical (< 6.2 V) */
        if (!vbat_idle_mv || charger.idchg_ma < 1024 || charger.vbat_mv < 6200)
            vbat_idle_mv = charger.vbat_mv;
    }
    if (!charger_reg(0x26, &v))
        charger.vbus_mv = (v >> 8) ? (v >> 8) * 64 + 3200 : 0;
    if (!charger_reg(0x2A, &v))
        charger.iin_ma = (v >> 8) * 50;

    charger.ok = 1;
    charger.status = st;
    charger.source = !!(st & ST_SOURCE);
    charger.type = 0;
    charger.usb_code = -1;
    if (charger.source) {
        if (!charger_detector_reg(3, &code)) {
            charger.type = DETECT[code & 15];
            charger.usb_code = code;
        }
        /* External DC (13.8 V) takes priority over USB PC detection so charging
         * is not throttled to 64 mA when both DC and USB are connected. */
        if (charger.vbus_mv > CHARGER_DC_MV)
            charger.type = 5;
    }
    want = charger.source && charger.enabled;

    if (charger.source) {               /* the input's limit, charging or not */
        charger.input_ma = INPUT_MA[charger.type];
        set_reg(0x0E, (uint16_t)(charger.input_ma / 50 << 8));
    }
    if (want) {
        charger.charge_ma = CHARGE_MA[charger.type];
        set_reg(0x04, MAX_VOLTAGE);
        set_reg(0x02, (uint16_t)(charger.charge_ma / 64 << 6));
        set_reg(0x00, OPTION0_CHARGE);
    } else {
        charger.charge_ma = 0;
        set_reg(0x00, OPTION0_INHIBIT);
    }

    charger_write(0x3A, ADC_ONE_SHOT);

    charger.charging = want && (st & ST_CHARGING);
    led(charger.charging);
    charger.polls++;
}

int charger_power(void)
{
    if (!charger.ok || !charger.source)
        return CHARGER_ON_BATTERY;
    return charger.vbus_mv > CHARGER_DC_MV ? CHARGER_ON_DC : CHARGER_ON_USB;
}

int charger_no_battery(void)
{
    return charger.ok && charger.source && charger.polls > 1 && charger.vbat_mv < 5500;
}

/* A Li-ion cell's voltage against its charge (BP-272 2S pack: BQ25713
 * terminates at 8384 mV = 4192 mV/cell with 64 mV ADC steps, reading
 * ~8320 mV = 4160 mV/cell when full under radio load). */
static const struct { uint16_t mv; uint8_t pct; } CELL[] = {
    { 4150, 100 }, { 4060, 90 }, { 3980, 80 }, { 3900, 70 }, { 3820, 58 }, { 3750, 45 },
    { 3700, 35 }, { 3650, 25 }, { 3600, 16 }, { 3550, 9 }, { 3450, 4 }, { 3300, 0 },
};

int charger_percent(void)
{
    int src_mv = vbat_idle_mv ? vbat_idle_mv : charger.vbat_mv;
    int mv = src_mv / 2, n = (int)(sizeof CELL / sizeof CELL[0]);

    if (!charger.ok || charger.polls < 2 || charger_no_battery())
        return -1;
    if (mv >= CELL[0].mv)
        return 100;
    for (int i = 1; i < n; i++)
        if (mv >= CELL[i].mv)
            return CELL[i].pct + (CELL[i - 1].pct - CELL[i].pct) * (mv - CELL[i].mv) /
                   (CELL[i - 1].mv - CELL[i].mv);
    return 0;
}
