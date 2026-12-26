///////////////////////////////////////////////////////////////////////
// File:        cblobindex_test.cc
// Description: Tests for the index of the blobs of a list by position.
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

#include "include_gunit.h"

#include "helpers.h" // for TRand
#include "rect.h"    // for TBOX
#include "stepblob.h"
#include "werd.h"

#include <vector>

namespace tesseract {
namespace {

// Appends a blob for each of the given boxes to the list.
void AppendBlobs(const std::vector<TBOX> &boxes, C_BLOB_LIST *blobs) {
  C_BLOB_IT it(blobs);
  for (const TBOX &box : boxes) {
    it.add_to_end(C_BLOB::FakeBlob(box));
  }
}

// Returns the bounding boxes of the blobs of the list in their order.
std::vector<TBOX> BoxesOf(C_BLOB_LIST *blobs) {
  std::vector<TBOX> boxes;
  C_BLOB_IT it(blobs);
  for (it.mark_cycle_pt(); !it.cycled_list(); it.forward()) {
    boxes.push_back(it.data()->bounding_box());
  }
  return boxes;
}

// Returns a box with its bottom left corner in [origin, origin + range) and
// a width and a height in [1, max_size].
TBOX RandomBox(TRand *random, int origin, int range, int max_size) {
  const int left = origin + random->IntRand() % range;
  const int bottom = origin + random->IntRand() % range;
  const int width = 1 + random->IntRand() % max_size;
  const int height = 1 + random->IntRand() % max_size;
  return TBOX(left, bottom, left + width, bottom + height);
}

// The index finds the same blobs for a box as a comparison of the box with
// all blobs, in the order of the list, for small and large blobs.
TEST(CBlobIndexTest, FindsBlobsWhichOverlap) {
  TRand random;
  random.set_seed(1);
  const int kMaxSizes[] = {1, 20, 31, 32, 33, 200, 3000};
  for (int max_size : kMaxSizes) {
    const int kRange = 2000;
    std::vector<TBOX> boxes;
    for (int i = 0; i < 300; ++i) {
      // Every tenth blob is much larger than the others.
      boxes.push_back(RandomBox(&random, 100, kRange, i % 10 == 0 ? 8 * max_size : max_size));
    }
    C_BLOB_LIST blobs;
    AppendBlobs(boxes, &blobs);
    ASSERT_EQ(BoxesOf(&blobs), boxes);
    {
      CBlobIndex index(&blobs);
      EXPECT_TRUE(blobs.empty());
      for (int q = 0; q < 300; ++q) {
        // Some of the boxes are partly or completely outside of all blobs.
        const TBOX query = RandomBox(&random, 0, kRange + 300, q % 7 == 0 ? 2000 : 50);
        std::vector<int> expected;
        for (int i = 0; i < static_cast<int>(boxes.size()); ++i) {
          EXPECT_EQ(index.box(i), boxes[i]);
          if (query.overlap(boxes[i])) {
            expected.push_back(i);
          }
        }
        EXPECT_EQ(index.Overlapping(query), expected);
      }
    }
    // The index puts all blobs back in their order.
    EXPECT_EQ(BoxesOf(&blobs), boxes);
  }
}

// A blob which was taken from the index belongs to the caller, the others
// go back to the list.
TEST(CBlobIndexTest, PutsBackBlobsWhichWereNotTaken) {
  const std::vector<TBOX> boxes = {TBOX(0, 0, 10, 10), TBOX(5, 5, 100, 20), TBOX(50, 0, 60, 300),
                                   TBOX(200, 200, 210, 210), TBOX(0, 0, 10, 10)};
  C_BLOB_LIST blobs;
  AppendBlobs(boxes, &blobs);
  {
    CBlobIndex index(&blobs);
    EXPECT_EQ(index.Overlapping(TBOX(0, 0, 5, 5)), std::vector<int>({0, 1, 4}));
    EXPECT_FALSE(index.taken(1));
    C_BLOB *blob = index.Take(1);
    EXPECT_TRUE(index.taken(1));
    EXPECT_EQ(blob->bounding_box(), boxes[1]);
    delete blob;
    blob = index.Take(4);
    EXPECT_EQ(blob->bounding_box(), boxes[4]);
    delete blob;
    // A blob which was taken is still found.
    EXPECT_EQ(index.Overlapping(TBOX(0, 0, 5, 5)), std::vector<int>({0, 1, 4}));
  }
  EXPECT_EQ(BoxesOf(&blobs), std::vector<TBOX>({boxes[0], boxes[2], boxes[3]}));
}

TEST(CBlobIndexTest, EmptyList) {
  C_BLOB_LIST blobs;
  {
    CBlobIndex index(&blobs);
    EXPECT_TRUE(index.Overlapping(TBOX(0, 0, 100, 100)).empty());
  }
  EXPECT_TRUE(blobs.empty());
}

} // namespace
} // namespace tesseract
