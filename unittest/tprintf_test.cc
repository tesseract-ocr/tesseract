// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// Tests for the output of tprintf and tesserr, which both write to stderr
// or to the file which is named by the parameter debug_file.

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#  include <process.h> // for _getpid
#else
#  include <unistd.h> // for getpid
#endif

#include "gtest/gtest.h"
#include "params.h"
#include "tesserrstream.h"
#include "tprintf.h"

namespace tesseract {

class TprintfTest : public testing::Test {
protected:
  void SetUp() override {
    // Test programs can run at the same time, and so can several instances
    // of this one, therefore the file names include the process id.
#ifdef _WIN32
    const int pid = _getpid();
#else
    const int pid = getpid();
#endif
    std::error_code ec;
    std::filesystem::create_directories("tmp", ec);
    const std::string prefix = "tmp/tprintf_test_" + std::to_string(pid);
    file1_ = prefix + "_1.log";
    file2_ = prefix + "_2.log";
    missing_ = prefix + "_missing_directory/debug.log";
    SetDebugFile("");
  }

  void TearDown() override {
    // Close the debug file before it is removed.
    SetDebugFile("");
    get_debugfp();
    std::error_code ec;
    std::filesystem::remove(file1_, ec);
    std::filesystem::remove(file2_, ec);
  }

  static void SetDebugFile(const std::string &name) {
    ASSERT_TRUE(ParamUtils::SetParam("debug_file", name.c_str(),
                                     SET_PARAM_CONSTRAINT_NONE, GlobalParams()));
  }

  static std::string ReadFile(const std::string &name) {
    std::ifstream stream(name, std::ios::binary);
    EXPECT_TRUE(stream.good()) << "cannot read " << name;
    std::ostringstream contents;
    contents << stream.rdbuf();
    return contents.str();
  }

