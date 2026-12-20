///////////////////////////////////////////////////////////////////////
// File:        intsimdmatrixi8mm.cpp
// Description: int32 sums of int8 matrix products for many input vectors
//              with the Armv8.6 int8 matrix multiply instruction SMMLA.
//
// SMMLA multiplies a 2 x 8 int8 matrix (two outputs) with an 8 x 2 int8
// matrix (two input vectors) and adds the 2 x 2 int32 result to an
// accumulator. In the NEON weight layout the 16 weights of an output for a
// block of inputs are consecutive, so the left operand for 8 inputs of two
// outputs is one 64 bit zip of the weights of the two outputs. Each weight
// is used for 8 input vectors instead of one (matrix.vector with SDOT).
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

#include "intsimdmatrixi8mm.h"

#if defined(HAVE_NEON_I8MM)

#  include <arm_neon.h>
#  include <cstddef>

namespace tesseract {

// Number of outputs in a group of the NEON weight layout.
constexpr int kOutputsPerGroup = 8;
// Number of input vectors which are processed together.
constexpr int kVectorsPerPass = 8;

// Stores the results of up to 8 vectors for 8 outputs from the SMMLA tiles
// c[p][q] (p: pair of outputs, q: pair of vectors). Each tile holds
// {o(2p) t(2q), o(2p) t(2q+1), o(2p+1) t(2q), o(2p+1) t(2q+1)}.
TARGET_I8MM static inline void StoreTiles(const int32x4_t c[4][4], int nt,
                                          int32_t *out, int out_stride) {
  for (int k = 0; k < nt; ++k) {
    const int q = k >> 1;
    int32_t *row = out + static_cast<ptrdiff_t>(k) * out_stride;
    if ((k & 1) == 0) {
      vst1q_s32(row, vuzp1q_s32(c[0][q], c[1][q]));
      vst1q_s32(row + 4, vuzp1q_s32(c[2][q], c[3][q]));
    } else {
      vst1q_s32(row, vuzp2q_s32(c[0][q], c[1][q]));
      vst1q_s32(row + 4, vuzp2q_s32(c[2][q], c[3][q]));
    }
  }
}

TARGET_I8MM void InputSumsI8MM(int dim1, int dim2, const int8_t *wi,
                               int in_blocks, const int8_t *u, int u_stride,
                               int num_t, int32_t *out, int out_stride) {
  const int num_in = dim2 - 1;
  const int rounded_num_in = (num_in + kI8MMInputsPerBlock - 1) /
                             kI8MMInputsPerBlock * kI8MMInputsPerBlock;
  const ptrdiff_t w_step =
      static_cast<ptrdiff_t>(rounded_num_in + 1) * kOutputsPerGroup;
  const int groups = (dim1 + kOutputsPerGroup - 1) / kOutputsPerGroup;
  // Groups of outputs in the outer loop: the weights of a group stay in the
  // L1 cache while all vectors pass by.
  for (int g = 0; g < groups; ++g) {
    const int8_t *wg = wi + g * w_step;
    for (int t = 0; t < num_t; t += kVectorsPerPass) {
      const int nt = num_t - t < kVectorsPerPass ? num_t - t : kVectorsPerPass;
      // Missing vectors of the last pass repeat the last vector. Their
      // results are not stored.
      const int8_t *r[kVectorsPerPass];
      for (int k = 0; k < kVectorsPerPass; ++k) {
        r[k] = u + static_cast<ptrdiff_t>(t + (k < nt ? k : nt - 1)) * u_stride;
      }
      int32x4_t c[4][4];
      for (auto &cp : c) {
        for (auto &cq : cp) {
          cq = vdupq_n_s32(0);
        }
      }
      for (int b = 0; b < in_blocks; ++b) {
        const int8_t *wb = wg + b * kI8MMInputsPerBlock * kOutputsPerGroup;
        const int offset = b * kI8MMInputsPerBlock;
        // Right operands: inputs 0..7 (x_lo) and 8..15 (x_hi) of two vectors.
        int8x16_t x_lo[4], x_hi[4];
        for (int q = 0; q < 4; ++q) {
          const int64x2_t a = vreinterpretq_s64_s8(vld1q_s8(r[2 * q] + offset));
          const int64x2_t b2 =
              vreinterpretq_s64_s8(vld1q_s8(r[2 * q + 1] + offset));
          x_lo[q] = vreinterpretq_s8_s64(vzip1q_s64(a, b2));
          x_hi[q] = vreinterpretq_s8_s64(vzip2q_s64(a, b2));
        }
        for (int p = 0; p < 4; ++p) {
          // Left operands: inputs 0..7 and 8..15 of the outputs 2p and 2p+1.
          const int64x2_t w0 = vreinterpretq_s64_s8(vld1q_s8(wb + 32 * p));
          const int64x2_t w1 = vreinterpretq_s64_s8(vld1q_s8(wb + 32 * p + 16));
          const int8x16_t w_lo = vreinterpretq_s8_s64(vzip1q_s64(w0, w1));
          const int8x16_t w_hi = vreinterpretq_s8_s64(vzip2q_s64(w0, w1));
          for (int q = 0; q < 4; ++q) {
            c[p][q] = vmmlaq_s32(c[p][q], w_lo, x_lo[q]);
            c[p][q] = vmmlaq_s32(c[p][q], w_hi, x_hi[q]);
          }
        }
      }
      StoreTiles(
          c, nt,
          out + static_cast<ptrdiff_t>(t) * out_stride + g * kOutputsPerGroup,
          out_stride);
    }
  }
}

} // namespace tesseract

#endif // HAVE_NEON_I8MM
