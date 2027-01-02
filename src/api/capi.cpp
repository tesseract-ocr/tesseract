///////////////////////////////////////////////////////////////////////
// File:        capi.cpp
// Description: C-API TessBaseAPI
//
// (C) Copyright 2012, Google Inc.
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//
///////////////////////////////////////////////////////////////////////

#include <tesseract/capi.h>

#include <exception>
#include <utility>

namespace {

void LogCAPIException(const char *func_name, const char *what) noexcept {
  fprintf(stderr, "%s: C++ exception caught at C API boundary: %s\n", func_name,
          what != nullptr ? what : "(no message)");
}

void LogCAPIUnknownException(const char *func_name) noexcept {
  fprintf(stderr, "%s: unknown C++ exception caught at C API boundary\n", func_name);
}

#if defined(__cpp_exceptions) || defined(__EXCEPTIONS) || defined(_CPPUNWIND)

// Runs fn() and returns its result, translating any C++ exception into
// `fallback`. A C++ exception must not unwind across an extern "C" boundary:
// that is undefined behavior for C callers and aborts other language runtimes.
template <typename R, typename Fn>
R InvokeCAPI(const char *func_name, R fallback, Fn &&fn) {
  try {
    return fn();
  } catch (const std::exception &e) {
    LogCAPIException(func_name, e.what());
  } catch (...) {
    LogCAPIUnknownException(func_name);
  }
  return fallback;
}

template <typename Fn>
void InvokeCAPIVoid(const char *func_name, Fn &&fn) {
  try {
    fn();
  } catch (const std::exception &e) {
    LogCAPIException(func_name, e.what());
  } catch (...) {
    LogCAPIUnknownException(func_name);
  }
}

#else // C++ exceptions disabled

template <typename R, typename Fn>
R InvokeCAPI(const char *, R, Fn &&fn) {
  return fn();
}

template <typename Fn>
void InvokeCAPIVoid(const char *, Fn &&fn) {
  fn();
}

#endif

// Helpers supplying the failure sentinel for each return kind: NULL for
// pointers, -1 for integers, FALSE for BOOLs and 0.0f for floats.
template <typename Fn>
auto InvokeCAPIPtr(const char *func_name, Fn &&fn) -> decltype(fn()) {
  using R = decltype(fn());
  return InvokeCAPI<R>(func_name, nullptr, std::forward<Fn>(fn));
}

template <typename Fn>
int InvokeCAPIInt(const char *func_name, Fn &&fn) {
  return InvokeCAPI<int>(func_name, -1, std::forward<Fn>(fn));
}

template <typename Fn>
int InvokeCAPIBool(const char *func_name, Fn &&fn) {
  return InvokeCAPI<int>(func_name, FALSE, std::forward<Fn>(fn));
}

template <typename Fn>
float InvokeCAPIFloat(const char *func_name, Fn &&fn) {
  return InvokeCAPI<float>(func_name, 0.0f, std::forward<Fn>(fn));
}

} // namespace

const char *TessVersion() {
  return InvokeCAPIPtr("TessVersion", [] { return TessBaseAPI::Version(); });
}

static char *MakeText(const std::string& srcText) {
  auto *text = new char[srcText.size() + 1];
  srcText.copy(text, srcText.size());
  text[srcText.size()] = 0;
  return text;
}

void TessDeleteText(const char *text) {
  InvokeCAPIVoid("TessDeleteText", [text] { delete[] text; });
}

static char **MakeTextArray(const std::vector<std::string>& srcArr) {
  auto **arr = new char *[srcArr.size() + 1];
  for (size_t i = 0; i < srcArr.size(); ++i) {
    arr[i] = MakeText(srcArr[i]);
  }
  arr[srcArr.size()] = nullptr;
  return arr;
}

void TessDeleteTextArray(char **arr) {
  InvokeCAPIVoid("TessDeleteTextArray", [arr] {
    for (char **pos = arr; *pos != nullptr; ++pos) {
      delete[] * pos;
    }
    delete[] arr;
  });
}

void TessDeleteIntArray(const int *arr) {
  InvokeCAPIVoid("TessDeleteIntArray", [arr] { delete[] arr; });
}

TessResultRenderer *TessTextRendererCreate(const char *outputbase) {
  return InvokeCAPIPtr("TessTextRendererCreate",
                       [outputbase] { return new tesseract::TessTextRenderer(outputbase); });
}

TessResultRenderer *TessHOcrRendererCreate(const char *outputbase) {
  return InvokeCAPIPtr("TessHOcrRendererCreate",
                       [outputbase] { return new tesseract::TessHOcrRenderer(outputbase); });
}

TessResultRenderer *TessHOcrRendererCreate2(const char *outputbase, BOOL font_info) {
  return InvokeCAPIPtr("TessHOcrRendererCreate2", [outputbase, font_info] {
    return new tesseract::TessHOcrRenderer(outputbase, font_info != 0);
  });
}

TessResultRenderer *TessAltoRendererCreate(const char *outputbase) {
  return InvokeCAPIPtr("TessAltoRendererCreate",
                       [outputbase] { return new tesseract::TessAltoRenderer(outputbase); });
}

TessResultRenderer *TessPAGERendererCreate(const char *outputbase) {
  return InvokeCAPIPtr("TessPAGERendererCreate",
                       [outputbase] { return new tesseract::TessPAGERenderer(outputbase); });
}

