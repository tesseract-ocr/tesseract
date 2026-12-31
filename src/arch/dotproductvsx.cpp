///////////////////////////////////////////////////////////////////////
// File:        dotproductvsx.cpp
// Description: Dot product function for POWER (VSX).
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

#if defined(HAVE_VSX)

#  include "dotproduct.h"

#  include <cstddef> // for size_t

#  include <altivec.h>
// altivec.h defines macros which break C++ code.
#  undef bool
#  undef pixel
#  undef vector

namespace tesseract {

#  if defined(FAST_FLOAT)
using FloatVector = __vector float;
constexpr int kStep = 4;
#  else
using FloatVector = __vector double;
constexpr int kStep = 2;
#  endif

// Computes and returns the dot product of the n-vectors u and v.
// Four independent sums are calculated at the same time, because the
// multiply-add instruction needs several cycles for each of them.
TFloat DotProductVSX(const TFloat *u, const TFloat *v, int n) {
  FloatVector sum0 = vec_splats(static_cast<TFloat>(0));
  FloatVector sum1 = sum0;
  FloatVector sum2 = sum0;
  FloatVector sum3 = sum0;
  int i = 0;
  for (; i + 4 * kStep <= n; i += 4 * kStep) {
    sum0 = vec_madd(vec_xl(0, u + i), vec_xl(0, v + i), sum0);
    sum1 = vec_madd(vec_xl(0, u + i + kStep), vec_xl(0, v + i + kStep), sum1);
    sum2 = vec_madd(vec_xl(0, u + i + 2 * kStep),
                    vec_xl(0, v + i + 2 * kStep), sum2);
    sum3 = vec_madd(vec_xl(0, u + i + 3 * kStep),
                    vec_xl(0, v + i + 3 * kStep), sum3);
  }
  for (; i + kStep <= n; i += kStep) {
    sum0 = vec_madd(vec_xl(0, u + i), vec_xl(0, v + i), sum0);
  }
  const FloatVector sum = vec_add(vec_add(sum0, sum1), vec_add(sum2, sum3));
  TFloat total = vec_extract(sum, 0);
  for (int k = 1; k < kStep; ++k) {
    total += vec_extract(sum, k);
  }
  for (; i < n; ++i) {
    total += u[i] * v[i];
  }
  return total;
}

#  if defined(FAST_FLOAT)

// Returns the sums of the elements of each of the four vectors.
static inline FloatVector HorizontalSums(FloatVector a0, FloatVector a1,
                                         FloatVector a2, FloatVector a3) {
  using DoubleVector = __vector double;
  // s01 = (a0[0] + a0[2], a1[0] + a1[2], a0[1] + a0[3], a1[1] + a1[3]).
  const FloatVector s01 = vec_add(vec_mergeh(a0, a1), vec_mergel(a0, a1));
  const FloatVector s23 = vec_add(vec_mergeh(a2, a3), vec_mergel(a2, a3));
  // The casts are used to merge pairs of floats.
  const FloatVector even = reinterpret_cast<FloatVector>(
      vec_mergeh(reinterpret_cast<DoubleVector>(s01),
                 reinterpret_cast<DoubleVector>(s23)));
  const FloatVector odd = reinterpret_cast<FloatVector>(
      vec_mergel(reinterpret_cast<DoubleVector>(s01),
                 reinterpret_cast<DoubleVector>(s23)));
  return vec_add(even, odd);
}

// Computes v[i] = w[i] . u for num_rows rows of w with n used elements each.
// Four rows are handled per pass, so u is loaded only once for them and
// eight independent sums are calculated at the same time. The sums of the
// four rows are reduced together, which matters for short rows like those of
// a convolution of 3 x 3 inputs.
void RowDotProductsVSX(const float *w, int w_stride, int num_rows,
                       const float *u, int n, float *v) {
  int i = 0;
  for (; i + 4 <= num_rows; i += 4) {
    const float *w0 = w + static_cast<size_t>(i) * w_stride;
    const float *w1 = w0 + w_stride;
    const float *w2 = w1 + w_stride;
    const float *w3 = w2 + w_stride;
    FloatVector a0 = vec_splats(0.0f);
    FloatVector a1 = a0, a2 = a0, a3 = a0;
    FloatVector b0 = a0, b1 = a0, b2 = a0, b3 = a0;
    int j = 0;
    for (; j + 8 <= n; j += 8) {
      const FloatVector x = vec_xl(0, u + j);
      const FloatVector y = vec_xl(0, u + j + 4);
      a0 = vec_madd(vec_xl(0, w0 + j), x, a0);
      b0 = vec_madd(vec_xl(0, w0 + j + 4), y, b0);
      a1 = vec_madd(vec_xl(0, w1 + j), x, a1);
      b1 = vec_madd(vec_xl(0, w1 + j + 4), y, b1);
      a2 = vec_madd(vec_xl(0, w2 + j), x, a2);
      b2 = vec_madd(vec_xl(0, w2 + j + 4), y, b2);
      a3 = vec_madd(vec_xl(0, w3 + j), x, a3);
      b3 = vec_madd(vec_xl(0, w3 + j + 4), y, b3);
    }
    if (j + 4 <= n) {
      const FloatVector x = vec_xl(0, u + j);
      a0 = vec_madd(vec_xl(0, w0 + j), x, a0);
      a1 = vec_madd(vec_xl(0, w1 + j), x, a1);
      a2 = vec_madd(vec_xl(0, w2 + j), x, a2);
      a3 = vec_madd(vec_xl(0, w3 + j), x, a3);
      j += 4;
    }
    FloatVector totals = HorizontalSums(vec_add(a0, b0), vec_add(a1, b1),
                                        vec_add(a2, b2), vec_add(a3, b3));
    for (; j < n; j++) {
      // The remaining elements of the four rows, one column at a time.
      const FloatVector column = {w0[j], w1[j], w2[j], w3[j]};
      totals = vec_madd(column, vec_splats(u[j]), totals);
    }
    vec_xst(totals, 0, v + i);
  }
  for (; i < num_rows; i++) {
    v[i] = DotProductVSX(w + static_cast<size_t>(i) * w_stride, u, n);
  }
}

#  endif // FAST_FLOAT

} // namespace tesseract.

#endif /* HAVE_VSX */
