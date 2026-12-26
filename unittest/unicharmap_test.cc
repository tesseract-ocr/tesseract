///////////////////////////////////////////////////////////////////////
// File:        unicharmap_test.cc
// Description: Tests for the map from unichar strings to unichar ids.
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

#include "unicharmap.h"

#include <string>

namespace tesseract {
namespace {

TEST(UnicharmapTest, FindsInsertedStrings) {
  UNICHARMAP map;
  EXPECT_FALSE(map.contains("a", 1));
  EXPECT_EQ(map.minmatch("a"), 0);
  map.insert("a", 3);
  map.insert("abc", 4);
  map.insert("\xc3\xa4", 5);
  EXPECT_TRUE(map.contains("a", 1));
  EXPECT_EQ(map.unichar_to_id("a", 1), 3);
  EXPECT_TRUE(map.contains("abc", 3));
  EXPECT_EQ(map.unichar_to_id("abc", 3), 4);
  EXPECT_TRUE(map.contains("\xc3\xa4", 2));
  EXPECT_EQ(map.unichar_to_id("\xc3\xa4", 2), 5);
  // "ab" is only the start of a string in the map.
  EXPECT_FALSE(map.contains("ab", 2));
  EXPECT_FALSE(map.contains("abcd", 4));
  EXPECT_FALSE(map.contains("b", 1));
  EXPECT_FALSE(map.contains("\xc3", 1));
}

// Only the given number of characters is used, and not more than the string
// has.
TEST(UnicharmapTest, UsesGivenLength) {
  UNICHARMAP map;
  map.insert("a", 3);
  map.insert("abc", 4);
  EXPECT_TRUE(map.contains("abcd", 1));
  EXPECT_EQ(map.unichar_to_id("abcd", 1), 3);
  EXPECT_TRUE(map.contains("abcd", 3));
  EXPECT_EQ(map.unichar_to_id("abcd", 3), 4);
  EXPECT_FALSE(map.contains("abcd", 2));
  EXPECT_TRUE(map.contains("abc", 10));
  EXPECT_EQ(map.unichar_to_id("abc", 10), 4);
  EXPECT_FALSE(map.contains("abc", 0));
  EXPECT_FALSE(map.contains("abc", UNICHAR_LEN + 1));
  EXPECT_FALSE(map.contains("", 1));
  EXPECT_FALSE(map.contains(nullptr, 1));
}

// minmatch returns the length of the shortest start of the string which is
// in the map.
TEST(UnicharmapTest, MinMatch) {
  UNICHARMAP map;
  map.insert("abc", 4);
  EXPECT_EQ(map.minmatch("abcd"), 3);
  EXPECT_EQ(map.minmatch("abc"), 3);
  EXPECT_EQ(map.minmatch("ab"), 0);
  EXPECT_EQ(map.minmatch("xabc"), 0);
  EXPECT_EQ(map.minmatch(""), 0);
  map.insert("a", 3);
  EXPECT_EQ(map.minmatch("abcd"), 1);
  const std::string long_string(UNICHAR_LEN, 'x');
  map.insert(long_string.c_str(), 7);
  EXPECT_EQ(map.minmatch((long_string + "y").c_str()), UNICHAR_LEN);
  EXPECT_EQ(map.minmatch(long_string.substr(1).c_str()), 0);
}

TEST(UnicharmapTest, InsertReplacesAndClearRemoves) {
  UNICHARMAP map;
  map.insert("a", 3);
  map.insert("a", 9);
  EXPECT_EQ(map.unichar_to_id("a", 1), 9);
  // An empty string is not inserted.
  map.insert("", 1);
  EXPECT_FALSE(map.contains("", 1));
  map.clear();
  EXPECT_FALSE(map.contains("a", 1));
  EXPECT_EQ(map.minmatch("a"), 0);
  map.insert("b", 2);
  EXPECT_EQ(map.unichar_to_id("b", 1), 2);
}

// The memory for the map must not depend on the number of bytes which the
// strings do not share: the old tree needed 4 KiB for each of them, which is
// 3 GiB for these strings.
TEST(UnicharmapTest, ManyLongStrings) {
  UNICHARMAP map;
  const int kNumStrings = 30000;
  for (int i = 0; i < kNumStrings; ++i) {
    std::string str = std::to_string(i);
    str.insert(0, UNICHAR_LEN - str.size(), static_cast<char>('A' + i % 26));
    map.insert(str.c_str(), i);
  }
  std::string str = std::to_string(kNumStrings - 1);
  str.insert(0, UNICHAR_LEN - str.size(), static_cast<char>('A' + (kNumStrings - 1) % 26));
  EXPECT_EQ(map.unichar_to_id(str.c_str(), UNICHAR_LEN), kNumStrings - 1);
}

} // namespace
} // namespace tesseract