TessResultRenderer *TessTsvRendererCreate(const char *outputbase) {
  return InvokeCAPIPtr("TessTsvRendererCreate",
                       [outputbase] { return new tesseract::TessTsvRenderer(outputbase); });
}

TessResultRenderer *TessPDFRendererCreate(const char *outputbase, const char *datadir,
                                          BOOL textonly) {
  return InvokeCAPIPtr("TessPDFRendererCreate", [outputbase, datadir, textonly] {
    return new tesseract::TessPDFRenderer(outputbase, datadir, textonly != 0);
  });
}

TessResultRenderer *TessUnlvRendererCreate(const char *outputbase) {
  return InvokeCAPIPtr("TessUnlvRendererCreate",
                       [outputbase] { return new tesseract::TessUnlvRenderer(outputbase); });
}

TessResultRenderer *TessBoxTextRendererCreate(const char *outputbase) {
  return InvokeCAPIPtr("TessBoxTextRendererCreate",
                       [outputbase] { return new tesseract::TessBoxTextRenderer(outputbase); });
}

TessResultRenderer *TessWordStrBoxRendererCreate(const char *outputbase) {
  return InvokeCAPIPtr("TessWordStrBoxRendererCreate",
                       [outputbase] { return new tesseract::TessWordStrBoxRenderer(outputbase); });
}

TessResultRenderer *TessLSTMBoxRendererCreate(const char *outputbase) {
  return InvokeCAPIPtr("TessLSTMBoxRendererCreate",
                       [outputbase] { return new tesseract::TessLSTMBoxRenderer(outputbase); });
}

void TessDeleteResultRenderer(TessResultRenderer *renderer) {
  InvokeCAPIVoid("TessDeleteResultRenderer", [renderer] { delete renderer; });
}

void TessResultRendererInsert(TessResultRenderer *renderer, TessResultRenderer *next) {
  InvokeCAPIVoid("TessResultRendererInsert", [&] { renderer->insert(next); });
}

TessResultRenderer *TessResultRendererNext(TessResultRenderer *renderer) {
  return InvokeCAPIPtr("TessResultRendererNext", [renderer] { return renderer->next(); });
}

BOOL TessResultRendererBeginDocument(TessResultRenderer *renderer, const char *title) {
  return InvokeCAPIBool("TessResultRendererBeginDocument", [&] {
    return static_cast<int>(renderer->BeginDocument(title));
  });
}

BOOL TessResultRendererAddImage(TessResultRenderer *renderer, TessBaseAPI *api) {
  return InvokeCAPIBool("TessResultRendererAddImage",
                        [&] { return static_cast<int>(renderer->AddImage(api)); });
}

BOOL TessResultRendererEndDocument(TessResultRenderer *renderer) {
  return InvokeCAPIBool("TessResultRendererEndDocument",
                        [renderer] { return static_cast<int>(renderer->EndDocument()); });
}

const char *TessResultRendererExtention(TessResultRenderer *renderer) {
  return InvokeCAPIPtr("TessResultRendererExtention",
                       [renderer] { return renderer->file_extension(); });
}

const char *TessResultRendererTitle(TessResultRenderer *renderer) {
  return InvokeCAPIPtr("TessResultRendererTitle", [renderer] { return renderer->title(); });
}

int TessResultRendererImageNum(TessResultRenderer *renderer) {
  return InvokeCAPIInt("TessResultRendererImageNum", [renderer] { return renderer->imagenum(); });
}

TessBaseAPI *TessBaseAPICreate() {
  return InvokeCAPIPtr("TessBaseAPICreate", [] { return new TessBaseAPI; });
}

void TessBaseAPIDelete(TessBaseAPI *handle) {
  InvokeCAPIVoid("TessBaseAPIDelete", [handle] { delete handle; });
}

void TessBaseAPISetInputName(TessBaseAPI *handle, const char *name) {
  InvokeCAPIVoid("TessBaseAPISetInputName", [&] { handle->SetInputName(name); });
}

const char *TessBaseAPIGetInputName(TessBaseAPI *handle) {
  return InvokeCAPIPtr("TessBaseAPIGetInputName", [handle] { return handle->GetInputName(); });
}

void TessBaseAPISetInputImage(TessBaseAPI *handle, Pix *pix) {
  InvokeCAPIVoid("TessBaseAPISetInputImage", [&] { handle->SetInputImage(pix); });
}

Pix *TessBaseAPIGetInputImage(TessBaseAPI *handle) {
  return InvokeCAPIPtr("TessBaseAPIGetInputImage", [handle] { return handle->GetInputImage(); });
}

int TessBaseAPIGetSourceYResolution(TessBaseAPI *handle) {
  return InvokeCAPIInt("TessBaseAPIGetSourceYResolution",
                       [handle] { return handle->GetSourceYResolution(); });
}

const char *TessBaseAPIGetDatapath(TessBaseAPI *handle) {
  return InvokeCAPIPtr("TessBaseAPIGetDatapath", [handle] { return handle->GetDatapath(); });
}

void TessBaseAPISetOutputName(TessBaseAPI *handle, const char *name) {
  InvokeCAPIVoid("TessBaseAPISetOutputName", [&] { handle->SetOutputName(name); });
}

