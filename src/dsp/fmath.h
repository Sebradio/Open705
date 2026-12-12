/* Small float helpers, for the program's own use: g21k's C library has
   no fast log. */

#ifndef FMATH_H
#define FMATH_H

/* log2(x) for x > 0, about 0.0014 off (0.004 dB): the float's exponent,
   and a cubic for the mantissa */
float log2f_(float x);

#endif
