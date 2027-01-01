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

// Unit tests for TBLOB/TESSLINE outline management.
//
// In particular: EliminateDuplicateOutlines must only remove an outline that
// walks the same cycle of EDGEPTs as the outline it is a duplicate of. Two
// distinct cycles can have identical bounding boxes (this happens when thin
// outlines are chopped into small pieces); deleting a TESSLINE whose loop is
// the only handle into its cycle would orphan the cycle's EDGEPTs, causing
// the memory leak reported as OSS-Fuzz issue 42525527 (Indirect-leak in
// tesseract::make_edgept).
//
// Ownership note: a TESSLINE "owns" the EDGEPT cycle its loop points into,
// and ~TESSLINE (via TESSLINE::Clear) deletes that cycle. The TBLOB therefore
// takes ownership of everything assigned to its outlines list, so these tests
// attach every cycle to a TESSLINE and let the TBLOB destructor do the
// cleanup.

#include "include_gunit.h"

#include "blobs.h"
#include "coutln.h"   // for C_OUTLINE
#include "mod128.h"   // for DIR128
#include "stepblob.h" // for C_BLOB

#include <memory> // for std::unique_ptr
#include <vector> // for std::vector

namespace tesseract {

namespace {

// Builds a circular list of EDGEPTs from the given (x, y) points and returns
// the first node.
EDGEPT *MakeCycle(const std::vector<TPOINT> &points) {
  std::vector<EDGEPT *> pts;
  for (const auto &pos : points) {
    pts.push_back(new EDGEPT);
    pts.back()->pos = pos;
  }
  for (size_t i = 0; i < points.size(); ++i) {
    pts[i]->next = pts[(i + 1) % points.size()];
    pts[i]->prev = pts[(i + points.size() - 1) % points.size()];
  }
  return pts.front();
}

// Counts the number of EDGEPT nodes in the cycle containing start.
int CycleSize(EDGEPT *start) {
  int count = 0;
  EDGEPT *pt = start;
  do {
    pt = pt->next;
    ++count;
  } while (pt != start);
  return count;
}

// Two TESSLINEs walking the same cycle are true duplicates: only one may
// remain, and the cycle's EDGEPTs must survive for the survivor. The two
// outlines are deliberately rooted at *different* points of the cycle (as
// SPLIT::UnsplitOutlineList produces them), so the cycle must actually be
// traversed to recognize the shared points.
TEST(EliminateDuplicateOutlinesTest, SameCycleIsEliminated) {
  EDGEPT *cycle1 = MakeCycle({TPOINT(0, 0), TPOINT(0, 20), TPOINT(20, 20), TPOINT(20, 0)});

  TBLOB blob;
  auto *outline1 = new TESSLINE;
  outline1->topleft = {0, 20};
  outline1->botright = {20, 20};
  outline1->loop = cycle1;

  auto *outline2 = new TESSLINE;
  outline2->topleft = {0, 20};
  outline2->botright = {20, 20};
  outline2->loop = cycle1->next; // same cycle as outline1, different root point
  outline1->next = outline2;
  blob.outlines = outline1;

  blob.EliminateDuplicateOutlines();

  // Exactly one outline remains ...
  ASSERT_EQ(blob.outlines, outline1);
  EXPECT_EQ(outline1->next, nullptr);
  // ... and its cycle is intact and still traversable.
  EXPECT_EQ(CycleSize(outline1->loop), 4);
}

// Two TESSLINEs with the same bounding box but *different* cycles are NOT
// duplicates: both must remain, and each cycle must stay owned by its
// TESSLINE. (Regressions here leave orphaned EDGEPT cycles - the OSS-Fuzz
// 42525527 leak.)
TEST(EliminateDuplicateOutlinesTest, SameBoxDifferentCycleIsKept) {
  EDGEPT *cycle1 = MakeCycle({TPOINT(0, 0), TPOINT(0, 20), TPOINT(20, 20), TPOINT(20, 0)});
  EDGEPT *cycle2 = MakeCycle({TPOINT(21, 0), TPOINT(21, 20), TPOINT(41, 20), TPOINT(41, 0)});

  TBLOB blob;
  auto *outline1 = new TESSLINE;
  outline1->topleft = {0, 20};
  outline1->botright = {20, 20};
  outline1->loop = cycle1;

  auto *outline2 = new TESSLINE;
  outline2->topleft = {0, 20};
  outline2->botright = {20, 20};
  outline2->loop = cycle2; // different cycle, same box
  outline1->next = outline2;
  blob.outlines = outline1;

  blob.EliminateDuplicateOutlines();

  // Both outlines must survive.
  ASSERT_EQ(blob.outlines, outline1);
  ASSERT_EQ(outline1->next, outline2);
  EXPECT_EQ(outline2->next, nullptr);
  // Both cycles must remain intact.
  EXPECT_EQ(CycleSize(outline1->loop), 4);
  EXPECT_EQ(CycleSize(outline2->loop), 4);
}

// Duplicates must be found wherever they are in the list, also among many
// other outlines with the same bounding box. The first outline of each cycle
// survives in its place and is no longer a hole, all others are untouched.
TEST(EliminateDuplicateOutlinesTest, DuplicatesAmongManyOutlines) {
  const int kNumCycles = 1000;
  TBLOB blob;
  std::vector<TESSLINE *> originals;
  TESSLINE *last_outline = nullptr;
  auto append = [&](EDGEPT *loop) {
    auto *outline = new TESSLINE;
    outline->topleft = {0, 20};
    outline->botright = {20, 20};
    outline->loop = loop;
    outline->is_hole = true;
    (last_outline != nullptr ? last_outline->next : blob.outlines) = outline;
    last_outline = outline;
    return outline;
  };
  for (int i = 0; i < kNumCycles; ++i) {
    originals.push_back(
        append(MakeCycle({TPOINT(0, 0), TPOINT(0, 20), TPOINT(20, 20), TPOINT(20, 0)})));
    if (i == kNumCycles / 2) {
      // Adjacent duplicate in the middle of the list.
      append(originals.back()->loop->prev);
    }
  }
  // Two duplicates of the first cycle and one of the last at the end.
  append(originals.front()->loop->next);
  append(originals.front()->loop);
  append(originals.back()->loop->next->next);

  blob.EliminateDuplicateOutlines();

  ASSERT_EQ(blob.NumOutlines(), kNumCycles);
  TESSLINE *outline = blob.outlines;
  for (int i = 0; i < kNumCycles; ++i, outline = outline->next) {
    ASSERT_EQ(outline, originals[i]);
    EXPECT_EQ(CycleSize(outline->loop), 4);
    EXPECT_EQ(outline->is_hole, i != 0 && i != kNumCycles / 2 && i != kNumCycles - 1);
  }
}

// Returns the number of points of the polygonal approximation of an outline
// which is a rectangle with a square bump in the middle of its right side.
int PolygonSizeOfRectangleWithBump(int width, int height, int bump) {
  // Directions of the steps of an outline.
  const int kWest = 0, kSouth = 32, kEast = 64, kNorth = 96;
  std::vector<DIR128> steps;
  auto add_steps = [&steps](int dir, int count) {
    steps.insert(steps.end(), count, DIR128(static_cast<int16_t>(dir)));
  };
  const int below = (height - bump) / 2;
  add_steps(kEast, width);
  add_steps(kNorth, below);
  add_steps(kEast, bump);
  add_steps(kNorth, bump);
  add_steps(kWest, bump);
  add_steps(kNorth, height - bump - below);
  add_steps(kWest, width);
  add_steps(kSouth, height);
  // The blob takes the ownership of the outline.
  C_BLOB blob(new C_OUTLINE(ICOORD(0, 0), &steps[0],
                            static_cast<int16_t>(steps.size())));
  std::unique_ptr<TBLOB> tblob(TBLOB::PolygonalCopy(false, &blob));
  return CycleSize(tblob->outlines->loop);
}

// The polygonal approximation removes points which are close to each other.
// The limit for that grows with the size of the outline, and its calculation
// had a signed integer overflow for outlines which are larger than 2317
// pixels. The limit was negative then, so no point was removed.
TEST(PolygonalCopyTest, LargeOutlineLosesSmallBump) {
  // A bump of 4 pixels is too small to be kept for outlines of this size.
  EXPECT_EQ(PolygonSizeOfRectangleWithBump(10, 2000, 4), 4);
  // 2400 * 2400 * 400 is more than INT32_MAX.
  EXPECT_EQ(PolygonSizeOfRectangleWithBump(10, 2400, 4), 4);
}

} // namespace

} // namespace tesseract
