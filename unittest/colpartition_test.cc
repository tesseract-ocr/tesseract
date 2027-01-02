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

#include "colpartition.h"

#include "blobbox.h"  // for BLOBNBOX
#include "stepblob.h" // for C_BLOB

#include "include_gunit.h"

#include <vector> // for std::vector

namespace tesseract {

class TestableColPartition : public ColPartition {
public:
  void SetColumnRange(int first, int last) {
    set_first_column(first);
    set_last_column(last);
  }
};

class ColPartitionTest : public testing::Test {
protected:
  void SetUp() override {
    std::locale::global(std::locale(""));
  }

  void TearDown() override {}
};

// Makes a partition from a row of blobs with the given widths, which are 20
// pixels high and 3 pixels apart, and returns whether it is a leader.
static bool IsLeader(const std::vector<int> &widths) {
  ColPartition part(BRT_UNKNOWN, ICOORD(0, 1));
  int left = 100;
  for (int width : widths) {
    part.AddBox(
        new BLOBNBOX(C_BLOB::FakeBlob(TBOX(left, 50, left + width, 70))));
    left += width + 3;
  }
  const bool result = part.MarkAsLeaderIfMonospaced();
  part.DeleteBoxes();
  return result;
}

// A leader is a row of blobs with the same width and the same gaps. The test
// for the same width used only the left pixel column of each blob, so any
// row of blobs with the same gaps was a leader.
TEST_F(ColPartitionTest, LeaderNeedsBlobsOfSameWidth) {
  EXPECT_TRUE(IsLeader({12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12, 12}));
  // Blobs like the characters of a word with a regular spacing.
  EXPECT_FALSE(IsLeader({12, 14, 9, 13, 11, 15, 10, 12, 14, 9, 13, 11, 15, 10}));
}

TEST_F(ColPartitionTest, IsInSameColumnAsReflexive) {
  TestableColPartition a, b;
  a.SetColumnRange(1, 2);
  b.SetColumnRange(3, 3);

  EXPECT_TRUE(a.IsInSameColumnAs(a));
  EXPECT_TRUE(b.IsInSameColumnAs(b));
}

TEST_F(ColPartitionTest, IsInSameColumnAsBorders) {
  TestableColPartition a, b, c, d;
  a.SetColumnRange(0, 1);
  b.SetColumnRange(1, 2);
  c.SetColumnRange(2, 3);
  d.SetColumnRange(4, 5);

  EXPECT_TRUE(a.IsInSameColumnAs(b));
  EXPECT_TRUE(b.IsInSameColumnAs(a));
  EXPECT_FALSE(c.IsInSameColumnAs(d));
  EXPECT_FALSE(d.IsInSameColumnAs(c));
  EXPECT_FALSE(a.IsInSameColumnAs(d));
}

TEST_F(ColPartitionTest, IsInSameColumnAsSuperset) {
  TestableColPartition a, b;
  a.SetColumnRange(4, 7);
  b.SetColumnRange(2, 8);

  EXPECT_TRUE(a.IsInSameColumnAs(b));
  EXPECT_TRUE(b.IsInSameColumnAs(a));
}

TEST_F(ColPartitionTest, IsInSameColumnAsPartialOverlap) {
  TestableColPartition a, b;
  a.SetColumnRange(3, 8);
  b.SetColumnRange(6, 10);

  EXPECT_TRUE(a.IsInSameColumnAs(b));
  EXPECT_TRUE(b.IsInSameColumnAs(a));
}

// The medians of a leader partition were only set if a blob was removed from
// it. Without them ColPartitionGrid::FindPartitionPartners had a signed
// integer overflow (OSS-Fuzz issue 591173410).
TEST_F(ColPartitionTest, LeaderHasMedians) {
  ColPartition part(BRT_UNKNOWN, ICOORD(0, 1));
  // Ten dots of 3 x 3 pixels with a pitch of 12 pixels.
  for (int i = 0; i < 10; ++i) {
    const int left = 100 + 12 * i;
    part.AddBox(new BLOBNBOX(C_BLOB::FakeBlob(TBOX(left, 50, left + 3, 53))));
  }
  ASSERT_TRUE(part.MarkAsLeaderIfMonospaced());
  EXPECT_EQ(part.boxes_count(), 10);
  // The medians are rounded, so allow a difference of one pixel.
  EXPECT_NEAR(part.median_bottom(), 50, 1);
  EXPECT_NEAR(part.median_top(), 53, 1);
  EXPECT_NEAR(part.median_height(), 3, 1);
  EXPECT_NEAR(part.median_left(), 154, 1);
  EXPECT_NEAR(part.median_right(), 157, 1);
  EXPECT_NEAR(part.median_width(), 3, 1);
  part.DeleteBoxes();
}

// Makes a line of ten 15x20 blobs at y=50..70, with one ascender reaching
// y=74, so that the median top is 70 while the bounding box top is 74.
static void MakeTestLine(ColPartition *line) {
  for (int i = 0; i < 10; ++i) {
    const int left = 100 + 20 * i;
    line->AddBox(new BLOBNBOX(C_BLOB::FakeBlob(TBOX(left, 50, left + 15, 70))));
  }
  line->AddBox(new BLOBNBOX(C_BLOB::FakeBlob(TBOX(100, 50, 110, 74))));
  line->ComputeLimits();
}

// A small mark such as a quotation mark at the end of a line sits above the
// median top of the line, so its vertical core does not overlap the line's
// core. It must still be recognized as a stray part of that line instead of
// becoming a text block of its own. See issue #2634.
TEST_F(ColPartitionTest, SmallStrayMarkOnLine) {
  ColPartition line(BRT_TEXT, ICOORD(0, 1));
  MakeTestLine(&line);
  ColPartition mark(BRT_TEXT, ICOORD(0, 1));
  mark.AddBox(new BLOBNBOX(C_BLOB::FakeBlob(TBOX(299, 68, 303, 74))));
  mark.ComputeLimits();
  EXPECT_FALSE(line.VSignificantCoreOverlap(mark));
  EXPECT_TRUE(mark.IsSmallStrayOfLine(line));
  EXPECT_FALSE(line.IsSmallStrayOfLine(mark));
  // A mark far from the line is not part of it.
  ColPartition far_mark(BRT_TEXT, ICOORD(0, 1));
  far_mark.AddBox(new BLOBNBOX(C_BLOB::FakeBlob(TBOX(320, 68, 324, 74))));
  far_mark.ComputeLimits();
  EXPECT_FALSE(far_mark.IsSmallStrayOfLine(line));
  // A mark outside the vertical extent of the line is not part of it.
  ColPartition high_mark(BRT_TEXT, ICOORD(0, 1));
  high_mark.AddBox(new BLOBNBOX(C_BLOB::FakeBlob(TBOX(299, 76, 303, 84))));
  high_mark.ComputeLimits();
  EXPECT_FALSE(high_mark.IsSmallStrayOfLine(line));
  // A blob as tall as the line is not a small stray mark.
  ColPartition tall_mark(BRT_TEXT, ICOORD(0, 1));
  tall_mark.AddBox(new BLOBNBOX(C_BLOB::FakeBlob(TBOX(299, 50, 303, 76))));
  tall_mark.ComputeLimits();
  EXPECT_FALSE(tall_mark.IsSmallStrayOfLine(line));
  // A singleton line cannot absorb another mark.
  ColPartition single_line(BRT_TEXT, ICOORD(0, 1));
  single_line.AddBox(new BLOBNBOX(C_BLOB::FakeBlob(TBOX(100, 50, 115, 70))));
  single_line.ComputeLimits();
  EXPECT_FALSE(mark.IsSmallStrayOfLine(single_line));
  line.DeleteBoxes();
  mark.DeleteBoxes();
  far_mark.DeleteBoxes();
  high_mark.DeleteBoxes();
  tall_mark.DeleteBoxes();
  single_line.DeleteBoxes();
}

} // namespace tesseract
