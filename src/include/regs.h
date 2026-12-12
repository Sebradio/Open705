/* Memory-mapped registers. */
#ifndef REGS_H
#define REGS_H

#include <stdint.h>

#ifdef __arm__
#define REG8(a)  (*(volatile uint8_t *)(a))
#define REG16(a) (*(volatile uint16_t *)(a))
#define REG32(a) (*(volatile uint32_t *)(a))
#else
#include "host.h"                       /* the host tests' stand-ins (src/tests) */
#endif

#endif
