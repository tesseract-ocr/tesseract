///////////////////////////////////////////////////////////////////////
// File:        functions_test.cc
// Description: Tests that the table based Tanh() and Logistic() saturate
//              for huge arguments without an undefined conversion to an
//              integer, and that they still interpolate in range.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
//
///////////////////////////////////////////////////////////////////////

#include "include_gunit.h"

#include "functions.h"

#include "helpers.h" // for TRand

#include <algorithm> // for std::max_element
#include <cfenv>
#include <cmath>
#include <limits>
#include <vector>

namespace tesseract {

// Regression test for the table based Tanh() and Logistic().
//
// Their argument is the output of WeightMatrix::MatrixDotVector() and is only
// bounded by the weights and scales of the model, which are loaded without a
// range check. The functions used to scale the argument by kScaleFactor and
// convert it to unsigned *before* comparing the index with the table size;
// converting a value which does not fit is undefined, raises FE_INVALID
// (which the tesseract CLI traps when built with g++) and, below 2^63, yields
// a truncated index that can pass the check so that the result was far
// outside the range of the function.

// Arguments that saturate, including ones for which 256 * x does not fit
// into a 32 bit or 64 bit integer.
static const TFloat kLargeArgs[] = {16.0f, 1e3f, 1e6f, 1e10f, 1e16f, 1e20f, 3e38f};

TEST(FunctionsTest, TanhSaturates) {
  std::feclearexcept(FE_ALL_EXCEPT);
  for (TFloat x : kLargeArgs) {
    EXPECT_FLOAT_EQ(1, Tanh(x)) << "x=" << x;
    EXPECT_FLOAT_EQ(-1, Tanh(-x)) << "x=" << -x;
  }
  EXPECT_EQ(0, std::fetestexcept(FE_INVALID));
}

TEST(FunctionsTest, LogisticSaturates) {
  std::feclearexcept(FE_ALL_EXCEPT);
  for (TFloat x : kLargeArgs) {
    EXPECT_FLOAT_EQ(1, Logistic(x)) << "x=" << x;
    EXPECT_FLOAT_EQ(0, Logistic(-x)) << "x=" << -x;
  }
  EXPECT_EQ(0, std::fetestexcept(FE_INVALID));
}

// Arguments inside the table still interpolate.
TEST(FunctionsTest, InterpolatesInRange) {
  for (TFloat x = -15.0f; x <= 15.0f; x += 0.37f) {
    EXPECT_NEAR(std::tanh(x), Tanh(x), 1e-3) << "x=" << x;
    EXPECT_NEAR(1 / (1 + std::exp(-x)), Logistic(x), 1e-3) << "x=" << x;
  }
}

// AdamUpdate, which uses SIMD code if the CPU supports it, must give exactly
// the same results as the expression which it replaces for all lengths.
TEST(FunctionsTest, AdamUpdateMatchesScalar) {
  TRand random;
  random.set_seed(1);
  std::vector<TFloat> sum, sqsum, weights;
  // Special values: no gradients at all, tiny and huge values.
  const TFloat kSpecial[] = {0.0f, 1e-38f, 1e-30f, 1e-16f, 1e-8f, 1.0f, 1e30f};
  for (TFloat sq : kSpecial) {
    for (TFloat s : {0.0f, -0.0f, 1e-30f, -1e-10f, 1e-3f, -2.5f}) {
      sum.push_back(s);
      sqsum.push_back(sq);
      weights.push_back(static_cast<TFloat>(random.SignedRand(1.0)));
    }
  }
  for (int i = 0; i < 4000; ++i) {
    TFloat gradient = static_cast<TFloat>(
        random.SignedRand(1.0) * std::pow(10.0, random.SignedRand(6.0)));
    sum.push_back(static_cast<TFloat>(gradient * random.SignedRand(1e-3)));
    sqsum.push_back(gradient * gradient);
    weights.push_back(static_cast<TFloat>(random.SignedRand(2.0)));
  }
  const size_t kLengths[] = {sum.size(), 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31};
  for (TFloat epsilon : {1e-11f, 1e-8f, 0.0f}) {
    for (size_t n : kLengths) {
      // The weights are in the middle of a larger vector to detect writes
      // outside of the n values.
      const TFloat kGuard = 12345;
      std::vector<TFloat> result(n + 2, kGuard);
      std::copy(weights.begin(), weights.begin() + n, result.begin() + 1);
      AdamUpdate(n, sum.data(), sqsum.data(), epsilon, result.data() + 1);
      for (size_t i = 0; i < n; ++i) {
        TFloat expected = weights[i];
        // The same expression as in the generic function, also with sqrt
        // instead of std::sqrt.
        expected += sum[i] / (sqrt(sqsum[i]) + epsilon);
        if (std::isnan(expected)) {
          // 0 / 0 (only without epsilon).
          EXPECT_TRUE(std::isnan(result[i + 1])) << "i=" << i << ", n=" << n;
        } else {
          EXPECT_EQ(expected, result[i + 1])
              << "i=" << i << ", n=" << n << ", sum=" << sum[i]
              << ", sqsum=" << sqsum[i] << ", epsilon=" << epsilon;
        }
      }
      EXPECT_EQ(kGuard, result[0]);
      EXPECT_EQ(kGuard, result[n + 1]);
    }
  }
}

// The functions for whole vectors (TanhVector, LogisticVector and
// FloatToInt8Vector, which use SIMD code if the CPU supports it) must give
// exactly the same results as the scalar functions for all lengths, also for
// huge values and at the limits of the table.
TEST(FunctionsTest, VectorFunctionsMatchScalar) {
  std::vector<TFloat> values = {0.0f,   -0.0f,  1e-30f, -1e-30f, 0.5f / 256,
                                1.0f,   -1.0f,  15.99f, -15.99f, 4095.0f / 256,
                                -4095.0f / 256, 16.0f,  -16.0f,  1e30f,
                                -1e30f, 3e38f,  -3e38f};
  // Values around the entries of the table and the limits of int8_t.
  for (int i = -4100; i <= 4100; i += 7) {
    values.push_back(i / 256.0f);
    values.push_back(std::nextafter(i / 256.0f, 100.0f));
    values.push_back(std::nextafter(i / 256.0f, -100.0f));
  }
  for (int i = -260; i <= 260; ++i) {
    values.push_back(i / 254.0f);
    values.push_back(std::nextafter(i / 254.0f, 100.0f));
    values.push_back(std::nextafter(i / 254.0f, -100.0f));
  }
  TRand random;
  random.set_seed(1);
  for (int i = 0; i < 4000; ++i) {
    values.push_back(static_cast<TFloat>(random.SignedRand(20.0)));
  }
  std::feclearexcept(FE_ALL_EXCEPT);
  const size_t kLengths[] = {values.size(), 1, 2, 7, 8, 9, 15, 16, 17, 31, 48};
  for (size_t n : kLengths) {
    // The results are written to the middle of a larger vector to detect
    // writes outside of the n values.
    const TFloat kGuard = 12345;
    std::vector<TFloat> tanh_result(n + 2, kGuard);
    std::vector<TFloat> logistic_result(n + 2, kGuard);
    std::vector<int8_t> int_result(n + 2, 99);
    TanhVector(n, values.data(), tanh_result.data() + 1);
    LogisticVector(n, values.data(), logistic_result.data() + 1);
    FloatToInt8Vector(n, values.data(), int_result.data() + 1);
    for (size_t i = 0; i < n; ++i) {
      TFloat x = values[i];
      EXPECT_EQ(Tanh(x), tanh_result[i + 1]) << "x=" << x << ", n=" << n;
      EXPECT_EQ(Logistic(x), logistic_result[i + 1]) << "x=" << x << ", n=" << n;
      int expected =
          IntCastRounded(ClipToRange<TFloat>(x * INT8_MAX, -INT8_MAX, INT8_MAX));
      EXPECT_EQ(expected, int_result[i + 1]) << "x=" << x << ", n=" << n;
    }
    EXPECT_EQ(kGuard, tanh_result[0]);
    EXPECT_EQ(kGuard, tanh_result[n + 1]);
    EXPECT_EQ(kGuard, logistic_result[0]);
    EXPECT_EQ(kGuard, logistic_result[n + 1]);
    EXPECT_EQ(99, int_result[0]);
    EXPECT_EQ(99, int_result[n + 1]);
    // The functions can also be used in place.
    std::vector<TFloat> inout(values.begin(), values.begin() + n);
    TanhVector(n, inout.data(), inout.data());
    for (size_t i = 0; i < n; ++i) {
      EXPECT_EQ(tanh_result[i + 1], inout[i]) << "in place, i=" << i;
    }
  }
  EXPECT_EQ(0, std::fetestexcept(FE_INVALID));
}

// SoftmaxInPlace() must clip before it subtracts the maximum: the activations
// are only bounded by the model, and the difference of two finite values can
// overflow (FE_OVERFLOW, which the tesseract CLI traps when built with g++).
TEST(FunctionsTest, SoftmaxDoesNotOverflow) {
  const TFloat kHuge = std::numeric_limits<TFloat>::max() * 0.75f;
  const TFloat kHugeInputs[][3] = {{kHuge, -kHuge, kHuge},
                                   {-kHuge, kHuge, 0},
                                   {std::numeric_limits<TFloat>::max(),
                                    std::numeric_limits<TFloat>::lowest(), 0}};
  for (const auto &input : kHugeInputs) {
    TFloat max_input = *std::max_element(input, input + 3);
    TFloat inout[3] = {input[0], input[1], input[2]};
    std::feclearexcept(FE_ALL_EXCEPT);
    SoftmaxInPlace(3, inout);
#if !defined(__clang__)
    // clang creates code which causes some FP exceptions (see tesseract.cpp).
    EXPECT_EQ(0, std::fetestexcept(FE_OVERFLOW | FE_INVALID));
#endif
    TFloat total = 0;
    for (int i = 0; i < 3; ++i) {
      // Only the maxima get a probability which is not tiny.
      if (input[i] == max_input) {
        EXPECT_GT(inout[i], 0.3f) << "i=" << i;
      } else {
        EXPECT_GT(inout[i], 0) << "i=" << i;
        EXPECT_LT(inout[i], 1e-30f) << "i=" << i;
      }
      total += inout[i];
    }
    EXPECT_FLOAT_EQ(1, total);
  }
  // Ordinary activations still give the softmax function.
  TFloat inout[] = {1.0f, -2.0f, 0.5f, 3.0f, -100.0f};
  const int n = sizeof(inout) / sizeof(inout[0]);
  std::vector<double> expected(inout, inout + n);
  double expected_total = 0;
  for (auto &e : expected) {
    e = std::exp(std::max(e - 3.0, -86.0));
    expected_total += e;
  }
  SoftmaxInPlace(n, inout);
  for (int i = 0; i < n; ++i) {
    EXPECT_NEAR(expected[i] / expected_total, inout[i], 1e-6) << "i=" << i;
  }
}

} // namespace tesseract
