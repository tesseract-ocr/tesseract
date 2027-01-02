///////////////////////////////////////////////////////////////////////
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
///////////////////////////////////////////////////////////////////////

// Verifies that C++ exceptions thrown inside Tesseract are translated into
// the C API failure sentinels instead of unwinding across extern "C".

#include <tesseract/capi.h>

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <new>
#include <string>

#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)

namespace {

std::atomic<bool> g_fail_next_allocation{false};

// Replaces the global operator new in this test binary (libtesseract is
// linked into it) so that std::bad_alloc can be injected into a C API call.
// Only the first allocation after arming fails, so exception logging inside
// the C API wrapper cannot itself trigger another failure.
void *AllocateOrThrow(std::size_t size) {
  if (g_fail_next_allocation.exchange(false, std::memory_order_relaxed)) {
    throw std::bad_alloc();
  }
  void *p = std::malloc(size != 0 ? size : 1);
  if (p == nullptr) {
    throw std::bad_alloc();
  }
  return p;
}

// Arms a one-shot std::bad_alloc for the next C++ allocation.
class ScopedBadAlloc {
 public:
  ScopedBadAlloc() {
    g_fail_next_allocation.store(true, std::memory_order_relaxed);
  }
  ~ScopedBadAlloc() {
    g_fail_next_allocation.store(false, std::memory_order_relaxed);
  }
  ScopedBadAlloc(const ScopedBadAlloc &) = delete;
  ScopedBadAlloc &operator=(const ScopedBadAlloc &) = delete;
};

} // namespace

void *operator new(std::size_t size) {
  return AllocateOrThrow(size);
}

void *operator new[](std::size_t size) {
  return AllocateOrThrow(size);
}

void operator delete(void *p) noexcept {
  std::free(p);
}

void operator delete[](void *p) noexcept {
  std::free(p);
}

void operator delete(void *p, std::size_t) noexcept {
  std::free(p);
}

void operator delete[](void *p, std::size_t) noexcept {
  std::free(p);
}

TEST(CAPIExceptionTest, NormalCallsStillWork) {
  TessBaseAPI *api = TessBaseAPICreate();
  ASSERT_NE(api, nullptr);

  TessBaseAPISetInputName(api, "input");
  EXPECT_STREQ(TessBaseAPIGetInputName(api), "input");
  EXPECT_EQ(TessBaseAPIGetPageSegMode(api), tesseract::PSM_SINGLE_BLOCK);
  EXPECT_EQ(TessBaseAPIOem(api), tesseract::OEM_DEFAULT);

  char **langs = TessBaseAPIGetLoadedLanguagesAsVector(api);
  ASSERT_NE(langs, nullptr);
  EXPECT_EQ(langs[0], nullptr);
  TessDeleteTextArray(langs);

  TessBaseAPIDelete(api);

  TessResultRenderer *renderer = TessTextRendererCreate("-");
  ASSERT_NE(renderer, nullptr);
  EXPECT_STREQ(TessResultRendererExtention(renderer), "txt");
  TessDeleteResultRenderer(renderer);
}

TEST(CAPIExceptionTest, BadAllocInCreateReturnsNull) {
  TessBaseAPI *api;
  {
    ScopedBadAlloc fail;
    api = TessBaseAPICreate();
  }
  EXPECT_EQ(api, nullptr);
}

TEST(CAPIExceptionTest, BadAllocInRendererCreateReturnsNull) {
  TessResultRenderer *renderer;
  {
    ScopedBadAlloc fail;
    renderer = TessTextRendererCreate("-");
  }
  EXPECT_EQ(renderer, nullptr);
}

TEST(CAPIExceptionTest, BadAllocInInitReturnsMinusOne) {
  TessBaseAPI *api = TessBaseAPICreate();
  ASSERT_NE(api, nullptr);

  int rc;
  {
    ScopedBadAlloc fail;
    rc = TessBaseAPIInit3(api, nullptr, "eng");
  }
  EXPECT_EQ(rc, -1);
  TessBaseAPIDelete(api);
}

TEST(CAPIExceptionTest, BadAllocInSetVariableReturnsFalse) {
  TessBaseAPI *api = TessBaseAPICreate();
  ASSERT_NE(api, nullptr);

  BOOL result;
  {
    ScopedBadAlloc fail;
    result = TessBaseAPISetVariable(api, "tessedit_char_whitelist", "abc");
  }
  EXPECT_EQ(result, FALSE);
  TessBaseAPIDelete(api);
}

TEST(CAPIExceptionTest, BadAllocInLanguageListReturnsNull) {
  TessBaseAPI *api = TessBaseAPICreate();
  ASSERT_NE(api, nullptr);

  char **langs;
  {
    ScopedBadAlloc fail;
    langs = TessBaseAPIGetLoadedLanguagesAsVector(api);
  }
  EXPECT_EQ(langs, nullptr);
  TessBaseAPIDelete(api);
}

TEST(CAPIExceptionTest, BadAllocInVoidFunctionIsContained) {
  TessBaseAPI *api = TessBaseAPICreate();
  ASSERT_NE(api, nullptr);
  TessBaseAPISetInputName(api, "before");

  const std::string long_name(100, 'x');
  {
    ScopedBadAlloc fail;
    TessBaseAPISetInputName(api, long_name.c_str());
  }
  // The exception was caught and the handle is still usable; std::string
  // assignment leaves the previous value intact on allocation failure.
  EXPECT_STREQ(TessBaseAPIGetInputName(api), "before");
  TessBaseAPIDelete(api);
}

#endif // exceptions enabled
