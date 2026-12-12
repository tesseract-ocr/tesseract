///////////////////////////////////////////////////////////////////////
// File:        intsindmatrixsse.cpp
// Description: SSE implementation of 8-bit int SIMD matrix multiply.
// Author:      Ray Smith
//
// (C) Copyright 2017, Google Inc.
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

#if !defined(__SSE4_1__)
#  if defined(__i686__) || defined(__x86_64__)
#    error Implementation only for SSE 4.1 capable architectures
#  endif
#else

#  include "intsimdmatrix.h"

#  include <emmintrin.h>
#  include <smmintrin.h>
#  include <cstdint>

namespace tesseract {

// Number of rows of the weight matrix which are computed at a time.
constexpr int kNumRows = 4;

// Number of 8 bit inputs which are used at a time. The rows of the weight
// matrix and the input are padded to a multiple of it, so no code is needed
// for a remainder.
constexpr int kNumInputsPerRegister = 16;
constexpr int kNumInputsPerGroup = 16;

// Returns the sum of the four 32 bit values of sum.
static inline int32_t HorizontalSum(__m128i sum) {
  sum = _mm_add_epi32(sum, _mm_shuffle_epi32(sum, _MM_SHUFFLE(1, 0, 3, 2)));
  sum = _mm_add_epi32(sum, _mm_shuffle_epi32(sum, _MM_SHUFFLE(2, 3, 0, 1)));
  return _mm_cvtsi128_si32(sum);
}

// Loads 8 8-bit values and extends them to 16 bit.
static inline __m128i Load8(const int8_t *p) {
  return _mm_cvtepi8_epi16(_mm_loadl_epi64(reinterpret_cast<const __m128i *>(p)));
}

// Computes kRows results of matrix.vector v = Wu. The input is extended to
// 16 bit only once for all rows.
template <int kRows>
static inline void PartialMatrixDotVector(const int8_t *wi, const TFloat *scales, const int8_t *u,
                                          int rounded_num_in, TFloat *v) {
  const int stride = rounded_num_in + 1;
  __m128i sums[kRows];
  for (int r = 0; r < kRows; ++r) {
    sums[r] = _mm_setzero_si128();
  }
  for (int offset = 0; offset < rounded_num_in; offset += kNumInputsPerRegister) {
    const __m128i u_lo = Load8(u + offset);
    const __m128i u_hi = Load8(u + offset + 8);
    for (int r = 0; r < kRows; ++r) {
      const int8_t *w = wi + r * stride + offset;
      // _mm_madd_epi16 multiplies 8 pairs of 16 bit values and adds the
      // products in pairs, which gives four 32 bit results.
      __m128i sum = _mm_madd_epi16(u_lo, Load8(w));
      sum = _mm_add_epi32(sum, _mm_madd_epi16(u_hi, Load8(w + 8)));
      sums[r] = _mm_add_epi32(sums[r], sum);
    }
  }
  for (int r = 0; r < kRows; ++r) {
    // Add in the bias and correct for integer values.
    const int32_t bias = wi[r * stride + rounded_num_in] * INT8_MAX;
    v[r] = (HorizontalSum(sums[r]) + bias) * scales[r];
  }
}

static void matrixDotVector(int dim1, int dim2, const int8_t *wi, const TFloat *scales,
                            const int8_t *u, TFloat *v) {
  const int num_out = dim1;
  const int num_in = dim2 - 1;
  const int rounded_num_in = IntSimdMatrix::Roundup(num_in, kNumInputsPerGroup);
  const int stride = rounded_num_in + 1;
  int output = 0;
  for (; output + kNumRows <= num_out; output += kNumRows) {
    PartialMatrixDotVector<kNumRows>(wi, scales, u, rounded_num_in, v);
    wi += kNumRows * stride;
    scales += kNumRows;
    v += kNumRows;
  }
  for (; output < num_out; output++) {
    PartialMatrixDotVector<1>(wi, scales, u, rounded_num_in, v);
    wi += stride;
    scales++;
    v++;
  }
}

const IntSimdMatrix IntSimdMatrix::intSimdMatrixSSE = {
    matrixDotVector,
    // Number of 32 bit outputs held in each register.
    1,
    // Maximum number of registers that we will use to hold outputs.
    1,
    // Number of 8 bit inputs in the inputs register.
    kNumInputsPerRegister,
    // Number of inputs in each weight group.
    kNumInputsPerGroup
};

} // namespace tesseract.

#endif