BOOL TessBaseAPISetVariable(TessBaseAPI *handle, const char *name, const char *value) {
  return InvokeCAPIBool("TessBaseAPISetVariable",
                        [&] { return static_cast<int>(handle->SetVariable(name, value)); });
}

BOOL TessBaseAPISetDebugVariable(TessBaseAPI *handle, const char *name, const char *value) {
  return InvokeCAPIBool("TessBaseAPISetDebugVariable",
                        [&] { return static_cast<int>(handle->SetDebugVariable(name, value)); });
}

BOOL TessBaseAPIGetIntVariable(const TessBaseAPI *handle, const char *name, int *value) {
  return InvokeCAPIBool("TessBaseAPIGetIntVariable",
                        [&] { return static_cast<int>(handle->GetIntVariable(name, value)); });
}

BOOL TessBaseAPIGetBoolVariable(const TessBaseAPI *handle, const char *name, BOOL *value) {
  return InvokeCAPIBool("TessBaseAPIGetBoolVariable", [&] {
    bool boolValue;
    bool result = handle->GetBoolVariable(name, &boolValue);
    if (result) {
      *value = static_cast<int>(boolValue);
    }
    return static_cast<int>(result);
  });
}

BOOL TessBaseAPIGetDoubleVariable(const TessBaseAPI *handle, const char *name, double *value) {
  return InvokeCAPIBool("TessBaseAPIGetDoubleVariable",
                        [&] { return static_cast<int>(handle->GetDoubleVariable(name, value)); });
}

const char *TessBaseAPIGetStringVariable(const TessBaseAPI *handle, const char *name) {
  return InvokeCAPIPtr("TessBaseAPIGetStringVariable",
                       [handle, name] { return handle->GetStringVariable(name); });
}

void TessBaseAPIPrintVariables(const TessBaseAPI *handle, FILE *fp) {
  InvokeCAPIVoid("TessBaseAPIPrintVariables", [&] { handle->PrintVariables(fp); });
}

BOOL TessBaseAPIPrintVariablesToFile(const TessBaseAPI *handle, const char *filename) {
  return InvokeCAPIBool("TessBaseAPIPrintVariablesToFile", [&] {
    FILE *fp = fopen(filename, "w");
    if (fp != nullptr) {
      handle->PrintVariables(fp);
      fclose(fp);
      return TRUE;
    }
    return FALSE;
  });
}

int TessBaseAPIInit4(TessBaseAPI *handle, const char *datapath, const char *language,
                     TessOcrEngineMode mode, char **configs, int configs_size, char **vars_vec,
                     char **vars_values, size_t vars_vec_size, BOOL set_only_non_debug_params) {
  return InvokeCAPIInt("TessBaseAPIInit4", [&] {
    std::vector<std::string> varNames;
    std::vector<std::string> varValues;
    if (vars_vec != nullptr && vars_values != nullptr) {
      for (size_t i = 0; i < vars_vec_size; i++) {
        varNames.emplace_back(vars_vec[i]);
        varValues.emplace_back(vars_values[i]);
      }
    }

    return handle->Init(datapath, language, mode, configs, configs_size, &varNames, &varValues,
                        set_only_non_debug_params != 0);
  });
}

int TessBaseAPIInit1(TessBaseAPI *handle, const char *datapath, const char *language,
                     TessOcrEngineMode oem, char **configs, int configs_size) {
  return InvokeCAPIInt("TessBaseAPIInit1", [&] {
    return handle->Init(datapath, language, oem, configs, configs_size, nullptr, nullptr, false);
  });
}

int TessBaseAPIInit2(TessBaseAPI *handle, const char *datapath, const char *language,
                     TessOcrEngineMode oem) {
  return InvokeCAPIInt("TessBaseAPIInit2",
                       [&] { return handle->Init(datapath, language, oem); });
}

int TessBaseAPIInit3(TessBaseAPI *handle, const char *datapath, const char *language) {
  return InvokeCAPIInt("TessBaseAPIInit3", [&] { return handle->Init(datapath, language); });
}

int TessBaseAPIInit5(TessBaseAPI *handle, const char *data, int data_size, const char *language,
                     TessOcrEngineMode mode, char **configs, int configs_size, char **vars_vec,
                     char **vars_values, size_t vars_vec_size, BOOL set_only_non_debug_params) {
  return InvokeCAPIInt("TessBaseAPIInit5", [&] {
    // TessBaseAPI::Init takes data_size == 0 as the flag that data is a
    // NUL-terminated datapath instead of traineddata in memory. An empty
    // buffer is not a valid model, so reject it here rather than have it
    // read as a string.
    if (data == nullptr || data_size <= 0) {
      return -1;
    }

    std::vector<std::string> varNames;
    std::vector<std::string> varValues;
    if (vars_vec != nullptr && vars_values != nullptr) {
      for (size_t i = 0; i < vars_vec_size; i++) {
        varNames.emplace_back(vars_vec[i]);
        varValues.emplace_back(vars_values[i]);
      }
    }

    return handle->Init(data, data_size, language, mode, configs, configs_size, &varNames,
                        &varValues, set_only_non_debug_params != 0, nullptr);
  });
}

