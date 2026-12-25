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

#include "strokewidth.h"

#include "blobbox.h"          // for BLOBNBOX, TO_BLOCK
#include "colpartition.h"     // for ColPartition
#include "colpartitiongrid.h" // for ColPartitionGrid
#include "ocrblock.h"         // for BLOCK
#include "stepblob.h"         // for C_BLOB

#include "include_gunit.h"

#include <vector> // for std::vector

namespace tesseract {

// Size of the square test page in pixels.
const int kPageSize = 1200;
// Size of a grid cell in pixels.
const int kGridSize = 24;
// Gaps between the blobs of a row in pixels.
const int kGaps[] = {3, 9, 4, 12};

class StrokeWidthTest : public testing::Test {
protected:
  void SetUp() override {
    std::locale::global(std::locale(""));
    block_ = new BLOCK("", true, 0, 0, 0, 0, kPageSize, kPageSize);
    to_block_ = new TO_BLOCK(block_);
  }

  void TearDown() override {
    delete to_block_;
    delete block_;
  }

  // Adds a row of noise blobs with the given widths and the given height to
  // the block. The gaps between the blobs differ, so the row is no leader.
  void AddNoiseRow(const std::vector<int> &widths, int height) {
    BLOBNBOX_IT it(&to_block_->noise_blobs);
    int left = 100;
    for (int width : widths) {
      auto *blob = new BLOBNBOX(
          C_BLOB::FakeBlob(TBOX(left, 600, left + width, 600 + height)));
      // No rule lines on the page.
      blob->set_left_rule(0);
      blob->set_right_rule(kPageSize);
      it.add_to_end(blob);
      left += width + kGaps[it.length() % 4];
    }
  }

  // Runs the search for leaders, which also decides which noise blobs are
  // kept as text, and returns the number of blobs which are text afterwards.
  int NumTextBlobs() {
    StrokeWidth stroke_width(kGridSize, ICOORD(0, 0),
                             ICOORD(kPageSize, kPageSize));
    ColPartitionGrid part_grid(kGridSize, ICOORD(0, 0),
                               ICOORD(kPageSize, kPageSize));
    stroke_width.FindLeaderPartitions(to_block_, &part_grid);
    // Leaders are partitions in the grid. Their blobs stay in the block.
    part_grid.DeleteParts();
    return to_block_->blobs.length();
  }

  BLOCK *block_ = nullptr;
  TO_BLOCK *to_block_ = nullptr;
};

// Widths of blobs like the characters of a line of text.
static const std::vector<int> kTextWidths = {22, 14, 18, 9,  20, 16, 12,
                                             24, 15, 19, 11, 17, 21, 13};

// On a page where most of the text is large, for example a title page, the
// characters of a line of normal text are noise blobs because of their size.
// They must be kept as text (issue #4827).
TEST_F(StrokeWidthTest, RowOfTextSizedNoiseBlobsIsText) {
  AddNoiseRow(kTextWidths, 28);
  EXPECT_EQ(NumTextBlobs(), static_cast<int>(kTextWidths.size()));
  EXPECT_TRUE(to_block_->noise_blobs.empty());
}

// A row of blobs which are too small for text is no text line.
TEST_F(StrokeWidthTest, RowOfTinyNoiseBlobsIsNoText) {
  AddNoiseRow({9, 2, 5, 3, 8, 2, 6, 4, 9, 3, 7, 2, 8, 4}, 5);
  EXPECT_EQ(NumTextBlobs(), 0);
  EXPECT_EQ(to_block_->noise_blobs.length(), 14);
}

// A few blobs with the height of text are no text line.
TEST_F(StrokeWidthTest, ShortRowOfNoiseBlobsIsNoise) {
  AddNoiseRow({22, 14, 18, 9}, 28);
  EXPECT_EQ(NumTextBlobs(), 0);
  EXPECT_EQ(to_block_->noise_blobs.length(), 4);
}

// Box of a digit like the page number of a contents page.
const TBOX kDigitBox(600, 100, 618, 130);

class StrokeWidthSearchBoxTest : public testing::Test {
protected:
  void SetUp() override {
    std::locale::global(std::locale(""));
  }

  // Returns the box in which a partition of one digit searches for
  // partitions to merge with.
  static TBOX SearchBox(bool leader_on_left, bool leader_on_right) {
    StrokeWidth stroke_width(kGridSize, ICOORD(0, 0),
                             ICOORD(kPageSize, kPageSize));
    auto *blob = new BLOBNBOX(C_BLOB::FakeBlob(kDigitBox));
    blob->set_leader_on_left(leader_on_left);
    blob->set_leader_on_right(leader_on_right);
    ColPartition part(BRT_UNKNOWN, ICOORD(0, 1));
    part.AddBox(blob);
    TBOX box = part.bounding_box();
    EXPECT_TRUE(stroke_width.OrientationSearchBox(&part, &box));
    part.DeleteBoxes();
    return box;
  }
};

// Without a leader the search reaches as far as the height of the partition.
TEST_F(StrokeWidthSearchBoxTest, ReachIsHeightWithoutLeader) {
  const TBOX box = SearchBox(false, false);
  EXPECT_EQ(box.left(), kDigitBox.left() - kDigitBox.height());
  EXPECT_EQ(box.right(), kDigitBox.right() + kDigitBox.height());
  EXPECT_EQ(box.bottom(), kDigitBox.bottom());
  EXPECT_EQ(box.top(), kDigitBox.top());
}

// The page number of a contents page can be further from the last dot of
// its leader than its own height. It was marked as the neighbour of the
// leader, so its search must reach as far as that mark does, which is two
// grid cells, or leader and number are lost (third entry of issue #4826).
TEST_F(StrokeWidthSearchBoxTest, ReachesLeaderBesideTheBlob) {
  ASSERT_GT(2 * kGridSize, kDigitBox.height());
  TBOX box = SearchBox(true, false);
  EXPECT_EQ(box.left(), kDigitBox.left() - 2 * kGridSize);
  EXPECT_EQ(box.right(), kDigitBox.right() + kDigitBox.height());
  box = SearchBox(false, true);
  EXPECT_EQ(box.left(), kDigitBox.left() - kDigitBox.height());
  EXPECT_EQ(box.right(), kDigitBox.right() + 2 * kGridSize);
}

} // namespace tesseract
