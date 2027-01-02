///////////////////////////////////////////////////////////////////////
// File:        intsimdmatrix_test.cc
// Author:      rays@google.com (Ray Smith)
//
// Copyright 2017 Google Inc. All Rights Reserved.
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
#include <gtest/gtest.h>
#include <gtest/internal/gtest-port.h>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>
#include "include_gunit.h"
#include "intsimdmatrixi8mm.h"
#include "matrix.h"
#include "simddetect.h"

namespace tesseract {

class IntSimdMatrixTest : public ::testing::Test {
protected:
  void SetUp() override {
    std::locale::global(std::locale(""));
  }

  // Makes a random weights matrix of the given size.
  GENERIC_2D_ARRAY<int8_t> InitRandom(int no, int ni) {
    GENERIC_2D_ARRAY<int8_t> a(no, ni, 0);
    for (int i = 0; i < no; ++i) {
      for (int j = 0; j < ni; ++j) {
        a(i, j) = static_cast<int8_t>(random_.SignedRand(INT8_MAX));
      }
    }
    return a;
  }
  // Makes a random input vector of the given size, with rounding up.
  std::vector<int8_t> RandomVector(int size, const IntSimdMatrix &matrix) {
    int rounded_size = matrix.RoundInputs(size);
    std::vector<int8_t> v(rounded_size, 0);
    for (int i = 0; i < size; ++i) {
      v[i] = static_cast<int8_t>(random_.SignedRand(INT8_MAX));
    }
    return v;
  }
  // Makes a random scales vector of the given size.
  std::vector<TFloat> RandomScales(int size) {
    std::vector<TFloat> v(size);
    for (int i = 0; i < size; ++i) {
      v[i] = (1.0 + random_.SignedRand(1.0)) / INT8_MAX;
    }
    return v;
  }
  // Tests a range of sizes and compares the results against the generic version.
  void ExpectEqualResults(const IntSimdMatrix &matrix) {
    TFloat total = 0.0;
    for (int num_out = 1; num_out < 130; ++num_out) {
      for (int num_in = 1; num_in < 130; ++num_in) {
        GENERIC_2D_ARRAY<int8_t> w = InitRandom(num_out, num_in + 1);
        std::vector<int8_t> u = RandomVector(num_in, matrix);
        std::vector<TFloat> scales = RandomScales(num_out);
        // The kernel under test may round the output to a different size than
        // the globally selected one, so size the result buffer for it.
        int ro = matrix.matrixDotVectorFunction != nullptr
                     ? matrix.RoundOutputs(num_out)
                     : num_out;
        std::vector<TFloat> base_result(num_out);
        IntSimdMatrix::MatrixDotVector(w, scales, u.data(), base_result.data());
        std::vector<TFloat> test_result(ro);
        std::vector<int8_t> shaped_wi;
        int32_t rounded_num_out;
        matrix.Init(w, shaped_wi, rounded_num_out);
        scales.resize(rounded_num_out);
        if (matrix.matrixDotVectorFunction) {
          matrix.matrixDotVectorFunction(w.dim1(), w.dim2(), &shaped_wi[0], &scales[0], &u[0],
                                         &test_result[0]);
        } else {
          IntSimdMatrix::MatrixDotVector(w, scales, u.data(), test_result.data());
        }
        for (int i = 0; i < num_out; ++i) {
          EXPECT_FLOAT_EQ(base_result[i], test_result[i]) << "i=" << i;
          total += base_result[i];
        }
      }
    }
    // Compare sum of all results with expected value.
#ifdef FAST_FLOAT
    EXPECT_FLOAT_EQ(total, -423236.53f);
#else
    EXPECT_FLOAT_EQ(total, -423243.392011);
#endif
  }

