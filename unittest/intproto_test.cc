///////////////////////////////////////////////////////////////////////
// File:        intproto_test.cc
// Description: Tests that a corrupt TESSDATA_INTTEMP component in a
//              .traineddata file is rejected without memory corruption.
//              The count fields (NumClassPruners, NumClasses,
//              NumProtoSets) are read from the untrusted file and used
//              as loop bounds that write into fixed-size arrays in
//              Classify::ReadIntTemplates, so they must be validated
//              before use. The same goes for the NumProtos of each class,
//              which indexes arrays that are sized from NumProtoSets, and
//              for the font set of each class, which is indexed by the
//              configs of the class.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
//
///////////////////////////////////////////////////////////////////////

#include "include_gunit.h"

#include <tesseract/baseapi.h>

#include "classify.h"     // for Classify (ReadIntTemplates)
#include "intproto.h"     // for MAX_NUM_CLASS_PRUNERS, MAX_NUM_CLASSES
#include "serialis.h"     // for TFile
#include "tessdatamanager.h"
#include "util/littleendian.h" // for AppendLittleEndian
#include "util/tempdir.h" // for CreateTempDir, RemoveTempDir

#include <cstdint>
#include <cstdio>
#include <numeric> // for std::iota
#include <string>
#include <vector>

namespace tesseract {
namespace {

// Minimal legacy unicharset component (two characters: space and 'a').
const char kMinUnicharset[] =
    "2\n"
    "NULL 1 0,255,0,255,0,0,0,0,0,0 Latin 2 0 2\n"
    "a 1 0,255,0,255,0,0,0,0,0,0 Latin 2 0 2\n";

// Builds an inttemp component in the current (version -5) on-disk layout,
// as written by Classify::WriteIntTemplates:
//   uint32 unicharset_size, int32 version_id, uint32 NumClassPruners,
//   uint32 NumClasses, the class pruners (all zero), then per class:
//   uint16 NumProtos, uint8 NumProtoSets, uint8 NumConfigs.
std::vector<char> MakeInttemp(int32_t version_id, uint32_t num_class_pruners,
                              uint32_t num_classes, uint32_t unicharset_size,
                              uint8_t num_proto_sets = 0, uint16_t num_protos = 0,
                              uint8_t num_configs = 0) {
  std::vector<char> data;
  // Appends n bytes of values as little-endian data.
  auto append = [&data](const auto *p, size_t n) {
    AppendLittleEndian(&data, p, n / sizeof(*p));
  };
  append(&unicharset_size, sizeof(unicharset_size));
  append(&version_id, sizeof(version_id));
  append(&num_class_pruners, sizeof(num_class_pruners));
  append(&num_classes, sizeof(num_classes));
  // A number which is rejected needs no class pruners in the file.
  if (num_class_pruners <= MAX_NUM_CLASS_PRUNERS) {
    data.resize(data.size() + num_class_pruners * sizeof(CLASS_PRUNER_STRUCT));
  }
  for (uint32_t c = 0; c < num_classes && c < MAX_NUM_CLASSES; ++c) {
    append(&num_protos, sizeof(num_protos));
    append(&num_proto_sets, sizeof(num_proto_sets));
    append(&num_configs, sizeof(num_configs));
  }
  return data;
}

// Builds a complete inttemp component in the version 3 on-disk layout (the
// last one without font tables): the given number of class pruners and one
// class with the given NumProtos and NumProtoSets, followed by its
// MAX_NUM_CONFIGS config lengths, its NumProtoSets * PROTOS_PER_PROTO_SET
// proto lengths and its proto sets, all zero.
std::vector<char> MakeInttempWithProtos(uint16_t num_protos, uint8_t num_proto_sets,
                                        uint32_t num_class_pruners = 1) {
  std::vector<char> data = MakeInttemp(-3, num_class_pruners, 1, 1, num_proto_sets, num_protos);
  data.resize(data.size() + MAX_NUM_CONFIGS * sizeof(uint16_t) +
              num_proto_sets * (PROTOS_PER_PROTO_SET + sizeof(PROTO_SET_STRUCT)));
  return data;
}

// Builds a complete inttemp component in the version 4 on-disk layout (the
// first one with font tables): one class pruner and one class without protos
// which has the given NumConfigs and font set id, followed by an empty font
// info table and a font set table with a single font set of the given size.
std::vector<char> MakeInttempWithFontSet(uint8_t num_configs, int32_t font_set_id,
                                         uint32_t font_set_size) {
  std::vector<char> data = MakeInttemp(-4, 1, 1, 1);
  // Appends n bytes of values as little-endian data.
  auto append = [&data](const auto *p, size_t n) {
    AppendLittleEndian(&data, p, n / sizeof(*p));
  };
  // The class header ends with NumConfigs, followed by the config lengths.
  data.back() = static_cast<char>(num_configs);
  data.resize(data.size() + num_configs * sizeof(uint16_t));
  append(&font_set_id, sizeof(font_set_id));
  // Each table starts with its reserved and its used size.
  const int32_t table_sizes[] = {0, 0, 1, 1};
  append(table_sizes, sizeof(table_sizes));
  append(&font_set_size, sizeof(font_set_size));
  data.resize(data.size() + font_set_size * sizeof(int32_t));
  return data;
}

// Builds an inttemp component in the old (version 1) on-disk layout. Besides
// the common header this carries the IndexFor[] table (unicharset_size x
// int16), the ClassIdFor[] table (num_classes x int32) and one class pruner
// (NUM_CP_BUCKETS^3 x WERDS_PER_CP_VECTOR uint32 words), as read by the version < 2 path of
// Classify::ReadIntTemplates.
std::vector<char> MakeLegacyInttemp(int32_t version_id, uint32_t num_classes,
                                    uint32_t unicharset_size,
                                    const std::vector<int32_t> &class_ids) {
  std::vector<char> data;
  // Appends n bytes of values as little-endian data.
  auto append = [&data](const auto *p, size_t n) {
    AppendLittleEndian(&data, p, n / sizeof(*p));
  };
  uint32_t num_class_pruners = 1;
  append(&unicharset_size, sizeof(unicharset_size));
  append(&version_id, sizeof(version_id));
  append(&num_class_pruners, sizeof(num_class_pruners));
  append(&num_classes, sizeof(num_classes));
  for (uint32_t i = 0; i < unicharset_size; ++i) {
    int16_t index = 0;
    append(&index, sizeof(index));
  }
  for (uint32_t i = 0; i < num_classes; ++i) {
    int32_t class_id =
        i < class_ids.size() ? class_ids[i] : static_cast<int32_t>(i);
    append(&class_id, sizeof(class_id));
  }
  // One class pruner is NUM_CP_BUCKETS^3 vectors of WERDS_PER_CP_VECTOR words
  // each, i.e. WERDS_PER_CP uint32 words total.
  for (uint32_t w = 0; w < WERDS_PER_CP; ++w) {
    uint32_t zero = 0;
    append(&zero, sizeof(zero));
  }
  uint16_t num_protos = 0;
  uint8_t num_proto_sets = 0;
  uint8_t num_configs = 0;
  // Before version 3 each class has 32 config lengths (OLD_MAX_NUM_CONFIGS).
  const uint16_t config_lengths[32] = {};
  for (uint32_t c = 0; c < num_classes && c < MAX_NUM_CLASSES; ++c) {
    append(&num_protos, sizeof(num_protos));
    append(&num_proto_sets, sizeof(num_proto_sets));
    append(&num_configs, sizeof(num_configs));
    append(config_lengths, sizeof(config_lengths));
  }
  return data;
}

// Writes a traineddata file with a minimal unicharset, the given (corrupt)
// inttemp component and optionally a shape table to dir/eng.traineddata.
bool WriteCorruptTraineddata(const std::string &dir,
                             const std::vector<char> &inttemp,
                             const std::vector<char> &shapetable = {}) {
  TessdataManager mgr;
  mgr.OverwriteEntry(TESSDATA_UNICHARSET, kMinUnicharset, sizeof(kMinUnicharset) - 1);
  mgr.OverwriteEntry(TESSDATA_INTTEMP, inttemp.data(), static_cast<int>(inttemp.size()));
  if (!shapetable.empty()) {
    mgr.OverwriteEntry(TESSDATA_SHAPE_TABLE, shapetable.data(),
                       static_cast<int>(shapetable.size()));
  }
  return mgr.SaveFile((dir + "/eng.traineddata").c_str(), nullptr);
}

// Returns whether Classify::ReadIntTemplates accepts the given component.
bool ReadsInttemp(const std::vector<char> &inttemp) {
  Classify classifier;
  TFile fp;
  fp.Open(inttemp.data(), inttemp.size());
  INT_TEMPLATES_STRUCT *templates = classifier.ReadIntTemplates(&fp, true);
  const bool accepted = templates != nullptr;
  delete templates;
  return accepted;
}

class IntprotoTest : public testing::Test {
protected:
  void SetUp() override {
    dir_ = CreateTempDir("tess_intproto_test_");
    ASSERT_FALSE(dir_.empty());
  }
  void TearDown() override {
    RemoveTempDir(dir_);
  }
  // Expects the legacy engine to reject the corrupted traineddata
  // gracefully (init failure) instead of corrupting memory.
  void ExpectInitFails(const std::vector<char> &inttemp,
                       const std::vector<char> &shapetable = {}) {
    ASSERT_TRUE(WriteCorruptTraineddata(dir_, inttemp, shapetable));
    tesseract::TessBaseAPI api;
    EXPECT_EQ(api.Init(dir_.c_str(), "eng", tesseract::OEM_TESSERACT_ONLY), -1);
  }
  std::string dir_;
};

// NumClassPruners exceeds MAX_NUM_CLASS_PRUNERS: the pruner-read loop would
// write past the end of INT_TEMPLATES_STRUCT::ClassPruners[].
TEST_F(IntprotoTest, RejectsTooManyClassPruners) {
  ExpectInitFails(MakeInttemp(-5, MAX_NUM_CLASS_PRUNERS + 1, 0, 1));
}

// NumClasses exceeds MAX_NUM_CLASSES: the class-read loop would write past
// the end of INT_TEMPLATES_STRUCT::Class[].
TEST_F(IntprotoTest, RejectsTooManyClasses) {
  ExpectInitFails(MakeInttemp(-5, 0, MAX_NUM_CLASSES + 1, 1));
}

// A class with NumProtoSets > MAX_NUM_PROTO_SETS: the proto-set loop would
// write past the end of INT_CLASS_STRUCT::ProtoSets[].
TEST_F(IntprotoTest, RejectsTooManyProtoSets) {
  ExpectInitFails(MakeInttemp(-5, 1, 1, 1, MAX_NUM_PROTO_SETS + 1));
}

// A class with more protos than its proto sets hold: ProtoLengths and
// ProtoSets[] are sized from NumProtoSets, but the adaption code
// (IntegerMatcher::FindGoodProtos, AddIntProto) indexes them by proto id up
// to NumProtos.
TEST_F(IntprotoTest, RejectsMoreProtosThanProtoSetsHold) {
  ExpectInitFails(MakeInttemp(-5, 1, 1, 1, 0, 1));
  ExpectInitFails(MakeInttemp(-5, 1, 1, 1, 1, PROTOS_PER_PROTO_SET + 1));
  ExpectInitFails(MakeInttemp(-5, 1, 1, 1, 1, MAX_NUM_PROTOS));
  EXPECT_FALSE(ReadsInttemp(MakeInttempWithProtos(PROTOS_PER_PROTO_SET + 1, 1)));
}

// A class that uses every place of its proto sets must still be accepted.
TEST_F(IntprotoTest, AcceptsFullProtoSets) {
  EXPECT_TRUE(ReadsInttemp(MakeInttempWithProtos(0, 0)));
  EXPECT_TRUE(ReadsInttemp(MakeInttempWithProtos(PROTOS_PER_PROTO_SET, 1)));
  EXPECT_TRUE(ReadsInttemp(MakeInttempWithProtos(MAX_NUM_PROTOS, MAX_NUM_PROTO_SETS)));
}

// ClassPruner sizes its arrays from NumClasses, but writes scores for each
// class pruner, so there must be as many as the classes need.
TEST_F(IntprotoTest, RejectsWrongNumberOfClassPruners) {
  EXPECT_TRUE(ReadsInttemp(MakeInttempWithProtos(0, 0, 1)));
  EXPECT_FALSE(ReadsInttemp(MakeInttempWithProtos(0, 0, 0)));
  EXPECT_FALSE(ReadsInttemp(MakeInttempWithProtos(0, 0, 2)));
  EXPECT_FALSE(ReadsInttemp(MakeInttempWithProtos(0, 0, 100)));
}

// The class pruners of a version 1 inttemp are converted from class indexes
// to class ids. One more can be needed for the additional class 0.
TEST_F(IntprotoTest, ConvertsClassPrunersOfOldVersion) {
  for (uint32_t num_classes : {1, 31, 32}) {
    std::vector<int32_t> class_ids(num_classes);
    std::iota(class_ids.begin(), class_ids.end(), 1);
    const auto inttemp = MakeLegacyInttemp(-1, num_classes, num_classes + 1, class_ids);
    Classify classifier;
    TFile fp;
    ASSERT_TRUE(fp.Open(inttemp.data(), inttemp.size()));
    INT_TEMPLATES_STRUCT *templates = classifier.ReadIntTemplates(&fp, true);
    ASSERT_NE(templates, nullptr);
    EXPECT_EQ(templates->NumClasses, num_classes + 1);
    EXPECT_EQ(templates->NumClassPruners, num_classes / CLASSES_PER_CP + 1);
    delete templates;
  }
}

// A class with more configs than its font set has entries: each config of a
// matched class is mapped to a font or shape by its index in the font set
// (Classify::ClassAndConfigIDToFontOrShapeID).
TEST_F(IntprotoTest, RejectsMoreConfigsThanFontSetEntries) {
  EXPECT_FALSE(ReadsInttemp(MakeInttempWithFontSet(1, 0, 0)));
  EXPECT_FALSE(ReadsInttemp(MakeInttempWithFontSet(3, 0, 2)));
  EXPECT_FALSE(ReadsInttemp(MakeInttempWithFontSet(MAX_NUM_CONFIGS, 0, MAX_NUM_CONFIGS - 1)));
  ExpectInitFails(MakeInttempWithFontSet(3, 0, 2));
}

// A class with a font set id which is not in the font set table.
TEST_F(IntprotoTest, RejectsFontSetIdOutOfRange) {
  EXPECT_FALSE(ReadsInttemp(MakeInttempWithFontSet(0, 1, 0)));
  EXPECT_FALSE(ReadsInttemp(MakeInttempWithFontSet(2, 1, 2)));
  EXPECT_FALSE(ReadsInttemp(MakeInttempWithFontSet(0, -1, 0)));
}

// A class with a font set entry for each of its configs must still be
// accepted.
TEST_F(IntprotoTest, AcceptsConfigsWithinFontSet) {
  EXPECT_TRUE(ReadsInttemp(MakeInttempWithFontSet(0, 0, 0)));
  EXPECT_TRUE(ReadsInttemp(MakeInttempWithFontSet(2, 0, 2)));
  EXPECT_TRUE(ReadsInttemp(MakeInttempWithFontSet(2, 0, 3)));
  EXPECT_TRUE(ReadsInttemp(MakeInttempWithFontSet(MAX_NUM_CONFIGS, 0, MAX_NUM_CONFIGS)));
}

// A shape table is a list of shapes, each with a byte which says whether the
// shape is present. An absent shape is a null pointer in memory, which the
// classifier cannot use, so a model with such a shape table is rejected.
TEST_F(IntprotoTest, RejectsShapeTableWithAbsentShape) {
  // A valid inttemp, so that the shape table is the only reason to fail.
  const std::vector<char> inttemp = MakeInttempWithFontSet(0, 0, 0);
  ASSERT_TRUE(ReadsInttemp(inttemp));
  // One shape, which is absent.
  ExpectInitFails(inttemp, {1, 0, 0, 0, 0});
  // An absent shape after a shape without unichars.
  ExpectInitFails(inttemp, {2, 0, 0, 0, /* present */ 1, /* sorted */ 0,
                            /* no unichars */ 0, 0, 0, 0, /* absent */ 0});
}

// A class with NumConfigs > MAX_NUM_CONFIGS: the integer matcher uses it as
// a loop bound over MAX_NUM_CONFIGS-sized arrays. Checked in both the current
// layout and the version 3 layout, which stores a fixed number of
// ConfigLengths and so used to bypass the check.
TEST_F(IntprotoTest, RejectsTooManyConfigs) {
  ExpectInitFails(MakeInttemp(-5, 0, 1, 1, 0, 0, MAX_NUM_CONFIGS + 1));
}

TEST_F(IntprotoTest, RejectsTooManyConfigsInOldFormat) {
  ExpectInitFails(MakeInttemp(-3, 0, 1, 1, 0, 0, MAX_NUM_CONFIGS + 1));
}

// unicharset_size exceeds MAX_NUM_CLASSES: the version < 2 class-id-index
// read would write past the end of IndexFor[].
TEST_F(IntprotoTest, RejectsTooLargeUnicharsetSize) {
  ExpectInitFails(MakeInttemp(-1, 0, 0, MAX_NUM_CLASSES + 1));
}

// A version 1 inttemp whose ClassIdFor[] carries a negative class id. The
// max_class_id upper-bound check can never fire for a negative id, so it
// must be rejected by the individual LegalClassId check before it indexes
// Class[].
TEST_F(IntprotoTest, RejectsNegativeClassId) {
  ExpectInitFails(MakeLegacyInttemp(-1, 1, 2, {static_cast<int32_t>(-30000)}));
}

// Same, with a class id at exactly MAX_NUM_CLASSES: above the legal range,
// but still a positive value.
TEST_F(IntprotoTest, RejectsTooLargeClassId) {
  ExpectInitFails(MakeLegacyInttemp(-1, 1, 2, {MAX_NUM_CLASSES}));
}

// The class ids of a version 1 inttemp can have any order, but each id from 1
// to NumClasses must occur exactly once. Other ids ended the process.
TEST_F(IntprotoTest, RejectsNonContiguousClassIds) {
  EXPECT_TRUE(ReadsInttemp(MakeLegacyInttemp(-1, 1, 2, {1})));
  EXPECT_TRUE(ReadsInttemp(MakeLegacyInttemp(-1, 3, 4, {2, 3, 1})));
  EXPECT_FALSE(ReadsInttemp(MakeLegacyInttemp(-1, 3, 4, {1, 2, 4})));
  EXPECT_FALSE(ReadsInttemp(MakeLegacyInttemp(-1, 3, 4, {1, 2, 2})));
  ExpectInitFails(MakeLegacyInttemp(-1, 1, 2, {2}));
}

// A component which ends early must be rejected: the memory which a short
// read should have filled is not initialized. Nothing follows the classes in
// version 3, so only the short read itself tells there.
TEST_F(IntprotoTest, RejectsTruncatedInttemp) {
  for (const auto &complete : {MakeInttempWithProtos(1, 1), MakeInttempWithFontSet(2, 0, 2)}) {
    ASSERT_TRUE(ReadsInttemp(complete));
    const size_t pruner_begin = 4 * sizeof(uint32_t);
    const size_t pruner_end = pruner_begin + sizeof(CLASS_PRUNER_STRUCT);
    std::vector<char> inttemp = complete;
    for (size_t size = complete.size() - 1; size > 0; --size) {
      inttemp.resize(size);
      EXPECT_FALSE(ReadsInttemp(inttemp)) << "size " << size << " of " << complete.size();
      // The class pruner is large and uniform: a cut every 1000 bytes is
      // enough there, every cut elsewhere.
      if (size > pruner_begin + 1000 && size <= pruner_end) {
        size -= 999;
      }
    }
  }
}

} // namespace
} // namespace tesseract