const char *TessBaseAPIGetInitLanguagesAsString(const TessBaseAPI *handle) {
  return InvokeCAPIPtr("TessBaseAPIGetInitLanguagesAsString",
                       [handle] { return handle->GetInitLanguagesAsString(); });
}

char **TessBaseAPIGetLoadedLanguagesAsVector(const TessBaseAPI *handle) {
  return InvokeCAPIPtr("TessBaseAPIGetLoadedLanguagesAsVector", [handle] {
    std::vector<std::string> languages;
    handle->GetLoadedLanguagesAsVector(&languages);
    return MakeTextArray(languages);
  });
}

char **TessBaseAPIGetAvailableLanguagesAsVector(const TessBaseAPI *handle) {
  return InvokeCAPIPtr("TessBaseAPIGetAvailableLanguagesAsVector", [handle] {
    std::vector<std::string> languages;
    handle->GetAvailableLanguagesAsVector(&languages);
    return MakeTextArray(languages);
  });
}

void TessBaseAPIInitForAnalysePage(TessBaseAPI *handle) {
  InvokeCAPIVoid("TessBaseAPIInitForAnalysePage", [handle] { handle->InitForAnalysePage(); });
}

void TessBaseAPIReadConfigFile(TessBaseAPI *handle, const char *filename) {
  InvokeCAPIVoid("TessBaseAPIReadConfigFile", [&] { handle->ReadConfigFile(filename); });
}

void TessBaseAPIReadDebugConfigFile(TessBaseAPI *handle, const char *filename) {
  InvokeCAPIVoid("TessBaseAPIReadDebugConfigFile", [&] { handle->ReadDebugConfigFile(filename); });
}

void TessBaseAPISetPageSegMode(TessBaseAPI *handle, TessPageSegMode mode) {
  InvokeCAPIVoid("TessBaseAPISetPageSegMode", [&] { handle->SetPageSegMode(mode); });
}

TessPageSegMode TessBaseAPIGetPageSegMode(const TessBaseAPI *handle) {
  return InvokeCAPI<TessPageSegMode>("TessBaseAPIGetPageSegMode", tesseract::PSM_SINGLE_BLOCK,
                                     [handle] { return handle->GetPageSegMode(); });
}

char *TessBaseAPIRect(TessBaseAPI *handle, const unsigned char *imagedata, int bytes_per_pixel,
                      int bytes_per_line, int left, int top, int width, int height) {
  return InvokeCAPIPtr("TessBaseAPIRect", [&] {
    return handle->TesseractRect(imagedata, bytes_per_pixel, bytes_per_line, left, top, width,
                                 height);
  });
}

#ifndef DISABLED_LEGACY_ENGINE
void TessBaseAPIClearAdaptiveClassifier(TessBaseAPI *handle) {
  InvokeCAPIVoid("TessBaseAPIClearAdaptiveClassifier",
                 [handle] { handle->ClearAdaptiveClassifier(); });
}
#endif

void TessBaseAPISetImage(TessBaseAPI *handle, const unsigned char *imagedata, int width, int height,
                         int bytes_per_pixel, int bytes_per_line) {
  InvokeCAPIVoid("TessBaseAPISetImage", [&] {
    handle->SetImage(imagedata, width, height, bytes_per_pixel, bytes_per_line);
  });
}

void TessBaseAPISetImage2(TessBaseAPI *handle, struct Pix *pix) {
  InvokeCAPIVoid("TessBaseAPISetImage2", [&] { handle->SetImage(pix); });
}

void TessBaseAPISetSourceResolution(TessBaseAPI *handle, int ppi) {
  InvokeCAPIVoid("TessBaseAPISetSourceResolution", [&] { handle->SetSourceResolution(ppi); });
}

void TessBaseAPISetRectangle(TessBaseAPI *handle, int left, int top, int width, int height) {
  InvokeCAPIVoid("TessBaseAPISetRectangle",
                 [&] { handle->SetRectangle(left, top, width, height); });
}

struct Pix *TessBaseAPIGetThresholdedImage(TessBaseAPI *handle) {
  return InvokeCAPIPtr("TessBaseAPIGetThresholdedImage",
                       [handle] { return handle->GetThresholdedImage(); });
}

float TessBaseAPIGetGradient(TessBaseAPI *handle) {
  return InvokeCAPIFloat("TessBaseAPIGetGradient", [handle] { return handle->GetGradient(); });
}

void TessBaseAPIClearPersistentCache(TessBaseAPI * /*handle*/) {
  InvokeCAPIVoid("TessBaseAPIClearPersistentCache",
                 [] { TessBaseAPI::ClearPersistentCache(); });
}

#ifndef DISABLED_LEGACY_ENGINE

BOOL TessBaseAPIDetectOrientationScript(TessBaseAPI *handle, int *orient_deg, float *orient_conf,
                                        const char **script_name, float *script_conf) {
  return InvokeCAPIBool("TessBaseAPIDetectOrientationScript", [&] {
    auto success =
        handle->DetectOrientationScript(orient_deg, orient_conf, script_name, script_conf);
    return static_cast<BOOL>(success);
  });
}

#endif

struct Boxa *TessBaseAPIGetRegions(TessBaseAPI *handle, struct Pixa **pixa) {
  return InvokeCAPIPtr("TessBaseAPIGetRegions", [&] { return handle->GetRegions(pixa); });
}

