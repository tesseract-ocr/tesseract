///////////////////////////////////////////////////////////////////////
// File:        convolve_test.cc
// Description: Tests the 3x3 Convolve layer for one image (with a special
//              code path for aarch64, Convolve::ForwardPatches3x3) against
//              the generic code, which is used for a batch of 2 images.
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

#include "convolve.h"
#include "helpers.h" // for TRand
#include "include_gunit.h"
#include "networkio.h"
#include "networkscratch.h"
#include "stridemap.h"

#include <cstdint>

namespace tesseract {
namespace {

// Runs a 3x3 Convolve on an image of height x width (one input feature) as a
// batch of 1, and on the same image followed by a second one as a batch of 2.
// The generic code visits the timesteps of the first image in the same order,
// so it also takes the same random values for the parts outside of the image.
// The outputs for the first image must be identical.
void ExpectSameAsGeneric(bool int_mode, int height, int width) {
  TRand random;
  StrideMap one_image;
  one_image.SetStride({{height, width}});
  StrideMap two_images;
  two_images.SetStride({{height, width}, {height, width}});
  NetworkIO single;
  single.ResizeToMap(int_mode, one_image, 1);
  NetworkIO batch;
  batch.ResizeToMap(int_mode, two_images, 1);
  const int size = height * width;
  for (int t = 0; t < 2 * size; ++t) {
    const int r = random.IntRand();
    if (int_mode) {
      const int8_t value = static_cast<int8_t>(r % 255 - 127);
      batch.mutable_i(t)[0] = value;
      if (t < size) {
        single.mutable_i(t)[0] = value;
      }
    } else {
      const float value = static_cast<float>(r % 2001 - 1000) / 1000.0f;
      batch.f(t)[0] = value;
      if (t < size) {
        single.f(t)[0] = value;
      }
    }
  }
  Convolve convolve("Convolve", 1, 1, 1);
  TRand randomizer;
  convolve.SetRandomizer(&randomizer);
  NetworkScratch scratch;
  NetworkIO single_output;
  randomizer.set_seed(42);
  convolve.Forward(false, single, nullptr, &scratch, &single_output);
  NetworkIO batch_output;
  randomizer.set_seed(42);
  convolve.Forward(false, batch, nullptr, &scratch, &batch_output);
  ASSERT_EQ(9, single_output.NumFeatures());
  ASSERT_EQ(9, batch_output.NumFeatures());
  ASSERT_EQ(size, single_output.Width());
  for (int t = 0; t < size; ++t) {
    for (int f = 0; f < 9; ++f) {
      if (int_mode) {
        ASSERT_EQ(batch_output.i(t)[f], single_output.i(t)[f])
            << "height=" << height << " width=" << width << " t=" << t
            << " f=" << f;
      } else {
        ASSERT_EQ(batch_output.f(t)[f], single_output.f(t)[f])
            << "height=" << height << " width=" << width << " t=" << t
            << " f=" << f;
      }
    }
  }
}

TEST(ConvolveTest, Float3x3) {
  for (int height : {1, 2, 3, 4, 17}) {
    for (int width : {1, 2, 3, 4, 5, 16, 17, 33}) {
      ExpectSameAsGeneric(false, height, width);
    }
  }
}

TEST(ConvolveTest, Int3x3) {
  for (int height : {1, 2, 3, 4, 17}) {
    for (int width : {1, 2, 3, 4, 5, 16, 17, 33}) {
      ExpectSameAsGeneric(true, height, width);
    }
  }
}

} // namespace
} // namespace tesseract
