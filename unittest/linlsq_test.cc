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

#include "linlsq.h"

#include "include_gunit.h"

#include <algorithm> // for std::sort
#include <vector>

namespace tesseract {

class LLSQTest : public testing::Test {
protected:
  void SetUp() override {
    std::locale::global(std::locale(""));
  }

public:
  void TearDown() override {}

  void ExpectCorrectLine(const LLSQ &llsq, double m, double c, double rms, double pearson,
                         double tolerance) {
    EXPECT_NEAR(m, llsq.m(), tolerance);
    EXPECT_NEAR(c, llsq.c(llsq.m()), tolerance);
    EXPECT_NEAR(rms, llsq.rms(llsq.m(), llsq.c(llsq.m())), tolerance);
    EXPECT_NEAR(pearson, llsq.pearson(), tolerance);
  }
  FCOORD PtsMean(const std::vector<FCOORD> &pts) {
    FCOORD total(0, 0);
    for (const auto &p : pts) {
      total += p;
    }
    return (pts.size() > 0) ? total / pts.size() : total;
  }
  void VerifyRmsOrth(const std::vector<FCOORD> &pts, const FCOORD &orth) {
    LLSQ llsq;
    FCOORD xavg = PtsMean(pts);
    FCOORD nvec = !orth;
    nvec.normalise();
    double expected_answer = 0;
    for (const auto &p : pts) {
      llsq.add(p.x(), p.y());
      double dot = nvec % (p - xavg);
      expected_answer += dot * dot;
    }
    expected_answer /= pts.size();
    expected_answer = sqrt(expected_answer);
    EXPECT_NEAR(expected_answer, llsq.rms_orth(orth), 0.0001);
  }
  void ExpectCorrectVector(const LLSQ &llsq, FCOORD correct_mean_pt, FCOORD correct_vector,
                           float tolerance) {
    FCOORD mean_pt = llsq.mean_point();
    FCOORD vector = llsq.vector_fit();
    EXPECT_NEAR(correct_mean_pt.x(), mean_pt.x(), tolerance);
    EXPECT_NEAR(correct_mean_pt.y(), mean_pt.y(), tolerance);
    EXPECT_NEAR(correct_vector.x(), vector.x(), tolerance);
    EXPECT_NEAR(correct_vector.y(), vector.y(), tolerance);
  }
};

// Tests a simple baseline-style normalization.
TEST_F(LLSQTest, BasicLines) {
  LLSQ llsq;
  llsq.add(1.0, 1.0);
  llsq.add(2.0, 2.0);
  ExpectCorrectLine(llsq, 1.0, 0.0, 0.0, 1.0, 1e-6);
  float half_root_2 = sqrt(2.0) / 2.0f;
  ExpectCorrectVector(llsq, FCOORD(1.5f, 1.5f), FCOORD(half_root_2, half_root_2), 1e-6);
  llsq.remove(2.0, 2.0);
  llsq.add(1.0, 2.0);
  llsq.add(10.0, 1.0);
  llsq.add(-8.0, 1.0);
  // The point at 1,2 pulls the result away from what would otherwise be a
  // perfect fit to a horizontal line by 0.25 unit, with rms error of 0.433.
  ExpectCorrectLine(llsq, 0.0, 1.25, 0.433, 0.0, 1e-2);
  ExpectCorrectVector(llsq, FCOORD(1.0f, 1.25f), FCOORD(1.0f, 0.0f), 1e-3);
  llsq.add(1.0, 2.0, 10.0);
  // With a heavy weight, the point at 1,2 pulls the line nearer.
  ExpectCorrectLine(llsq, 0.0, 1.786, 0.41, 0.0, 1e-2);
  ExpectCorrectVector(llsq, FCOORD(1.0f, 1.786f), FCOORD(1.0f, 0.0f), 1e-3);
}

// Tests a simple baseline-style normalization with a rotation.
TEST_F(LLSQTest, Vectors) {
  LLSQ llsq;
  llsq.add(1.0, 1.0);
  llsq.add(1.0, -1.0);
  ExpectCorrectVector(llsq, FCOORD(1.0f, 0.0f), FCOORD(0.0f, 1.0f), 1e-6);
  llsq.add(0.9, -2.0);
  llsq.add(1.1, -3.0);
  llsq.add(0.9, 2.0);
  llsq.add(1.10001, 3.0);
  ExpectCorrectVector(llsq, FCOORD(1.0f, 0.0f), FCOORD(0.0f, 1.0f), 1e-3);
}

// Verify that rms_orth() actually calculates:
//   sqrt( sum (!nvec * (x_i - x_avg))^2 / n)
TEST_F(LLSQTest, RmsOrthWorksAsIntended) {
  std::vector<FCOORD> pts;
  pts.emplace_back(0.56f, 0.95f);
  pts.emplace_back(0.09f, 0.09f);
  pts.emplace_back(0.13f, 0.77f);
  pts.emplace_back(0.16f, 0.83f);
  pts.emplace_back(0.45f, 0.79f);
  VerifyRmsOrth(pts, FCOORD(1.f, 0.f));
  VerifyRmsOrth(pts, FCOORD(1.f, 1.f));
  VerifyRmsOrth(pts, FCOORD(1.f, 2.f));
  VerifyRmsOrth(pts, FCOORD(2.f, 1.f));
}

static const double kPi = 3.14159265358979323846;

// Returns the median of the given circular values, and checks that the
// function only reorders the values.
template <typename T>
static T CircularMedian(T modulus, std::vector<T> v) {
  std::vector<T> sorted_input(v);
  std::sort(sorted_input.begin(), sorted_input.end());
  T median = MedianOfCircularValues(modulus, v);
  std::sort(v.begin(), v.end());
  EXPECT_EQ(sorted_input, v);
  return median;
}

// Values which are far from both ends of their range give the plain median.
TEST_F(LLSQTest, CircularMedianWithoutWrapAround) {
  // Angles of nearly horizontal baselines in the range [-pi/2, pi/2].
  EXPECT_EQ(0.0, CircularMedian<double>(kPi, {-0.02, 0.01, 0.03, -0.01, 0.0}));
  // Line offsets in the range [0, line spacing).
  EXPECT_EQ(11.0, CircularMedian<double>(40.0, {10.0, 12.0, 11.0, 13.0, 9.0}));
  EXPECT_EQ(11.0f,
            CircularMedian<float>(40.0f, {10.0f, 12.0f, 11.0f, 13.0f, 9.0f}));
  EXPECT_EQ(180, CircularMedian<int>(360, {170, 190, 180, 200, 160}));
  // Outliers on both sides.
  EXPECT_EQ(0.01, CircularMedian<double>(
                      kPi, {-0.02, 0.01, 0.03, 1.5, -1.5, 0.02, 0.0}));
}

// Values on both sides of the wrap-around point of a signed range.
TEST_F(LLSQTest, CircularMedianOfSignedValues) {
  // Angles of nearly vertical baselines in the range [-pi/2, pi/2].
  // In circular order: 1.55, 1.56, 1.57, -1.56, -1.55.
  EXPECT_EQ(1.57,
            CircularMedian<double>(kPi, {1.55, -1.56, 1.56, -1.55, 1.57}));
  EXPECT_EQ(1.57f,
            CircularMedian<float>(kPi, {1.55f, -1.56f, 1.56f, -1.55f, 1.57f}));
  // In circular order: 177, 178, 179, -180, -179, -178, -177.
  EXPECT_EQ(-180,
            CircularMedian<int>(360, {-179, 178, -177, 179, -180, 177, -178}));
}

// Values on both sides of the wrap-around point of an unsigned range.
TEST_F(LLSQTest, CircularMedianOfUnsignedValues) {
  // Line offsets in the range [0, line spacing).
  // In circular order: 38.5, 39.0, 39.5, 0.1, 0.2, 0.5, 1.0.
  EXPECT_EQ(0.1, CircularMedian<double>(
                     40.0, {0.5, 39.0, 1.0, 39.5, 0.2, 38.5, 0.1}));
  EXPECT_EQ(0.1f, CircularMedian<float>(
                      40.0f, {0.5f, 39.0f, 1.0f, 39.5f, 0.2f, 38.5f, 0.1f}));
  EXPECT_EQ(0, CircularMedian<int>(360, {358, 2, 359, 1, 0, 3, 357}));
  // An odd modulus.
  EXPECT_EQ(0, CircularMedian<int>(7, {6, 0, 1}));
  // Outliers at 12 and 20.
  EXPECT_EQ(0.1, CircularMedian<double>(
                     40.0, {0.2, 39.7, 0.1, 39.9, 20.0, 0.3, 12.0}));
}

// Values which are not in a single range, like the results of fmod for
// positive and negative numbers. The value returned is one of them, unchanged.
TEST_F(LLSQTest, CircularMedianOfMixedValues) {
  // Modulo 40: 1.0, 39.5, 39.8, 0.2, 0.1, so in circular order:
  // -0.5, 39.8, -39.9, 0.2, -39.0.
  EXPECT_EQ(-39.9,
            CircularMedian<double>(40.0, {-39.0, -0.5, 39.8, 0.2, -39.9}));
  // Modulo 360: 359, 1, 0, so in circular order: -1, 720, 361.
  EXPECT_EQ(720, CircularMedian<int>(360, {-1, 361, 720}));
}

// A single value, and even numbers of values, where the upper one of the two
// values in the middle is returned.
TEST_F(LLSQTest, CircularMedianOfFewValues) {
  EXPECT_EQ(5.0, CircularMedian<double>(40.0, {5.0}));
  EXPECT_EQ(-1.0, CircularMedian<double>(kPi, {-1.0}));
  EXPECT_EQ(45, CircularMedian<int>(40, {45}));
  EXPECT_EQ(12.0, CircularMedian<double>(40.0, {12.0, 10.0}));
  // In circular order: 39.0, 1.0.
  EXPECT_EQ(1.0, CircularMedian<double>(40.0, {1.0, 39.0}));
  // In circular order: 39.0, 39.5, 0.5, 1.0.
  EXPECT_EQ(0.5, CircularMedian<double>(40.0, {0.5, 39.0, 1.0, 39.5}));
}

// The sign of the modulus does not matter, and without a modulus the plain
// median is returned.
TEST_F(LLSQTest, CircularMedianWithUnusualModulus) {
  EXPECT_EQ(0.1, CircularMedian<double>(
                     -40.0, {0.5, 39.0, 1.0, 39.5, 0.2, 38.5, 0.1}));
  EXPECT_EQ(
      1.0, CircularMedian<double>(0.0, {0.5, 39.0, 1.0, 39.5, 0.2, 38.5, 0.1}));
  EXPECT_EQ(3, CircularMedian<int>(0, {358, 2, 359, 1, 0, 3, 357}));
}

} // namespace tesseract
