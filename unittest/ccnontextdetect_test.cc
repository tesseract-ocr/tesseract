// (C) Copyright 2026, Stefan Weil
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "ccnontextdetect.h"

#include "blobbox.h"  // for BLOBNBOX, TO_BLOCK
#include "image.h"    // for Image
#include "ocrblock.h" // for BLOCK
#include "stepblob.h" // for C_BLOB

#include "include_gunit.h"

#include <allheaders.h>

namespace tesseract {

// Size of the test page and of a grid cell in pixels.
const int kPageSize = 1200;
const int kGridSize = 24;

class CCNonTextDetectTest : public testing::Test {
protected:
  void SetUp() override {
    std::locale::global(std::locale(""));
    block_ = new BLOCK("", true, 0, 0, 0, 0, kPageSize, kPageSize);
    to_block_ = new TO_BLOCK(block_);
  }

  void TearDown() override {
    mask_.destroy();
    delete to_block_;
    delete block_;
  }

  // Adds rows of small blobs, 4 pixels wide and 8 pixels apart, to the cells
  // from (first_x, first_y) to (last_x, last_y) of the grid. The rows have the
  // given height and the given distance from row to row.
  void AddBlobRows(int first_x, int first_y, int last_x, int last_y, int height,
                   int pitch) {
    BLOBNBOX_IT it(&to_block_->noise_blobs);
    for (int y = first_y * kGridSize; y + height <= (last_y + 1) * kGridSize;
         y += pitch) {
      for (int x = first_x * kGridSize; x + 4 <= (last_x + 1) * kGridSize;
           x += 8) {
        it.add_to_end(
            new BLOBNBOX(C_BLOB::FakeBlob(TBOX(x, y, x + 4, y + height))));
      }
    }
  }

  // Makes the mask of the non-text regions of the page.
  void ComputeMask() {
    Image photo_map = pixCreate(kPageSize, kPageSize, 1);
    CCNonTextDetect detector(kGridSize, ICOORD(0, 0),
                             ICOORD(kPageSize, kPageSize));
    mask_ = detector.ComputeNonTextMask(false, photo_map, to_block_);
    photo_map.destroy();
  }

  // Returns whether the middle of the given grid cell is non-text.
  bool IsNonText(int grid_x, int grid_y) {
    l_uint32 value = 0;
    pixGetPixel(mask_, grid_x * kGridSize + kGridSize / 2,
                kPageSize - 1 - (grid_y * kGridSize + kGridSize / 2), &value);
    return value != 0;
  }

  BLOCK *block_ = nullptr;
  TO_BLOCK *to_block_ = nullptr;
  Image mask_;
};

// Faintly printed text breaks up into small blobs which keep the structure of
// text lines all over the region, so it is not an image.
TEST_F(CCNonTextDetectTest, FaintTextIsText) {
  AddBlobRows(10, 10, 39, 39, 4, 12);
  ComputeMask();
  EXPECT_FALSE(IsNonText(12, 12));
  EXPECT_FALSE(IsNonText(25, 25));
  EXPECT_FALSE(IsNonText(37, 37));
}

// The small blobs of a drawing cover all pixel rows, so it is an image.
TEST_F(CCNonTextDetectTest, DenseBlobsAreNonText) {
  AddBlobRows(10, 10, 39, 39, 8, 8);
  ComputeMask();
  EXPECT_TRUE(IsNonText(12, 12));
  EXPECT_TRUE(IsNonText(25, 25));
  EXPECT_TRUE(IsNonText(37, 37));
}

// A part of a drawing which is hatched with horizontal lines looks like text
// lines, but it is still a part of the image (issue #4825).
TEST_F(CCNonTextDetectTest, HatchedPartOfDrawingIsNonText) {
  // The drawing with a hole for the hatched part.
  AddBlobRows(10, 10, 39, 21, 8, 8);
  AddBlobRows(10, 22, 19, 27, 8, 8);
  AddBlobRows(30, 22, 39, 27, 8, 8);
  AddBlobRows(10, 28, 39, 39, 8, 8);
  // The hatched part.
  AddBlobRows(20, 22, 29, 27, 4, 12);
  ComputeMask();
  EXPECT_TRUE(IsNonText(12, 12));
  EXPECT_TRUE(IsNonText(24, 24));
  EXPECT_TRUE(IsNonText(25, 25));
  EXPECT_TRUE(IsNonText(37, 37));
}

} // namespace tesseract
