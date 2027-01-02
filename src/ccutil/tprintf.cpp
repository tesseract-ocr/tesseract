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

#include <atomic>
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

// File for debug output which is used by get_debugfp() without a lock.
// It is a null pointer until the first output and after each change of
// debug_file. The file is opened by the next output then.
static std::atomic<FILE *> debugfp{nullptr};

// State of the debug output. All members are protected by the mutex.
struct DebugOutput {
  std::mutex mutex;
  // Current value of debug_file. It is a copy which is updated by the
  // change hook of the parameter, so the parameter itself is never read
  // by a thread which writes a log message.
  std::string name;
  // File which was opened last, stderr, or nullptr before the first output.
  FILE *file = nullptr;
  // Value of debug_file for which the file was set.
  std::string file_name;
};

// The object is never destroyed because log messages can be written by
// destructors of static objects.
static DebugOutput &debug_output() {
  static DebugOutput *output = new DebugOutput;
  return *output;
}

// Change hook of debug_file.
static void DebugFileChanged(const std::string &value) {
  DebugOutput &output = debug_output();
  std::lock_guard<std::mutex> lock(output.mutex);
  output.name = value;
  debugfp.store(nullptr, std::memory_order_release);
}

// Set the hook, and get a value which was set before that.
[[maybe_unused]] static const bool debug_file_hook_is_set = [] {
  debug_file.set_change_hook(DebugFileChanged);
  DebugFileChanged(debug_file.c_str());
  return true;
}();

// Open the file for debug output if debug_file was changed since the last
// call, and make it known to get_debugfp().
static FILE *OpenDebugFile() {
  DebugOutput &output = debug_output();
  std::lock_guard<std::mutex> lock(output.mutex);
  FILE *fp = debugfp.load(std::memory_order_relaxed);
  if (fp != nullptr) {
    // Another thread was faster.
    return fp;
  }
  if (output.file == nullptr || output.name != output.file_name) {
    if (output.file != stderr && output.file != nullptr) {
      fclose(output.file);
    }
    output.file_name = output.name;
    if (output.name.empty()) {
      // Write to stderr.
      output.file = stderr;
    } else {
      // Write to file.
      const char *name = output.name.c_str();
#ifdef _WIN32
      if (output.name == "/dev/null") {
        // Replace /dev/null by nul for Windows.
        name = "nul";
      }
#endif
      output.file = fopen(name, "wb");
      if (output.file == nullptr) {
        output.file = stderr;
        fprintf(stderr, "Error: Cannot open debug file %s: %s\n", name,
                strerror(errno));
      }
    }
  }
  debugfp.store(output.file, std::memory_order_release);
  return output.file;
}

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
// Several threads can write log messages at the same time, but debug_file
// must only be changed while no other thread writes one: the file which
// such a thread got here is closed by the next output after the change.
FILE *get_debugfp() {
  FILE *fp = debugfp.load(std::memory_order_acquire);
  if (fp == nullptr) {
    fp = OpenDebugFile();
  }
  return fp;
}

TessErrStream tesserr;

} // namespace tesseract
