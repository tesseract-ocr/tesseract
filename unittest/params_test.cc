// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include <cstdint> // for int32_t
#include <cstring>  // for strcmp
#include <string>   // for std::string
#include <vector>   // for std::vector

#include "include_gunit.h"
#include "langconfig.h"
#include "params.h"
#include "serialis.h" // for TFile

namespace tesseract {

namespace {

std::vector<std::string> g_filtered_names;

// Filter used by the ReadParamsFromFp tests: records every name the parser
// asks about and allows only the four member parameters of ParamsTest.
bool AllowTestParams(const char *name) {
  g_filtered_names.emplace_back(name);
  return strcmp(name, "test_int") == 0 || strcmp(name, "test_bool") == 0 ||
         strcmp(name, "test_string") == 0 || strcmp(name, "test_double") == 0;
}

} // namespace

// A set of member parameters of all four types, with a parameter which
// has to be set before the initialization and a debug parameter.
class ParamsTest : public testing::Test {
protected:
  ParamsVectors vectors_;
  IntParam int_param_{7, "test_int", "An integer", false, &vectors_};
  BoolParam bool_param_{true, "test_bool", "A boolean", false, &vectors_};
  StringParam string_param_{" abc", "test_string", "A string", false, &vectors_};
  DoubleParam double_param_{0.123456789012345, "test_double", "A double", false, &vectors_};
  IntParam init_param_{1, "test_init", "An init parameter", true, &vectors_};
  IntParam debug_param_{2, "test_debug_level", "A debug parameter", false, &vectors_};

  // Writes contents to a temporary config file and opens it for parsing.
  bool OpenConfig(const std::string &contents, TFile *fp) {
    std::string dir = file::MakeTmpdirForTestProgram();
    std::string path = file::JoinPath(dir, "params_test.config");
    if (!file::WriteStringToFile(contents, path)) {
      return false;
    }
    return fp->Open(path.c_str(), nullptr);
  }

