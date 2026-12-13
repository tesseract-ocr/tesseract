// Copyright 2008 Google Inc. All Rights Reserved.
// Author: scharron@google.com (Samuel Charron)
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "ccutil.h"
#include "tesserrstream.h"  // for tesserr
#include "tprintf.h"  // for tprintf

#include <cstdlib>
#include <cstring>      // for std::strlen
#include <string>       // for std::wstring
#include <system_error> // for std::error_code, std::system_error

namespace tesseract {

CCUtil::CCUtil()
    : params_()
      , INT_INIT_MEMBER(ambigs_debug_level, 0, "Debug level for unichar ambiguities", &params_)
      , BOOL_MEMBER(use_ambigs_for_adaption, false,
                  "Use ambigs for deciding"
                  " whether to adapt to a character",
                  &params_) {}

// Destructor.
// It is defined here, so the compiler can create a single vtable
// instead of weak vtables in every compilation unit.
CCUtil::~CCUtil() = default;

/**
 * @brief Finds the path to the tessdata directory.
 *
 * Order of precedence:
 * 1. `datapath`, if not empty (used as is; for an in-memory Init it holds the
 *    language, not a path, so it is deliberately not validated).
 * 2. `TESSDATA_PREFIX` environment variable, if it names an existing directory.
 * 3. Windows only: the "tessdata" directory next to the executable.
 * 4. Compile-time `TESSDATA_PREFIX`.
 * 5. The current directory (".").
 *
 * Never throws: all filesystem queries use the std::error_code overloads.
 */
static std::filesystem::path find_data_path(const std::string &datapath) {
  // If datapath is set, always use it even if it is not a valid directory
  if (!datapath.empty()) {
    try {
      return std::filesystem::path(datapath);
    } catch (const std::system_error &) {
      tprintf("Warning: datapath cannot be represented as a filesystem path, ignoring.\n");
    }
  }

  // Check environment variable if datapath is not specified
  if (const char *tessdata_prefix = std::getenv("TESSDATA_PREFIX")) {
    try {
      std::filesystem::path path(tessdata_prefix);
      std::error_code ec;
      if (std::filesystem::is_directory(path, ec)) {
        return path;
      }
    } catch (const std::system_error &) {
      // Ignore environment values that cannot be represented as paths.
    }
    tprintf("Warning: TESSDATA_PREFIX %s is not a directory or cannot be used as one, "
            "ignoring.\n",
            tessdata_prefix);
  }

#ifdef _WIN32
  // GetModuleFileNameW truncates the path and returns the buffer size when it
  // does not fit, so retry with a larger buffer instead of giving up.
  std::wstring module_path(MAX_PATH, L'\0');
  for (;;) {
    const DWORD length =
        GetModuleFileNameW(nullptr, module_path.data(), static_cast<DWORD>(module_path.size()));
    if (length == 0) {
      break; // No executable path available.
    }
    if (length < module_path.size()) {
      module_path.resize(length);
      auto tessdata_subdir = std::filesystem::path(module_path).parent_path() / "tessdata";
      std::error_code ec;
      if (std::filesystem::is_directory(tessdata_subdir, ec)) {
        try {
          // path::string() throws for characters outside the active code page
          // (no UTF-8 manifest). Old ANSI code silently fell back; do the same.
          (void)tessdata_subdir.string();
          return tessdata_subdir;
        } catch (const std::system_error &) {
        }
      }
      break;
    }
    module_path.resize(module_path.size() * 2);
  }
#endif

  // Fallback to compile-time or current directory
#ifdef TESSDATA_PREFIX
  // Some software (for example conda) patches TESSDATA_PREFIX in the binary,
  // so it might be shorter. Recalculate its length.
  std::string prefix = TESSDATA_PREFIX "/tessdata/";
  prefix.resize(std::strlen(prefix.c_str()));
  try {
    return std::filesystem::path(prefix);
  } catch (const std::system_error &) {
    return std::filesystem::path(".");
  }
#else
  return std::filesystem::path("."); // as before ("./"), no throw, stays relative
#endif
}

/**
 * @brief CCUtil::main_setup - set location of tessdata and name of image
 *
 * @param datapath directory with language files and config files; when empty,
 *                 a default location is determined by find_data_path.
 * @param basename name of image
 */
void CCUtil::main_setup(const std::string &datapath,
                        const std::string &basename) {
  imagebasename = basename; /**< name of image */
  // "/ """ keeps a trailing separator so that GetDatapath() stays compatible
  // with clients that concatenate file names onto it.
  datadir = find_data_path(datapath) / "";
  try {
    datadir_string = datadir.string();
  } catch (const std::system_error &) {
    // GetDatapath() reports an empty path instead of throwing.
    datadir_string.clear();
  }
}
} // namespace tesseract
