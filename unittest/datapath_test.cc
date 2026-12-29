// Tests for std::filesystem-based datadir handling (PR #4372).
//
// Needs eng.traineddata: set TESSDATA_PREFIX to a tessdata directory.
// Tests that need it are skipped otherwise.

#include "include_gunit.h"

#include <tesseract/baseapi.h>

#include "ccutil.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#  include <process.h>
#else
#  include <unistd.h>
#endif

namespace tesseract {

namespace fs = std::filesystem;

namespace {

bool EndsWithSeparator(const std::string &s) {
  return !s.empty() && (s.back() == '/' || s.back() == '\\');
}

bool HasWarningLine(const std::string &text) {
  std::istringstream lines(text);
  std::string line;
  while (std::getline(lines, line)) {
    if (line.rfind("Warning:", 0) == 0) {
      return true;
    }
  }
  return false;
}

// Sets or unsets an environment variable for the lifetime of the object.
class ScopedEnv {
public:
  ScopedEnv(const char *name, const std::optional<std::string> &value) : name_(name) {
    if (const char *old = std::getenv(name)) {
      old_ = old;
    }
    Set(value);
  }
  ~ScopedEnv() {
    Set(old_);
  }

private:
  void Set(const std::optional<std::string> &value) {
#ifdef _WIN32
    _putenv_s(name_.c_str(), value ? value->c_str() : "");
#else
    if (value) {
      setenv(name_.c_str(), value->c_str(), 1);
    } else {
      unsetenv(name_.c_str());
    }
#endif
  }
  std::string name_;
  std::optional<std::string> old_;
};

// Unique temporary directory, removed on destruction.
class TempDir {
public:
  TempDir() {
    const auto process_id =
#ifdef _WIN32
        _getpid();
#else
        getpid();
#endif
    std::random_device random;
    const fs::path temp_root = fs::temp_directory_path();
    for (int attempt = 0; attempt < 100; ++attempt) {
      path_ = temp_root / ("tess_datapath_test_" + std::to_string(process_id) + "_" +
                           std::to_string(random()));
      std::error_code ec;
      if (fs::create_directory(path_, ec)) {
        return;
      }
      if (ec) {
        throw fs::filesystem_error("Failed to create temporary directory", path_, ec);
      }
    }
    throw std::runtime_error("Failed to create a unique datapath test directory");
  }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }
  const fs::path &path() const {
    return path_;
  }

private:
  fs::path path_;
};

void WriteFile(const fs::path &p, const std::string &content) {
  fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary);
  out << content;
}

} // namespace

// ---------------------------------------------------------------------------
// CCUtil::main_setup / find_data_path (no traineddata needed)
// ---------------------------------------------------------------------------

TEST(DatapathTest, ArgvDirectoryGetsTrailingSeparator) {
  TempDir tmp;
  CCUtil util;
  util.main_setup(tmp.path().string(), "img");  // no trailing separator given
  EXPECT_TRUE(EndsWithSeparator(util.datadir.string())) << util.datadir;
  EXPECT_EQ(util.datadir, tmp.path() / "");
}

TEST(DatapathTest, ExistingTrailingSeparatorIsNotDoubled) {
  TempDir tmp;
  CCUtil util;
  util.main_setup((tmp.path() / "").string(), "img");
  EXPECT_EQ(util.datadir, tmp.path() / "");
  const std::string s = util.datadir.string();
  EXPECT_FALSE(s.size() > 1 && EndsWithSeparator(s.substr(0, s.size() - 1))) << s;
}

// Finding 3: argv0 that is not a directory (Init from memory passes the
// language here) must not produce a warning.
TEST(DatapathTest, NonDirectoryArgvDoesNotWarn) {
  CCUtil util;
  ::testing::internal::CaptureStderr();
  util.main_setup("eng", "img");
  const std::string err = ::testing::internal::GetCapturedStderr();
  EXPECT_FALSE(HasWarningLine(err)) << err;
  EXPECT_EQ(util.datadir, fs::path("eng") / "");
}

TEST(DatapathTest, EnvPrefixIsUsedWhenArgvEmpty) {
  TempDir tmp;
  ScopedEnv env("TESSDATA_PREFIX", tmp.path().string());
  CCUtil util;
  util.main_setup("", "img");
  EXPECT_EQ(util.datadir, tmp.path() / "");
}

