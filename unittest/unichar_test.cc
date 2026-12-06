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

#include <tesseract/unichar.h>
#include "gmock/gmock.h" // for testing::ElementsAreArray
#include "include_gunit.h"

namespace tesseract {

TEST(UnicharTest, Conversion) {
  // This test verifies that Unichar::UTF8ToUTF32 and Unichar::UTF32ToUTF8
  // show the required conversion properties.
  // Test for round-trip utf8-32-8 for 1, 2, 3 and 4 byte codes.
  const char *kUTF8Src = "a\u05d0\u0ca4\U0002a714";
  const std::vector<char32> kUTF32Src = {'a', 0x5d0, 0xca4, 0x2a714};
  // Check for round-trip conversion.
  std::vector<char32> utf32 = UNICHAR::UTF8ToUTF32(kUTF8Src);
  EXPECT_THAT(utf32, testing::ElementsAreArray(kUTF32Src));
  std::string utf8 = UNICHAR::UTF32ToUTF8(utf32);
  EXPECT_STREQ(kUTF8Src, utf8.c_str());
}

TEST(UnicharTest, InvalidText) {
  // This test verifies that Unichar correctly deals with invalid text.
  const char *kInvalidUTF8 = "a b\200d string";
  const std::vector<char32> kInvalidUTF32 = {'a', ' ', 0x200000, 'x'};
  // Invalid utf8 produces an empty vector.
  std::vector<char32> utf32 = UNICHAR::UTF8ToUTF32(kInvalidUTF8);
  EXPECT_TRUE(utf32.empty());
  // Invalid utf32 produces an empty string.
  std::string utf8 = UNICHAR::UTF32ToUTF8(kInvalidUTF32);
  EXPECT_TRUE(utf8.empty());
}

TEST(UnicharTest, TruncatedUtf8) {
  // This test verifies that UTF8ToUTF32 does not read past the end of a
  // string that ends with a truncated multibyte prefix (issue #4495).
  // A truncated multibyte prefix is invalid UTF-8, so the conversion
  // must return an empty vector instead of reading past the NUL.
  // Keep the explicit NULs to make the truncation boundary visible in each
  // fixture; without them, the literal terminator is implicit.
  const char *kTruncated2 = "\xC2\0";
  const char *kTruncated3 = "\xE8\0";
  const char *kTruncated4 = "\xF0\0";
  const char *kTruncatedMid = "ab\xE8\0";
  const char *kIllegalLeading = "\x80\0";
  EXPECT_TRUE(UNICHAR::UTF8ToUTF32(kTruncated2).empty());
  EXPECT_TRUE(UNICHAR::UTF8ToUTF32(kTruncated3).empty());
  EXPECT_TRUE(UNICHAR::UTF8ToUTF32(kTruncated4).empty());
  EXPECT_TRUE(UNICHAR::UTF8ToUTF32(kTruncatedMid).empty());
  EXPECT_TRUE(UNICHAR::UTF8ToUTF32(kIllegalLeading).empty());
}

TEST(UnicharTest, IteratorTruncatedUtf8) {
  // This test verifies that UNICHAR::const_iterator treats a multibyte prefix
  // without all of its continuation bytes as an illegal character: it steps
  // over it by one byte, so that it stops at the end of the string instead of
  // jumping over the terminating NUL.
  const char *kIncomplete[] = {"ab\xC2", "ab\xE2",  "ab\xE2\x99", "ab\xF0\x9F\x98",
                               "\xE2z",  "\xF0\x9F", "\xE2\x99z"};
  for (const char *str : kIncomplete) {
    const int len = strlen(str);
    const UNICHAR::const_iterator end = UNICHAR::end(str, len);
    UNICHAR::const_iterator it = UNICHAR::begin(str, len);
    int bytes = 0;
    for (; bytes < len && it != end; ++it) {
      if (static_cast<unsigned char>(*it.utf8_data()) >= 0x80) {
        char buf[5];
        EXPECT_FALSE(it.is_legal());
        EXPECT_EQ(it.utf8_len(), 1);
        EXPECT_EQ(it.get_utf8(buf), 1);
        EXPECT_EQ(buf[0], ' ');
        EXPECT_EQ(*it, ' ');
      }
      ++bytes;
    }
    EXPECT_TRUE(it == end);
    EXPECT_EQ(bytes, len);
  }
  // A complete character is still returned whole.
  const char *kHeart = "\xE2\x99\xA5";
  UNICHAR::const_iterator it = UNICHAR::begin(kHeart, 3);
  EXPECT_TRUE(it.is_legal());
  EXPECT_EQ(it.utf8_len(), 3);
  EXPECT_EQ(*it, 0x2665);
  ++it;
  EXPECT_TRUE(it == UNICHAR::end(kHeart, 3));
  // An incomplete sequence inside a string is invalid UTF-8 as well.
  EXPECT_TRUE(UNICHAR::UTF8ToUTF32("\xE2" "ab").empty());
}

} // namespace tesseract