struct Boxa *TessBaseAPIGetTextlines(TessBaseAPI *handle, struct Pixa **pixa, int **blockids) {
  return InvokeCAPIPtr("TessBaseAPIGetTextlines",
                       [&] { return handle->GetTextlines(pixa, blockids); });
}

struct Boxa *TessBaseAPIGetTextlines1(TessBaseAPI *handle, const BOOL raw_image,
                                      const int raw_padding, struct Pixa **pixa, int **blockids,
                                      int **paraids) {
  return InvokeCAPIPtr("TessBaseAPIGetTextlines1", [&] {
    return handle->GetTextlines(raw_image != 0, raw_padding, pixa, blockids, paraids);
  });
}

struct Boxa *TessBaseAPIGetStrips(TessBaseAPI *handle, struct Pixa **pixa, int **blockids) {
  return InvokeCAPIPtr("TessBaseAPIGetStrips",
                       [&] { return handle->GetStrips(pixa, blockids); });
}

struct Boxa *TessBaseAPIGetWords(TessBaseAPI *handle, struct Pixa **pixa) {
  return InvokeCAPIPtr("TessBaseAPIGetWords", [&] { return handle->GetWords(pixa); });
}

struct Boxa *TessBaseAPIGetConnectedComponents(TessBaseAPI *handle, struct Pixa **cc) {
  return InvokeCAPIPtr("TessBaseAPIGetConnectedComponents",
                       [&] { return handle->GetConnectedComponents(cc); });
}

struct Boxa *TessBaseAPIGetComponentImages(TessBaseAPI *handle, TessPageIteratorLevel level,
                                           BOOL text_only, struct Pixa **pixa, int **blockids) {
  return InvokeCAPIPtr("TessBaseAPIGetComponentImages", [&] {
    return handle->GetComponentImages(level, static_cast<bool>(text_only), pixa, blockids);
  });
}

struct Boxa *TessBaseAPIGetComponentImages1(TessBaseAPI *handle, const TessPageIteratorLevel level,
                                            const BOOL text_only, const BOOL raw_image,
                                            const int raw_padding, struct Pixa **pixa,
                                            int **blockids, int **paraids) {
  return InvokeCAPIPtr("TessBaseAPIGetComponentImages1", [&] {
    return handle->GetComponentImages(level, static_cast<bool>(text_only), raw_image != 0,
                                      raw_padding, pixa, blockids, paraids);
  });
}

int TessBaseAPIGetThresholdedImageScaleFactor(const TessBaseAPI *handle) {
  return InvokeCAPI<int>("TessBaseAPIGetThresholdedImageScaleFactor", 0,
                         [handle] { return handle->GetThresholdedImageScaleFactor(); });
}

TessPageIterator *TessBaseAPIAnalyseLayout(TessBaseAPI *handle) {
  return InvokeCAPIPtr("TessBaseAPIAnalyseLayout", [handle] { return handle->AnalyseLayout(); });
}

int TessBaseAPIRecognize(TessBaseAPI *handle, ETEXT_DESC *monitor) {
  return InvokeCAPIInt("TessBaseAPIRecognize", [&] { return handle->Recognize(monitor); });
}

BOOL TessBaseAPIProcessPages(TessBaseAPI *handle, const char *filename, const char *retry_config,
                             int timeout_millisec, TessResultRenderer *renderer) {
  return InvokeCAPIBool("TessBaseAPIProcessPages", [&] {
    return static_cast<int>(handle->ProcessPages(filename, retry_config, timeout_millisec,
                                                 renderer));
  });
}

BOOL TessBaseAPIProcessPage(TessBaseAPI *handle, struct Pix *pix, int page_index,
                            const char *filename, const char *retry_config, int timeout_millisec,
                            TessResultRenderer *renderer) {
  return InvokeCAPIBool("TessBaseAPIProcessPage", [&] {
    return static_cast<int>(
        handle->ProcessPage(pix, page_index, filename, retry_config, timeout_millisec, renderer));
  });
}

TessResultIterator *TessBaseAPIGetIterator(TessBaseAPI *handle) {
  return InvokeCAPIPtr("TessBaseAPIGetIterator", [handle] { return handle->GetIterator(); });
}

TessMutableIterator *TessBaseAPIGetMutableIterator(TessBaseAPI *handle) {
  return InvokeCAPIPtr("TessBaseAPIGetMutableIterator",
                       [handle] { return handle->GetMutableIterator(); });
}

char *TessBaseAPIGetUTF8Text(TessBaseAPI *handle) {
  return InvokeCAPIPtr("TessBaseAPIGetUTF8Text", [handle] { return handle->GetUTF8Text(); });
}

char *TessBaseAPIGetHOCRText(TessBaseAPI *handle, int page_number) {
  return InvokeCAPIPtr("TessBaseAPIGetHOCRText",
                       [&] { return handle->GetHOCRText(nullptr, page_number); });
}

char *TessBaseAPIGetAltoText(TessBaseAPI *handle, int page_number) {
  return InvokeCAPIPtr("TessBaseAPIGetAltoText",
                       [&] { return handle->GetAltoText(page_number); });
}

