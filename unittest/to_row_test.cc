///////////////////////////////////////////////////////////////////////
// File:        to_row_test.cc
// Description: Tests that TO_ROW::insert_blobs gives the same row as
//              a call of TO_ROW::insert_blob for each blob.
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

#include "blobbox.h"
#include "helpers.h" // for TRand
#include "rect.h"    // for TBOX

#include <algorithm> // for std::sort
#include <utility>   // for std::pair
#include <vector>

namespace tesseract {
namespace {

// A blob is identified by its left edge and by its bottom, which the tests
// use as a serial number.
using BlobKey = std::pair<int, int>;

BLOBNBOX *MakeBlob(int left, int serial) {
  auto *blob = new BLOBNBOX;
  blob->set_bounding_box(TBOX(left, serial, left + 1, serial + 1));
  return blob;
}

// Appends blobs with the given left edges to the row without sorting them.
void AppendBlobs(const std::vector<int> &lefts, int *serial, TO_ROW *row) {
  BLOBNBOX_IT it = row->blob_list();
  for (int left : lefts) {
    it.add_to_end(MakeBlob(left, (*serial)++));
  }
}

std::vector<BlobKey> BlobsOf(TO_ROW *row) {
  std::vector<BlobKey> result;
  BLOBNBOX_IT it = row->blob_list();
  for (it.mark_cycle_pt(); !it.cycled_list(); it.forward()) {
    result.emplace_back(it.data()->bounding_box().left(), it.data()->bounding_box().bottom());
  }
  return result;
}

// Puts blobs with the left edges new_lefts into two rows which both have
// blobs with the left edges old_lefts, with insert_blob for each blob and
// with insert_blobs for all of them, and expects the same rows.
void ExpectSameRows(const std::vector<int> &old_lefts, const std::vector<int> &new_lefts) {
  TO_ROW row1;
  TO_ROW row2;
  int serial1 = 0;
  int serial2 = 0;
  AppendBlobs(old_lefts, &serial1, &row1);
  AppendBlobs(old_lefts, &serial2, &row2);
  std::vector<BLOBNBOX *> new_blobs;
  for (int left : new_lefts) {
    row1.insert_blob(MakeBlob(left, serial1++));
    new_blobs.push_back(MakeBlob(left, serial2++));
  }
  row2.insert_blobs(new_blobs);
  EXPECT_TRUE(new_blobs.empty());
  EXPECT_EQ(BlobsOf(&row1), BlobsOf(&row2));
  EXPECT_EQ(row2.blob_list()->length(), static_cast<int>(old_lefts.size() + new_lefts.size()));
  BLOBNBOX::clear_blobnboxes(row1.blob_list());
  BLOBNBOX::clear_blobnboxes(row2.blob_list());
}

TEST(ToRowTest, InsertBlobsIntoEmptyRow) {
  ExpectSameRows({}, {});
  ExpectSameRows({}, {5});
  ExpectSameRows({}, {5, 3, 5, 1, 9, 3});
  ExpectSameRows({1, 2, 3}, {});
}

TEST(ToRowTest, InsertBlobsIntoSortedRow) {
  ExpectSameRows({10, 20, 30}, {5});
  ExpectSameRows({10, 20, 30}, {35});
  ExpectSameRows({10, 20, 30}, {20, 10, 30, 20});
  ExpectSameRows({10, 20, 20, 30}, {25, 15, 5, 35, 15, 25});
}

// The blobs of a row are sorted in most cases, but nothing guarantees it.
TEST(ToRowTest, InsertBlobsIntoUnsortedRow) {
  ExpectSameRows({30, 10, 20}, {15, 25, 5, 35, 30, 10});
  ExpectSameRows({20, 20, 10, 10}, {10, 20, 15, 10});
}

TEST(ToRowTest, InsertBlobsRandom) {
  TRand random;
  random.set_seed(42);
  for (int round = 0; round < 300; ++round) {
    const bool sorted = round % 2 == 0;
    const int range = 1 + random.IntRand() % 40;
    std::vector<int> old_lefts(random.IntRand() % 30);
    for (int &left : old_lefts) {
      left = random.IntRand() % range;
    }
    if (sorted) {
      std::sort(old_lefts.begin(), old_lefts.end());
    }
    std::vector<int> new_lefts(random.IntRand() % 30);
    for (int &left : new_lefts) {
      left = random.IntRand() % range - 2;
    }
    ExpectSameRows(old_lefts, new_lefts);
  }
}

} // namespace
} // namespace tesseract