  // Tests the extreme values of weights and inputs for some sizes and
  // compares the results against the generic version. The products of these
  // values are the largest possible ones, so this detects implementations
  // which overflow in intermediate results.
  void ExpectEqualResultsForExtremeValues(const IntSimdMatrix &matrix) {
    const int8_t kExtremes[] = {INT8_MIN, INT8_MAX};
    for (int8_t weight : kExtremes) {
      for (int8_t input : kExtremes) {
        for (int num_out : {1, 7, 8, 9, 33}) {
          for (int num_in : {1, 15, 16, 17, 100}) {
            GENERIC_2D_ARRAY<int8_t> w(num_out, num_in + 1, weight);
            std::vector<int8_t> u(matrix.RoundInputs(num_in), 0);
            std::fill(u.begin(), u.begin() + num_in, input);
            std::vector<TFloat> scales(num_out, 1);
            int ro = num_out;
            if (IntSimdMatrix::intSimdMatrix) {
              ro = IntSimdMatrix::intSimdMatrix->RoundOutputs(ro);
            }
            std::vector<TFloat> base_result(num_out);
            IntSimdMatrix::MatrixDotVector(w, scales, u.data(),
                                           base_result.data());
            std::vector<TFloat> test_result(ro);
            std::vector<int8_t> shaped_wi;
            int32_t rounded_num_out;
            matrix.Init(w, shaped_wi, rounded_num_out);
            scales.resize(rounded_num_out);
            if (matrix.matrixDotVectorFunction) {
              matrix.matrixDotVectorFunction(w.dim1(), w.dim2(), &shaped_wi[0],
                                             &scales[0], &u[0],
                                             &test_result[0]);
            } else {
              IntSimdMatrix::MatrixDotVector(w, scales, u.data(),
                                             test_result.data());
            }
            for (int i = 0; i < num_out; ++i) {
              EXPECT_EQ(base_result[i], test_result[i])
                  << "weight=" << static_cast<int>(weight)
                  << ", input=" << static_cast<int>(input)
                  << ", num_out=" << num_out << ", num_in=" << num_in
                  << ", i=" << i;
            }
          }
        }
      }
    }
  }

