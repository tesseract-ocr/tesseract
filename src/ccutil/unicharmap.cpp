///////////////////////////////////////////////////////////////////////
// File:        unicharmap.cpp
// Description: Unicode character/ligature to integer id class.
// Author:      Thomas Kielbus
//
// (C) Copyright 2006, Google Inc.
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

#include "unicharmap.h"

#include <tesseract/unichar.h>

#include <algorithm>
#include <cassert>

namespace tesseract {

// The constructor and the destructor are kept as functions of the library,
// as they were before the map replaced the tree of nodes.
UNICHARMAP::UNICHARMAP() = default;

UNICHARMAP::~UNICHARMAP() = default;

// Return the key for the given unichar representation: the first length
// characters from it maximum, stopping at the first null character.
static std::string make_key(const char *const unichar_repr, int length) {
  return std::string(unichar_repr,
                     std::find(unichar_repr, unichar_repr + length, '\0'));
}

// Search the given unichar representation in the map, using length characters
// from it maximum.
UNICHAR_ID UNICHARMAP::unichar_to_id(const char *const unichar_repr, int length) const {
  assert(*unichar_repr != '\0');
  assert(length > 0 && length <= UNICHAR_LEN);

  if (length <= 0 || *unichar_repr == '\0') {
    return INVALID_UNICHAR_ID;
  }
  auto it = ids.find(make_key(unichar_repr, length));
  return it != ids.end() ? it->second : INVALID_UNICHAR_ID;
}

// Insert the given unichar representation in the map with the given id,
// replacing the id of a representation which is already present.
void UNICHARMAP::insert(const char *const unichar_repr, UNICHAR_ID id) {
  if (*unichar_repr == '\0') {
    return;
  }
  std::string key(unichar_repr);
  max_length = std::max(max_length, key.size());
  ids[key] = id;
}

// Search the given unichar representation in the map, using length characters
// from it maximum.
bool UNICHARMAP::contains(const char *const unichar_repr, int length) const {
  if (unichar_repr == nullptr || *unichar_repr == '\0') {
    return false;
  }
  if (length <= 0 || length > UNICHAR_LEN) {
    return false;
  }
  auto it = ids.find(make_key(unichar_repr, length));
  return it != ids.end() && it->second >= 0;
}

// Return the minimum number of characters that must be used from this string
// to obtain a match in the UNICHARMAP.
int UNICHARMAP::minmatch(const char *const unichar_repr) const {
  std::string key;
  for (const char *current_char = unichar_repr;
       *current_char != '\0' && key.size() < max_length; ++current_char) {
    key += *current_char;
    auto it = ids.find(key);
    if (it != ids.end() && it->second >= 0) {
      return current_char + 1 - unichar_repr;
    }
  }
  return 0;
}

void UNICHARMAP::clear() {
  ids.clear();
  max_length = 0;
}

} // namespace tesseract
