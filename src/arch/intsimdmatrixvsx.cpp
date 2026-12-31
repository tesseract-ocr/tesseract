///////////////////////////////////////////////////////////////////////
// File:        intsimdmatrixvsx.cpp
// Description: matrix-vector product for 8-bit data on POWER (VSX).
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
#  include "config_auto.h" // for HAVE_VSX, ...
#endif

#if defined(HAVE_VSX)

#  include "intsimdmatrix.h"
#  include "tesstypes.h"

#  include <cstdint>

#  include <altivec.h>
// altivec.h defines macros which break C++ code.
#  undef bool
#  undef pixel
#  undef vector

namespace tesseract {

// One register holds the 4 partial sums of a single output.
constexpr int kNumOutputsPerRegister = 1;
// Number of outputs which are computed in one pass over the inputs.
constexpr int kMaxOutputRegisters = 16;
// Number of 8 bit inputs in one register.
constexpr int kNumInputsPerRegister = 16;
// The weights of one output for a whole register of inputs are adjacent.
constexpr int kNumInputsPerGroup = 16;
// Init() adds 128 to the weights with this value, see PartialMatrixDotVector.
constexpr int8_t kWeightXor = -128;

using Int8x16 = __vector signed char;
using UInt8x16 = __vector unsigned char;
using Int32x4 = __vector signed int;

// Returns the sum of the 4 elements.
static inline int32_t HorizontalSum(Int32x4 a) {
  a = vec_add(a, vec_sld(a, a, 8));
  a = vec_add(a, vec_sld(a, a, 4));
  return vec_extract(a, 0);
}

// Returns the sums of the 4 elements of each of the 4 registers.
static inline Int32x4 HorizontalSums(Int32x4 a0, Int32x4 a1, Int32x4 a2,
                                     Int32x4 a3) {
  using Int64x2 = __vector long long;
  // a0[0] + a0[2], a1[0] + a1[2], a0[1] + a0[3], a1[1] + a1[3]
  const Int32x4 s01 = vec_add(vec_mergeh(a0, a1), vec_mergel(a0, a1));
  const Int32x4 s23 = vec_add(vec_mergeh(a2, a3), vec_mergel(a2, a3));
  const Int32x4 even = reinterpret_cast<Int32x4>(vec_mergeh(
      reinterpret_cast<Int64x2>(s01), reinterpret_cast<Int64x2>(s23)));
  const Int32x4 odd = reinterpret_cast<Int32x4>(vec_mergel(
      reinterpret_cast<Int64x2>(s01), reinterpret_cast<Int64x2>(s23)));
  return vec_add(even, odd);
}

// Returns the sum of num_in inputs. num_in must be a multiple of
// kNumInputsPerRegister.
static inline int32_t SumOfInputs(const int8_t *u, int num_in) {
  Int32x4 sum = vec_splats(0);
  for (int j = 0; j < num_in; j += kNumInputsPerRegister) {
    sum = vec_sum4s(vec_xl(j, u), sum);
  }
  return HorizontalSum(sum);
}

// Computes N results of the matrix-vector product.
//
// VMSUMMBM multiplies 16 signed by 16 unsigned bytes and adds the products
// to 4 sums of 32 bits. There is no instruction which does that for two
// signed operands, so the weights are stored as unsigned bytes with 128
// added (see kWeightXor), and the function gets offset = 128 * (sum of the
// inputs) to correct the result:
//   sum(w[j] * u[j]) = sum((w[j] + 128) * u[j]) - 128 * sum(u[j])
// This is exact for all values of the weights and the inputs.
template <int N>
static inline void PartialMatrixDotVector(const int8_t *wi,
                                          const TFloat *scales,
                                          const int8_t *u, int num_in,
                                          int32_t offset, TFloat *v) {
  Int32x4 sums[N];
  for (int i = 0; i < N; ++i) {
    sums[i] = vec_splats(0);
  }
  for (int j = 0; j < num_in; j += kNumInputsPerRegister) {
    const Int8x16 inputs = vec_xl(j, u);
    for (int i = 0; i < N; ++i) {
      const UInt8x16 weights =
          vec_xl(0, reinterpret_cast<const unsigned char *>(wi));
      sums[i] = vec_msum(inputs, weights, sums[i]);
      wi += kNumInputsPerGroup;
    }
  }
  // wi points to the biases now.
  alignas(16) int32_t totals[N];
  int i = 0;
  for (; i + 4 <= N; i += 4) {
    vec_st(HorizontalSums(sums[i], sums[i + 1], sums[i + 2], sums[i + 3]), 0,
           &totals[i]);
  }
  for (; i < N; ++i) {
    totals[i] = HorizontalSum(sums[i]);
  }
  // Add in the bias and apply scaling.
  for (i = 0; i < N; ++i) {
    v[i] = (totals[i] - offset + wi[i] * INT8_MAX) * scales[i];
  }
}

// Computes matrix.vector v = Wu.
// u is of size W.dim2() - 1 and the output v is of size W.dim1().
// u is imagined to have an extra element at the end with value 1, to
// implement the bias, but it doesn't actually have it.
// The input u must be padded to a multiple of kNumInputsPerRegister. The
// values of the padding do not matter: the weights for it are 0 (stored as
// 128), and the offset removes what they add.
static void matrixDotVector(int dim1, int dim2, const int8_t *wi,
                            const TFloat *scales, const int8_t *u, TFloat *v) {
  const int num_out = dim1;
  const int num_in = dim2 - 1;
  // Each call to a partial function consumes the weights of its outputs for
  // the rounded number of inputs and their biases.
  const int rounded_num_in = IntSimdMatrix::Roundup(num_in, kNumInputsPerGroup);
  const int w_step = rounded_num_in + 1;
  const int32_t offset = 128 * SumOfInputs(u, rounded_num_in);
  int output = 0;
  for (; output + 16 <= num_out; output += 16) {
    PartialMatrixDotVector<16>(wi, scales, u, rounded_num_in, offset, v);
    wi += 16 * w_step;
    scales += 16;
    v += 16;
  }
  if (output + 8 <= num_out) {
    PartialMatrixDotVector<8>(wi, scales, u, rounded_num_in, offset, v);
    wi += 8 * w_step;
    scales += 8;
    v += 8;
    output += 8;
  }
  if (output + 4 <= num_out) {
    PartialMatrixDotVector<4>(wi, scales, u, rounded_num_in, offset, v);
    wi += 4 * w_step;
    scales += 4;
    v += 4;
    output += 4;
  }
  if (output + 2 <= num_out) {
    PartialMatrixDotVector<2>(wi, scales, u, rounded_num_in, offset, v);
    wi += 2 * w_step;
    scales += 2;
    v += 2;
    output += 2;
  }
  if (output < num_out) {
    PartialMatrixDotVector<1>(wi, scales, u, rounded_num_in, offset, v);
  }
}

static_assert(kMaxOutputRegisters == 16,
              "matrixDotVector handles sets of 16, 8, 4, 2 and 1 outputs");

const IntSimdMatrix IntSimdMatrix::intSimdMatrixVSX = {
    // Function.
    matrixDotVector,
    // Number of 32 bit outputs held in each register.
    kNumOutputsPerRegister,
    // Maximum number of registers that we will use to hold outputs.
    kMaxOutputRegisters,
    // Number of 8 bit inputs in the inputs register.
    kNumInputsPerRegister,
    // Number of inputs in each weight group.
    kNumInputsPerGroup,
    // Value which is combined with the weights by exclusive or.
    kWeightXor
};

} // namespace tesseract.

#endif /* HAVE_VSX */
