// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include <cmath>   // for std::signbit
#include <cstdint> // for int32_t
#include <string>  // for std::string
#include <thread>  // for std::thread

#include "include_gunit.h"
#include "params.h"

namespace tesseract {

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

// Each instance changes only its own parameter. Run with ThreadSanitizer
// to catch writes to unchanged globals, even when the final values are correct.
TEST_F(ParamsTest, RestoreInParallel) {
  INT_VAR(shared_int, 42, "A shared integer");
  BOOL_VAR(shared_bool, true, "A shared boolean");
  STRING_VAR(shared_string, "abc", "A shared string");
  double_VAR(shared_nan, std::nan(""), "A shared NaN");

  ParamsVectors other;
  IntParam other_param(3, "other_int", "An integer", false, &other);
  ParamsBackup first, second;
  ParamUtils::SaveParams(SET_PARAM_CONSTRAINT_NON_INIT_ONLY, &vectors_, &first);
  ParamUtils::SaveParams(SET_PARAM_CONSTRAINT_NON_INIT_ONLY, &other, &second);
  int_param_.set_value(8);
  other_param.set_value(4);

  std::thread worker([&] { ParamUtils::RestoreParams(second); });
  ParamUtils::RestoreParams(first);
  worker.join();
  EXPECT_EQ(7, static_cast<int32_t>(int_param_));
  EXPECT_EQ(3, static_cast<int32_t>(other_param));
  EXPECT_EQ(42, static_cast<int32_t>(shared_int));
  EXPECT_TRUE(static_cast<bool>(shared_bool));
  EXPECT_STREQ("abc", shared_string.c_str());
  EXPECT_TRUE(std::isnan(static_cast<double>(shared_nan)));
}

TEST_F(ParamsTest, RestoresSignOfZero) {
  ParamsBackup backup;
  double_param_.set_value(-0.0);
  ParamUtils::SaveParams(SET_PARAM_CONSTRAINT_NONE, &vectors_, &backup);
  double_param_.set_value(0.0);
  ParamUtils::RestoreParams(backup);
  EXPECT_TRUE(std::signbit(static_cast<double>(double_param_)));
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

} // namespace tesseract