  TRand random_;
};

// Test the C++ implementation without SIMD.
TEST_F(IntSimdMatrixTest, C) {
  static const IntSimdMatrix matrix = {nullptr, 1, 1, 1, 1};
  ExpectEqualResults(matrix);
}

// Tests that the SSE implementation gets the same result as the vanilla.
TEST_F(IntSimdMatrixTest, SSE) {
#if defined(HAVE_SSE4_1)
  if (!SIMDDetect::IsSSEAvailable()) {
    GTEST_LOG_(INFO) << "No SSE found! Not tested!";
    GTEST_SKIP();
  }
  ExpectEqualResults(IntSimdMatrix::intSimdMatrixSSE);
#else
  GTEST_LOG_(INFO) << "SSE unsupported! Not tested!";
  GTEST_SKIP();
#endif
}

TEST_F(IntSimdMatrixTest, SSEExtremeValues) {
#if defined(HAVE_SSE4_1)
  if (!SIMDDetect::IsSSEAvailable()) {
    GTEST_LOG_(INFO) << "No SSE found! Not tested!";
    GTEST_SKIP();
  }
  ExpectEqualResultsForExtremeValues(IntSimdMatrix::intSimdMatrixSSE);
#else
  GTEST_LOG_(INFO) << "SSE unsupported! Not tested!";
  GTEST_SKIP();
#endif
}

// Tests that the implementation for WebAssembly with relaxed SIMD gets the
// same result as the vanilla.
TEST_F(IntSimdMatrixTest, WASMRelaxed) {
#if defined(HAVE_WASM_RELAXED_SIMD)
  ExpectEqualResults(IntSimdMatrix::intSimdMatrixWASMRelaxed);
#else
  GTEST_LOG_(INFO) << "WebAssembly relaxed SIMD unsupported! Not tested!";
  GTEST_SKIP();
#endif
}

TEST_F(IntSimdMatrixTest, WASMRelaxedExtremeValues) {
#if defined(HAVE_WASM_RELAXED_SIMD)
  ExpectEqualResultsForExtremeValues(IntSimdMatrix::intSimdMatrixWASMRelaxed);
#else
  GTEST_LOG_(INFO) << "WebAssembly relaxed SIMD unsupported! Not tested!";
  GTEST_SKIP();
#endif
}

// Tests that the AVX2 implementation gets the same result as the vanilla.
TEST_F(IntSimdMatrixTest, AVX2) {
#if defined(HAVE_AVX2)
  if (!SIMDDetect::IsAVX2Available()) {
    GTEST_LOG_(INFO) << "No AVX2 found! Not tested!";
    GTEST_SKIP();
  }
  ExpectEqualResults(IntSimdMatrix::intSimdMatrixAVX2);
#else
  GTEST_LOG_(INFO) << "AVX2 unsupported! Not tested!";
  GTEST_SKIP();
#endif
}

// Tests that the NEON implementation gets the same result as the vanilla.
TEST_F(IntSimdMatrixTest, NEON) {
#if defined(__aarch64__)
  ExpectEqualResults(IntSimdMatrix::intSimdMatrixNEON);
#else
  GTEST_LOG_(INFO) << "NEON unsupported! Not tested!";
  GTEST_SKIP();
#endif
}

TEST_F(IntSimdMatrixTest, NEONExtremeValues) {
#if defined(__aarch64__)
  ExpectEqualResultsForExtremeValues(IntSimdMatrix::intSimdMatrixNEON);
#else
  GTEST_LOG_(INFO) << "NEON unsupported! Not tested!";
  GTEST_SKIP();
#endif
}

// Tests that the VSX implementation gets the same result as the vanilla.
TEST_F(IntSimdMatrixTest, VSX) {
#if defined(HAVE_VSX)
  ExpectEqualResults(IntSimdMatrix::intSimdMatrixVSX);
#else
  GTEST_LOG_(INFO) << "VSX unsupported! Not tested!";
  GTEST_SKIP();
#endif
}

// The VSX implementation adds 128 to the weights and corrects the sums, which
// must be exact for the extreme values, too.
TEST_F(IntSimdMatrixTest, VSXExtremeValues) {
#if defined(HAVE_VSX)
  ExpectEqualResultsForExtremeValues(IntSimdMatrix::intSimdMatrixVSX);
#else
  GTEST_LOG_(INFO) << "VSX unsupported! Not tested!";
  GTEST_SKIP();
#endif
}

// Tests that the NEON implementation with the dot product instructions gets
// the same result as the vanilla.
TEST_F(IntSimdMatrixTest, NEONDotProd) {
#if defined(__aarch64__)
  if (!SIMDDetect::IsNEONDotProdAvailable()) {
    GTEST_LOG_(INFO) << "No NEON dot product instructions found! Not tested!";
    GTEST_SKIP();
  }
  ExpectEqualResults(IntSimdMatrix::intSimdMatrixNEONDotProd);
#else
  GTEST_LOG_(INFO) << "NEON unsupported! Not tested!";
  GTEST_SKIP();
#endif
}

TEST_F(IntSimdMatrixTest, NEONDotProdExtremeValues) {
#if defined(__aarch64__)
  if (!SIMDDetect::IsNEONDotProdAvailable()) {
    GTEST_LOG_(INFO) << "No NEON dot product instructions found! Not tested!";
    GTEST_SKIP();
  }
  ExpectEqualResultsForExtremeValues(IntSimdMatrix::intSimdMatrixNEONDotProd);
#else
  GTEST_LOG_(INFO) << "NEON unsupported! Not tested!";
  GTEST_SKIP();
#endif
}

// The weights of the NEON kernels (shaped by intSimdMatrixNEONDotProd) are
// also used by the aarch64 helpers which split a product into the int32 sums
// of the first blocks of 16 inputs (InputSumsI8MM, for many vectors at once)
// and the rest (MatrixDotVectorWithSumsNEON). Tests that both give the same
// results as the generic product, for random and extreme values.
#if defined(__aarch64__)
class IntSimdMatrixSplitTest : public IntSimdMatrixTest {
protected:
  // Compares the split product of num_t random (or constant) vectors with
  // the generic product for all possible splits.
  void ExpectEqualSplitResults(int num_out, int num_in, int num_t,
                               bool use_i8mm, const int8_t *weight = nullptr,
                               const int8_t *input = nullptr) {
    const IntSimdMatrix &matrix = IntSimdMatrix::intSimdMatrixNEONDotProd;
    GENERIC_2D_ARRAY<int8_t> w =
        weight ? GENERIC_2D_ARRAY<int8_t>(num_out, num_in + 1, *weight)
               : InitRandom(num_out, num_in + 1);
    const int stride = matrix.RoundInputs(num_in);
    std::vector<int8_t> u(static_cast<size_t>(stride) * num_t, 0);
    for (int t = 0; t < num_t; ++t) {
      for (int i = 0; i < num_in; ++i) {
        u[t * stride + i] =
            input ? *input : static_cast<int8_t>(random_.SignedRand(INT8_MAX));
      }
    }
    std::vector<TFloat> scales =
        weight ? std::vector<TFloat>(num_out, 1) : RandomScales(num_out);
    std::vector<TFloat> base_result(num_out);
    std::vector<int8_t> shaped_wi;
    int32_t rounded_num_out;
    std::vector<TFloat> base_scales = scales;
    matrix.Init(w, shaped_wi, rounded_num_out);
    scales.resize(rounded_num_out);
    const int ro = rounded_num_out;
    const int num_blocks = stride / kI8MMInputsPerBlock;
    for (int in_blocks = 0; in_blocks <= num_blocks; ++in_blocks) {
      std::vector<int32_t> sums(static_cast<size_t>(ro) * num_t, 0);
#  if defined(HAVE_NEON_I8MM)
      if (use_i8mm) {
        InputSumsI8MM(w.dim1(), w.dim2(), &shaped_wi[0], in_blocks, u.data(),
                      stride, num_t, sums.data(), ro);
      }
#  endif
      for (int t = 0; t < num_t; ++t) {
        const int8_t *ut = &u[t * stride];
        IntSimdMatrix::MatrixDotVector(w, base_scales, ut, base_result.data());
        // The generic int32 sums of the first in_blocks blocks.
        std::vector<int32_t> expected_sums(ro, 0);
        for (int o = 0; o < num_out; ++o) {
          for (int i = 0; i < std::min(num_in, in_blocks * kI8MMInputsPerBlock);
               ++i) {
            expected_sums[o] += w(o, i) * ut[i];
          }
        }
        const int32_t *pre = &expected_sums[0];
        if (use_i8mm) {
          for (int o = 0; o < num_out; ++o) {
            EXPECT_EQ(expected_sums[o], sums[t * ro + o])
                << "num_out=" << num_out << ", num_in=" << num_in << ", t=" << t
                << ", in_blocks=" << in_blocks << ", o=" << o;
          }
          pre = &sums[t * ro];
        }
        std::vector<TFloat> test_result(ro);
        MatrixDotVectorWithSumsNEON(w.dim1(), w.dim2(), &shaped_wi[0],
                                    &scales[0], in_blocks, pre, ut,
                                    &test_result[0]);
        for (int o = 0; o < num_out; ++o) {
          EXPECT_EQ(base_result[o], test_result[o])
              << "num_out=" << num_out << ", num_in=" << num_in << ", t=" << t
              << ", in_blocks=" << in_blocks << ", o=" << o;
        }
      }
    }
  }

