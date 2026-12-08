///////////////////////////////////////////////////////////////////////
// File:        thresholder_test.cc
// Description: Tests ImageThresholder::ThresholdRectToPix against a plain
//              implementation of its rule, for 8 bit gray and 32 bit RGBA
//              images. This covers the NEON code for aarch64, with widths
//              which are not a multiple of 16 or 32 and rectangles with an
//              offset.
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

#include <allheaders.h>

#include "helpers.h" // for TRand
#include "image.h"
#include "include_gunit.h"
#include "thresholder.h"

#include <vector>

namespace tesseract {
namespace {

// Gives the tests access to ThresholdRectToPix.
class TestThresholder : public ImageThresholder {
public:
  using ImageThresholder::ThresholdRectToPix;
};

class ThresholderTest : public testing::Test {
protected:
  // Returns an image with random bytes. Small values are frequent, so many
  // pixels are equal to a threshold.
  Image RandomImage(int width, int height, int depth) {
    Image pix = pixCreate(width, height, depth);
    uint32_t *data = pixGetData(pix);
    const int wpl = pixGetWpl(pix);
    for (int i = 0; i < wpl * height; ++i) {
      uint32_t word = 0;
      for (int b = 0; b < 4; ++b) {
        const int r = random_.IntRand();
        const uint32_t byte = (r & 1) ? (r >> 1) & 0xff : (r >> 1) % 4 + 99;
        word = (word << 8) | byte;
      }
      data[i] = word;
    }
    return pix;
  }

  // Thresholds the rectangle (left, top, width, height) of pix and compares
  // the result with the rule of ThresholdRectToPix: a pixel is black if any
  // channel c with hi_values[c] >= 0 has
  // (pixel > thresholds[c]) == (hi_values[c] == 0).
  void ExpectCorrectResult(Image pix, int num_channels, int left, int top,
                           int width, int height,
                           const std::vector<int> &thresholds,
                           const std::vector<int> &hi_values) {
    TestThresholder thresholder;
    thresholder.SetImage(pix);
    thresholder.SetRectangle(left, top, width, height);
    Image result = nullptr;
    thresholder.ThresholdRectToPix(pix, num_channels, thresholds, hi_values,
                                   &result);
    ASSERT_EQ(width, pixGetWidth(result));
    ASSERT_EQ(height, pixGetHeight(result));
    const uint32_t *src = pixGetData(pix);
    const int src_wpl = pixGetWpl(pix);
    const uint32_t *dst = pixGetData(result);
    const int wpl = pixGetWpl(result);
    int errors = 0;
    for (int y = 0; y < height; ++y) {
      const uint32_t *line = src + (y + top) * src_wpl;
      for (int x = 0; x < width; ++x) {
        bool black = false;
        for (int c = 0; c < num_channels; ++c) {
          const int pixel =
              Image::getDataByte(line, (x + left) * num_channels + c);
          if (hi_values[c] >= 0 &&
              (pixel > thresholds[c]) == (hi_values[c] == 0)) {
            black = true;
          }
        }
        if (Image::getDataBit(dst + y * wpl, x) != (black ? 1 : 0) &&
            errors++ < 10) {
          ADD_FAILURE() << "channels=" << num_channels << " left=" << left
                        << " top=" << top << " width=" << width << " x=" << x
                        << " y=" << y;
        }
      }
    }
    EXPECT_EQ(0, errors);
    result.destroy();
  }

  TRand random_;
};

// Widths around the 32 pixels of a NEON step and odd offsets.
const int kWidths[] = {1, 3, 15, 16, 17, 31, 32, 33, 63, 64, 65, 100};
const int kLefts[] = {0, 1, 2, 3, 5, 17};

TEST_F(ThresholderTest, Gray8) {
  const int kImageWidth = 130;
  const int kImageHeight = 4;
  Image pix = RandomImage(kImageWidth, kImageHeight, 8);
  // Thresholds outside of 0..255 make all pixels white or black.
  for (int threshold : {-1, 0, 99, 100, 101, 254, 255, 256}) {
    for (int hi_value : {-1, 0, 1}) {
      for (int width : kWidths) {
        for (int left : kLefts) {
          ExpectCorrectResult(pix, 1, left, 1, width, 3, {threshold},
                              {hi_value});
        }
      }
    }
  }
  pix.destroy();
}

TEST_F(ThresholderTest, RGBA32) {
  const int kImageWidth = 130;
  const int kImageHeight = 4;
  Image pix = RandomImage(kImageWidth, kImageHeight, 32);
  for (int i = 0; i < 50; ++i) {
    std::vector<int> thresholds(4);
    std::vector<int> hi_values(4);
    for (int c = 0; c < 4; ++c) {
      // Mostly thresholds near the frequent pixel values, sometimes values
      // outside of 0..255, which the generic code handles.
      const int r = random_.IntRand();
      thresholds[c] = r % 10 == 0 ? (r % 20 == 0 ? -1 : 256) : 98 + r % 5;
      hi_values[c] = random_.IntRand() % 3 - 1;
    }
    for (int width : kWidths) {
      for (int left : kLefts) {
        ExpectCorrectResult(pix, 4, left, 1, width, 3, thresholds, hi_values);
      }
    }
  }
  pix.destroy();
}

} // namespace
} // namespace tesseract
