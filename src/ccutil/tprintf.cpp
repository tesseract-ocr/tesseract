/**********************************************************************
 * File:        tprintf.cpp
 * Description: Trace version of printf - portable between UX and NT
 * Author:      Phil Cheatle
 *
 * (C) Copyright 1995, Hewlett-Packard Ltd.
 ** Licensed under the Apache License, Version 2.0 (the "License");
 ** you may not use this file except in compliance with the License.
 ** You may obtain a copy of the License at
 ** http://www.apache.org/licenses/LICENSE-2.0
 ** Unless required by applicable law or agreed to in writing, software
 ** distributed under the License is distributed on an "AS IS" BASIS,
 ** WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 ** See the License for the specific language governing permissions and
 ** limitations under the License.
 *
 **********************************************************************/

// Include automatically generated configuration file if running autoconf.
#ifdef HAVE_CONFIG_H
#  include "config_auto.h"
#endif

#include "tesserrstream.h"
#include "tprintf.h"

#include "params.h"

#include <cerrno>  // for errno
#include <climits> // for INT_MAX
#include <cstdarg>
#include <cstdio>
#include <cstring> // for strerror
#include <mutex>
#include <string>  // for std::string

namespace tesseract {

INT_VAR(log_level, INT_MAX, "Logging level");

static STRING_VAR(debug_file, "", "File to send tprintf output to");

// File for debug output.
FILE *debugfp;

// Value of debug_file for which debugfp was set.
static std::string debugfp_name;

// Set output for log messages.
// The output is written to stderr if debug_file is empty.
// Otherwise it is written to debug_file.
// It is possible to switch between stderr and debug_file output:
// tprintf("write to configured output\n");
// debug_file = "";
// tprintf("write to stderr\n");
// debug_file = "/tmp/log";
// tprintf("write to /tmp/log\n");
// debug_file = "";
// tprintf("write to stderr\n");
// The file is closed when debug_file changes, so the result must not be
// kept by the caller.
// The output is also written to stderr if debug_file cannot be opened.
// This is reported once, and the file is not opened again until
// debug_file changes.
FILE *get_debugfp() {
  // Several OCR instances can log their first message at the same time.
  // The caller must still change debug_file only while logging is idle.
  static std::mutex mutex;
  std::lock_guard<std::mutex> lock(mutex);
#ifdef _WIN32
  if (debug_file == "/dev/null") {
    // Replace /dev/null by nul for Windows.
    debug_file = "nul";
  }
#endif
  if (debugfp == nullptr || !(debug_file == debugfp_name)) {
    if (debugfp != stderr && debugfp != nullptr) {
      fclose(debugfp);
    }
    debugfp_name = debug_file.c_str();
    if (debug_file.empty()) {
      // Write to stderr.
      debugfp = stderr;
    } else {
      // Write to file.
      debugfp = fopen(debug_file.c_str(), "wb");
      if (debugfp == nullptr) {
        debugfp = stderr;
        fprintf(stderr, "Error: Cannot open debug file %s: %s\n", debug_file.c_str(),
                strerror(errno));
      }
    }
  }
  return debugfp;
}

TessErrStream tesserr;

} // namespace tesseract
