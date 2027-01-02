///////////////////////////////////////////////////////////////////////
// File:        unicharset_load_test.cc
// Description: Tests that UNICHARSET::load_via_fgets rejects unicharset
//              files whose insertions desynchronize the id loop index
//              from the unichars vector (duplicate or empty
//              representations), which would make the subsequent set_*
//              calls write out of bounds, non-positive size counts and
//              size counts above MAX_NUM_CLASSES.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
//
///////////////////////////////////////////////////////////////////////

#include "include_gunit.h"

#include "matchdefs.h" // for MAX_NUM_CLASSES
#include "serialis.h" // for TFile
#include "unicharset.h"
#include "ambigs.h" // for UnicharAmbigs

#include <cstdio>
#include <cstring>
#include <string>

namespace tesseract {
namespace {

// Loads the given unicharset text via the TFile-based loader.
bool LoadUnicharset(const char *text, UNICHARSET *unicharset) {
  TFile fp;
  if (!fp.Open(text, std::strlen(text))) {
    return false;
  }
  return unicharset->load_from_file(&fp, false);
}

// A duplicate representation makes the second insert a no-op, so on
// unpatched code the set_* calls for the remaining lines write past
// the end of the unichars vector (ASan container-overflow).
TEST(UnicharsetLoadTest, RejectsDuplicateRepresentation) {
  const char *text = "3\nA 0 Latin\nA 0 Latin\nB 0 Latin\n";
  UNICHARSET unicharset;
  EXPECT_FALSE(LoadUnicharset(text, &unicharset));
}

// A non-positive size count must be rejected; on unpatched code a
// zero or negative count loads an empty unicharset successfully.
TEST(UnicharsetLoadTest, RejectsNonPositiveCount) {
  const char *texts[] = {"0\n", "-1\n"};
  for (const char *text : texts) {
    UNICHARSET unicharset;
    EXPECT_FALSE(LoadUnicharset(text, &unicharset));
  }
}

// A size count of MAX_NUM_CLASSES + 1 must be rejected; on unpatched code
// the load succeeds and the oversized id would index out of bounds in the
// fixed-size arrays of the legacy classifier.
TEST(UnicharsetLoadTest, RejectsOversizedCount) {
  std::string text;
  text += std::to_string(MAX_NUM_CLASSES + 1);
  text += '\n';
  text += "A 0 Latin\n";
  UNICHARSET unicharset;
  EXPECT_FALSE(LoadUnicharset(text.c_str(), &unicharset));
  EXPECT_EQ(unicharset.size(), 0u);
}

// A size count of exactly MAX_NUM_CLASSES must be accepted: the last id is
// MAX_NUM_CLASSES - 1, so the limit is inclusive. This guards against an
// off-by-one in the check, which would reject a valid unicharset.
TEST(UnicharsetLoadTest, AcceptsMaximumCount) {
  std::string text;
  text += std::to_string(MAX_NUM_CLASSES);
  text += '\n';
  for (int i = 0; i < MAX_NUM_CLASSES; i++) {
    char repr[16];
    snprintf(repr, sizeof(repr), "c%05d", i);
    text += repr;
    text += " 0 Latin\n";
  }
  UNICHARSET unicharset;
  ASSERT_TRUE(LoadUnicharset(text.c_str(), &unicharset));
  EXPECT_EQ(unicharset.size(), static_cast<size_t>(MAX_NUM_CLASSES));
}

// An other_case or mirror id outside [0, size) must not be stored as is:
// the recogniser indexes unichars with it (SizesDistinct, mirroring of
// unichar ids), so on unpatched code a negative id from a model's
// unicharset reads out of bounds. Like an id >= size, it falls back to the
// unichar itself. A valid id in range must still be kept.
TEST(UnicharsetLoadTest, ReplacesOutOfRangeOtherCaseAndMirror) {
  const char *text =
      "4\n"
      "a 3 0,255,0,255,0,0,0,0,0,0 Latin -100000000 0 -2 a\n"
      "b 3 0,255,0,255,0,0,0,0,0,0 Latin 4 0 7 b\n"
      "c 3 0,255,0,255,0,0,0,0,0,0 Latin 3 0 1 c\n"
      "d 3 0,255,0,255,0,0,0,0,0,0 Latin 2 0 0 d\n";
  UNICHARSET unicharset;
  ASSERT_TRUE(LoadUnicharset(text, &unicharset));
  ASSERT_EQ(unicharset.size(), 4u);
  EXPECT_EQ(unicharset.get_other_case(0), 0);
  EXPECT_EQ(unicharset.get_mirror(0), 0);
  EXPECT_EQ(unicharset.get_other_case(1), 1);
  EXPECT_EQ(unicharset.get_mirror(1), 1);
  EXPECT_EQ(unicharset.get_other_case(2), 3);
  EXPECT_EQ(unicharset.get_mirror(2), 1);
  EXPECT_EQ(unicharset.get_other_case(3), 2);
  EXPECT_EQ(unicharset.get_mirror(3), 0);
}

// A valid unicharset must still be accepted.
TEST(UnicharsetLoadTest, AcceptsValidUnicharset) {
  const char *text = "3\nA 0 Latin\nB 0 Latin\nC 0 Latin\n";
  UNICHARSET unicharset;
  ASSERT_TRUE(LoadUnicharset(text, &unicharset));
  EXPECT_EQ(unicharset.size(), 3u);
  EXPECT_STREQ(unicharset.id_to_unichar(1), "B");
}

// An illegal byte in an entry which looks like a fragment has the step 0, so
// the search for the next separator never ended.
TEST(UnicharsetLoadTest, IllegalUtf8InFragment) {
  UNICHARSET unicharset;
  ASSERT_TRUE(LoadUnicharset("3\nA 0 Latin\n|\xff|0|2 0 Latin\n|A|0|2 0 Latin\n", &unicharset));
  EXPECT_EQ(unicharset.get_fragment(1), nullptr);
  EXPECT_NE(unicharset.get_fragment(2), nullptr);
}

// The unicharset cannot store a replacement with more than UNICHAR_LEN bytes.
// Such an ambiguity must be ignored. It got an invalid id, which was used as
// an index for a write.
TEST(UnicharsetLoadTest, IgnoresTooLongAmbiguity) {
#ifdef DISABLED_LEGACY_ENGINE
  // Skip test because UnicharAmbigs is missing.
  GTEST_SKIP();
#else
  const char *entries = "3\na 0 Latin\nb 0 Latin\n\U0001d400 0 Latin\n";
  UNICHARSET unicharset, encoder_set;
  ASSERT_TRUE(LoadUnicharset(entries, &unicharset));
  ASSERT_TRUE(LoadUnicharset(entries, &encoder_set));
  UnicharAmbigs ambigs;
  ambigs.InitUnicharAmbigs(unicharset, true);
  std::string text = "v2\na ";
  for (int i = 0; i < 8; ++i) {
    text += "\U0001d400"; // 4 bytes each
  }
  text += " 1\nb aa 1\n";
  TFile fp;
  ASSERT_TRUE(fp.Open(text.data(), text.size()));
  ambigs.LoadUnicharAmbigs(encoder_set, &fp, 0, true, &unicharset);
  EXPECT_EQ(ambigs.replace_ambigs()[0], nullptr);
  EXPECT_NE(ambigs.replace_ambigs()[1], nullptr);
  // Only the valid replacement was added.
  EXPECT_EQ(unicharset.size(), 4u);
  EXPECT_TRUE(unicharset.get_isngram(unicharset.unichar_to_id("aa")));
#endif
}

} // namespace
} // namespace tesseract