  std::string file1_;
  std::string file2_;
  std::string missing_;
};

// The debug file is opened once when several threads write their first
// message at the same time, and it gets the messages of all of them.
TEST_F(TprintfTest, ConcurrentFirstWrite) {
  const int kNumThreads = 4;
  const int kNumRounds = 50;
  std::string expected;
  for (int i = 0; i < kNumThreads; ++i) {
    expected += "message\n";
  }
  for (int round = 0; round < kNumRounds; ++round) {
    // The new file is not opened before the first output.
    SetDebugFile(file1_);
    std::atomic<int> waiting{0};
    std::atomic<bool> start{false};
    std::vector<std::thread> threads;
    for (int i = 0; i < kNumThreads; ++i) {
      threads.emplace_back([&waiting, &start] {
        ++waiting;
        while (!start) {
          std::this_thread::yield();
        }
        tprintf("message\n");
      });
    }
    while (waiting < kNumThreads) {
      std::this_thread::yield();
    }
    start = true;
    for (auto &thread : threads) {
      thread.join();
    }
    SetDebugFile("");
    get_debugfp();
    ASSERT_EQ(expected, ReadFile(file1_)) << "round " << round;
  }
}

// A debug file is closed and stderr is used again when the parameters
// are reset to their default values.
TEST_F(TprintfTest, ResetToDefaultsSwitchesToStderr) {
  SetDebugFile(file1_);
  tprintf("tprintf %d\n", 1);
  ParamUtils::ResetToDefaults(nullptr);
  testing::internal::CaptureStderr();
  tprintf("tprintf %d\n", 2);
  EXPECT_EQ("tprintf 2\n", testing::internal::GetCapturedStderr());
  EXPECT_EQ("tprintf 1\n", ReadFile(file1_));
}

// Setting the name of the current debug file again does not truncate it.
TEST_F(TprintfTest, SameNameKeepsFile) {
  SetDebugFile(file1_);
  tprintf("tprintf %d\n", 1);
  SetDebugFile(file1_);
  tprintf("tprintf %d\n", 2);
  SetDebugFile("");
  get_debugfp();
  EXPECT_EQ("tprintf 1\ntprintf 2\n", ReadFile(file1_));
}

// A debug file which is set after the first output to stderr is used
// by tprintf and by tesserr.
TEST_F(TprintfTest, SwitchesFromStderrToFile) {
  testing::internal::CaptureStderr();
  tprintf("tprintf %d\n", 1);
  tesserr << "tesserr " << 1 << '\n';
  SetDebugFile(file1_);
  tprintf("tprintf %d\n", 2);
  tesserr << "tesserr " << 2 << '\n';
  SetDebugFile("");
  tprintf("tprintf %d\n", 3);
  EXPECT_EQ("tprintf 1\ntesserr 1\ntprintf 3\n", testing::internal::GetCapturedStderr());
  EXPECT_EQ("tprintf 2\ntesserr 2\n", ReadFile(file1_));
}

// The debug file is closed when the parameter is cleared. Output of tesserr
// which follows must go to stderr, not to the closed file.
TEST_F(TprintfTest, SwitchesFromFileToStderr) {
  SetDebugFile(file1_);
  tesserr << "tesserr " << 1 << '\n';
  tprintf("tprintf %d\n", 1);
  SetDebugFile("");
  testing::internal::CaptureStderr();
  tprintf("tprintf %d\n", 2);
  tesserr << "tesserr " << 2 << '\n';
  tesserr << '3';
  EXPECT_EQ("tprintf 2\ntesserr 2\n3", testing::internal::GetCapturedStderr());
  EXPECT_EQ("tesserr 1\ntprintf 1\n", ReadFile(file1_));
}

// Each file gets the output which was written while it was the debug file,
// also when the parameter changes from one file name to another one.
TEST_F(TprintfTest, SwitchesBetweenFiles) {
  testing::internal::CaptureStderr();
  SetDebugFile(file1_);
  tprintf("tprintf %d\n", 1);
  tesserr << "tesserr " << 1 << '\n';
  SetDebugFile(file2_);
  tesserr << "tesserr " << 2 << '\n';
  tprintf("tprintf %d\n", 2);
  SetDebugFile("");
  tesserr << "tesserr " << 3 << '\n';
  EXPECT_EQ("tesserr 3\n", testing::internal::GetCapturedStderr());
  EXPECT_EQ("tprintf 1\ntesserr 1\n", ReadFile(file1_));
  EXPECT_EQ("tesserr 2\ntprintf 2\n", ReadFile(file2_));
}

// A debug file which cannot be opened is reported once, and the output goes
// to stderr. A valid file name which is set later is used again.
TEST_F(TprintfTest, FallsBackToStderrWhenFileCannotBeOpened) {
  testing::internal::CaptureStderr();
  SetDebugFile(missing_);
  tprintf("tprintf %d\n", 1);
  tesserr << "tesserr " << 1 << '\n';
  tprintf("tprintf %d\n", 2);
  const std::string output = testing::internal::GetCapturedStderr();
  const std::string expected = "tprintf 1\ntesserr 1\ntprintf 2\n";
  ASSERT_GE(output.size(), expected.size());
  // The output follows a single message which names the file.
  EXPECT_EQ(expected, output.substr(output.size() - expected.size()));
  const std::string message = output.substr(0, output.size() - expected.size());
  EXPECT_NE(std::string::npos, message.find(missing_)) << message;
  EXPECT_EQ(message.find('\n'), message.size() - 1) << message;

  testing::internal::CaptureStderr();
  SetDebugFile(file1_);
  tprintf("tprintf %d\n", 3);
  tesserr << "tesserr " << 3 << '\n';
  SetDebugFile("");
  get_debugfp();
  EXPECT_EQ("", testing::internal::GetCapturedStderr());
  EXPECT_EQ("tprintf 3\ntesserr 3\n", ReadFile(file1_));
}

} // namespace tesseract