char *TessBaseAPIGetPAGEText(TessBaseAPI *handle, int page_number) {
  return InvokeCAPIPtr("TessBaseAPIGetPAGEText", [&] { return handle->GetPAGEText(page_number); });
}

char *TessBaseAPIGetTsvText(TessBaseAPI *handle, int page_number) {
  return InvokeCAPIPtr("TessBaseAPIGetTsvText", [&] { return handle->GetTSVText(page_number); });
}

char *TessBaseAPIGetBoxText(TessBaseAPI *handle, int page_number) {
  return InvokeCAPIPtr("TessBaseAPIGetBoxText", [&] { return handle->GetBoxText(page_number); });
}

char *TessBaseAPIGetWordStrBoxText(TessBaseAPI *handle, int page_number) {
  return InvokeCAPIPtr("TessBaseAPIGetWordStrBoxText",
                       [&] { return handle->GetWordStrBoxText(page_number); });
}

char *TessBaseAPIGetLSTMBoxText(TessBaseAPI *handle, int page_number) {
  return InvokeCAPIPtr("TessBaseAPIGetLSTMBoxText",
                       [&] { return handle->GetLSTMBoxText(page_number); });
}

char *TessBaseAPIGetUNLVText(TessBaseAPI *handle) {
  return InvokeCAPIPtr("TessBaseAPIGetUNLVText", [handle] { return handle->GetUNLVText(); });
}

int TessBaseAPIMeanTextConf(TessBaseAPI *handle) {
  return InvokeCAPI<int>("TessBaseAPIMeanTextConf", 0, [handle] { return handle->MeanTextConf(); });
}

int *TessBaseAPIAllWordConfidences(TessBaseAPI *handle) {
  return InvokeCAPIPtr("TessBaseAPIAllWordConfidences",
                       [handle] { return handle->AllWordConfidences(); });
}

#ifndef DISABLED_LEGACY_ENGINE
BOOL TessBaseAPIAdaptToWordStr(TessBaseAPI *handle, TessPageSegMode mode, const char *wordstr) {
  return InvokeCAPIBool("TessBaseAPIAdaptToWordStr",
                        [&] { return static_cast<int>(handle->AdaptToWordStr(mode, wordstr)); });
}
#endif

void TessBaseAPIClear(TessBaseAPI *handle) {
  InvokeCAPIVoid("TessBaseAPIClear", [handle] { handle->Clear(); });
}

void TessBaseAPIEnd(TessBaseAPI *handle) {
  InvokeCAPIVoid("TessBaseAPIEnd", [handle] { handle->End(); });
}

int TessBaseAPIIsValidWord(TessBaseAPI *handle, const char *word) {
  // Returns 0 (false) on failure, matching the boolean meaning of the result.
  return InvokeCAPI<int>("TessBaseAPIIsValidWord", 0, [&] { return handle->IsValidWord(word); });
}

BOOL TessBaseAPIGetTextDirection(TessBaseAPI *handle, int *out_offset, float *out_slope) {
  return InvokeCAPIBool("TessBaseAPIGetTextDirection", [&] {
    return static_cast<int>(handle->GetTextDirection(out_offset, out_slope));
  });
}

const char *TessBaseAPIGetUnichar(TessBaseAPI *handle, int unichar_id) {
  return InvokeCAPIPtr("TessBaseAPIGetUnichar",
                       [&] { return handle->GetUnichar(unichar_id); });
}

void TessBaseAPISetMinOrientationMargin(TessBaseAPI *handle, double margin) {
  InvokeCAPIVoid("TessBaseAPISetMinOrientationMargin",
                 [&] { handle->set_min_orientation_margin(margin); });
}

int TessBaseAPINumDawgs(const TessBaseAPI *handle) {
  return InvokeCAPI<int>("TessBaseAPINumDawgs", 0, [handle] { return handle->NumDawgs(); });
}

TessOcrEngineMode TessBaseAPIOem(const TessBaseAPI *handle) {
  return InvokeCAPI<TessOcrEngineMode>("TessBaseAPIOem", tesseract::OEM_DEFAULT,
                                       [handle] { return handle->oem(); });
}

void TessBaseGetBlockTextOrientations(TessBaseAPI *handle, int **block_orientation,
                                      bool **vertical_writing) {
  InvokeCAPIVoid("TessBaseGetBlockTextOrientations", [&] {
    handle->GetBlockTextOrientations(block_orientation, vertical_writing);
  });
}

void TessPageIteratorDelete(TessPageIterator *handle) {
  InvokeCAPIVoid("TessPageIteratorDelete", [handle] { delete handle; });
}

TessPageIterator *TessPageIteratorCopy(const TessPageIterator *handle) {
  return InvokeCAPIPtr("TessPageIteratorCopy", [handle] { return new TessPageIterator(*handle); });
}

void TessPageIteratorBegin(TessPageIterator *handle) {
  InvokeCAPIVoid("TessPageIteratorBegin", [handle] { handle->Begin(); });
}

BOOL TessPageIteratorNext(TessPageIterator *handle, TessPageIteratorLevel level) {
  return InvokeCAPIBool("TessPageIteratorNext",
                        [&] { return static_cast<int>(handle->Next(level)); });
}

BOOL TessPageIteratorIsAtBeginningOf(const TessPageIterator *handle, TessPageIteratorLevel level) {
  return InvokeCAPIBool("TessPageIteratorIsAtBeginningOf",
                        [&] { return static_cast<int>(handle->IsAtBeginningOf(level)); });
}

