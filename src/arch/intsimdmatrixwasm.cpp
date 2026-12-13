///////////////////////////////////////////////////////////////////////
// File:        intsimdmatrixwasm.cpp
// Description: matrix-vector product for 8-bit data with the relaxed SIMD
//              instructions of WebAssembly.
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

#if !defined(__wasm_relaxed_simd__)
#  error Implementation only for WebAssembly with relaxed SIMD (-mrelaxed-simd)
#else

#  include "intsimdmatrix.h"

#  include <wasm_simd128.h>
#  include <cstdint>

namespace tesseract {

// Number of rows of the weight matrix which are computed together.
constexpr int kNumRows = 4;
// Number of 8 bit inputs in a register.
constexpr int kNumInputsPerRegister = 16;
// The weights of a row are padded to a multiple of this number, so that
// neither the weights nor the inputs need code for a remainder.
constexpr int kNumInputsPerGroup = 16;

// Computes the sum of the four 32 bit values in a register.
static inline int32_t HorizontalSum(v128_t sum) {
  sum = wasm_i32x4_add(sum, wasm_i32x4_shuffle(sum, sum, 2, 3, 0, 1));
  return wasm_i32x4_extract_lane(sum, 0) + wasm_i32x4_extract_lane(sum, 1);
}

// The relaxed dot product multiplies 16 pairs of 8 bit values and adds the
// products in pairs. A JavaScript engine can map it to a single instruction
// of the CPU (pmaddubsw on x86, sdot on ARM), but only for a second operand
// in the range 0..127: the result for other values depends on the CPU.
//
// Inputs and weights are both signed, so the second operand is the absolute
// value |u| of the inputs, and the first operand is the weight w for an
// input which is not negative and ~w = -w - 1 for a negative input. Unlike
// -w, that value always fits in 8 bits. As ~w * |u| = w * u - |u|, the sum
// of the products is too small by the sum of |u| for the negative inputs.
// That correction is the same for all rows of the weight matrix.
//
// The sum of two products is at least 2 * -128 * 127 and at most
// 2 * 127 * 127 and fits in 16 bits.

// Computes the correction for the inputs u: the sum of |u| for all negative
// inputs. Returns false if an input is -128. Its absolute value is not a
// valid second operand of the relaxed dot product, so the code with that
// instruction cannot be used. NetworkIO only writes inputs from -127 to 127.
static inline bool InputCorrection(const int8_t *u, int rounded_num_in, int32_t *correction) {
  const v128_t zero = wasm_i8x16_const_splat(0);
  const v128_t minimum = wasm_i8x16_const_splat(INT8_MIN);
  v128_t sum = zero;
  v128_t is_minimum = zero;
  for (int offset = 0; offset < rounded_num_in; offset += kNumInputsPerRegister) {
    const v128_t inputs = wasm_v128_load(u + offset);
    is_minimum = wasm_v128_or(is_minimum, wasm_i8x16_eq(inputs, minimum));
    // |u| for the negative inputs, 0 for the others.
    const v128_t magnitudes = wasm_v128_and(wasm_i8x16_abs(inputs), wasm_i8x16_lt(inputs, zero));
    sum = wasm_i32x4_add(
        sum, wasm_u32x4_extadd_pairwise_u16x8(wasm_u16x8_extadd_pairwise_u8x16(magnitudes)));
  }
  *correction = HorizontalSum(sum);
  return !wasm_v128_any_true(is_minimum);
}

// Computes part of matrix.vector v = Wu for kRows rows of the weight matrix.
// correction is the result of InputCorrection for u.
template <int kRows>
static inline void PartialMatrixDotVector(const int8_t *wi, const TFloat *scales, const int8_t *u,
                                          int rounded_num_in, int32_t correction, TFloat *v) {
  // Each row has rounded_num_in weights and one bias.
  const int stride = rounded_num_in + 1;
  const v128_t zero = wasm_i8x16_const_splat(0);
  v128_t sums[kRows];
  for (int r = 0; r < kRows; ++r) {
    sums[r] = zero;
  }
  for (int offset = 0; offset < rounded_num_in; offset += kNumInputsPerRegister) {
    const v128_t inputs = wasm_v128_load(u + offset);
    // All bits set for a negative input.
    const v128_t negative = wasm_i8x16_lt(inputs, zero);
    const v128_t magnitudes = wasm_i8x16_abs(inputs);
    for (int r = 0; r < kRows; ++r) {
      // Invert the weights of the negative inputs.
      const v128_t weights =
          wasm_v128_xor(wasm_v128_load(wi + r * stride + offset), negative);
      const v128_t products = wasm_i16x8_relaxed_dot_i8x16_i7x16(weights, magnitudes);
      sums[r] = wasm_i32x4_add(sums[r], wasm_i32x4_extadd_pairwise_i16x8(products));
    }
  }
  for (int r = 0; r < kRows; ++r) {
    // Add in the bias and correct for integer values.
    const int32_t bias = wi[r * stride + rounded_num_in] * INT8_MAX;
    v[r] = (HorizontalSum(sums[r]) + correction + bias) * scales[r];
  }
}

// Computes matrix.vector v = Wu without SIMD instructions for inputs which
// the code above cannot handle.
static void MatrixDotVectorPlain(int num_out, int rounded_num_in, const int8_t *wi,
                                 const TFloat *scales, const int8_t *u, TFloat *v) {
  const int stride = rounded_num_in + 1;
  for (int output = 0; output < num_out; output++, wi += stride) {
    int32_t total = 0;
    for (int j = 0; j < rounded_num_in; j++) {
      total += wi[j] * u[j];
    }
    v[output] = (total + wi[rounded_num_in] * INT8_MAX) * scales[output];
  }
}

// Computes matrix.vector v = Wu.
// u is of size W.dim2() - 1 and the output v is of size W.dim1().
// u is padded to a multiple of kNumInputsPerRegister with zeros (see
// RoundInputs), and the weights of each row are padded to a multiple of
// kNumInputsPerGroup (see IntSimdMatrix::Init).
static void matrixDotVector(int dim1, int dim2, const int8_t *wi, const TFloat *scales,
                            const int8_t *u, TFloat *v) {
  const int num_out = dim1;
  const int num_in = dim2 - 1;
  const int rounded_num_in = IntSimdMatrix::Roundup(num_in, kNumInputsPerGroup);
  const int stride = rounded_num_in + 1;
  int32_t correction;
  if (!InputCorrection(u, rounded_num_in, &correction)) {
    MatrixDotVectorPlain(num_out, rounded_num_in, wi, scales, u, v);
    return;
  }
  int output = 0;
  for (; output + kNumRows <= num_out; output += kNumRows) {
    PartialMatrixDotVector<kNumRows>(wi, scales, u, rounded_num_in, correction, v);
    wi += kNumRows * stride;
    scales += kNumRows;
    v += kNumRows;
  }
  for (; output < num_out; output++) {
    PartialMatrixDotVector<1>(wi, scales, u, rounded_num_in, correction, v);
    wi += stride;
    scales++;
    v++;
  }
}

const IntSimdMatrix IntSimdMatrix::intSimdMatrixWASMRelaxed = {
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
