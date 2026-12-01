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

} // namespace tesseract