BOOL TessPageIteratorIsAtFinalElement(const TessPageIterator *handle, TessPageIteratorLevel level,
                                      TessPageIteratorLevel element) {
  return InvokeCAPIBool("TessPageIteratorIsAtFinalElement",
                        [&] { return static_cast<int>(handle->IsAtFinalElement(level, element)); });
}

BOOL TessPageIteratorBoundingBox(const TessPageIterator *handle, TessPageIteratorLevel level,
                                 int *left, int *top, int *right, int *bottom) {
  return InvokeCAPIBool("TessPageIteratorBoundingBox", [&] {
    return static_cast<int>(handle->BoundingBox(level, left, top, right, bottom));
  });
}

TessPolyBlockType TessPageIteratorBlockType(const TessPageIterator *handle) {
  return InvokeCAPI<TessPolyBlockType>("TessPageIteratorBlockType", tesseract::PT_UNKNOWN,
                                       [handle] { return handle->BlockType(); });
}

struct Pix *TessPageIteratorGetBinaryImage(const TessPageIterator *handle,
                                           TessPageIteratorLevel level) {
  return InvokeCAPIPtr("TessPageIteratorGetBinaryImage",
                       [&] { return handle->GetBinaryImage(level); });
}

struct Pix *TessPageIteratorGetImage(const TessPageIterator *handle, TessPageIteratorLevel level,
                                     int padding, struct Pix *original_image, int *left, int *top) {
  return InvokeCAPIPtr("TessPageIteratorGetImage", [&] {
    return handle->GetImage(level, padding, original_image, left, top);
  });
}

BOOL TessPageIteratorBaseline(const TessPageIterator *handle, TessPageIteratorLevel level, int *x1,
                              int *y1, int *x2, int *y2) {
  return InvokeCAPIBool("TessPageIteratorBaseline",
                        [&] { return static_cast<int>(handle->Baseline(level, x1, y1, x2, y2)); });
}

void TessPageIteratorOrientation(TessPageIterator *handle, TessOrientation *orientation,
                                 TessWritingDirection *writing_direction,
                                 TessTextlineOrder *textline_order, float *deskew_angle) {
  InvokeCAPIVoid("TessPageIteratorOrientation", [&] {
    handle->Orientation(orientation, writing_direction, textline_order, deskew_angle);
  });
}

void TessPageIteratorParagraphInfo(TessPageIterator *handle,
                                   TessParagraphJustification *justification, BOOL *is_list_item,
                                   BOOL *is_crown, int *first_line_indent) {
  InvokeCAPIVoid("TessPageIteratorParagraphInfo", [&] {
    bool bool_is_list_item;
    bool bool_is_crown;
    handle->ParagraphInfo(justification, &bool_is_list_item, &bool_is_crown, first_line_indent);
    if (is_list_item != nullptr) {
      *is_list_item = static_cast<int>(bool_is_list_item);
    }
    if (is_crown != nullptr) {
      *is_crown = static_cast<int>(bool_is_crown);
    }
  });
}

void TessResultIteratorDelete(TessResultIterator *handle) {
  InvokeCAPIVoid("TessResultIteratorDelete", [handle] { delete handle; });
}

TessResultIterator *TessResultIteratorCopy(const TessResultIterator *handle) {
  return InvokeCAPIPtr("TessResultIteratorCopy",
                       [handle] { return new TessResultIterator(*handle); });
}

TessPageIterator *TessResultIteratorGetPageIterator(TessResultIterator *handle) {
  return InvokeCAPIPtr("TessResultIteratorGetPageIterator", [handle] { return handle; });
}

const TessPageIterator *TessResultIteratorGetPageIteratorConst(const TessResultIterator *handle) {
  return InvokeCAPIPtr("TessResultIteratorGetPageIteratorConst", [handle] { return handle; });
}

TessChoiceIterator *TessResultIteratorGetChoiceIterator(const TessResultIterator *handle) {
  return InvokeCAPIPtr("TessResultIteratorGetChoiceIterator",
                       [handle] { return new TessChoiceIterator(*handle); });
}

BOOL TessResultIteratorNext(TessResultIterator *handle, TessPageIteratorLevel level) {
  return InvokeCAPIBool("TessResultIteratorNext",
                        [&] { return static_cast<int>(handle->Next(level)); });
}

char *TessResultIteratorGetUTF8Text(const TessResultIterator *handle, TessPageIteratorLevel level) {
  return InvokeCAPIPtr("TessResultIteratorGetUTF8Text",
                       [&] { return handle->GetUTF8Text(level); });
}

float TessResultIteratorConfidence(const TessResultIterator *handle, TessPageIteratorLevel level) {
  return InvokeCAPIFloat("TessResultIteratorConfidence",
                         [&] { return handle->Confidence(level); });
}

const char *TessResultIteratorWordRecognitionLanguage(const TessResultIterator *handle) {
  return InvokeCAPIPtr("TessResultIteratorWordRecognitionLanguage",
                       [handle] { return handle->WordRecognitionLanguage(); });
}

