///////////////////////////////////////////////////////////////////////
// File:        adaptive_test.cc
// Description: Tests for reading and writing adapted templates:
//              ReadAdaptedClass and ReadAdaptedTemplates reject a corrupt
//              record without passing file-controlled pointers to the
//              destructor (which unconditionally deletes the Config[]
//              entries and walks the TempProtos list), for both the Temp
//              and Perm Config[] union branches. Reading keeps the font
//              tables of the classifier and maps the font ids of the
//              adapted configs to them, and adapted templates can be
//              saved, read back and saved again.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
//
///////////////////////////////////////////////////////////////////////

#include "include_gunit.h"

#include "adaptive.h" // for ADAPT_CLASS_STRUCT, ReadAdaptedClass
#include "bitvec.h"   // for WordsInVectorOfSize
#include "classify.h" // for Classify (ReadAdaptedTemplates)
#include "fontinfo.h" // for FontInfo, FontSet
#include "intproto.h" // for INT_TEMPLATES_STRUCT, AddIntProto, AddIntConfig
#include "oldlist.h"  // for push
#include "serialis.h" // for TFile

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace tesseract {
namespace {

// Builds a single ADAPT_CLASS_STRUCT record for ReadAdaptedClass:
//   [ADAPT_CLASS_STRUCT raw] [PermProtos bitvector] [PermConfigs bitvector]
//   [int32 NumTempProtos] [int32 NumConfigs]
// All bytes of the struct are set to a non-null fill value so that the
// pointer-bearing members (TempProtos, Config[]) hold file-controlled
// pointers. NumConfigs controls how many Config[] entries are filled with
// real (nullptr) allocations, and perm_configs controls which slots the file
// marks permanent.
std::vector<char> MakeAdaptedClassRecord(int32_t num_temp_protos, int32_t num_configs,
                                         uint8_t fill, const std::vector<uint32_t> &perm_configs) {
  std::vector<char> data(sizeof(ADAPT_CLASS_STRUCT), static_cast<char>(fill));
  ADAPT_CLASS_STRUCT layout;
  const auto *base = reinterpret_cast<const char *>(&layout);
  data[reinterpret_cast<const char *>(&layout.NumPermConfigs) - base] = 0;
  data[reinterpret_cast<const char *>(&layout.MaxNumTimesSeen) - base] = 0;
  // PermProtos and PermConfigs are reallocated by ReadAdaptedClass, so their
  // initial (file) values are irrelevant; leave them as the fill value.
  auto append = [&data](const void *p, size_t n) {
    const char *b = static_cast<const char *>(p);
    data.insert(data.end(), b, b + n);
  };
  std::vector<uint32_t> perm_protos(WordsInVectorOfSize(MAX_NUM_PROTOS), 0);
  append(perm_protos.data(), perm_protos.size() * sizeof(uint32_t));
  append(perm_configs.data(), perm_configs.size() * sizeof(uint32_t));
  append(&num_temp_protos, sizeof(int32_t));
  append(&num_configs, sizeof(int32_t));
  return data;
}

// Appends a permanent config without ambiguities and with the given font id
// as WritePermConfig writes it.
void AppendPermConfig(int32_t font_id, std::vector<char> *record) {
  record->push_back(0); // NumAmbigs
  const char *b = reinterpret_cast<const char *>(&font_id);
  record->insert(record->end(), b, b + sizeof(font_id));
}

// Appends a temporary config without protos and with the given font id as
// WriteTempConfig writes it.
void AppendTempConfig(int32_t font_id, std::vector<char> *record) {
  TEMP_CONFIG_STRUCT config(0, font_id);
  // No words of the proto bit vector follow the struct in the record.
  config.ProtoVectorSize = 0;
  const char *b = reinterpret_cast<const char *>(&config);
  record->insert(record->end(), b, b + sizeof(config));
}

class ReadAdaptedClassTest : public testing::Test {
 protected:
  // Runs ReadAdaptedClass on the given record. The point is that every exit
  // path destructs the class cleanly, which ASan verifies; a file-controlled
  // pointer reaching the destructor aborts the process.
  ADAPT_CLASS_STRUCT *Read(const std::vector<char> &record) {
    TFile fp;
    fp.Open(record.data(), record.size());
    if (fp.RemainingBytes() != record.size()) {
      return nullptr;
    }
    return ReadAdaptedClass(&fp);
  }
};

// Success path with no configs: every Config[] entry is a file-controlled
// pointer, and TempProtos is a file-controlled (bogus) list. The destructor
// must not delete them.
TEST_F(ReadAdaptedClassTest, SuccessPathDoesNotDeleteFilePointers) {
  std::vector<uint32_t> perm_configs(WordsInVectorOfSize(MAX_NUM_CONFIGS), 0);
  auto record = MakeAdaptedClassRecord(/*num_temp_protos=*/0, /*num_configs=*/0, /*fill=*/0x42,
                                       perm_configs);
  ADAPT_CLASS_STRUCT *Class = Read(record);
  EXPECT_NE(Class, nullptr);
  // Destroying the class must not delete the file-controlled Config[]
  // entries nor walk the file-controlled TempProtos list.
  delete Class;
}

// First reject path: NumTempProtos is negative, so the class is deleted
// before TempProtos is ever reset. The file-controlled TempProtos list
// must not be walked by the destructor.
TEST_F(ReadAdaptedClassTest, RejectPathDoesNotWalkFileTempProtos) {
  std::vector<uint32_t> perm_configs(WordsInVectorOfSize(MAX_NUM_CONFIGS), 0);
  auto record = MakeAdaptedClassRecord(/*num_temp_protos=*/-1, /*num_configs=*/0, /*fill=*/0x42,
                                       perm_configs);
  ADAPT_CLASS_STRUCT *Class = Read(record);
  EXPECT_EQ(Class, nullptr);
}

// Success path where the file marks every config permanent but loads none
// (NumConfigs = 0). The destructor takes the Perm branch for all 64 slots
// the load loop never filled, so it must read the (aliased, nulled) Perm
// member rather than delete a file-controlled pointer.
TEST_F(ReadAdaptedClassTest, PermBranchDoesNotDeleteFilePointers) {
  std::vector<uint32_t> perm_configs(WordsInVectorOfSize(MAX_NUM_CONFIGS), 0xFFFFFFFF);
  auto record = MakeAdaptedClassRecord(/*num_temp_protos=*/0, /*num_configs=*/0, /*fill=*/0x42,
                                       perm_configs);
  ADAPT_CLASS_STRUCT *Class = Read(record);
  EXPECT_NE(Class, nullptr);
  delete Class;
}

// The font ids of the configs index the font table of the classifier which
// saved the class. With a map they become the ids of the same fonts in the
// current classifier, or unknown for a font which it does not have and for
// an id which the saved table did not have. Without a map they are kept.
TEST_F(ReadAdaptedClassTest, MapsFontIdsOfConfigs) {
  // The first six configs are permanent, the next six are temporary.
  std::vector<uint32_t> perm_configs(WordsInVectorOfSize(MAX_NUM_CONFIGS), 0);
  perm_configs[0] = 0x3F;
  const int32_t saved_ids[] = {0, 1, 2, 3, kUnknownFontinfoId, kBlankFontinfoId};
  const int kNumIds = sizeof(saved_ids) / sizeof(saved_ids[0]);
  auto record = MakeAdaptedClassRecord(/*num_temp_protos=*/0, /*num_configs=*/2 * kNumIds,
                                       /*fill=*/0x42, perm_configs);
  for (int32_t id : saved_ids) {
    AppendPermConfig(id, &record);
  }
  for (int32_t id : saved_ids) {
    AppendTempConfig(id, &record);
  }
  // The saved table had three fonts: the second is unknown here, and the
  // saved id 3 is beyond that table.
  const std::vector<int> font_id_map = {7, kUnknownFontinfoId, 0};
  const int32_t mapped_ids[] = {7, kUnknownFontinfoId, 0,
                                kUnknownFontinfoId, kUnknownFontinfoId, kBlankFontinfoId};
  for (const std::vector<int> *map : {&font_id_map, static_cast<const std::vector<int> *>(nullptr)}) {
    TFile fp;
    ASSERT_TRUE(fp.Open(record.data(), record.size()));
    ADAPT_CLASS_STRUCT *Class = ReadAdaptedClass(&fp, map);
    ASSERT_NE(Class, nullptr);
    EXPECT_EQ(fp.RemainingBytes(), 0u);
    const int32_t *expected = map != nullptr ? mapped_ids : saved_ids;
    for (int i = 0; i < kNumIds; i++) {
      EXPECT_EQ(Class->Config[i].Perm->FontinfoId, expected[i]) << i;
      EXPECT_EQ(Class->Config[kNumIds + i].Temp->FontinfoId, expected[i]) << i;
    }
    delete Class;
  }
}

// ReadAdaptedTemplates has the same one-line-too-late reset: a truncated
// ADAPT_TEMPLATES_STRUCT record takes the FRead != 1 reject path with
// Templates->Templates (offset 0) still holding file bytes, and the Class[]
// reset loop sits below that branch. ~ADAPT_TEMPLATES_STRUCT reads
// Templates->NumClasses through the file-sourced pointer, so the record must
// be neutralised before the destructor runs.
class ReadAdaptedTemplatesTest : public testing::Test {
 protected:
  // A truncated record: the whole struct is fill, with the first word set to
  // a non-null pointer so the destructor's Templates != nullptr check is true
  // and it reads (Templates)->NumClasses through it. Shorter than the struct
  // size, so FRead copies fewer than sizeof and returns != 1.
  std::vector<char> MakeTruncatedRecord(uint8_t fill, uint64_t first_word) {
    std::vector<char> data(sizeof(ADAPT_TEMPLATES_STRUCT), static_cast<char>(fill));
    std::memcpy(data.data(), &first_word, sizeof(uint64_t));
    data.resize(64); // smaller than sizeof(ADAPT_TEMPLATES_STRUCT) -> FRead != 1
    return data;
  }

  // Pre-adapted templates as Classify::WriteAdaptedTemplates writes them for
  // an empty unicharset: the raw ADAPT_TEMPLATES_STRUCT, then integer
  // templates in the current (version -5) layout without class pruners and
  // classes, followed by their font tables: one font "F" without spacing
  // info and one font set which holds only font_id.
  std::vector<char> MakeRecordWithFontTables(int32_t font_id) {
    std::vector<char> data(sizeof(ADAPT_TEMPLATES_STRUCT), 0);
    auto append = [&data](const void *p, size_t n) {
      const char *b = static_cast<const char *>(p);
      data.insert(data.end(), b, b + n);
    };
    // unicharset size, version id, NumClassPruners, NumClasses
    const int32_t header[] = {0, -5, 0, 0};
    // size_reserved_ and size_used_ of a table with one entry
    const int32_t one_entry[] = {1, 1};
    const int32_t name_size = 1;
    const uint32_t properties = 0;
    const uint32_t num_spacings = 0;
    const uint32_t font_set_size = 1;
    append(header, sizeof(header));
    append(one_entry, sizeof(one_entry)); // the fonts
    append(&name_size, sizeof(name_size));
    append("F", name_size);
    append(&properties, sizeof(properties));
    append(one_entry, sizeof(one_entry)); // the spacing info of the fonts
    append(&num_spacings, sizeof(num_spacings));
    append(one_entry, sizeof(one_entry)); // the font sets
    append(&font_set_size, sizeof(font_set_size));
    append(&font_id, sizeof(font_id));
    return data;
  }

  Classify classifier_;
};

// A short record with a non-null first word must be rejected cleanly, not
// crash the destructor on the file-sourced Templates pointer.
TEST_F(ReadAdaptedTemplatesTest, RejectPathDoesNotReadFilePointer) {
  auto record = MakeTruncatedRecord(/*fill=*/0x45, /*first_word=*/0x4545454545454540ULL);
  TFile fp;
  ASSERT_TRUE(fp.Open(record.data(), record.size()));
  EXPECT_EQ(classifier_.ReadAdaptedTemplates(&fp), nullptr);
}

// The integer templates in a pre-adapted templates file end with a copy of
// the font tables. The classes of the pre-trained templates index the font
// sets of the classifier, and the ids in those sets index its font table or
// shape table without further checks (Classify::ComputeCharNormArrays), so
// the tables from the file must be skipped and must not replace them.
TEST_F(ReadAdaptedTemplatesTest, KeepsFontTablesOfClassifier) {
  const FontSet font_set_of_model = {3};
  classifier_.get_fontset_table().push_back(font_set_of_model);
  auto record = MakeRecordWithFontTables(/*font_id=*/1000);
  TFile fp;
  ASSERT_TRUE(fp.Open(record.data(), record.size()));
  ADAPT_TEMPLATES_STRUCT *templates = classifier_.ReadAdaptedTemplates(&fp);
  ASSERT_NE(templates, nullptr);
  delete templates;
  EXPECT_EQ(fp.RemainingBytes(), 0u);
  EXPECT_EQ(classifier_.get_fontinfo_table().size(), 0);
  ASSERT_EQ(classifier_.get_fontset_table().size(), 1);
  EXPECT_EQ(classifier_.get_fontset_table().at(0), font_set_of_model);
}

// The font ids of the adapted configs index the font table in the file, so
// ReadIntTemplates returns for each of its fonts the id of the font with
// the same name in the classifier.
TEST_F(ReadAdaptedTemplatesTest, MapsFontsOfFileToFontsOfClassifier) {
  auto record = MakeRecordWithFontTables(/*font_id=*/0);
  const char *templates_data = record.data() + sizeof(ADAPT_TEMPLATES_STRUCT);
  const size_t templates_size = record.size() - sizeof(ADAPT_TEMPLATES_STRUCT);
  std::vector<int> font_id_map = {5};
  // The classifier has no font "F".
  for (const char *name : {"E", "G"}) {
    FontInfo font;
    font.name = new char[2]{name[0], '\0'};
    classifier_.get_fontinfo_table().push_back(font);
  }
  {
    TFile fp;
    ASSERT_TRUE(fp.Open(templates_data, templates_size));
    INT_TEMPLATES_STRUCT *templates = classifier_.ReadIntTemplates(&fp, false, &font_id_map);
    ASSERT_NE(templates, nullptr);
    delete templates;
    EXPECT_EQ(font_id_map, std::vector<int>({kUnknownFontinfoId}));
  }
  // Now it has, with the id 2.
  FontInfo font;
  font.name = new char[2]{'F', '\0'};
  classifier_.get_fontinfo_table().push_back(font);
  TFile fp;
  ASSERT_TRUE(fp.Open(templates_data, templates_size));
  INT_TEMPLATES_STRUCT *templates = classifier_.ReadIntTemplates(&fp, false, &font_id_map);
  ASSERT_NE(templates, nullptr);
  delete templates;
  EXPECT_EQ(font_id_map, std::vector<int>({2}));
  EXPECT_EQ(classifier_.get_fontinfo_table().size(), 3);
}

// Integer templates before version 4 have no font tables, so the font ids
// of the adapted configs in such a file are ids of the classifier's fonts
// and are kept.
TEST_F(ReadAdaptedTemplatesTest, KeepsFontIdsOfFileWithoutFontTables) {
  // unicharset size, version id, NumClassPruners, NumClasses
  const int32_t header[] = {0, -3, 0, 0};
  const char *b = reinterpret_cast<const char *>(header);
  const std::vector<char> record(b, b + sizeof(header));
  for (const char *name : {"E", "F"}) {
    FontInfo font;
    font.name = new char[2]{name[0], '\0'};
    classifier_.get_fontinfo_table().push_back(font);
  }
  std::vector<int> font_id_map = {5};
  TFile fp;
  ASSERT_TRUE(fp.Open(record.data(), record.size()));
  INT_TEMPLATES_STRUCT *templates = classifier_.ReadIntTemplates(&fp, false, &font_id_map);
  ASSERT_NE(templates, nullptr);
  delete templates;
  EXPECT_EQ(fp.RemainingBytes(), 0u);
  EXPECT_EQ(font_id_map, std::vector<int>({0, 1}));
  EXPECT_EQ(classifier_.get_fontinfo_table().size(), 2);
}

// Adapted classes have no font set: the fonts of their configs are in the
// configs. WriteAdaptedTemplates (classify_save_adapted_templates) aborted
// for a class with an adapted config, because WriteIntTemplates compared its
// number of configs with the size of font set 0 of the model.
class WriteAdaptedTemplatesTest : public testing::Test {
 protected:
  void SetUp() override {
    for (const char *unichar : {"a", "b", "c"}) {
      classifier_.unicharset.unichar_insert(unichar);
    }
    // The model has two fonts and a font set with three entries.
    for (const char *name : {"E", "F"}) {
      FontInfo font;
      font.name = new char[2]{name[0], '\0'};
      classifier_.get_fontinfo_table().push_back(font);
    }
    const FontSet font_set_of_model = {0, 1, 1};
    classifier_.get_fontset_table().push_back(font_set_of_model);
  }

  // Adapts the given class the way Classify::InitAdaptedClass does: one
  // temporary proto which belongs to one temporary config.
  void Adapt(ADAPT_TEMPLATES_STRUCT *templates, int class_id, int fontinfo_id) {
    INT_CLASS_STRUCT *int_class = templates->Templates->Class[class_id];
    ADAPT_CLASS_STRUCT *adapted_class = templates->Class[class_id];
    const int proto_id = AddIntProto(int_class);
    auto *temp_proto = new TEMP_PROTO_STRUCT();
    temp_proto->ProtoId = proto_id;
    adapted_class->TempProtos = push(adapted_class->TempProtos, temp_proto);
    const int config_id = AddIntConfig(int_class);
    auto *config = new TEMP_CONFIG_STRUCT(proto_id, fontinfo_id);
    SET_BIT(config->Protos, proto_id);
    TempConfigFor(adapted_class, config_id) = config;
  }

  // Returns the bytes which WriteAdaptedTemplates writes for the templates.
  std::vector<char> Write(ADAPT_TEMPLATES_STRUCT *templates) {
    std::vector<char> data;
    std::unique_ptr<FILE, int (*)(FILE *)> stream(tmpfile(), &fclose);
    FILE *fp = stream.get();
    if (fp != nullptr) {
      classifier_.WriteAdaptedTemplates(fp, templates);
      const long size = ftell(fp);
      if (size <= 0) {
        return data;
      }
      data.resize(size);
      rewind(fp);
      if (fread(data.data(), 1, data.size(), fp) != data.size()) {
        data.clear();
      }
    }
    return data;
  }

  // Checks the adapted class 1 of the templates which were read back.
  void ExpectAdaptedClass(const ADAPT_TEMPLATES_STRUCT *templates) {
    ASSERT_EQ(templates->Templates->NumClasses, classifier_.unicharset.size());
    EXPECT_EQ(templates->Templates->Class[0]->NumConfigs, 0);
    EXPECT_EQ(templates->Templates->Class[1]->NumConfigs, 1);
    EXPECT_EQ(templates->Templates->Class[1]->NumProtos, 1);
    for (unsigned i = 0; i < templates->Templates->NumClasses; i++) {
      EXPECT_EQ(templates->Templates->Class[i]->font_set_id, -1) << i;
    }
    const TEMP_CONFIG_STRUCT *config = TempConfigFor(templates->Class[1], 0);
    ASSERT_NE(config, nullptr);
    EXPECT_EQ(config->FontinfoId, 1);
  }

  Classify classifier_;
};

// Templates with an adapted class are saved, read back and saved again.
TEST_F(WriteAdaptedTemplatesTest, SavesAndReadsAdaptedClass) {
  ADAPT_TEMPLATES_STRUCT *templates = classifier_.NewAdaptedTemplates();
  ASSERT_NE(templates, nullptr);
  Adapt(templates, /*class_id=*/1, /*fontinfo_id=*/1);
  std::vector<char> data = Write(templates);
  delete templates;
  ASSERT_FALSE(data.empty());

  TFile fp;
  ASSERT_TRUE(fp.Open(data.data(), data.size()));
  templates = classifier_.ReadAdaptedTemplates(&fp);
  ASSERT_NE(templates, nullptr);
  EXPECT_EQ(fp.RemainingBytes(), 0u);
  ExpectAdaptedClass(templates);
  std::vector<char> data2 = Write(templates);
  delete templates;
  EXPECT_EQ(data.size(), data2.size());
}

// Older versions saved the adapted classes with the id of a font set of the
// model. It is ignored, so that the templates can be saved again, also with
// a model whose font sets and fonts are different.
TEST_F(WriteAdaptedTemplatesTest, IgnoresSavedFontSetId) {
  ADAPT_TEMPLATES_STRUCT *templates = classifier_.NewAdaptedTemplates();
  ASSERT_NE(templates, nullptr);
  Adapt(templates, /*class_id=*/1, /*fontinfo_id=*/1);
  // A font set with one entry for the one config of class 1.
  const FontSet font_set = {0};
  templates->Templates->Class[1]->font_set_id = classifier_.get_fontset_table().push_back(font_set);
  ASSERT_EQ(templates->Templates->Class[1]->font_set_id, 1);
  std::vector<char> data = Write(templates);
  delete templates;
  ASSERT_FALSE(data.empty());

  // Another model: it has only font set 0, and the font "F" has the id 0.
  Classify other;
  for (const char *unichar : {"a", "b", "c"}) {
    other.unicharset.unichar_insert(unichar);
  }
  FontInfo font;
  font.name = new char[2]{'F', '\0'};
  other.get_fontinfo_table().push_back(font);
  const FontSet font_set_of_other = {0, 0, 0};
  other.get_fontset_table().push_back(font_set_of_other);
  TFile fp;
  ASSERT_TRUE(fp.Open(data.data(), data.size()));
  templates = other.ReadAdaptedTemplates(&fp);
  ASSERT_NE(templates, nullptr);
  EXPECT_EQ(templates->Templates->Class[1]->font_set_id, -1);
  const TEMP_CONFIG_STRUCT *config = TempConfigFor(templates->Class[1], 0);
  ASSERT_NE(config, nullptr);
  EXPECT_EQ(config->FontinfoId, 0);
  std::unique_ptr<FILE, int (*)(FILE *)> stream(tmpfile(), &fclose);
  ASSERT_NE(stream.get(), nullptr);
  other.WriteAdaptedTemplates(stream.get(), templates);
  EXPECT_GT(ftell(stream.get()), 0);
  delete templates;
}

} // namespace
} // namespace tesseract
