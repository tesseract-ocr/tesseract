///////////////////////////////////////////////////////////////////////
// File:        blobgrid.cpp
// Description: BBGrid of BLOBNBOX with useful BLOBNBOX-specific methods.
// Copyright 2011 Google Inc. All Rights Reserved.
// Author: rays@google.com (Ray Smith)
// Created:     Sat Jun 11 10:30:01 PST 2011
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
//
///////////////////////////////////////////////////////////////////////

#include "blobgrid.h"

#include <algorithm> // for std::stable_sort
#include <utility>   // for std::pair
#include <vector>    // for std::vector

namespace tesseract {

BlobGrid::BlobGrid(int gridsize, const ICOORD &bleft, const ICOORD &tright)
    : BBGrid<BLOBNBOX, BLOBNBOX_CLIST, BLOBNBOX_C_IT>(gridsize, bleft, tright) {}

// Destructor.
// It is defined here, so the compiler can create a single vtable
// instead of weak vtables in every compilation unit.
BlobGrid::~BlobGrid() = default;

// Inserts all the blobs from the given list, with x and y spreading,
// without removing from the source list, so ownership remains with the
// source list.
void BlobGrid::InsertBlobList(BLOBNBOX_LIST *blobs) {
  // InsertBBox keeps each cell sorted by walking its list from the front, so
  // adding the blobs one by one takes time quadratic in the number of blobs
  // in a cell. Nothing limits that number for small and noise blobs, as the
  // cell size comes from the larger blobs only. So instead collect the new
  // entries of all the cells, sort them, and merge them into each cell in a
  // single pass. The resulting grid is the same.
  std::vector<std::pair<int, BLOBNBOX *>> entries;
  BLOBNBOX_IT blob_it(blobs);
  for (blob_it.mark_cycle_pt(); !blob_it.cycled_list(); blob_it.forward()) {
    BLOBNBOX *blob = blob_it.data();
    if (!blob->joined_to_prev()) {
      const TBOX &box = blob->bounding_box();
      int start_x, start_y, end_x, end_y;
      GridCoords(box.left(), box.bottom(), &start_x, &start_y);
      GridCoords(box.right(), box.top(), &end_x, &end_y);
      for (int y = start_y; y <= end_y; ++y) {
        for (int x = start_x; x <= end_x; ++x) {
          entries.emplace_back(y * gridwidth_ + x, blob);
        }
      }
    }
  }
  std::stable_sort(entries.begin(), entries.end(), [](const auto &e1, const auto &e2) {
    return e1.first != e2.first ? e1.first < e2.first
                                : StdSortByBoxLeft<BLOBNBOX>(e1.second, e2.second);
  });
  std::vector<BLOBNBOX *> old_blobs;
  std::vector<BLOBNBOX *> merged;
  for (auto entry = entries.begin(); entry != entries.end();) {
    const int index = entry->first;
    BLOBNBOX_CLIST &cell = grid_[index];
    // Take out what the cell already holds, in its sorted order.
    old_blobs.clear();
    BLOBNBOX_C_IT cell_it(&cell);
    for (cell_it.mark_cycle_pt(); !cell_it.cycled_list(); cell_it.forward()) {
      old_blobs.push_back(cell_it.data());
    }
    cell.shallow_clear();
    merged.clear();
    auto old_it = old_blobs.begin();
    for (; entry != entries.end() && entry->first == index; ++entry) {
      BLOBNBOX *blob = entry->second;
      // As add_sorted does, put a new blob after the ones that sort the same.
      while (old_it != old_blobs.end() && SortByBoxLeft<BLOBNBOX>(*old_it, blob) <= 0) {
        merged.push_back(*old_it++);
      }
      // Don't add a blob that is already in the cell.
      bool found = false;
      for (auto it = merged.rbegin();
           !found && it != merged.rend() && SortByBoxLeft<BLOBNBOX>(*it, blob) == 0; ++it) {
        found = *it == blob;
      }
      if (!found) {
        merged.push_back(blob);
      }
    }
    merged.insert(merged.end(), old_it, old_blobs.end());
    cell_it.set_to_list(&cell);
    for (auto *blob : merged) {
      cell_it.add_to_end(blob);
    }
  }
}

} // namespace tesseract.