TEST(DatapathTest, ArgvWinsOverEnv) {
  TempDir env_dir, arg_dir;
  ScopedEnv env("TESSDATA_PREFIX", env_dir.path().string());
  CCUtil util;
  util.main_setup(arg_dir.path().string(), "img");
  EXPECT_EQ(util.datadir, arg_dir.path() / "");
}

TEST(DatapathTest, MissingEnvPrefixIsIgnoredWithWarning) {
  TempDir tmp;
  const fs::path bogus = tmp.path() / "does-not-exist";
  ScopedEnv env("TESSDATA_PREFIX", bogus.string());
  CCUtil util;
  ::testing::internal::CaptureStderr();
  util.main_setup("", "img");
  const std::string err = ::testing::internal::GetCapturedStderr();
  EXPECT_NE(err.find("is not a directory"), std::string::npos) << err;
  EXPECT_NE(util.datadir, bogus / "");
  EXPECT_TRUE(EndsWithSeparator(util.datadir.string()));
}

// Finding 4: filesystem errors must not escape as exceptions.
TEST(DatapathTest, UnqueryableEnvPrefixDoesNotThrow) {
  ScopedEnv env("TESSDATA_PREFIX", std::string(5000, 'a'));  // ENAMETOOLONG
  CCUtil util;
  EXPECT_NO_THROW(util.main_setup("", "img"));
  EXPECT_TRUE(EndsWithSeparator(util.datadir.string()));
}

// The fallback may be relative or compile-time configured, but is never empty.
TEST(DatapathTest, FallbackIsNonEmptyWithSeparator) {
  ScopedEnv env("TESSDATA_PREFIX", std::nullopt);
  CCUtil util;
  EXPECT_NO_THROW(util.main_setup("", "img"));
  EXPECT_FALSE(util.datadir.empty());
  EXPECT_TRUE(EndsWithSeparator(util.datadir.string())) << util.datadir;
}

// Finding 2: string concatenation (as in ParamsEditor) must give a valid path.
TEST(DatapathTest, StringConcatenationYieldsValidPath) {
  TempDir tmp;
  CCUtil util;
  util.main_setup(tmp.path().string(), "img");
  const std::string joined = util.datadir.string() + "configs/edited";
  EXPECT_EQ(fs::path(joined), tmp.path() / "configs" / "edited");
}

// ---------------------------------------------------------------------------
// TessBaseAPI integration (needs eng.traineddata)
// ---------------------------------------------------------------------------

class DatapathApiTest : public ::testing::Test {
protected:
  void SetUp() override {
    const char *prefix = std::getenv("TESSDATA_PREFIX");
    if (prefix == nullptr || !fs::exists(fs::path(prefix) / "eng.traineddata")) {
      GTEST_SKIP() << "eng.traineddata not found via TESSDATA_PREFIX";
    }
    // Private tessdata copy so tests can add config and user-words files.
    fs::copy_file(fs::path(prefix) / "eng.traineddata", tmp_.path() / "eng.traineddata");
    dir_ = tmp_.path().string();
  }

  TempDir tmp_;
  std::string dir_;
};

// Findings 2 and 5.
TEST_F(DatapathApiTest, GetDatapathEndsWithSeparatorAndTracksInit) {
  TessBaseAPI api;
  ASSERT_NE(api.GetDatapath(), nullptr);
  EXPECT_STREQ(api.GetDatapath(), "");  // before Init: empty, no crash

  ASSERT_EQ(api.Init(dir_.c_str(), "eng"), 0);
  const std::string dp = api.GetDatapath();
  EXPECT_TRUE(EndsWithSeparator(dp)) << dp;
  EXPECT_EQ(fs::path(dp), tmp_.path() / "");
  api.End();
}

TEST_F(DatapathApiTest, GetDatapathAfterFailedReinitDoesNotCrash) {
  TessBaseAPI api;
  ASSERT_EQ(api.Init(dir_.c_str(), "eng"), 0);
  ::testing::internal::CaptureStderr();
  EXPECT_NE(api.Init(dir_.c_str(), "xyz"), 0);
  ::testing::internal::GetCapturedStderr();
  ASSERT_NE(api.GetDatapath(), nullptr);
  api.End();
}