  void ExpectEqualSplitResultsForAllSizes(bool use_i8mm) {
    // Partial and complete groups of 8 outputs and 8 vectors, and inputs
    // around the block boundaries.
    for (int num_out : {1, 7, 8, 9, 16, 33}) {
      for (int num_in : {1, 15, 16, 17, 32, 48, 100}) {
        for (int num_t : {1, 2, 7, 8, 9, 17}) {
          ExpectEqualSplitResults(num_out, num_in, num_t, use_i8mm);
        }
      }
    }
    const int8_t kExtremes[] = {INT8_MIN, INT8_MAX};
    for (int8_t weight : kExtremes) {
      for (int8_t input : kExtremes) {
        for (int num_in : {16, 17, 100}) {
          ExpectEqualSplitResults(9, num_in, 9, use_i8mm, &weight, &input);
        }
      }
    }
  }
};

// Tests the completion of a split product with the NEON (dot product) code.
TEST_F(IntSimdMatrixSplitTest, NEONDotProdWithSums) {
  if (!SIMDDetect::IsNEONDotProdAvailable()) {
    GTEST_LOG_(INFO) << "No NEON dot product instructions found! Not tested!";
    GTEST_SKIP();
  }
  ExpectEqualSplitResultsForAllSizes(false);
}

// Tests the int32 sums for many vectors with SMMLA and their completion.
TEST_F(IntSimdMatrixSplitTest, I8MM) {
#  if defined(HAVE_NEON_I8MM)
  if (!SIMDDetect::IsI8MMAvailable()) {
    GTEST_LOG_(INFO) << "No i8mm instructions found! Not tested!";
    GTEST_SKIP();
  }
  ExpectEqualSplitResultsForAllSizes(true);
#  else
  GTEST_LOG_(INFO) << "i8mm unsupported! Not tested!";
  GTEST_SKIP();
#  endif
}
#endif // __aarch64__

// The weights of the AVX2 kernel are also used by the functions which split a
// product into the int32 sums of the first groups of 4 inputs
// (InputSumsAVX512VNNI, for many vectors at once) and the rest
// (MatrixDotVectorWithSumsAVX512VNNI). Tests that both give the same results
// as the generic product, for random and extreme values.
#if defined(HAVE_AVX2) && defined(HAVE_AVX512VNNI)
class IntSimdMatrixAVX512VNNITest : public IntSimdMatrixTest {
protected:
  // Compares the split product of num_t random (or constant) vectors with
  // the generic product for all possible splits.
  void ExpectEqualSplitResults(int num_out, int num_in, int num_t,
                               const int8_t *weight = nullptr,
                               const int8_t *input = nullptr) {
    const IntSimdMatrix &matrix = IntSimdMatrix::intSimdMatrixAVX2;
    const int inputs_per_block = matrix.num_inputs_per_group_;
    GENERIC_2D_ARRAY<int8_t> w =
        weight ? GENERIC_2D_ARRAY<int8_t>(num_out, num_in + 1, *weight)
               : InitRandom(num_out, num_in + 1);
    const int stride = matrix.RoundInputs(num_in);
    std::vector<int8_t> u(static_cast<size_t>(stride) * num_t, 0);
    for (int t = 0; t < num_t; ++t) {
      for (int i = 0; i < num_in; ++i) {
        u[t * stride + i] =
            input ? *input : static_cast<int8_t>(random_.SignedRand(INT8_MAX));
      }
    }
    std::vector<TFloat> scales =
        weight ? std::vector<TFloat>(num_out, 1) : RandomScales(num_out);
    std::vector<TFloat> base_result(num_out);
    std::vector<int8_t> shaped_wi;
    int32_t rounded_num_out;
    std::vector<TFloat> base_scales = scales;
    matrix.Init(w, shaped_wi, rounded_num_out);
    scales.resize(rounded_num_out);
    const int ro = rounded_num_out;
    // The sums are stored with a larger stride than needed and must not
    // write beyond the rounded number of outputs.
    const int out_stride = ro + 3;
    const int32_t kUnused = 0x55aa55aa;
    const int num_blocks = (num_in + inputs_per_block - 1) / inputs_per_block;
    for (int in_blocks = 0; in_blocks <= num_blocks; ++in_blocks) {
      std::vector<int32_t> sums(static_cast<size_t>(out_stride) * num_t,
                                kUnused);
      InputSumsAVX512VNNI(w.dim1(), w.dim2(), &shaped_wi[0], in_blocks,
                          u.data(), stride, num_t, sums.data(), out_stride);
      for (int t = 0; t < num_t; ++t) {
        const int8_t *ut = &u[t * stride];
        IntSimdMatrix::MatrixDotVector(w, base_scales, ut, base_result.data());
        // The generic int32 sums of the first in_blocks blocks.
        for (int o = 0; o < num_out; ++o) {
          int32_t expected_sum = 0;
          for (int i = 0; i < std::min(num_in, in_blocks * inputs_per_block);
               ++i) {
            expected_sum += w(o, i) * ut[i];
          }
          EXPECT_EQ(expected_sum, sums[t * out_stride + o])
              << "num_out=" << num_out << ", num_in=" << num_in << ", t=" << t
              << ", in_blocks=" << in_blocks << ", o=" << o;
        }
        for (int o = ro; o < out_stride; ++o) {
          EXPECT_EQ(kUnused, sums[t * out_stride + o]);
        }
        std::vector<TFloat> test_result(ro);
        MatrixDotVectorWithSumsAVX512VNNI(
            w.dim1(), w.dim2(), &shaped_wi[0], &scales[0], in_blocks,
            &sums[t * out_stride], ut, &test_result[0]);
        for (int o = 0; o < num_out; ++o) {
          EXPECT_EQ(base_result[o], test_result[o])
              << "num_out=" << num_out << ", num_in=" << num_in << ", t=" << t
              << ", in_blocks=" << in_blocks << ", o=" << o;
        }
      }
    }
  }
};

// Tests the int32 sums for many vectors and their completion.
TEST_F(IntSimdMatrixAVX512VNNITest, Split) {
  if (!SIMDDetect::IsAVX512VNNIAvailable() ||
      !SIMDDetect::IsAVX512VLAvailable()) {
    GTEST_LOG_(INFO) << "No AVX512VNNI with AVX512VL found! Not tested!";
    GTEST_SKIP();
  }
  // All sets of output registers of the weight layout (64, 32, 16 and 8
  // outputs) alone and combined, partial registers, inputs around the
  // boundaries of groups and registers, partial and complete passes of 4
  // vectors.
  for (int num_out : {1, 7, 8, 9, 16, 24, 33, 48, 56, 64, 96, 120, 129}) {
    for (int num_in : {1, 3, 4, 5, 31, 32, 33, 100}) {
      for (int num_t : {1, 2, 3, 4, 5, 8, 11}) {
        ExpectEqualSplitResults(num_out, num_in, num_t);
      }
    }
  }
  const int8_t kExtremes[] = {INT8_MIN, INT8_MAX};
  for (int8_t weight : kExtremes) {
    for (int8_t input : kExtremes) {
      for (int num_in : {4, 5, 100}) {
        ExpectEqualSplitResults(41, num_in, 7, &weight, &input);
      }
    }
  }
}
#endif // HAVE_AVX2 && HAVE_AVX512VNNI

} // namespace tesseract
