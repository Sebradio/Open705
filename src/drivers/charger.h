/* Charging the battery while the radio is on, as the stock firmware does
 * it (charger.c): the TI BQ25713 charger at 0x6B and the MAX14656 USB
 * charger detector at 0x35, both on the RIIC1 pins; the CHARGE LED. */
#ifndef CHARGER_H
#define CHARGER_H

#include <stdint.h>

struct charger_state {
    int ok;                             /* the charger answered */
    int enabled;                        /* to charge when there is a source (SET: Charging (Power ON)) */
    int source;                         /* a source on the input (USB or DC) */
    int type;                           /* its kind as the detector saw it, 0..5 (charger.c) */
    int usb_code;                       /* the detector's register 3 (the USB port's), -1 not read */
    int input_ma, charge_ma;            /* the limits set: from the source, into the battery */
    int charging;                       /* the charger says it charges (pre-charge or fast) */
    int ichg_ma, idchg_ma;              /* its ADC: into the battery, out of it */
    int vbat_mv, vsys_mv, vbus_mv;      /* its ADC */
    int iin_ma;                         /* its ADC: from the source */
    uint16_t status;                    /* ChargerStatus as last read: CHARGER_* */
    unsigned polls;                     /* charger_poll()s so far: a new reading */
};
#define CHARGER_FAST    (1u << 10)      /* IN_FCHRG: fast charge */
#define CHARGER_PRE     (1u << 9)       /* IN_PCHRG: pre-charge */
#define CHARGER_LIMITED (3u << 11)      /* IN_VINDPM, IN_IINDPM: the source at its limit */
extern struct charger_state charger;

/* once a second, from one task: the source looked at, the charger set as
 * it should be (written again whenever it differs: a new source resets
 * it), the CHARGE LED */
void charger_poll(void);

/* What powers the radio, from the charger's input: the DC jack and the
 * USB port both feed it, the higher wins [HW, 2026-12-18: DC 11.6 V at
 * the input, USB alone 3.7..5 V]. Over CHARGER_DC_MV: DC. */
enum { CHARGER_ON_BATTERY, CHARGER_ON_USB, CHARGER_ON_DC };
#define CHARGER_DC_MV 7000
int charger_power(void);
/* the battery's charge, 0..100 %, from its voltage (two Li-ion cells);
 * -1 not known (no reading yet), or no battery (charger_no_battery) */
int charger_percent(void);
/* 1: a source, and no battery to be seen (its voltage under 5.5 V) */
int charger_no_battery(void);

/* switching off: the CHARGE LED off, as nothing will keep it right. The
 * charger goes on as set (charging, if it was, until the chip finds the
 * battery full); stock's boot inhibits it again at the next power-on. */
void charger_switch_off(void);

/* For the console (another task: the bus is charger_poll()'s): set
 * charger_dump_wanted, and the next charger_poll() reads the charger's
 * registers 0x00..0x3E and the detector's 0..15 into these, then clears
 * it. */
extern volatile int charger_dump_wanted;
extern uint16_t charger_regs[32];
extern uint8_t charger_detector_regs[16];

#endif
