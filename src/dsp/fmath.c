/* Small float helpers (fmath.h). */

#include "fmath.h"

float log2f_(float x)
{
  union { float f; int i; } u;
  float m;
  int e;

  u.f = x;
  e = ((u.i >> 23) & 0xFF) - 127;
  u.i = (u.i & 0x007FFFFF) | 0x3F800000;
  m = u.f;
  /* log2 on [1, 2): a least-squares cubic, error < 0.0014 */
  return (float)e + ((0.153924649f * m - 1.029558393f) * m + 3.010850996f) * m
                  - 2.133886631f;
}