  void ChangeAll() {
    int_param_.set_value(-7);
    bool_param_.set_value(false);
    string_param_.set_value("xyz");
    double_param_.set_value(2.5);
    init_param_.set_value(11);
    debug_param_.set_value(12);
  }
};

// The backup restores exactly the saved values, also a string with a
// leading space and a double with more than six significant digits, which
// a config file made by PrintParams does not preserve.
TEST_F(ParamsTest, RestoresSavedValues) {
  ParamsBackup backup;
  ParamUtils::SaveParams(SET_PARAM_CONSTRAINT_NONE, &vectors_, &backup);
  ChangeAll();
  ParamUtils::RestoreParams(backup);
  EXPECT_EQ(7, static_cast<int32_t>(int_param_));
  EXPECT_TRUE(static_cast<bool>(bool_param_));
  EXPECT_STREQ(" abc", string_param_.c_str());
  EXPECT_EQ(0.123456789012345, static_cast<double>(double_param_));
  EXPECT_EQ(1, static_cast<int32_t>(init_param_));
  EXPECT_EQ(2, static_cast<int32_t>(debug_param_));
}

// Only the parameters which satisfy the constraint are saved and restored.
TEST_F(ParamsTest, SavesOnlyParamsWhichSatisfyConstraint) {
  ParamsBackup backup;
  ParamUtils::SaveParams(SET_PARAM_CONSTRAINT_NON_INIT_ONLY, &vectors_, &backup);
  ChangeAll();
  ParamUtils::RestoreParams(backup);
  EXPECT_EQ(7, static_cast<int32_t>(int_param_));
  EXPECT_STREQ(" abc", string_param_.c_str());
  EXPECT_EQ(11, static_cast<int32_t>(init_param_));
  EXPECT_EQ(2, static_cast<int32_t>(debug_param_));

  ParamUtils::SaveParams(SET_PARAM_CONSTRAINT_NONE, &vectors_, &backup);
  ParamsBackup debug_backup;
  ParamUtils::SaveParams(SET_PARAM_CONSTRAINT_DEBUG_ONLY, &vectors_, &debug_backup);
  ChangeAll();
  int_param_.set_value(-8);
  ParamUtils::RestoreParams(debug_backup);
  EXPECT_EQ(-8, static_cast<int32_t>(int_param_));
  EXPECT_FALSE(static_cast<bool>(bool_param_));
  EXPECT_STREQ("xyz", string_param_.c_str());
  EXPECT_EQ(2.5, static_cast<double>(double_param_));
  EXPECT_EQ(11, static_cast<int32_t>(init_param_));
  EXPECT_EQ(2, static_cast<int32_t>(debug_param_));
}

// Saving again replaces the values of an earlier backup.
TEST_F(ParamsTest, SavingAgainReplacesBackup) {
  ParamsBackup backup;
  ParamUtils::SaveParams(SET_PARAM_CONSTRAINT_NONE, &vectors_, &backup);
  const auto num_int_params = backup.int_params.size();
  int_param_.set_value(8);
  ParamUtils::SaveParams(SET_PARAM_CONSTRAINT_NONE, &vectors_, &backup);
  EXPECT_EQ(num_int_params, backup.int_params.size());
  int_param_.set_value(9);
  ParamUtils::RestoreParams(backup);
  EXPECT_EQ(8, static_cast<int32_t>(int_param_));
}

// Without member parameters only the global parameters are saved.
TEST_F(ParamsTest, SavesGlobalParamsWithoutMemberParams) {
  ParamsBackup backup;
  ParamUtils::SaveParams(SET_PARAM_CONSTRAINT_NONE, nullptr, &backup);
  ChangeAll();
  ParamUtils::RestoreParams(backup);
  EXPECT_EQ(-7, static_cast<int32_t>(int_param_));
  EXPECT_STREQ("xyz", string_param_.c_str());
}

// The filter overload skips parameters for which the predicate returns false
// without calling SetParam or reporting an error, and never sees blank or
// comment lines.
TEST_F(ParamsTest, ReadParamsFromFpFiltersNames) {
  g_filtered_names.clear();
  const std::string config =
      "# comment line\n"
      "\n"
      "   \n"
      "  # indented comment\n"
      "test_int 42\n"
      "test_bool false\n"
      "test_string hello\n"
      "test_double 3.5\n"
      "test_debug_level 99\n"
      "unknown_param 1\n";
  TFile fp;
  ASSERT_TRUE(OpenConfig(config, &fp));
  EXPECT_FALSE(ParamUtils::ReadParamsFromFp(SET_PARAM_CONSTRAINT_NONE, &fp, &vectors_,
                                            &AllowTestParams));
  EXPECT_EQ(42, static_cast<int32_t>(int_param_));
  EXPECT_FALSE(static_cast<bool>(bool_param_));
  EXPECT_STREQ("hello", string_param_.c_str());
  EXPECT_EQ(3.5, static_cast<double>(double_param_));
  EXPECT_EQ(1, static_cast<int32_t>(init_param_));
  EXPECT_EQ(2, static_cast<int32_t>(debug_param_));
  ASSERT_EQ(6u, g_filtered_names.size());
  EXPECT_EQ("test_int", g_filtered_names[0]);
  EXPECT_EQ("test_bool", g_filtered_names[1]);
  EXPECT_EQ("test_string", g_filtered_names[2]);
  EXPECT_EQ("test_double", g_filtered_names[3]);
  EXPECT_EQ("test_debug_level", g_filtered_names[4]);
  EXPECT_EQ("unknown_param", g_filtered_names[5]);
}

// The three-argument overload keeps its behavior: it reads every parameter and
// returns true if any of them was not found.
TEST_F(ParamsTest, ReadParamsFromFpWithoutFilter) {
  const std::string config =
      "# comment line\n"
      "\n"
      "test_int 13\n"
      "test_bool false\n"
      "test_string value with spaces\n"
      "test_double 1.25\n";
  TFile fp;
  ASSERT_TRUE(OpenConfig(config, &fp));
  EXPECT_FALSE(ParamUtils::ReadParamsFromFp(SET_PARAM_CONSTRAINT_NONE, &fp, &vectors_));
  EXPECT_EQ(13, static_cast<int32_t>(int_param_));
  EXPECT_FALSE(static_cast<bool>(bool_param_));
  EXPECT_STREQ("value with spaces", string_param_.c_str());
  EXPECT_EQ(1.25, static_cast<double>(double_param_));
}

// Without a filter an unknown parameter is reported as an error.
TEST_F(ParamsTest, ReadParamsFromFpReportsUnknownParameterWithoutFilter) {
  TFile fp;
  ASSERT_TRUE(OpenConfig("no_such_param 1\n", &fp));
  EXPECT_TRUE(ParamUtils::ReadParamsFromFp(SET_PARAM_CONSTRAINT_NONE, &fp, &vectors_));
  EXPECT_EQ(7, static_cast<int32_t>(int_param_));
}

// Tests for what a traineddata lang.config is allowed to set and how its
// string values are validated.
class LangConfigTest : public testing::Test {};

// Only the parameters set by official langdata configs are allowed.
TEST_F(LangConfigTest, AllowsOnlyOfficialLangdataParams) {
  EXPECT_TRUE(IsAllowedLangConfigParam("allow_blob_division"));
  EXPECT_TRUE(IsAllowedLangConfigParam("enable_new_segsearch"));
  EXPECT_TRUE(IsAllowedLangConfigParam("language_model_penalty_case"));
  EXPECT_TRUE(IsAllowedLangConfigParam("tessedit_char_whitelist"));
  EXPECT_TRUE(IsAllowedLangConfigParam("tessedit_load_sublangs"));
  EXPECT_TRUE(IsAllowedLangConfigParam("textord_space_size_is_variable"));
  EXPECT_TRUE(IsAllowedLangConfigParam("tosp_use_pre_chopping"));
  EXPECT_TRUE(IsAllowedLangConfigParam("user_words_suffix"));
  EXPECT_FALSE(IsAllowedLangConfigParam("debug_file"));
  EXPECT_FALSE(IsAllowedLangConfigParam("tessedit_write_params_to_file"));
  EXPECT_FALSE(IsAllowedLangConfigParam("output_ambig_words_file"));
  EXPECT_FALSE(IsAllowedLangConfigParam("tessedit_ambigs_training"));
  EXPECT_FALSE(IsAllowedLangConfigParam("tessedit_write_images"));
  EXPECT_FALSE(IsAllowedLangConfigParam("classify_save_adapted_templates"));
  EXPECT_FALSE(IsAllowedLangConfigParam("save_doc_words"));
  EXPECT_FALSE(IsAllowedLangConfigParam("equationdetect_save_txt"));
  EXPECT_FALSE(IsAllowedLangConfigParam("user_words_file"));
  EXPECT_FALSE(IsAllowedLangConfigParam("user_patterns_file"));
  EXPECT_FALSE(IsAllowedLangConfigParam("curl_cookiefile"));
  EXPECT_FALSE(IsAllowedLangConfigParam("load_system_dawg"));
  EXPECT_FALSE(IsAllowedLangConfigParam(""));
  EXPECT_FALSE(IsAllowedLangConfigParam("tessedit_char_white"));
  EXPECT_FALSE(IsAllowedLangConfigParam("user_words_suffix2"));
}

// Sublanguage lists are split the same way as ParseLanguageString splits them
// and every language code has to be a safe token.
TEST_F(LangConfigTest, ValidatesSublangs) {
  EXPECT_TRUE(IsValidLangConfigSublangs(""));
  EXPECT_TRUE(IsValidLangConfigSublangs("eng"));
  EXPECT_TRUE(IsValidLangConfigSublangs("aze+aze_cyrl+chi_sim_vert+chi_tra_vert+grc"));
  EXPECT_TRUE(IsValidLangConfigSublangs("jpn_vert+srp_latn+uzb_cyrl+~chi_tra"));
  EXPECT_TRUE(IsValidLangConfigSublangs("++eng++jpn"));
  EXPECT_FALSE(IsValidLangConfigSublangs("/tmp/evil"));
  EXPECT_FALSE(IsValidLangConfigSublangs("../evil"));
  EXPECT_FALSE(IsValidLangConfigSublangs("eng+../evil"));
  EXPECT_FALSE(IsValidLangConfigSublangs("eng+~../evil"));
  EXPECT_FALSE(IsValidLangConfigSublangs("eng\\evil"));
  EXPECT_FALSE(IsValidLangConfigSublangs("eng.evil"));
  EXPECT_FALSE(IsValidLangConfigSublangs("eng evil"));
  EXPECT_FALSE(IsValidLangConfigSublangs("eng:evil"));
  EXPECT_FALSE(IsValidLangConfigSublangs("eng+"));
  EXPECT_FALSE(IsValidLangConfigSublangs("eng++"));
  EXPECT_FALSE(IsValidLangConfigSublangs("+"));
  EXPECT_FALSE(IsValidLangConfigSublangs("~"));
  EXPECT_FALSE(IsValidLangConfigSublangs("eng+~"));
  EXPECT_FALSE(IsValidLangConfigSublangs("~+eng"));
  EXPECT_FALSE(IsValidLangConfigSublangs("~~eng"));
  EXPECT_FALSE(IsValidLangConfigSublangs("eng~~jpn"));
}

// user_words_suffix is appended to the language data path prefix, so only an
// empty value or a single safe token is accepted.
TEST_F(LangConfigTest, ValidatesUserWordsSuffix) {
  EXPECT_TRUE(IsValidLangConfigUserWordsSuffix(""));
  EXPECT_TRUE(IsValidLangConfigUserWordsSuffix("special-words"));
  EXPECT_TRUE(IsValidLangConfigUserWordsSuffix("eng_user-words2"));
  EXPECT_FALSE(IsValidLangConfigUserWordsSuffix("../special-words"));
  EXPECT_FALSE(IsValidLangConfigUserWordsSuffix("/etc/passwd"));
  EXPECT_FALSE(IsValidLangConfigUserWordsSuffix("..\\special-words"));
  EXPECT_FALSE(IsValidLangConfigUserWordsSuffix("special.words"));
  EXPECT_FALSE(IsValidLangConfigUserWordsSuffix("special words"));
  EXPECT_FALSE(IsValidLangConfigUserWordsSuffix("C:special"));
}

} // namespace tesseract
