///////////////////////////////////////////////////////////////////////
// File:        functionsvsx.cpp
// Description: Non-linearity functions and conversion to int8_t for
//              POWER (VSX).
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
///////////////////////////////////////////////////////////////////////

#ifdef HAVE_CONFIG_H
#  include "config_auto.h" // for HAVE_VSX, FAST_FLOAT, ...
#endif

#if defined(HAVE_VSX) && defined(FAST_FLOAT)

#  include <cstdint>
#  include "dotproduct.h"
#  include "functions.h" // for Tanh, Logistic, TanhTable, LogisticTable
#  include "helpers.h"   // for ClipToRange, IntCastRounded

#  include <altivec.h>
// altivec.h defines macros which break C++ code.
#  undef bool
#  undef pixel
#  undef vector

namespace tesseract {

using Float32x4 = __vector float;
using Int32x4 = __vector signed int;
using UInt32x4 = __vector unsigned int;

// The functions give exactly the same results as the scalar functions Tanh,
// Logistic and IntCastRounded, because they do the same calculations in the
// same order. The linear interpolation is written as the same expression in
// the vector code as in the scalar code, t0 + (t1 - t0) * fraction, so that
// the compiler applies the same FMA contraction to both.

// Returns the vector (table[i0], table[i1], table[i2], table[i3]).
// There is no gather instruction, so the entries are loaded one by one and
// merged. A load of four adjacent entries could read behind the table.
static inline Float32x4 Gather(const float *table, int32_t i0, int32_t i1,
                               int32_t i2, int32_t i3) {
  const Float32x4 v02 =
      vec_mergeh(vec_splats(table[i0]), vec_splats(table[i2]));
  const Float32x4 v13 =
      vec_mergeh(vec_splats(table[i1]), vec_splats(table[i3]));
  return vec_mergeh(v02, v13);
}

// Returns the interpolated values of the table (TanhTable or LogisticTable)
// for the 4 values of a, which must not be negative, like the scalar
// functions do for x >= 0.
static inline Float32x4 Lookup(const float *table, Float32x4 a) {
  // Values which are too large for the table (the result is 1 for them) are
  // limited first, so the indices are always valid and nothing overflows,
  // also for huge values and for NaN (vec_min returns the limit then).
  const Float32x4 limit = vec_splats((kTableSize - 1) / kScaleFactor);
  const Float32x4 clamped = vec_min(a, limit);
  const Float32x4 scaled = vec_mul(clamped, vec_splats(kScaleFactor));
  const Int32x4 index =
      vec_min(vec_cts(scaled, 0), vec_splats(kTableSize - 2));
  // Each value gives table[i] and table[i + 1].
  const int32_t i0 = vec_extract(index, 0);
  const int32_t i1 = vec_extract(index, 1);
  const int32_t i2 = vec_extract(index, 2);
  const int32_t i3 = vec_extract(index, 3);
  const Float32x4 t0 = Gather(table, i0, i1, i2, i3);
  const Float32x4 t1 = Gather(table + 1, i0, i1, i2, i3);
  const Float32x4 fraction = vec_sub(scaled, vec_ctf(index, 0));
  // Linear interpolation. This is written as the same expression as the
  // scalar code, t0 + (t1 - t0) * fraction, instead of using an intrinsic,
  // so that the compiler applies the same FMA contraction to it as to the
  // scalar code and the results stay identical.
  const Float32x4 result = t0 + (t1 - t0) * fraction;
  // The result is 1 for values which are too large for the table.
  return vec_sel(result, vec_splats(1.0f), vec_cmpge(a, limit));
}

// Computes out[i] = Tanh(in[i]) for n values. in and out can be the same.
void TanhVectorVSX(int n, const float *in, float *out) {
  const Float32x4 zero = vec_splats(0.0f);
  const UInt32x4 sign_bit = vec_splats(0x80000000U);
  int i = 0;
  for (; i + 4 <= n; i += 4) {
    const Float32x4 x = vec_xl(0, in + i);
    // The sign bits are removed to use the table for the absolute value.
    const Float32x4 result = Lookup(TanhTable, vec_abs(x));
    // Tanh(x) = -Tanh(-x) for x < 0.
    const Float32x4 negated = reinterpret_cast<Float32x4>(
        vec_xor(reinterpret_cast<UInt32x4>(result), sign_bit));
    vec_xst(vec_sel(result, negated, vec_cmplt(x, zero)), 0, out + i);
  }
  for (; i < n; i++) {
    out[i] = Tanh(in[i]);
  }
}

// Computes out[i] = Logistic(in[i]) for n values. in and out can be the same.
void LogisticVectorVSX(int n, const float *in, float *out) {
  const Float32x4 zero = vec_splats(0.0f);
  const Float32x4 one = vec_splats(1.0f);
  int i = 0;
  for (; i + 4 <= n; i += 4) {
    const Float32x4 x = vec_xl(0, in + i);
    // The sign bits are removed to use the table for the absolute value.
    const Float32x4 result = Lookup(LogisticTable, vec_abs(x));
    // Logistic(x) = 1 - Logistic(-x) for x < 0.
    vec_xst(vec_sel(result, vec_sub(one, result), vec_cmplt(x, zero)), 0,
            out + i);
  }
  for (; i < n; i++) {
    out[i] = Logistic(in[i]);
  }
}

// Returns IntCastRounded(ClipToRange(x * INT8_MAX, -INT8_MAX, INT8_MAX)) for
// the 4 values of x.
static inline Int32x4 ScaleAndRound(Float32x4 x) {
  const Float32x4 scale = vec_splats(static_cast<float>(INT8_MAX));
  const Float32x4 lower = vec_splats(static_cast<float>(-INT8_MAX));
  const Float32x4 half = vec_splats(0.5f);
  const Float32x4 zero = vec_splats(0.0f);
  // NaN gives INT8_MAX.
  const Float32x4 y = vec_max(vec_min(vec_mul(x, scale), scale), lower);
  // Round half away from zero: truncate |y| + 0.5 and keep the sign.
  // (vec_cts truncates toward zero, like the cast to int in the scalar
  // function.)
  const Int32x4 positive = vec_cts(vec_add(y, half), 0);
  const Int32x4 negative =
      vec_sub(vec_splats(0), vec_cts(vec_sub(half, y), 0));
  return vec_sel(negative, positive, vec_cmpge(y, zero));
}

// Computes out[i] = IntCastRounded(ClipToRange(in[i] * INT8_MAX, -INT8_MAX,
// INT8_MAX)) for n values.
void FloatToInt8VectorVSX(int n, const float *in, int8_t *out) {
  int i = 0;
  // The values are in [-127, 127], so the narrowing conversions do not
  // saturate.
  for (; i + 16 <= n; i += 16) {
    const Int32x4 s0 = ScaleAndRound(vec_xl(0, in + i));
    const Int32x4 s1 = ScaleAndRound(vec_xl(0, in + i + 4));
    const Int32x4 s2 = ScaleAndRound(vec_xl(0, in + i + 8));
    const Int32x4 s3 = ScaleAndRound(vec_xl(0, in + i + 12));
    vec_xst(vec_packs(vec_packs(s0, s1), vec_packs(s2, s3)), 0, out + i);
  }
  for (; i + 4 <= n; i += 4) {
    alignas(16) int32_t s[4];
    vec_st(ScaleAndRound(vec_xl(0, in + i)), 0, s);
    out[i] = s[0];
    out[i + 1] = s[1];
    out[i + 2] = s[2];
    out[i + 3] = s[3];
  }
  for (; i < n; i++) {
    out[i] = IntCastRounded(
        ClipToRange<float>(in[i] * INT8_MAX, -INT8_MAX, INT8_MAX));
  }
}

} // namespace tesseract.

#endif /* HAVE_VSX && FAST_FLOAT */