const char *TessResultIteratorWordFontAttributes(const TessResultIterator *handle, BOOL *is_bold,
                                                 BOOL *is_italic, BOOL *is_underlined,
                                                 BOOL *is_monospace, BOOL *is_serif,
                                                 BOOL *is_smallcaps, int *pointsize, int *font_id) {
  return InvokeCAPIPtr("TessResultIteratorWordFontAttributes", [&] {
    bool bool_is_bold;
    bool bool_is_italic;
    bool bool_is_underlined;
    bool bool_is_monospace;
    bool bool_is_serif;
    bool bool_is_smallcaps;
    const char *ret = handle->WordFontAttributes(
        &bool_is_bold, &bool_is_italic, &bool_is_underlined, &bool_is_monospace, &bool_is_serif,
        &bool_is_smallcaps, pointsize, font_id);
    if (is_bold != nullptr) {
      *is_bold = static_cast<int>(bool_is_bold);
    }
    if (is_italic != nullptr) {
      *is_italic = static_cast<int>(bool_is_italic);
    }
    if (is_underlined != nullptr) {
      *is_underlined = static_cast<int>(bool_is_underlined);
    }
    if (is_monospace != nullptr) {
      *is_monospace = static_cast<int>(bool_is_monospace);
    }
    if (is_serif != nullptr) {
      *is_serif = static_cast<int>(bool_is_serif);
    }
    if (is_smallcaps != nullptr) {
      *is_smallcaps = static_cast<int>(bool_is_smallcaps);
    }
    return ret;
  });
}

BOOL TessResultIteratorWordIsFromDictionary(const TessResultIterator *handle) {
  return InvokeCAPIBool("TessResultIteratorWordIsFromDictionary",
                        [handle] { return static_cast<int>(handle->WordIsFromDictionary()); });
}

BOOL TessResultIteratorWordIsNumeric(const TessResultIterator *handle) {
  return InvokeCAPIBool("TessResultIteratorWordIsNumeric",
                        [handle] { return static_cast<int>(handle->WordIsNumeric()); });
}

BOOL TessResultIteratorSymbolIsSuperscript(const TessResultIterator *handle) {
  return InvokeCAPIBool("TessResultIteratorSymbolIsSuperscript",
                        [handle] { return static_cast<int>(handle->SymbolIsSuperscript()); });
}

BOOL TessResultIteratorSymbolIsSubscript(const TessResultIterator *handle) {
  return InvokeCAPIBool("TessResultIteratorSymbolIsSubscript",
                        [handle] { return static_cast<int>(handle->SymbolIsSubscript()); });
}

BOOL TessResultIteratorSymbolIsDropcap(const TessResultIterator *handle) {
  return InvokeCAPIBool("TessResultIteratorSymbolIsDropcap",
                        [handle] { return static_cast<int>(handle->SymbolIsDropcap()); });
}

void TessChoiceIteratorDelete(TessChoiceIterator *handle) {
  InvokeCAPIVoid("TessChoiceIteratorDelete", [handle] { delete handle; });
}

BOOL TessChoiceIteratorNext(TessChoiceIterator *handle) {
  return InvokeCAPIBool("TessChoiceIteratorNext",
                        [handle] { return static_cast<int>(handle->Next()); });
}

const char *TessChoiceIteratorGetUTF8Text(const TessChoiceIterator *handle) {
  return InvokeCAPIPtr("TessChoiceIteratorGetUTF8Text",
                       [handle] { return handle->GetUTF8Text(); });
}

float TessChoiceIteratorConfidence(const TessChoiceIterator *handle) {
  return InvokeCAPIFloat("TessChoiceIteratorConfidence", [handle] { return handle->Confidence(); });
}

ETEXT_DESC *TessMonitorCreate() {
  return InvokeCAPIPtr("TessMonitorCreate", [] { return new ETEXT_DESC(); });
}

void TessMonitorDelete(ETEXT_DESC *monitor) {
  InvokeCAPIVoid("TessMonitorDelete", [monitor] { delete monitor; });
}

void TessMonitorSetCancelFunc(ETEXT_DESC *monitor, TessCancelFunc cancelFunc) {
  InvokeCAPIVoid("TessMonitorSetCancelFunc", [&] { monitor->cancel = cancelFunc; });
}

void TessMonitorSetCancelThis(ETEXT_DESC *monitor, void *cancelThis) {
  InvokeCAPIVoid("TessMonitorSetCancelThis", [&] { monitor->cancel_this = cancelThis; });
}

void *TessMonitorGetCancelThis(ETEXT_DESC *monitor) {
  return InvokeCAPIPtr("TessMonitorGetCancelThis", [monitor] { return monitor->cancel_this; });
}

void TessMonitorSetProgressFunc(ETEXT_DESC *monitor, TessProgressFunc progressFunc) {
  InvokeCAPIVoid("TessMonitorSetProgressFunc",
                 [&] { monitor->progress_callback2 = progressFunc; });
}

int TessMonitorGetProgress(ETEXT_DESC *monitor) {
  return InvokeCAPIInt("TessMonitorGetProgress", [monitor] { return monitor->progress; });
}

void TessMonitorSetDeadlineMSecs(ETEXT_DESC *monitor, int deadline) {
  InvokeCAPIVoid("TessMonitorSetDeadlineMSecs",
                 [&] { monitor->set_deadline_msecs(deadline); });
}
