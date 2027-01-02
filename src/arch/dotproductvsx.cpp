///////////////////////////////////////////////////////////////////////
// File:        dotproductvsx.cpp
// Description: Dot product functions for POWER (VSX).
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

// Computes out[i * out_stride + j] = u[i] . v[j] for the num_u rows of u and
// the num_v rows of v, which all have n elements and are stored without gaps.
// Four rows of u and four rows of v are handled per pass, so each of them is
// loaded only once for 16 sums which are calculated at the same time.
void CrossDotProductsVSX(const float *u, int num_u, const float *v, int num_v,
                         int n, float *out, int out_stride) {
  int i = 0;
  for (; i + 4 <= num_u; i += 4) {
    const float *u0 = u + static_cast<size_t>(i) * n;
    const float *u1 = u0 + n;
    const float *u2 = u1 + n;
    const float *u3 = u2 + n;
    float *out0 = out + static_cast<size_t>(i) * out_stride;
    float *out1 = out0 + out_stride;
    float *out2 = out1 + out_stride;
    float *out3 = out2 + out_stride;
    int j = 0;
    for (; j + 4 <= num_v; j += 4) {
      const float *v0 = v + static_cast<size_t>(j) * n;
      const float *v1 = v0 + n;
      const float *v2 = v1 + n;
      const float *v3 = v2 + n;
      FloatVector a0 = vec_splats(0.0f);
      FloatVector a1 = a0, a2 = a0, a3 = a0;
      FloatVector b0 = a0, b1 = a0, b2 = a0, b3 = a0;
      FloatVector c0 = a0, c1 = a0, c2 = a0, c3 = a0;
      FloatVector d0 = a0, d1 = a0, d2 = a0, d3 = a0;
      int k = 0;
      for (; k + 4 <= n; k += 4) {
        const FloatVector y0 = vec_xl(0, v0 + k);
        const FloatVector y1 = vec_xl(0, v1 + k);
        const FloatVector y2 = vec_xl(0, v2 + k);
        const FloatVector y3 = vec_xl(0, v3 + k);
        FloatVector x = vec_xl(0, u0 + k);
        a0 = vec_madd(x, y0, a0);
        a1 = vec_madd(x, y1, a1);
        a2 = vec_madd(x, y2, a2);
        a3 = vec_madd(x, y3, a3);
        x = vec_xl(0, u1 + k);
        b0 = vec_madd(x, y0, b0);
        b1 = vec_madd(x, y1, b1);
        b2 = vec_madd(x, y2, b2);
        b3 = vec_madd(x, y3, b3);
        x = vec_xl(0, u2 + k);
        c0 = vec_madd(x, y0, c0);
        c1 = vec_madd(x, y1, c1);
        c2 = vec_madd(x, y2, c2);
        c3 = vec_madd(x, y3, c3);
        x = vec_xl(0, u3 + k);
        d0 = vec_madd(x, y0, d0);
        d1 = vec_madd(x, y1, d1);
        d2 = vec_madd(x, y2, d2);
        d3 = vec_madd(x, y3, d3);
      }
      // Each vector of totals has the sums of one row of u with the four
      // rows of v.
      FloatVector total0 = HorizontalSums(a0, a1, a2, a3);
      FloatVector total1 = HorizontalSums(b0, b1, b2, b3);
      FloatVector total2 = HorizontalSums(c0, c1, c2, c3);
      FloatVector total3 = HorizontalSums(d0, d1, d2, d3);
      for (; k < n; k++) {
        // The remaining elements, one column of the four rows of v at a time.
        const FloatVector y = {v0[k], v1[k], v2[k], v3[k]};
        total0 = vec_madd(vec_splats(u0[k]), y, total0);
        total1 = vec_madd(vec_splats(u1[k]), y, total1);
        total2 = vec_madd(vec_splats(u2[k]), y, total2);
        total3 = vec_madd(vec_splats(u3[k]), y, total3);
      }
      vec_xst(total0, 0, out0 + j);
      vec_xst(total1, 0, out1 + j);
      vec_xst(total2, 0, out2 + j);
      vec_xst(total3, 0, out3 + j);
    }
    for (; j < num_v; j++) {
      // The remaining rows of v are single vectors for the four rows of u.
      float last[4];
      RowDotProductsVSX(u0, n, 4, v + static_cast<size_t>(j) * n, n, last);
      out0[j] = last[0];
      out1[j] = last[1];
      out2[j] = last[2];
      out3[j] = last[3];
    }
  }
  // The remaining rows of u are single vectors for the rows of v.
  for (; i < num_u; i++) {
    RowDotProductsVSX(v, n, num_v, u + static_cast<size_t>(i) * n, n,
                      out + static_cast<size_t>(i) * out_stride);
  }
}

#  endif // FAST_FLOAT

} // namespace tesseract.

#endif /* HAVE_VSX */
