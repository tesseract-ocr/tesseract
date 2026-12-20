///////////////////////////////////////////////////////////////////////
// File:        intsimdmatrixavx512vnni.cpp
// Description: Split of the int8 matrix.vector product with AVX512-VNNI.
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

#include "intsimdmatrix.h"

// Visual Studio has no macro for AVX512-VNNI and allows its intrinsics with
// /arch:AVX512.
#if !(defined(__AVX512VNNI__) ||                     \
      (defined(_MSC_VER) && !defined(__clang__))) || \
    !defined(__AVX512VL__)
#  if defined(__i686__) || defined(__x86_64__)
#    error Implementation only for AVX512VNNI and AVX512VL capable architectures
#  endif
#else
#  include <immintrin.h>
#  include <cstddef> // for ptrdiff_t
#  include <cstdint>
#  include <cstring> // for std::memcpy

namespace tesseract {

// The code uses the weights in the layout of intSimdMatrixAVX2 (see
// IntSimdMatrix::Init): a register of 32 weights holds the weights of 4
// inputs for each of 8 outputs. Only registers of 256 bits are used.
//
// VPDPBUSD adds the 4 products of unsigned with signed bytes to each int32.
// The inputs are signed, so 128 is added to each of them, and the sum
// 128 * (sum of the weights) is subtracted from the result:
//   sum((u + 128) * w) - 128 * sum(w) = sum(u * w)
// None of the sums can overflow, so the int32 results are exact.

// Number of outputs held in each register. 8 x 32 bit ints.
constexpr int kNumOutputsPerRegister = 8;
// Maximum number of registers of a set of outputs in the weight layout.
constexpr int kMaxOutputRegisters = 8;
// Number of weights in a register.
constexpr int kNumInputsPerRegister = 32;
// Number of inputs in each weight group.
constexpr int kNumInputsPerGroup = 4;
// Number of input vectors which InputSumsAVX512VNNI processes together.
constexpr int kVectorsPerPass = 4;

// Replicates the 4 inputs at u 8 times and adds 128 to each of them.
static inline __m256i LoadInputGroup(const int8_t *u) {
  int32_t group;
  std::memcpy(&group, u, sizeof(group));
  return _mm256_xor_si256(_mm256_set1_epi32(group),
                          _mm256_set1_epi8(static_cast<char>(0x80)));
}

static inline __m256i LoadWeights(const int8_t *wi) {
  return _mm256_loadu_si256(reinterpret_cast<const __m256i *>(wi));
}

static inline __m256i LoadSums(const int32_t *sums) {
  return _mm256_loadu_si256(reinterpret_cast<const __m256i *>(sums));
}

static inline void StoreSums(int32_t *out, __m256i sums) {
  _mm256_storeu_si256(reinterpret_cast<__m256i *>(out), sums);
}

// Adds the products of one register of weights with the inputs of 4 vectors.
static inline void MultiplyGroup4(const __m256i &input0, const __m256i &input1,
                                  const __m256i &input2, const __m256i &input3,
                                  const int8_t *wi, __m256i &result0,
                                  __m256i &result1, __m256i &result2,
                                  __m256i &result3) {
  const __m256i weights = LoadWeights(wi);
  result0 = _mm256_dpbusd_epi32(result0, input0, weights);
  result1 = _mm256_dpbusd_epi32(result1, input1, weights);
  result2 = _mm256_dpbusd_epi32(result2, input2, weights);
  result3 = _mm256_dpbusd_epi32(result3, input3, weights);
}

// Adds the products of one register of weights with the inputs of a vector to
// result, and the sums of the weights to weight_sum.
static inline void MultiplyGroup1(const __m256i &input, const __m256i &ones,
                                  const int8_t *wi, __m256i &result,
                                  __m256i &weight_sum) {
  const __m256i weights = LoadWeights(wi);
  result = _mm256_dpbusd_epi32(result, input, weights);
  weight_sum = _mm256_dpbusd_epi32(weight_sum, ones, weights);
}

// Writes -128 * (sum of the weights of the first in_groups groups of inputs)
// for each output of num_registers registers.
static void InitialSums(const int8_t *wi, ptrdiff_t w_step, int in_groups,
                        int num_registers, int32_t *sums) {
  const __m256i ones = _mm256_set1_epi8(1);
  for (int r = 0; r < num_registers; ++r) {
    const int8_t *w = wi + r * kNumInputsPerRegister;
    __m256i weight_sum = _mm256_setzero_si256();
    for (int g = 0; g < in_groups; ++g, w += w_step) {
      weight_sum = _mm256_dpbusd_epi32(weight_sum, ones, LoadWeights(w));
    }
    StoreSums(sums + r * kNumOutputsPerRegister,
              _mm256_sub_epi32(_mm256_setzero_si256(),
                               _mm256_slli_epi32(weight_sum, 7)));
  }
}

// Computes the sums of the first in_groups groups of inputs of 4 vectors u
// for 4 registers (32 outputs). wi points to the weights of the first of the
// registers for the first group, w_step is the size of the weights for one
// group of inputs, initial are the sums from InitialSums. The results of the
// first num_t vectors are stored.
static void InputSums32(const int8_t *wi, ptrdiff_t w_step, int in_groups,
                        const int32_t *initial,
                        const int8_t *const u[kVectorsPerPass], int num_t,
                        int32_t *out, int out_stride) {
  const __m256i initial0 = LoadSums(initial);
  const __m256i initial1 = LoadSums(initial + 8);
  const __m256i initial2 = LoadSums(initial + 16);
  const __m256i initial3 = LoadSums(initial + 24);
  // resultTR: vector T, register R.
  __m256i result00 = initial0, result01 = initial1;
  __m256i result02 = initial2, result03 = initial3;
  __m256i result10 = initial0, result11 = initial1;
  __m256i result12 = initial2, result13 = initial3;
  __m256i result20 = initial0, result21 = initial1;
  __m256i result22 = initial2, result23 = initial3;
  __m256i result30 = initial0, result31 = initial1;
  __m256i result32 = initial2, result33 = initial3;
  for (int g = 0; g < in_groups; ++g, wi += w_step) {
    const int offset = g * kNumInputsPerGroup;
    const __m256i input0 = LoadInputGroup(u[0] + offset);
    const __m256i input1 = LoadInputGroup(u[1] + offset);
    const __m256i input2 = LoadInputGroup(u[2] + offset);
    const __m256i input3 = LoadInputGroup(u[3] + offset);
    MultiplyGroup4(input0, input1, input2, input3, wi, result00, result10,
                   result20, result30);
    MultiplyGroup4(input0, input1, input2, input3, wi + 32, result01, result11,
                   result21, result31);
    MultiplyGroup4(input0, input1, input2, input3, wi + 64, result02, result12,
                   result22, result32);
    MultiplyGroup4(input0, input1, input2, input3, wi + 96, result03, result13,
                   result23, result33);
  }
  StoreSums(out, result00);
  StoreSums(out + 8, result01);
  StoreSums(out + 16, result02);
  StoreSums(out + 24, result03);
  if (num_t > 1) {
    out += out_stride;
    StoreSums(out, result10);
    StoreSums(out + 8, result11);
    StoreSums(out + 16, result12);
    StoreSums(out + 24, result13);
  }
  if (num_t > 2) {
    out += out_stride;
    StoreSums(out, result20);
    StoreSums(out + 8, result21);
    StoreSums(out + 16, result22);
    StoreSums(out + 24, result23);
  }
  if (num_t > 3) {
    out += out_stride;
    StoreSums(out, result30);
    StoreSums(out + 8, result31);
    StoreSums(out + 16, result32);
    StoreSums(out + 24, result33);
  }
}

// Like InputSums32 for one register (8 outputs).
static void InputSums8(const int8_t *wi, ptrdiff_t w_step, int in_groups,
                       const int32_t *initial,
                       const int8_t *const u[kVectorsPerPass], int num_t,
                       int32_t *out, int out_stride) {
  __m256i result0 = LoadSums(initial);
  __m256i result1 = result0;
  __m256i result2 = result0;
  __m256i result3 = result0;
  for (int g = 0; g < in_groups; ++g, wi += w_step) {
    const int offset = g * kNumInputsPerGroup;
    MultiplyGroup4(LoadInputGroup(u[0] + offset), LoadInputGroup(u[1] + offset),
                   LoadInputGroup(u[2] + offset), LoadInputGroup(u[3] + offset),
                   wi, result0, result1, result2, result3);
  }
  StoreSums(out, result0);
  if (num_t > 1) {
    StoreSums(out + out_stride, result1);
  }
  if (num_t > 2) {
    StoreSums(out + 2 * out_stride, result2);
  }
  if (num_t > 3) {
    StoreSums(out + 3 * out_stride, result3);
  }
}

// Adds 127 * bias to the int32 results, scales them and writes 8 results.
static inline void ExtractResults8(__m256i result, const int8_t *bias,
                                   const TFloat *scales, TFloat *v) {
  const __m128i bias8 =
      _mm_loadl_epi64(reinterpret_cast<const __m128i *>(bias));
  const __m256i bias32 = _mm256_cvtepi8_epi32(bias8);
  result = _mm256_add_epi32(
      result, _mm256_mullo_epi32(bias32, _mm256_set1_epi32(INT8_MAX)));
#  if defined(FAST_FLOAT)
  _mm256_storeu_ps(
      v, _mm256_mul_ps(_mm256_cvtepi32_ps(result), _mm256_loadu_ps(scales)));
#  else
  const __m256d result0123 = _mm256_cvtepi32_pd(_mm256_castsi256_si128(result));
  const __m256d result4567 =
      _mm256_cvtepi32_pd(_mm256_extracti128_si256(result, 1));
  _mm256_storeu_pd(v, _mm256_mul_pd(result0123, _mm256_loadu_pd(scales)));
  _mm256_storeu_pd(v + 4,
                   _mm256_mul_pd(result4567, _mm256_loadu_pd(scales + 4)));
#  endif
}

// Returns result - 128 * weight_sum.
static inline __m256i SubtractOffset(__m256i result, __m256i weight_sum) {
  return _mm256_sub_epi32(result, _mm256_slli_epi32(weight_sum, 7));
}

// Computes 32 results for one vector from the sums pre of the first in_groups
// groups of inputs: adds the products of the other groups and the bias, and
// scales the results. wi points to the weights of the first of the 4 registers
// for the first group, bias to their bias weights.
static void PartialMatrixDotVectorWithSums32(const int8_t *wi, ptrdiff_t w_step,
                                             const int8_t *bias,
                                             const TFloat *scales,
                                             const int8_t *u, int in_groups,
                                             int num_groups, const int32_t *pre,
                                             TFloat *v) {
  const __m256i ones = _mm256_set1_epi8(1);
  __m256i result0 = LoadSums(pre);
  __m256i result1 = LoadSums(pre + 8);
  __m256i result2 = LoadSums(pre + 16);
  __m256i result3 = LoadSums(pre + 24);
  __m256i weight_sum0 = _mm256_setzero_si256();
  __m256i weight_sum1 = _mm256_setzero_si256();
  __m256i weight_sum2 = _mm256_setzero_si256();
  __m256i weight_sum3 = _mm256_setzero_si256();
  wi += in_groups * w_step;
  for (int g = in_groups; g < num_groups; ++g, wi += w_step) {
    const __m256i input = LoadInputGroup(u + g * kNumInputsPerGroup);
    MultiplyGroup1(input, ones, wi, result0, weight_sum0);
    MultiplyGroup1(input, ones, wi + 32, result1, weight_sum1);
    MultiplyGroup1(input, ones, wi + 64, result2, weight_sum2);
    MultiplyGroup1(input, ones, wi + 96, result3, weight_sum3);
  }
  ExtractResults8(SubtractOffset(result0, weight_sum0), bias, scales, v);
  ExtractResults8(SubtractOffset(result1, weight_sum1), bias + 8, scales + 8,
                  v + 8);
  ExtractResults8(SubtractOffset(result2, weight_sum2), bias + 16, scales + 16,
                  v + 16);
  ExtractResults8(SubtractOffset(result3, weight_sum3), bias + 24, scales + 24,
                  v + 24);
}

// Like PartialMatrixDotVectorWithSums32 for one register (8 results).
static void PartialMatrixDotVectorWithSums8(const int8_t *wi, ptrdiff_t w_step,
                                            const int8_t *bias,
                                            const TFloat *scales,
                                            const int8_t *u, int in_groups,
                                            int num_groups, const int32_t *pre,
                                            TFloat *v) {
  const __m256i ones = _mm256_set1_epi8(1);
  __m256i result = LoadSums(pre);
  __m256i weight_sum = _mm256_setzero_si256();
  wi += in_groups * w_step;
  for (int g = in_groups; g < num_groups; ++g, wi += w_step) {
    const __m256i input = LoadInputGroup(u + g * kNumInputsPerGroup);
    MultiplyGroup1(input, ones, wi, result, weight_sum);
  }
  ExtractResults8(SubtractOffset(result, weight_sum), bias, scales, v);
}

// Calls func(weights, w_step, bias, output, num_registers) for each part of
// the shaped weights wi which the kernels above handle in one call:
// num_registers (4 or 1) registers of 8 outputs from output on. See
// IntSimdMatrix::Init for the layout: sets of 64, 32, 16 and 8 outputs, each
// with the weights for all groups of inputs followed by the bias weights.
template <typename Func>
static inline void ForEachPart(int dim1, int dim2, const int8_t *wi,
                               Func func) {
  const int num_groups =
      IntSimdMatrix::Roundup(dim2 - 1, kNumInputsPerGroup) / kNumInputsPerGroup;
  const int rounded_num_out =
      IntSimdMatrix::Roundup(dim1, kNumOutputsPerRegister);
  int output = 0;
  for (int registers = kMaxOutputRegisters; registers >= 1; registers /= 2) {
    const int set_size = registers * kNumOutputsPerRegister;
    // Size of the weights of the set for one group of inputs.
    const ptrdiff_t w_step = registers * kNumInputsPerRegister;
    while (output + set_size <= rounded_num_out) {
      const int8_t *bias = wi + num_groups * w_step;
      const int part = registers >= 4 ? 4 : 1;
      for (int r = 0; r < registers; r += part) {
        func(wi + r * kNumInputsPerRegister, w_step,
             bias + r * kNumOutputsPerRegister,
             output + r * kNumOutputsPerRegister, part);
      }
      wi = bias + set_size;
      output += set_size;
    }
  }
}

void InputSumsAVX512VNNI(int dim1, int dim2, const int8_t *wi, int in_blocks,
                         const int8_t *u, int u_stride, int num_t, int32_t *out,
                         int out_stride) {
  // The parts of the weights in the outer loop: the weights of a part stay in
  // the L1 cache while all vectors pass by.
  ForEachPart(dim1, dim2, wi,
              [=](const int8_t *w, ptrdiff_t w_step, const int8_t * /*bias*/,
                  int output, int registers) {
                int32_t initial[4 * kNumOutputsPerRegister];
                InitialSums(w, w_step, in_blocks, registers, initial);
                for (int t = 0; t < num_t; t += kVectorsPerPass) {
                  const int nt =
                      num_t - t < kVectorsPerPass ? num_t - t : kVectorsPerPass;
                  // Missing vectors of the last pass repeat the last vector.
                  // Their results are not stored.
                  const int8_t *ut[kVectorsPerPass];
                  for (int k = 0; k < kVectorsPerPass; ++k) {
                    ut[k] =
                        u + static_cast<ptrdiff_t>(t + (k < nt ? k : nt - 1)) *
                                u_stride;
                  }
                  int32_t *out_t =
                      out + static_cast<ptrdiff_t>(t) * out_stride + output;
                  if (registers == 4) {
                    InputSums32(w, w_step, in_blocks, initial, ut, nt, out_t,
                                out_stride);
                  } else {
                    InputSums8(w, w_step, in_blocks, initial, ut, nt, out_t,
                               out_stride);
                  }
                }
              });
}

void MatrixDotVectorWithSumsAVX512VNNI(int dim1, int dim2, const int8_t *wi,
                                       const TFloat *scales, int in_blocks,
                                       const int32_t *pre, const int8_t *u,
                                       TFloat *v) {
  const int num_groups =
      IntSimdMatrix::Roundup(dim2 - 1, kNumInputsPerGroup) / kNumInputsPerGroup;
  ForEachPart(dim1, dim2, wi,
              [=](const int8_t *w, ptrdiff_t w_step, const int8_t *bias,
                  int output, int registers) {
                if (registers == 4) {
                  PartialMatrixDotVectorWithSums32(
                      w, w_step, bias, scales + output, u, in_blocks,
                      num_groups, pre + output, v + output);
                } else {
                  PartialMatrixDotVectorWithSums8(
                      w, w_step, bias, scales + output, u, in_blocks,
                      num_groups, pre + output, v + output);
                }
              });
}

} // namespace tesseract.

#endif
