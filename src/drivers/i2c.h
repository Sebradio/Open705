/* I2C by hand on two port 1 pins, as the stock firmware reads its chips:
 * each pin open drain as GPIO, let go (input, the pull-up takes it high)
 * or pulled low. About 100 kHz. Reads; i2c_write() is used for the
 * battery charger only (charger.c).
 *
 *   RIIC0 pins, P1_0 SCL, P1_1 SDA: the settings EEPROMs (eeprom.c)
 *   RIIC1 pins, P1_2 SCL, P1_3 SDA: the RTC, the battery charger
 *                                   (charger.c), the USB charger detector
 *
 * One bus is not safe from two tasks at once; two buses are (the port's
 * mode register is changed with interrupts off). */
#ifndef I2C_H
#define I2C_H

#include <stdint.h>

struct i2c_bus {
    uint16_t scl, sda;                  /* port 1 bits */
    int ready;                          /* set up, and any chip left mid-byte freed */
};

/* From 7-bit device @dev: write @wr (@nw bytes, the register's address),
 * then a repeated start and read @n bytes into @buf. 0, or -1 if the chip
 * did not answer. */
int i2c_read(struct i2c_bus *bus, uint8_t dev, const uint8_t *wr, int nw, uint8_t *buf, int n);

/* To 7-bit device @dev: @wr (@nw bytes: the register's address, then
 * the data). 0, or -1 if the chip did not acknowledge a byte. */
int i2c_write(struct i2c_bus *bus, uint8_t dev, const uint8_t *wr, int nw);

#endif