TEST_F(DatapathApiTest, AvailableLanguagesFound) {
  TessBaseAPI api;
  ASSERT_EQ(api.Init(dir_.c_str(), "eng"), 0);
  std::vector<std::string> langs;
  api.GetAvailableLanguagesAsVector(&langs);
  EXPECT_NE(std::find(langs.begin(), langs.end(), "eng"), langs.end());
  api.End();
}

// Finding 3: initialisation from memory passes the language as argv0.
TEST_F(DatapathApiTest, InitFromMemoryDoesNotWarn) {
  std::ifstream in(tmp_.path() / "eng.traineddata", std::ios::binary);
  std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  ASSERT_FALSE(data.empty());

  TessBaseAPI api;
  ::testing::internal::CaptureStderr();
  const int rc = api.Init(data.data(), static_cast<int>(data.size()), "eng", OEM_DEFAULT, nullptr,
                          0, nullptr, nullptr, false, nullptr);
  const std::string err = ::testing::internal::GetCapturedStderr();
  EXPECT_EQ(rc, 0);
  EXPECT_FALSE(HasWarningLine(err)) << err;
  api.End();
}

// Finding 1: language_data_path_prefix must be <datadir>/<lang>.
// With the bug, the suffix is appended to ".../tessdata" and the file
// ".../tessdatauser-words" is opened instead of ".../eng.user-words".
// Relies on Dict reporting the file name on stderr if it cannot open it.
TEST_F(DatapathApiTest, UserWordsSuffixResolvesToLangPrefixedFile) {
  WriteFile(tmp_.path() / "eng.user-words", "tesseract\nleptonica\n");

  const std::vector<std::string> vars{"user_words_suffix"};
  const std::vector<std::string> vals{"user-words"};

  TessBaseAPI api;
  ::testing::internal::CaptureStderr();
  const int rc = api.Init(dir_.c_str(), "eng", OEM_DEFAULT, nullptr, 0, &vars, &vals, false);
  const std::string err = ::testing::internal::GetCapturedStderr();
  EXPECT_EQ(rc, 0) << err;
  EXPECT_EQ(err.find("user-words"), std::string::npos) << err;
  api.End();
}

// read_config_file: configs/, tessconfigs/ and direct path, in that order.
TEST_F(DatapathApiTest, ConfigFileFoundInConfigsDir) {
  WriteFile(tmp_.path() / "configs" / "myconf", "tessedit_char_whitelist 0123456789\n");
  char name[] = "myconf";
  char *configs[] = {name};

  TessBaseAPI api;
  ASSERT_EQ(api.Init(dir_.c_str(), "eng", OEM_DEFAULT, configs, 1, nullptr, nullptr, false), 0);
  std::string v;
  ASSERT_TRUE(api.GetVariableAsString("tessedit_char_whitelist", &v));
  EXPECT_EQ(v, "0123456789");
  api.End();
}

TEST_F(DatapathApiTest, ConfigFileFoundInTessconfigsDir) {
  WriteFile(tmp_.path() / "tessconfigs" / "myconf2", "tessedit_char_whitelist abc\n");
  char name[] = "myconf2";
  char *configs[] = {name};

  TessBaseAPI api;
  ASSERT_EQ(api.Init(dir_.c_str(), "eng", OEM_DEFAULT, configs, 1, nullptr, nullptr, false), 0);
  std::string v;
  ASSERT_TRUE(api.GetVariableAsString("tessedit_char_whitelist", &v));
  EXPECT_EQ(v, "abc");
  api.End();
}

TEST_F(DatapathApiTest, ConfigFileFallsBackToGivenPath) {
  const fs::path cfg = tmp_.path() / "elsewhere" / "direct.cfg";
  WriteFile(cfg, "tessedit_char_whitelist xyz\n");
  std::string name = cfg.string();
  char *configs[] = {name.data()};

  TessBaseAPI api;
  ASSERT_EQ(api.Init(dir_.c_str(), "eng", OEM_DEFAULT, configs, 1, nullptr, nullptr, false), 0);
  std::string v;
  ASSERT_TRUE(api.GetVariableAsString("tessedit_char_whitelist", &v));
  EXPECT_EQ(v, "xyz");
  api.End();
}

} // namespace tesseract
