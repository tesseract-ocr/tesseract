/**********************************************************************
 * File:        baseapi.cpp
 * Description: Simple API for calling tesseract.
 * Author:      Ray Smith
 *
 * (C) Copyright 2006, Google Inc.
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

#define _USE_MATH_DEFINES // for M_PI

// Include automatically generated configuration file if running autoconf.
#ifdef HAVE_CONFIG_H
#  include "config_auto.h"
#endif

#include "boxword.h"    // for BoxWord
#include "coutln.h"     // for C_OUTLINE_IT, C_OUTLINE_LIST
#include "dawg_cache.h" // for DawgCache
#include "dict.h"       // for Dict
#include "elst.h"       // for ELIST_ITERATOR, ELISTIZE, ELISTIZEH
#include "environ.h"    // for l_uint8
#ifndef DISABLED_LEGACY_ENGINE
#include "equationdetect.h" // for EquationDetect, destructor of equ_detect_
#endif // ndef DISABLED_LEGACY_ENGINE
#include "errcode.h" // for ASSERT_HOST
#include "helpers.h" // for IntCastRounded, chomp_string, copy_string
#include "host.h"    // for MAX_PATH
#include "image.h"   // for Image, Leptonica (pixDestroy, boxCreate, ...)
#include "imageio.h" // for IFF_TIFF_G4, IFF_TIFF, IFF_TIFF_G3, ...
#ifndef DISABLED_LEGACY_ENGINE
#  include "intfx.h" // for INT_FX_RESULT_STRUCT
#endif
#include "mutableiterator.h" // for MutableIterator
#include "normalis.h"        // for kBlnBaselineOffset, kBlnXHeight
#include "ocrblock.h"        // for BLOCK, BLOCK_IT
#include "ocrrow.h"          // for ROW, ROW_IT
#include "pageres.h"         // for PAGE_RES_IT, WERD_RES, PAGE_RES, CR_DE...
#include "paragraphs.h"      // for DetectParagraphs
#include "params.h"          // for BoolParam, IntParam, DoubleParam, Stri...
#include "pdblock.h"         // for PDBLK
#include "points.h"          // for FCOORD
#include "polyblk.h"         // for POLY_BLOCK
#include "rect.h"            // for TBOX
#include "stepblob.h"        // for C_BLOB_IT, C_BLOB, C_BLOB_LIST
#include "tessdatamanager.h" // for TessdataManager, kTrainedDataSuffix
#include "tesseractclass.h"  // for Tesseract
#include "tprintf.h"         // for tprintf
#include "werd.h"            // for WERD, WERD_IT, W_FUZZY_NON, W_FUZZY_SP
#include "thresholder.h"     // for ImageThresholder

#include <tesseract/baseapi.h>
#include <tesseract/ocrclass.h>       // for ETEXT_DESC
#include <tesseract/osdetect.h>       // for OSResults, OSBestResult, OrientationId...
#include <tesseract/renderer.h>       // for TessResultRenderer
#include <tesseract/resultiterator.h> // for ResultIterator

#include <algorithm> // for std::sort
#include <cmath>    // for round, M_PI
#include <cstdint>  // for int32_t
#include <cstring>  // for strcmp, strcpy
#include <filesystem> // for std::filesystem
#include <fstream>  // for size_t
#include <iostream> // for std::cin
#include <locale>   // for std::locale::classic
#include <memory>   // for std::unique_ptr
#include <set>      // for std::set
#include <sstream>  // for std::stringstream
#include <string_view>
#include <vector>   // for std::vector

#ifdef HAVE_LIBCURL
#  include <curl/curl.h>
#endif

#ifdef __linux__
#  include <csignal> // for sigaction, SA_RESETHAND, SIGBUS, SIGFPE
#endif

#if defined(_WIN32)
#  include <fcntl.h> // for _O_BINARY
#  include <io.h>    // for _setmode
#endif

namespace tesseract {

static BOOL_VAR(stream_filelist, false, "Stream a filelist from stdin");
static STRING_VAR(document_title, "", "Title of output document (used for hOCR and PDF output)");
#ifdef HAVE_LIBCURL
static INT_VAR(curl_timeout, 0, "Timeout for curl in seconds");
static STRING_VAR(curl_cookiefile, "", "File with cookie data for curl");
#endif

/** Minimum sensible image size to be worth running Tesseract. */
const int kMinRectSize = 10;
/** Character returned when Tesseract couldn't recognize as anything. */
const char kTesseractReject = '~';
/** Character used by UNLV error counter as a reject. */
const char kUNLVReject = '~';
/** Character used by UNLV as a suspect marker. */
const char kUNLVSuspect = '^';

#ifndef DISABLED_LEGACY_ENGINE
/**
 * Filename used for input image file, from which to derive a name to search
 * for a possible UNLV zone file, if none is specified by SetInputName.
 */
static const char *kInputFile = "noname.tif";
static const char kUnknownFontName[] = "UnknownFont";

static STRING_VAR(classify_font_name, kUnknownFontName,
                  "Default font name to be used in training");

// Finds the name of the training font and returns it in fontname, by cutting
// it out based on the expectation that the filename is of the form:
// /path/to/dir/[lang].[fontname].exp[num]
// The [lang], [fontname] and [num] fields should not have '.' characters.
// If the global parameter classify_font_name is set, its value is used instead.
static void ExtractFontName(std::string_view filename, std::string* fontname) {
  *fontname = classify_font_name;
  if (*fontname == kUnknownFontName) {
    // filename is expected to be of the form [lang].[fontname].exp[num]
    // The [lang], [fontname] and [num] fields should not have '.' characters.
    auto basename_pos = filename.find_last_of('/');
    auto view = (basename_pos != std::string_view::npos)
                    ? filename.substr(basename_pos + 1)
                    : filename;
    auto firstdot = view.find_first_of('.');
    auto lastdot = view.find_last_of('.');
    if (firstdot != lastdot && firstdot != std::string_view::npos &&
        lastdot != std::string_view::npos) {
      ++firstdot;
      *fontname = view.substr(firstdot, lastdot - firstdot);
    }
  }
}
#endif

/* Add all available languages recursively.
 */
static void addAvailableLanguages(const std::string &datadir,
                                  std::vector<std::string> *langs) {
  // Use the functions which report an error instead of throwing an exception:
  // a directory which does not exist or cannot be read has no languages.
  std::error_code ec;
  std::filesystem::recursive_directory_iterator it(datadir,
      std::filesystem::directory_options::follow_directory_symlink |
      std::filesystem::directory_options::skip_permission_denied, ec);
  for (; !ec && it != std::filesystem::recursive_directory_iterator();
       it.increment(ec)) {
    auto path = it->path().lexically_relative(datadir);
    if (path.extension() == ".traineddata") {
      langs->push_back(path.replace_extension("").string());
    }
  }
}

TessBaseAPI::TessBaseAPI()
    : tesseract_(nullptr)
    , osd_tesseract_(nullptr)
    , equ_detect_(nullptr)
    , reader_(nullptr)
    ,
    // thresholder_ is initialized to nullptr here, but will be set before use
    // by: A constructor of a derived API or created
    // implicitly when used in InternalSetImage.
    thresholder_(nullptr)
    , paragraph_models_(nullptr)
    , block_list_(nullptr)
    , page_res_(nullptr)
    , last_oem_requested_(OEM_DEFAULT)
    , recognition_done_(false)
    , rect_left_(0)
    , rect_top_(0)
    , rect_width_(0)
    , rect_height_(0)
    , image_width_(0)
    , image_height_(0) {
}

TessBaseAPI::~TessBaseAPI() {
  End();
}

/**
 * Returns the version identifier as a static string. Do not delete.
 */
const char *TessBaseAPI::Version() {
  return TESSERACT_VERSION_STR;
}

/**
 * Set the name of the input file. Needed only for training and
 * loading a UNLV zone file.
 */
void TessBaseAPI::SetInputName(const char *name) {
  input_file_ = name ? name : "";
}

/** Set the name of the output files. Needed only for debugging. */
void TessBaseAPI::SetOutputName(const char *name) {
  output_file_ = name ? name : "";
}

bool TessBaseAPI::SetVariable(const char *name, const char *value) {
  if (tesseract_ == nullptr) {
    tesseract_ = new Tesseract;
  }
  return ParamUtils::SetParam(name, value, SET_PARAM_CONSTRAINT_NON_INIT_ONLY,
                              tesseract_->params());
}

bool TessBaseAPI::SetDebugVariable(const char *name, const char *value) {
  if (tesseract_ == nullptr) {
    tesseract_ = new Tesseract;
  }
  return ParamUtils::SetParam(name, value, SET_PARAM_CONSTRAINT_DEBUG_ONLY, tesseract_->params());
}

bool TessBaseAPI::GetIntVariable(const char *name, int *value) const {
  auto *p = ParamUtils::FindParam<IntParam>(name, GlobalParams()->int_params,
                                            tesseract_->params()->int_params);
  if (p == nullptr) {
    return false;
  }
  *value = static_cast<int32_t>(*p);
  return true;
}

bool TessBaseAPI::GetBoolVariable(const char *name, bool *value) const {
  auto *p = ParamUtils::FindParam<BoolParam>(name, GlobalParams()->bool_params,
                                             tesseract_->params()->bool_params);
  if (p == nullptr) {
    return false;
  }
  *value = bool(*p);
  return true;
}

const char *TessBaseAPI::GetStringVariable(const char *name) const {
  auto *p = ParamUtils::FindParam<StringParam>(name, GlobalParams()->string_params,
                                               tesseract_->params()->string_params);
  return (p != nullptr) ? p->c_str() : nullptr;
}

bool TessBaseAPI::GetDoubleVariable(const char *name, double *value) const {
  auto *p = ParamUtils::FindParam<DoubleParam>(name, GlobalParams()->double_params,
                                               tesseract_->params()->double_params);
  if (p == nullptr) {
    return false;
  }
  *value = static_cast<double>(*p);
  return true;
}

/** Get value of named variable as a string, if it exists. */
bool TessBaseAPI::GetVariableAsString(const char *name, std::string *val) const {
  return ParamUtils::GetParamAsString(name, tesseract_->params(), val);
}

#ifndef DISABLED_LEGACY_ENGINE

/** Print Tesseract fonts table to the given file. */
void TessBaseAPI::PrintFontsTable(FILE *fp) const {
  const int fontinfo_size = tesseract_->get_fontinfo_table().size();
  for (int font_index = 1; font_index < fontinfo_size; ++font_index) {
    FontInfo font = tesseract_->get_fontinfo_table().at(font_index);
    fprintf(fp, "ID=%3d: %s is_italic=%s is_bold=%s"
                " is_fixed_pitch=%s is_serif=%s is_fraktur=%s\n",
                font_index, font.name,
                font.is_italic() ? "true" : "false",
                font.is_bold() ? "true" : "false",
                font.is_fixed_pitch() ? "true" : "false",
                font.is_serif() ? "true" : "false",
                font.is_fraktur() ? "true" : "false");
  }
}

#endif

/** Print Tesseract parameters to the given file. */
void TessBaseAPI::PrintVariables(FILE *fp) const {
  ParamUtils::PrintParams(fp, tesseract_->params());
}

/**
 * The datapath must be the name of the data directory or
 * some other file in which the data directory resides (for instance argv[0].)
 * The language is (usually) an ISO 639-3 string. If it is nullptr or empty,
 * no language data is loaded and Recognize fails.
 * If numeric_mode is true, then only digits and Roman numerals will
 * be returned.
 * @return: 0 on success and -1 on initialization failure.
 */
int TessBaseAPI::Init(const char *datapath, const char *language, OcrEngineMode oem, char **configs,
                      int configs_size, const std::vector<std::string> *vars_vec,
                      const std::vector<std::string> *vars_values, bool set_only_non_debug_params) {
  return Init(datapath, 0, language, oem, configs, configs_size, vars_vec, vars_values,
              set_only_non_debug_params, nullptr);
}

// In-memory version reads the traineddata file directly from the given
// data[data_size] array. Also implements the version with a datapath in data,
// flagged by data_size = 0.
int TessBaseAPI::Init(const char *data, int data_size, const char *language, OcrEngineMode oem,
                      char **configs, int configs_size, const std::vector<std::string> *vars_vec,
                      const std::vector<std::string> *vars_values, bool set_only_non_debug_params,
                      FileReader reader) {
  if (language == nullptr) {
    language = "";
  }
  if (data == nullptr) {
    data = "";
  }
  std::string datapath = data_size == 0 ? data : language;
  // If the datapath, OcrEngineMode or the language have changed - start again.
  // Note that the language_ field stores the last requested language that was
  // initialized successfully. tesseract_->lang only holds the first loaded
  // language, so compare the full requested string.
  if (tesseract_ != nullptr &&
      (datapath_.empty() || language_.empty() || datapath_ != datapath ||
       last_oem_requested_ != oem || language_ != language)) {
    // The results of the last page point into the old tesseract_ object.
    ClearResults();
    delete tesseract_;
    tesseract_ = nullptr;
  }
  bool reset_classifier = true;
  if (tesseract_ == nullptr) {
    reset_classifier = false;
    tesseract_ = new Tesseract;
    if (reader != nullptr) {
      reader_ = reader;
    }
    TessdataManager mgr(reader_);
    if (data_size != 0) {
      mgr.LoadMemBuffer(language, data, data_size);
    }
    if (tesseract_->init_tesseract(datapath, output_file_, language, oem, configs,
                                   configs_size, vars_vec, vars_values, set_only_non_debug_params,
                                   &mgr) != 0) {
      return -1;
    }
  }

  // Update datapath and language requested for the last valid initialization.
  datapath_ = std::move(datapath);
  if (datapath_.empty() && !tesseract_->datadir.empty()) {
    datapath_ = tesseract_->datadir;
  }

  language_ = language;
  last_oem_requested_ = oem;

#ifndef DISABLED_LEGACY_ENGINE
  // For same language and datapath, just reset the adaptive classifier.
  if (reset_classifier) {
    tesseract_->ResetAdaptiveClassifier();
  }
#endif // ndef DISABLED_LEGACY_ENGINE
  return 0;
}

/**
 * Returns the languages string used in the last valid initialization.
 * If the last initialization specified "deu+hin" then that will be
 * returned. If hin loaded eng automatically as well, then that will
 * not be included in this list. To find the languages actually
 * loaded use GetLoadedLanguagesAsVector.
 * The returned string should NOT be deleted.
 */
const char *TessBaseAPI::GetInitLanguagesAsString() const {
  return language_.c_str();
}

/**
 * Returns the loaded languages in the vector of std::string.
 * Includes all languages loaded by the last Init, including those loaded
 * as dependencies of other loaded languages.
 */
void TessBaseAPI::GetLoadedLanguagesAsVector(std::vector<std::string> *langs) const {
  langs->clear();
  if (tesseract_ != nullptr) {
    langs->push_back(tesseract_->lang);
    int num_subs = tesseract_->num_sub_langs();
    for (int i = 0; i < num_subs; ++i) {
      langs->push_back(tesseract_->get_sub_lang(i)->lang);
    }
  }
}

/**
 * Returns the available languages in the sorted vector of std::string.
 */
void TessBaseAPI::GetAvailableLanguagesAsVector(std::vector<std::string> *langs) const {
  langs->clear();
  if (tesseract_ != nullptr) {
    addAvailableLanguages(tesseract_->datadir, langs);
    std::sort(langs->begin(), langs->end());
  }
}

/**
 * Init only for page layout analysis. Use only for calls to SetImage and
 * AnalysePage. Calls that attempt recognition will generate an error.
 */
void TessBaseAPI::InitForAnalysePage() {
  if (tesseract_ == nullptr) {
    tesseract_ = new Tesseract;
#ifndef DISABLED_LEGACY_ENGINE
    tesseract_->InitAdaptiveClassifier(nullptr);
#endif
  }
}

/**
 * Read a "config" file containing a set of parameter name, value pairs.
 * Searches the standard places: tessdata/configs, tessdata/tessconfigs
 * and also accepts a relative or absolute path name.
 */
void TessBaseAPI::ReadConfigFile(const char *filename) {
  tesseract_->read_config_file(filename, SET_PARAM_CONSTRAINT_NON_INIT_ONLY);
}

/** Same as above, but only set debug params from the given config file. */
void TessBaseAPI::ReadDebugConfigFile(const char *filename) {
  tesseract_->read_config_file(filename, SET_PARAM_CONSTRAINT_DEBUG_ONLY);
}

/**
 * Set the current page segmentation mode. Defaults to PSM_AUTO.
 * The mode is stored as an IntParam so it can also be modified by
 * ReadConfigFile or SetVariable("tessedit_pageseg_mode", mode as string).
 */
void TessBaseAPI::SetPageSegMode(PageSegMode mode) {
  if (tesseract_ == nullptr) {
    tesseract_ = new Tesseract;
  }
  tesseract_->tessedit_pageseg_mode.set_value(mode);
}

/** Return the current page segmentation mode. */
PageSegMode TessBaseAPI::GetPageSegMode() const {
  if (tesseract_ == nullptr) {
    return PSM_SINGLE_BLOCK;
  }
  return static_cast<PageSegMode>(static_cast<int>(tesseract_->tessedit_pageseg_mode));
}

/**
 * Recognize a rectangle from an image and return the result as a string.
 * May be called many times for a single Init.
 * Currently has no error checking.
 * Greyscale of 8 and color of 24 or 32 bits per pixel may be given.
 * Palette color images will not work properly and must be converted to
 * 24 bit.
 * Binary images of 1 bit per pixel may also be given but they must be
 * byte packed with the MSB of the first byte being the first pixel, and a
 * one pixel is WHITE. For binary images set bytes_per_pixel=0.
 * The recognized text is returned as a char* which is coded
 * as UTF8 and must be freed with the delete [] operator.
 */
char *TessBaseAPI::TesseractRect(const unsigned char *imagedata, int bytes_per_pixel,
                                 int bytes_per_line, int left, int top, int width, int height) {
  if (tesseract_ == nullptr || width < kMinRectSize || height < kMinRectSize) {
    return nullptr; // Nothing worth doing.
  }

  // Since this original api didn't give the exact size of the image,
  // we have to invent a reasonable value.
  int bits_per_pixel = bytes_per_pixel == 0 ? 1 : bytes_per_pixel * 8;
  SetImage(imagedata, bytes_per_line * 8 / bits_per_pixel, height + top, bytes_per_pixel,
           bytes_per_line);
  SetRectangle(left, top, width, height);

  return GetUTF8Text();
}

#ifndef DISABLED_LEGACY_ENGINE
/**
 * Call between pages or documents etc to free up memory and forget
 * adaptive data.
 */
void TessBaseAPI::ClearAdaptiveClassifier() {
  if (tesseract_ == nullptr) {
    return;
  }
  tesseract_->ResetAdaptiveClassifier();
  tesseract_->ResetDocumentDictionary();
}
#endif // ndef DISABLED_LEGACY_ENGINE

/**
 * Provide an image for Tesseract to recognize. Format is as
 * TesseractRect above. Copies the image buffer and converts to Pix.
 * SetImage clears all recognition results, and sets the rectangle to the
 * full image, so it may be followed immediately by a GetUTF8Text, and it
 * will automatically perform recognition.
 */
void TessBaseAPI::SetImage(const unsigned char *imagedata, int width, int height,
                           int bytes_per_pixel, int bytes_per_line) {
  if (InternalSetImage()) {
    thresholder_->SetImage(imagedata, width, height, bytes_per_pixel, bytes_per_line);
    SetInputImage(thresholder_->GetPixRect());
  }
}

void TessBaseAPI::SetSourceResolution(int ppi) {
  if (thresholder_) {
    thresholder_->SetSourceYResolution(ppi);
  } else {
    tprintf("Please call SetImage before SetSourceResolution.\n");
  }
}

/**
 * Provide an image for Tesseract to recognize. As with SetImage above,
 * Tesseract takes its own copy of the image, so it need not persist until
 * after Recognize.
 * Pix vs raw, which to use?
 * Use Pix where possible. Tesseract uses Pix as its internal representation
 * and it is therefore more efficient to provide a Pix directly.
 */
void TessBaseAPI::SetImage(Pix *pix) {
  if (InternalSetImage()) {
    if (pixGetSpp(pix) == 4 && pixGetInputFormat(pix) == IFF_PNG) {
      // remove alpha channel from png
      // The image belongs to the caller and may be in use by other threads,
      // so work on a private copy: the result must not be written back, and
      // pixRemoveAlpha temporarily changes the reference count of its input.
      Pix *p1 = pixCopy(nullptr, pix);
      Pix *p2 = pixRemoveAlpha(p1);
      pixDestroy(&p1);
      pixSetSpp(p2, 3);
      thresholder_->SetImage(p2);
      pixDestroy(&p2);
    } else {
      thresholder_->SetImage(pix);
    }
    SetInputImage(thresholder_->GetPixRect());
  }
}

/**
 * Restrict recognition to a sub-rectangle of the image. Call after SetImage.
 * The rectangle is clipped to the image.
 * Each SetRectangle clears the recognition results so multiple rectangles
 * can be recognized with the same image.
 */
void TessBaseAPI::SetRectangle(int left, int top, int width, int height) {
  if (thresholder_ == nullptr) {
    return;
  }
  thresholder_->SetRectangle(left, top, width, height);
  ClearResults();
}

/**
 * ONLY available after SetImage if you have Leptonica installed.
 * Get a copy of the internal thresholded image from Tesseract.
 */
Pix *TessBaseAPI::GetThresholdedImage() {
  if (tesseract_ == nullptr || thresholder_ == nullptr) {
    return nullptr;
  }
  if (tesseract_->pix_binary() == nullptr && !Threshold(&tesseract_->mutable_pix_binary()->pix_)) {
    return nullptr;
  }
  return tesseract_->pix_binary().clone();
}

/**
 * Get the result of page layout analysis as a leptonica-style
 * Boxa, Pixa pair, in reading order.
 * Can be called before or after Recognize.
 */
Boxa *TessBaseAPI::GetRegions(Pixa **pixa) {
  return GetComponentImages(RIL_BLOCK, false, pixa, nullptr);
}

int TessBaseAPI::GetTableCount() const {
  return page_res_ == nullptr ? 0 : static_cast<int>(tesseract_->tables().size());
}

bool TessBaseAPI::GetTableSize(int table, int *rows, int *columns) const {
  if (rows == nullptr || columns == nullptr || table < 0 || table >= GetTableCount()) {
    return false;
  }
  const auto &grid = tesseract_->tables()[table];
  *rows = static_cast<int>(grid.y.size()) - 1;
  *columns = static_cast<int>(grid.x.size()) - 1;
  return true;
}

bool TessBaseAPI::GetTableCellBoundingBox(int table, int row, int column, int *left, int *top,
                                         int *right, int *bottom) const {
  if (left == nullptr || top == nullptr || right == nullptr || bottom == nullptr) {
    return false;
  }
  int rows, columns;
  if (!GetTableSize(table, &rows, &columns) || row < 0 || row >= rows ||
      column < 0 || column >= columns) {
    return false;
  }
  const int scale = GetThresholdedImageScaleFactor();
  if (scale <= 0) {
    return false;
  }
  const auto &grid = tesseract_->tables()[table];
  // Layout uses a bottom-left origin, so the last interval is the top row.
  TBOX box(grid.x[column], grid.y[rows - row - 1], grid.x[column + 1], grid.y[rows - row]);
  box.rotate_large(grid.rotation);
  const int height = rect_height_ * scale;
  const int clipped_left = ClipToRange(box.left() / scale, 0, rect_width_);
  const int clipped_top = ClipToRange((height - box.top()) / scale, 0, rect_height_);
  *left = rect_left_ + clipped_left;
  *top = rect_top_ + clipped_top;
  *right = rect_left_ + ClipToRange((box.right() + scale - 1) / scale, clipped_left, rect_width_);
  *bottom =
      rect_top_ + ClipToRange((height - box.bottom() + scale - 1) / scale, clipped_top, rect_height_);
  return true;
}

/**
 * Get the textlines as a leptonica-style Boxa, Pixa pair, in reading order.
 * Can be called before or after Recognize.
 * If blockids is not nullptr, the block-id of each line is also returned as an
 * array of one element per line. delete [] after use.
 * If paraids is not nullptr, the paragraph-id of each line within its block is
 * also returned as an array of one element per line. delete [] after use.
 */
Boxa *TessBaseAPI::GetTextlines(const bool raw_image, const int raw_padding, Pixa **pixa,
                                int **blockids, int **paraids) {
  return GetComponentImages(RIL_TEXTLINE, true, raw_image, raw_padding, pixa, blockids, paraids);
}

/**
 * Get textlines and strips of image regions as a leptonica-style Boxa, Pixa
 * pair, in reading order. Enables downstream handling of non-rectangular
 * regions.
 * Can be called before or after Recognize.
 * If blockids is not nullptr, the block-id of each line is also returned as an
 * array of one element per line. delete [] after use.
 */
Boxa *TessBaseAPI::GetStrips(Pixa **pixa, int **blockids) {
  return GetComponentImages(RIL_TEXTLINE, false, pixa, blockids);
}

/**
 * Get the words as a leptonica-style
 * Boxa, Pixa pair, in reading order.
 * Can be called before or after Recognize.
 */
Boxa *TessBaseAPI::GetWords(Pixa **pixa) {
  return GetComponentImages(RIL_WORD, true, pixa, nullptr);
}

/**
 * Gets the individual connected (text) components (created
 * after pages segmentation step, but before recognition)
 * as a leptonica-style Boxa, Pixa pair, in reading order.
 * Can be called before or after Recognize.
 */
Boxa *TessBaseAPI::GetConnectedComponents(Pixa **pixa) {
  return GetComponentImages(RIL_SYMBOL, true, pixa, nullptr);
}

/**
 * Get the given level kind of components (block, textline, word etc.) as a
 * leptonica-style Boxa, Pixa pair, in reading order.
 * Can be called before or after Recognize.
 * If blockids is not nullptr, the block-id of each component is also returned
 * as an array of one element per component. delete [] after use.
 * If text_only is true, then only text components are returned.
 */
Boxa *TessBaseAPI::GetComponentImages(PageIteratorLevel level, bool text_only, bool raw_image,
                                      const int raw_padding, Pixa **pixa, int **blockids,
                                      int **paraids) {
  /*non-const*/ std::unique_ptr</*non-const*/ PageIterator> page_it(GetIterator());
  if (page_it == nullptr) {
    page_it.reset(AnalyseLayout());
  }
  if (page_it == nullptr) {
    return nullptr; // Failed.
  }

  // Count the components to get a size for the arrays.
  int component_count = 0;
  int left, top, right, bottom;

  if (raw_image) {
    // Get bounding box in original raw image with padding.
    do {
      if (page_it->BoundingBox(level, raw_padding, &left, &top, &right, &bottom) &&
          (!text_only || PTIsTextType(page_it->BlockType()))) {
        ++component_count;
      }
    } while (page_it->Next(level));
  } else {
    // Get bounding box from binarized imaged. Note that this could be
    // differently scaled from the original image.
    do {
      if (page_it->BoundingBoxInternal(level, &left, &top, &right, &bottom) &&
          (!text_only || PTIsTextType(page_it->BlockType()))) {
        ++component_count;
      }
    } while (page_it->Next(level));
  }

  Boxa *boxa = boxaCreate(component_count);
  if (pixa != nullptr) {
    *pixa = pixaCreate(component_count);
  }
  if (blockids != nullptr) {
    *blockids = new int[component_count];
  }
  if (paraids != nullptr) {
    *paraids = new int[component_count];
  }

  int blockid = 0;
  int paraid = 0;
  int component_index = 0;
  page_it->Begin();
  do {
    bool got_bounding_box;
    if (raw_image) {
      got_bounding_box = page_it->BoundingBox(level, raw_padding, &left, &top, &right, &bottom);
    } else {
      got_bounding_box = page_it->BoundingBoxInternal(level, &left, &top, &right, &bottom);
    }
    if (got_bounding_box && (!text_only || PTIsTextType(page_it->BlockType()))) {
      Box *lbox = boxCreate(left, top, right - left, bottom - top);
      boxaAddBox(boxa, lbox, L_INSERT);
      if (pixa != nullptr) {
        Pix *pix = nullptr;
        if (raw_image) {
          pix = page_it->GetImage(level, raw_padding, GetInputImage(), &left, &top);
        } else {
          pix = page_it->GetBinaryImage(level);
        }
        pixaAddPix(*pixa, pix, L_INSERT);
        pixaAddBox(*pixa, lbox, L_CLONE);
      }
      if (paraids != nullptr) {
        (*paraids)[component_index] = paraid;
        if (page_it->IsAtFinalElement(RIL_PARA, level)) {
          ++paraid;
        }
      }
      if (blockids != nullptr) {
        (*blockids)[component_index] = blockid;
        if (page_it->IsAtFinalElement(RIL_BLOCK, level)) {
          ++blockid;
          paraid = 0;
        }
      }
      ++component_index;
    }
  } while (page_it->Next(level));
  return boxa;
}

int TessBaseAPI::GetThresholdedImageScaleFactor() const {
  if (thresholder_ == nullptr) {
    return 0;
  }
  return thresholder_->GetScaleFactor();
}

/**
 * Runs page layout analysis in the mode set by SetPageSegMode.
 * May optionally be called prior to Recognize to get access to just
 * the page layout results. Returns an iterator to the results.
 * If merge_similar_words is true, words are combined where suitable for use
 * with a line recognizer. Use if you want to use AnalyseLayout to find the
 * textlines, and then want to process textline fragments with an external
 * line recognizer.
 * Returns nullptr on error or an empty page.
 * The returned iterator must be deleted after use.
 * WARNING! This class points to data held within the TessBaseAPI class, and
 * therefore can only be used while the TessBaseAPI class still exists and
 * has not been subjected to a call of Init, SetImage, Recognize, Clear, End
 * DetectOS, or anything else that changes the internal PAGE_RES.
 */
PageIterator *TessBaseAPI::AnalyseLayout() {
  return AnalyseLayout(false);
}

PageIterator *TessBaseAPI::AnalyseLayout(bool merge_similar_words) {
  if (FindLines() == 0) {
    if (block_list_->empty()) {
      return nullptr; // The page was empty.
    }
    delete page_res_;
    page_res_ = new PAGE_RES(merge_similar_words, block_list_, nullptr);
    DetectParagraphs(false);
    return new PageIterator(page_res_, tesseract_, thresholder_->GetScaleFactor(),
                            thresholder_->GetScaledYResolution(), rect_left_, rect_top_,
                            rect_width_, rect_height_);
  }
  return nullptr;
}

/**
 * Recognize the tesseract global image and return the result as Tesseract
 * internal structures.
 */
int TessBaseAPI::Recognize(ETEXT_DESC *monitor) {
  if (tesseract_ == nullptr) {
    return -1;
  }
  // Training line recognition (tessedit_train_line_recognizer, used by the
  // lstm.train config together with tessedit_init_config_only) needs no model.
  if (!tesseract_->tessedit_train_line_recognizer &&
      tesseract_->unicharset.size() <= SPECIAL_UNICHAR_CODES_COUNT) {
    // Only the special unichars are present, so no language data was loaded:
    // Init was called without a language (which loads nothing), Init failed
    // before the unicharset was loaded (for example because the traineddata
    // file is missing), or only InitForAnalysePage was used. Recognition needs
    // a model. An Init that fails after the unicharset was loaded is not
    // detected here.
    tprintf("Error: Recognize called without a loaded language. Pass a language to Init.\n");
    return -1;
  }
  tesseract_->set_auto_columns_used(0);
  // Automatic multi-column (newspaper) support: when enabled, detect the
  // column gutters, recognise each column independently and merge the results
  // in column-major order. If no gutter is found (single-column or irregular
  // page) this returns 0 and we fall through to the normal path below.
  // Only the page segmentation modes which look for columns themselves get
  // it: the other ones say that the page has a single column, block, line or
  // word, or take the blocks from a zone file for the whole page.
  // The modes below which take the segmentation from a box file, make
  // training data or show the results need the normal path.
  bool by_columns = tesseract_->textord_auto_columns &&
                    PSM_COL_FIND_ENABLED(tesseract_->tessedit_pageseg_mode) &&
                    !tesseract_->tessedit_train_line_recognizer &&
                    !tesseract_->interactive_display_mode;
#ifndef DISABLED_LEGACY_ENGINE
  if (tesseract_->tessedit_resegment_from_line_boxes ||
      tesseract_->tessedit_resegment_from_boxes ||
      tesseract_->tessedit_make_boxes_from_boxes ||
      tesseract_->tessedit_train_from_boxes ||
      tesseract_->tessedit_ambigs_training) {
    by_columns = false;
  }
#endif // ndef DISABLED_LEGACY_ENGINE
  if (by_columns) {
    const int result = RecognizeMultiColumn(monitor);
    if (result != 0) {
      return result > 0 ? 0 : -1;
    }
  }
  if (FindLines() != 0) {
    return -1;
  }
  delete page_res_;
  recognition_done_ = true;
  if (block_list_->empty()) {
    page_res_ = new PAGE_RES(false, block_list_, &tesseract_->prev_word_best_choice_);
    return 0; // Empty page.
  }

  tesseract_->SetBlackAndWhitelist();
#ifndef DISABLED_LEGACY_ENGINE
  if (tesseract_->tessedit_resegment_from_line_boxes) {
    page_res_ = tesseract_->ApplyBoxes(input_file_.c_str(), true, block_list_);
  } else if (tesseract_->tessedit_resegment_from_boxes) {
    page_res_ = tesseract_->ApplyBoxes(input_file_.c_str(), false, block_list_);
  } else
#endif // ndef DISABLED_LEGACY_ENGINE
  {
    page_res_ =
        new PAGE_RES(tesseract_->AnyLSTMLang(), block_list_, &tesseract_->prev_word_best_choice_);
  }

  if (page_res_ == nullptr) {
    // ApplyBoxes failed (no box file), so there is no result.
    recognition_done_ = false;
    return -1;
  }

  if (tesseract_->tessedit_train_line_recognizer) {
    if (!tesseract_->TrainLineRecognizer(input_file_.c_str(), output_file_, block_list_)) {
      // The words in page_res_ have no choices.
      recognition_done_ = false;
      return -1;
    }
    tesseract_->CorrectClassifyWords(page_res_);
    return 0;
  }
#ifndef DISABLED_LEGACY_ENGINE
  if (tesseract_->tessedit_make_boxes_from_boxes) {
    tesseract_->CorrectClassifyWords(page_res_);
    return 0;
  }
#endif // ndef DISABLED_LEGACY_ENGINE

  int result = 0;
  if (tesseract_->interactive_display_mode) {
#ifndef GRAPHICS_DISABLED
    tesseract_->pgeditor_main(rect_width_, rect_height_, page_res_);
#endif // !GRAPHICS_DISABLED
       // The page_res is invalid after an interactive session, so cleanup
       // in a way that lets us continue to the next page without crashing.
    delete page_res_;
    page_res_ = nullptr;
    recognition_done_ = false;
    return -1;
#ifndef DISABLED_LEGACY_ENGINE
  } else if (tesseract_->tessedit_train_from_boxes) {
    std::string fontname;
    ExtractFontName(output_file_, &fontname);
    tesseract_->ApplyBoxTraining(fontname, page_res_);
  } else if (tesseract_->tessedit_ambigs_training) {
    FILE *training_output_file = tesseract_->init_recog_training(input_file_.c_str());
    // OCR the page segmented into words by tesseract.
    tesseract_->recog_training_segmented(input_file_.c_str(), page_res_,
                                         training_output_file);
    fclose(training_output_file);
#endif // ndef DISABLED_LEGACY_ENGINE
  } else {
    // Now run the main recognition.
    bool wait_for_text = true;
    GetBoolVariable("paragraph_text_based", &wait_for_text);
    if (!wait_for_text) {
      DetectParagraphs(false);
    }
    if (tesseract_->recog_all_words(page_res_, monitor, nullptr, nullptr, 0)) {
      if (wait_for_text) {
        DetectParagraphs(true);
      }
    } else {
      result = -1;
    }
  }
  return result;
}

// Takes ownership of the input pix.
void TessBaseAPI::SetInputImage(Pix *pix) {
  tesseract_->set_pix_original(pix);
}

Pix *TessBaseAPI::GetInputImage() {
  return tesseract_->pix_original();
}

const char *TessBaseAPI::GetInputName() {
  if (!input_file_.empty()) {
    return input_file_.c_str();
  }
  return nullptr;
}

const char *TessBaseAPI::GetDatapath() {
  return tesseract_->datadir.c_str();
}

int TessBaseAPI::GetSourceYResolution() {
  if (thresholder_ == nullptr)
    return -1;
  return thresholder_->GetSourceYResolution();
}

// If flist exists, get data from there. Otherwise get data from buf.
// Seems convoluted, but is the easiest way I know of to meet multiple
// goals. Support streaming from stdin, and also work on platforms
// lacking fmemopen.
// TODO: check different logic for flist/buf and simplify.
bool TessBaseAPI::ProcessPagesFileList(FILE *flist, std::string *buf, const char *retry_config,
                                       int timeout_millisec, TessResultRenderer *renderer,
                                       int tessedit_page_number) {
  if (!flist && !buf) {
    return false;
  }
  unsigned page = (tessedit_page_number >= 0) ? tessedit_page_number : 0;
  char pagename[MAX_PATH];

  std::vector<std::string> lines;
  if (!flist) {
    std::string line;
    for (const auto ch : *buf) {
      if (ch == '\n') {
        lines.push_back(std::move(line));
        line.clear();
      } else {
        line.push_back(ch);
      }
    }
    if (!line.empty()) {
      // Add last line without terminating LF.
      lines.push_back(std::move(line));
    }
    if (lines.empty()) {
      return false;
    }
  }

  // Skip to the requested page number.
  for (unsigned i = 0; i < page; i++) {
    if (flist) {
      if (fgets(pagename, sizeof(pagename), flist) == nullptr) {
        break;
      }
    }
  }

  // Begin producing output
  if (renderer && !renderer->BeginDocument(document_title.c_str())) {
    return false;
  }

  // Loop over all pages - or just the requested one
  while (true) {
    if (flist) {
      if (fgets(pagename, sizeof(pagename), flist) == nullptr) {
        break;
      }
    } else {
      if (page >= lines.size()) {
        break;
      }
      snprintf(pagename, sizeof(pagename), "%s", lines[page].c_str());
    }
    chomp_string(pagename);
    Pix *pix = pixRead(pagename);
    if (pix == nullptr) {
      tprintf("Image file %s cannot be read!\n", pagename);
      return false;
    }
    tprintf("Page %u : %s\n", page, pagename);
    bool r = ProcessPage(pix, page, pagename, retry_config, timeout_millisec, renderer);
    pixDestroy(&pix);
    if (!r) {
      return false;
    }
    if (tessedit_page_number >= 0) {
      break;
    }
    ++page;
  }

  // Finish producing output
  if (renderer && !renderer->EndDocument()) {
    return false;
  }
  return true;
}

bool TessBaseAPI::ProcessPagesMultipageTiff(const l_uint8 *data, size_t size, const char *filename,
                                            const char *retry_config, int timeout_millisec,
                                            TessResultRenderer *renderer,
                                            int tessedit_page_number) {
  Pix *pix = nullptr;
  int page = (tessedit_page_number >= 0) ? tessedit_page_number : 0;
  size_t offset = 0;
  // Offsets of the image file directories which were already read.
  std::set<size_t> seen_offsets;
  for (;; ++page) {
    if (tessedit_page_number >= 0) {
      page = tessedit_page_number;
      pix = (data) ? pixReadMemTiff(data, size, page) : pixReadTiff(filename, page);
    } else {
      pix = (data) ? pixReadMemFromMultipageTiff(data, size, &offset)
                   : pixReadFromMultipageTiff(filename, &offset);
    }
    if (pix == nullptr) {
      break;
    }
    if (offset || page > 0) {
      // Only print page number for multipage TIFF file.
      tprintf("Page %d\n", page + 1);
    }
    auto page_string = std::to_string(page);
    SetVariable("applybox_page", page_string.c_str());
    bool r = ProcessPage(pix, page, filename, retry_config, timeout_millisec, renderer);
    pixDestroy(&pix);
    if (!r) {
      return false;
    }
    if (tessedit_page_number >= 0) {
      break;
    }
    if (!offset) {
      break;
    }
    // The offset comes from the file: a repeated one would loop forever,
    // so treat a cyclic chain of pages as the end of the document.
    if (!seen_offsets.insert(offset).second) {
      tprintf("Warning, TIFF file %s has a cyclic chain of pages\n", filename);
      break;
    }
  }
  return true;
}

// Master ProcessPages calls ProcessPagesInternal and then does any post-
// processing required due to being in a training mode.
bool TessBaseAPI::ProcessPages(const char *filename, const char *retry_config, int timeout_millisec,
                               TessResultRenderer *renderer) {
  bool result = ProcessPagesInternal(filename, retry_config, timeout_millisec, renderer);
#ifndef DISABLED_LEGACY_ENGINE
  if (result) {
    if (tesseract_->tessedit_train_from_boxes && !tesseract_->WriteTRFile(output_file_.c_str())) {
      tprintf("Write of TR file failed: %s\n", output_file_.c_str());
      return false;
    }
  }
#endif // ndef DISABLED_LEGACY_ENGINE
  return result;
}

#ifdef HAVE_LIBCURL
static size_t WriteMemoryCallback(void *contents, size_t size, size_t nmemb, void *userp) {
  size = size * nmemb;
  auto *buf = reinterpret_cast<std::string *>(userp);
  buf->append(reinterpret_cast<const char *>(contents), size);
  return size;
}
#endif

// In the ideal scenario, Tesseract will start working on data as soon
// as it can. For example, if you stream a filelist through stdin, we
// should start the OCR process as soon as the first filename is
// available. This is particularly useful when hooking Tesseract up to
// slow hardware such as a book scanning machine.
//
// Unfortunately there are tradeoffs. You can't seek on stdin. That
// makes automatic detection of datatype (TIFF? filelist? PNG?)
// impractical.  So we support a command line flag to explicitly
// identify the scenario that really matters: filelists on
// stdin. We'll still do our best if the user likes pipes.
bool TessBaseAPI::ProcessPagesInternal(const char *filename, const char *retry_config,
                                       int timeout_millisec, TessResultRenderer *renderer) {
  bool stdInput = !strcmp(filename, "stdin") || !strcmp(filename, "-");
  if (stdInput) {
#ifdef WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) == -1)
      tprintf("ERROR: cin to binary: %s", strerror(errno));
#endif // WIN32
  }

  if (stream_filelist) {
    return ProcessPagesFileList(stdin, nullptr, retry_config, timeout_millisec, renderer,
                                tesseract_->tessedit_page_number);
  }

  // At this point we are officially in autodetection territory.
  // That means any data in stdin must be buffered, to make it
  // seekable.
  std::string buf;
  const l_uint8 *data = nullptr;
  if (stdInput) {
    buf.assign((std::istreambuf_iterator<char>(std::cin)), (std::istreambuf_iterator<char>()));
    data = reinterpret_cast<const l_uint8 *>(buf.data());
  } else if (strstr(filename, "://") != nullptr) {
    // Get image or image list by URL.
#ifdef HAVE_LIBCURL
    CURL *curl = curl_easy_init();
    if (curl == nullptr) {
      fprintf(stderr, "Error, curl_easy_init failed\n");
      return false;
    } else {
      CURLcode curlcode;
      auto error = [curl, &curlcode](const char *function) {
        fprintf(stderr, "Error, %s failed with error %s\n", function, curl_easy_strerror(curlcode));
        curl_easy_cleanup(curl);
        return false;
      };
      curlcode = curl_easy_setopt(curl, CURLOPT_URL, filename);
      if (curlcode != CURLE_OK) {
        return error("curl_easy_setopt");
      }
      curlcode = curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
      if (curlcode != CURLE_OK) {
        return error("curl_easy_setopt");
      }
      // Follow HTTP, HTTPS, FTP and FTPS redirects.
      curlcode = curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1);
      if (curlcode != CURLE_OK) {
        return error("curl_easy_setopt");
      }
      // Allow no more than 8 redirections to prevent endless loops.
      curlcode = curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 8);
      if (curlcode != CURLE_OK) {
        return error("curl_easy_setopt");
      }
      int timeout = curl_timeout;
      if (timeout > 0) {
        curlcode = curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        if (curlcode != CURLE_OK) {
          return error("curl_easy_setopt");
        }
        curlcode = curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout);
        if (curlcode != CURLE_OK) {
          return error("curl_easy_setopt");
        }
      }
      std::string cookiefile = curl_cookiefile;
      if (!cookiefile.empty()) {
        curlcode = curl_easy_setopt(curl, CURLOPT_COOKIEFILE, cookiefile.c_str());
        if (curlcode != CURLE_OK) {
          return error("curl_easy_setopt");
        }
      }
      curlcode = curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteMemoryCallback);
      if (curlcode != CURLE_OK) {
        return error("curl_easy_setopt");
      }
      curlcode = curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
      if (curlcode != CURLE_OK) {
        return error("curl_easy_setopt");
      }
      curlcode = curl_easy_setopt(curl, CURLOPT_USERAGENT, "Tesseract OCR");
      if (curlcode != CURLE_OK) {
        return error("curl_easy_setopt");
      }
      curlcode = curl_easy_perform(curl);
      if (curlcode != CURLE_OK) {
        return error("curl_easy_perform");
      }
      curl_easy_cleanup(curl);
      data = reinterpret_cast<const l_uint8 *>(buf.data());
    }
#else
    fprintf(stderr, "Error, this tesseract has no URL support\n");
    return false;
#endif
  } else {
    // Check whether the input file can be read.
    if (FILE *file = fopen(filename, "rb")) {
      fclose(file);
    } else {
      fprintf(stderr, "Error, cannot read input file %s: %s\n", filename, strerror(errno));
      return false;
    }
  }

  // Here is our autodetection
  int format;
  int r =
      (data != nullptr) ? findFileFormatBuffer(data, &format) : findFileFormat(filename, &format);

  // Maybe we have a filelist
  if (r != 0 || format == IFF_UNKNOWN) {
    std::string s;
    if (data != nullptr) {
      s = buf.c_str();
    } else {
      std::ifstream t(filename);
      std::string u((std::istreambuf_iterator<char>(t)), std::istreambuf_iterator<char>());
      s = u.c_str();
    }
    return ProcessPagesFileList(nullptr, &s, retry_config, timeout_millisec, renderer,
                                tesseract_->tessedit_page_number);
  }

  // Maybe we have a TIFF which is potentially multipage
  bool tiff = (format == IFF_TIFF || format == IFF_TIFF_PACKBITS || format == IFF_TIFF_RLE ||
               format == IFF_TIFF_G3 || format == IFF_TIFF_G4 || format == IFF_TIFF_LZW ||
#if LIBLEPT_MAJOR_VERSION > 1 || LIBLEPT_MINOR_VERSION > 76
               format == IFF_TIFF_JPEG ||
#endif
               format == IFF_TIFF_ZIP);

  // Fail early if we can, before producing any output
  Pix *pix = nullptr;
  if (!tiff) {
    pix = (data != nullptr) ? pixReadMem(data, buf.size()) : pixRead(filename);
    if (pix == nullptr) {
      return false;
    }
  }

  // Begin the output
  if (renderer && !renderer->BeginDocument(document_title.c_str())) {
    pixDestroy(&pix);
    return false;
  }

  // Produce output
  r = (tiff) ? ProcessPagesMultipageTiff(data, buf.size(), filename, retry_config, timeout_millisec,
                                         renderer, tesseract_->tessedit_page_number)
             : ProcessPage(pix, 0, filename, retry_config, timeout_millisec, renderer);

  // Clean up memory as needed
  pixDestroy(&pix);

  // End the output
  if (!r || (renderer && !renderer->EndDocument())) {
    return false;
  }
  return true;
}

bool TessBaseAPI::ProcessPage(Pix *pix, int page_index, const char *filename,
                              const char *retry_config, int timeout_millisec,
                              TessResultRenderer *renderer) {
  SetInputName(filename);
  SetImage(pix);
  bool failed = false;

  if (tesseract_->tessedit_pageseg_mode == PSM_AUTO_ONLY) {
    // Disabled character recognition
    if (! std::unique_ptr<const PageIterator>(AnalyseLayout())) {
      failed = true;
    }
  } else if (tesseract_->tessedit_pageseg_mode == PSM_OSD_ONLY) {
    failed = FindLines() != 0;
  } else if (timeout_millisec > 0) {
    // Running with a timeout.
    ETEXT_DESC monitor;
    monitor.cancel = nullptr;
    monitor.cancel_this = nullptr;
    monitor.set_deadline_msecs(timeout_millisec);

    // Now run the main recognition.
    failed = Recognize(&monitor) < 0;
  } else {
    // Normal layout and character recognition with no timeout.
    failed = Recognize(nullptr) < 0;
  }

  if (tesseract_->tessedit_write_images) {
    Pix *page_pix = GetThresholdedImage();
    std::string output_filename = output_file_ + ".processed";
    if (page_index > 0) {
      output_filename += std::to_string(page_index);
    }
    output_filename += ".tif";
    pixWrite(output_filename.c_str(), page_pix, IFF_TIFF_G4);
    pixDestroy(&page_pix);
  }

  if (failed && retry_config != nullptr && retry_config[0] != '\0') {
    // Save current config variables before switching modes.
    ParamsBackup old_vars;
    ParamUtils::SaveParams(SET_PARAM_CONSTRAINT_NON_INIT_ONLY, tesseract_->params(), &old_vars);
    // Switch to alternate mode for retry.
    ReadConfigFile(retry_config);
    SetImage(pix);
    Recognize(nullptr);
    // Restore saved config variables.
    ParamUtils::RestoreParams(old_vars);
  }

  if (renderer && !failed) {
    failed = !renderer->AddImage(this);
  }

  return !failed;
}

/**
 * Get a left-to-right iterator to the results of LayoutAnalysis and/or
 * Recognize. The returned iterator must be deleted after use.
 */
LTRResultIterator *TessBaseAPI::GetLTRIterator() {
  if (tesseract_ == nullptr || page_res_ == nullptr) {
    return nullptr;
  }
  return new LTRResultIterator(page_res_, tesseract_, thresholder_->GetScaleFactor(),
                               thresholder_->GetScaledYResolution(), rect_left_, rect_top_,
                               rect_width_, rect_height_);
}

/**
 * Get a reading-order iterator to the results of LayoutAnalysis and/or
 * Recognize. The returned iterator must be deleted after use.
 * WARNING! This class points to data held within the TessBaseAPI class, and
 * therefore can only be used while the TessBaseAPI class still exists and
 * has not been subjected to a call of Init, SetImage, Recognize, Clear, End
 * DetectOS, or anything else that changes the internal PAGE_RES.
 */
ResultIterator *TessBaseAPI::GetIterator() {
  if (tesseract_ == nullptr || page_res_ == nullptr) {
    return nullptr;
  }
  return ResultIterator::StartOfParagraph(LTRResultIterator(
      page_res_, tesseract_, thresholder_->GetScaleFactor(), thresholder_->GetScaledYResolution(),
      rect_left_, rect_top_, rect_width_, rect_height_));
}

/**
 * Get a mutable iterator to the results of LayoutAnalysis and/or Recognize.
 * The returned iterator must be deleted after use.
 * WARNING! This class points to data held within the TessBaseAPI class, and
 * therefore can only be used while the TessBaseAPI class still exists and
 * has not been subjected to a call of Init, SetImage, Recognize, Clear, End
 * DetectOS, or anything else that changes the internal PAGE_RES.
 */
MutableIterator *TessBaseAPI::GetMutableIterator() {
  if (tesseract_ == nullptr || page_res_ == nullptr) {
    return nullptr;
  }
  return new MutableIterator(page_res_, tesseract_, thresholder_->GetScaleFactor(),
                             thresholder_->GetScaledYResolution(), rect_left_, rect_top_,
                             rect_width_, rect_height_);
}

/** Make a text string from the internal data structures. */
char *TessBaseAPI::GetUTF8Text() {
  if (tesseract_ == nullptr || (!recognition_done_ && Recognize(nullptr) < 0)) {
    return nullptr;
  }
  std::string text("");
  const std::unique_ptr</*non-const*/ ResultIterator> it(GetIterator());
  do {
    if (it->Empty(RIL_PARA)) {
      continue;
    }
    auto block_type = it->BlockType();
    switch (block_type) {
      case PT_FLOWING_IMAGE:
      case PT_HEADING_IMAGE:
      case PT_PULLOUT_IMAGE:
      case PT_HORZ_LINE:
      case PT_VERT_LINE:
        // Ignore images and lines for text output.
        continue;
      case PT_NOISE:
        ASSERT_HOST_MSG(false, "TODO: Please report image which triggers the noise case.\n");
      default:
        break;
    }

    const std::unique_ptr<const char[]> para_text(it->GetUTF8Text(RIL_PARA));
    text += para_text.get();
  } while (it->Next(RIL_PARA));
  return copy_string(text);
}

static void AddBoxToTSV(const PageIterator *it, PageIteratorLevel level, std::string &text) {
  int left, top, right, bottom;
  it->BoundingBox(level, &left, &top, &right, &bottom);
  text += "\t" + std::to_string(left);
  text += "\t" + std::to_string(top);
  text += "\t" + std::to_string(right - left);
  text += "\t" + std::to_string(bottom - top);
}

/**
 * Make a TSV-formatted string from the internal data structures.
 * page_number is 0-based but will appear in the output as 1-based.
 * Returned string must be freed with the delete [] operator.
 */
char *TessBaseAPI::GetTSVText(int page_number) {
  if (tesseract_ == nullptr ||
      ((page_res_ == nullptr || !recognition_done_) && Recognize(nullptr) < 0)) {
    return nullptr;
  }

#if !defined(NDEBUG)
  int lcnt = 1, bcnt = 1, pcnt = 1, wcnt = 1;
#endif
  int page_id = page_number + 1; // we use 1-based page numbers.

  int page_num = page_id;
  int block_num = 0;
  int par_num = 0;
  int line_num = 0;
  int word_num = 0;

  std::string tsv_str;
  tsv_str += "1\t" + std::to_string(page_num); // level 1 - page
  tsv_str += "\t" + std::to_string(block_num);
  tsv_str += "\t" + std::to_string(par_num);
  tsv_str += "\t" + std::to_string(line_num);
  tsv_str += "\t" + std::to_string(word_num);
  tsv_str += "\t" + std::to_string(rect_left_);
  tsv_str += "\t" + std::to_string(rect_top_);
  tsv_str += "\t" + std::to_string(rect_width_);
  tsv_str += "\t" + std::to_string(rect_height_);
  tsv_str += "\t-1\t\n";

  const std::unique_ptr</*non-const*/ ResultIterator> res_it(GetIterator());
  while (!res_it->Empty(RIL_BLOCK)) {
    if (res_it->Empty(RIL_WORD)) {
      res_it->Next(RIL_WORD);
      continue;
    }

    // Add rows for any new block/paragraph/textline.
    if (res_it->IsAtBeginningOf(RIL_BLOCK)) {
      block_num++;
      par_num = 0;
      line_num = 0;
      word_num = 0;
      tsv_str += "2\t" + std::to_string(page_num); // level 2 - block
      tsv_str += "\t" + std::to_string(block_num);
      tsv_str += "\t" + std::to_string(par_num);
      tsv_str += "\t" + std::to_string(line_num);
      tsv_str += "\t" + std::to_string(word_num);
      AddBoxToTSV(res_it.get(), RIL_BLOCK, tsv_str);
      tsv_str += "\t-1\t\n"; // end of row for block
    }
    if (res_it->IsAtBeginningOf(RIL_PARA)) {
      par_num++;
      line_num = 0;
      word_num = 0;
      tsv_str += "3\t" + std::to_string(page_num); // level 3 - paragraph
      tsv_str += "\t" + std::to_string(block_num);
      tsv_str += "\t" + std::to_string(par_num);
      tsv_str += "\t" + std::to_string(line_num);
      tsv_str += "\t" + std::to_string(word_num);
      AddBoxToTSV(res_it.get(), RIL_PARA, tsv_str);
      tsv_str += "\t-1\t\n"; // end of row for para
    }
    if (res_it->IsAtBeginningOf(RIL_TEXTLINE)) {
      line_num++;
      word_num = 0;
      tsv_str += "4\t" + std::to_string(page_num); // level 4 - line
      tsv_str += "\t" + std::to_string(block_num);
      tsv_str += "\t" + std::to_string(par_num);
      tsv_str += "\t" + std::to_string(line_num);
      tsv_str += "\t" + std::to_string(word_num);
      AddBoxToTSV(res_it.get(), RIL_TEXTLINE, tsv_str);
      tsv_str += "\t-1\t\n"; // end of row for line
    }

    // Now, process the word...
    int left, top, right, bottom;
    res_it->BoundingBox(RIL_WORD, &left, &top, &right, &bottom);
    word_num++;
    tsv_str += "5\t" + std::to_string(page_num); // level 5 - word
    tsv_str += "\t" + std::to_string(block_num);
    tsv_str += "\t" + std::to_string(par_num);
    tsv_str += "\t" + std::to_string(line_num);
    tsv_str += "\t" + std::to_string(word_num);
    tsv_str += "\t" + std::to_string(left);
    tsv_str += "\t" + std::to_string(top);
    tsv_str += "\t" + std::to_string(right - left);
    tsv_str += "\t" + std::to_string(bottom - top);
    tsv_str += "\t" + std::to_string(res_it->Confidence(RIL_WORD));
    tsv_str += "\t";

#if !defined(NDEBUG)
    // Increment counts if at end of block/paragraph/textline.
    if (res_it->IsAtFinalElement(RIL_TEXTLINE, RIL_WORD)) {
      lcnt++;
    }
    if (res_it->IsAtFinalElement(RIL_PARA, RIL_WORD)) {
      pcnt++;
    }
    if (res_it->IsAtFinalElement(RIL_BLOCK, RIL_WORD)) {
      bcnt++;
    }
#endif

    do {
      tsv_str += std::unique_ptr<const char[]>(res_it->GetUTF8Text(RIL_SYMBOL)).get();
      res_it->Next(RIL_SYMBOL);
    } while (!res_it->Empty(RIL_BLOCK) && !res_it->IsAtBeginningOf(RIL_WORD));
    tsv_str += "\n"; // end of row
#if !defined(NDEBUG)
    wcnt++;
#endif
  }

  return copy_string(tsv_str);
}

/** The 5 numbers output for each box (the usual 4 and a page number.) */
const int kNumbersPerBlob = 5;
/**
 * The number of bytes taken by each number. Since we use int16_t for ICOORD,
 * assume only 5 digits max.
 */
const int kBytesPerNumber = 5;
/**
 * Multiplier for max expected textlength assumes (kBytesPerNumber + space)
 * * kNumbersPerBlob plus the newline. Add to this the
 * original UTF8 characters, and one kMaxBytesPerLine for safety.
 */
const int kBytesPerBoxFileLine = (kBytesPerNumber + 1) * kNumbersPerBlob + 1;
/** Max bytes in the decimal representation of int64_t. */
const int kBytesPer64BitNumber = 20;
/**
 * A maximal single box could occupy kNumbersPerBlob numbers at
 * kBytesPer64BitNumber digits (if someone sneaks in a 64 bit value) and a
 * space plus the newline and the maximum length of a UNICHAR.
 * Test against this on each iteration for safety.
 */
const int kMaxBytesPerLine = kNumbersPerBlob * (kBytesPer64BitNumber + 1) + 1 + UNICHAR_LEN;

/**
 * The recognized text is returned as a char* which is coded
 * as a UTF8 box file.
 * page_number is a 0-base page index that will appear in the box file.
 * Returned string must be freed with the delete [] operator.
 */
char *TessBaseAPI::GetBoxText(int page_number) {
  if (tesseract_ == nullptr || (!recognition_done_ && Recognize(nullptr) < 0)) {
    return nullptr;
  }
  int blob_count;
  int utf8_length = TextLength(&blob_count);
  int total_length = blob_count * kBytesPerBoxFileLine + utf8_length + kMaxBytesPerLine;
  char *result = new char[total_length];
  result[0] = '\0';
  int output_length = 0;
  LTRResultIterator *it = GetLTRIterator();
  do {
    int left, top, right, bottom;
    if (it->BoundingBox(RIL_SYMBOL, &left, &top, &right, &bottom)) {
      const std::unique_ptr</*non-const*/ char[]> text(it->GetUTF8Text(RIL_SYMBOL));
      // Tesseract uses space for recognition failure. Fix to a reject
      // character, kTesseractReject so we don't create illegal box files.
      for (int i = 0; text[i] != '\0'; ++i) {
        if (text[i] == ' ') {
          text[i] = kTesseractReject;
        }
      }
      snprintf(result + output_length, total_length - output_length, "%s %d %d %d %d %d\n",
               text.get(), left, image_height_ - bottom, right, image_height_ - top, page_number);
      output_length += strlen(result + output_length);
      // Just in case...
      if (output_length + kMaxBytesPerLine > total_length) {
        break;
      }
    }
  } while (it->Next(RIL_SYMBOL));
  delete it;
  return result;
}

/**
 * Conversion table for non-latin characters.
 * Maps characters out of the latin set into the latin set.
 * TODO(rays) incorporate this translation into unicharset.
 */
const int kUniChs[] = {0x20ac, 0x201c, 0x201d, 0x2018, 0x2019, 0x2022, 0x2014, 0};
/** Latin chars corresponding to the unicode chars above. */
const int kLatinChs[] = {0x00a2, 0x0022, 0x0022, 0x0027, 0x0027, 0x00b7, 0x002d, 0};

/**
 * The recognized text is returned as a char* which is coded
 * as UNLV format Latin-1 with specific reject and suspect codes.
 * Returned string must be freed with the delete [] operator.
 */
char *TessBaseAPI::GetUNLVText() {
  if (tesseract_ == nullptr || (!recognition_done_ && Recognize(nullptr) < 0)) {
    return nullptr;
  }
  bool tilde_crunch_written = false;
  bool last_char_was_newline = true;
  bool last_char_was_tilde = false;

  int total_length = TextLength(nullptr);
  PAGE_RES_IT page_res_it(page_res_);
  char *result = new char[total_length];
  char *ptr = result;
  for (page_res_it.restart_page(); page_res_it.word() != nullptr; page_res_it.forward()) {
    WERD_RES *word = page_res_it.word();
    // Process the current word.
    if (word->unlv_crunch_mode != CR_NONE) {
      if (word->unlv_crunch_mode != CR_DELETE &&
          (!tilde_crunch_written ||
           (word->unlv_crunch_mode == CR_KEEP_SPACE && word->word->space() > 0 &&
            !word->word->flag(W_FUZZY_NON) && !word->word->flag(W_FUZZY_SP)))) {
        if (!word->word->flag(W_BOL) && word->word->space() > 0 && !word->word->flag(W_FUZZY_NON) &&
            !word->word->flag(W_FUZZY_SP)) {
          /* Write a space to separate from preceding good text */
          *ptr++ = ' ';
          last_char_was_tilde = false;
        }
        if (!last_char_was_tilde) {
          // Write a reject char.
          last_char_was_tilde = true;
          *ptr++ = kUNLVReject;
          tilde_crunch_written = true;
          last_char_was_newline = false;
        }
      }
    } else {
      // NORMAL PROCESSING of non tilde crunched words.
      tilde_crunch_written = false;
      tesseract_->set_unlv_suspects(word);
      const char *wordstr = word->best_choice->unichar_string().c_str();
      const auto &lengths = word->best_choice->unichar_lengths();
      int length = lengths.length();
      int i = 0;
      int offset = 0;

      if (last_char_was_tilde && word->word->space() == 0 && wordstr[offset] == ' ') {
        // Prevent adjacent tilde across words - we know that adjacent tildes
        // within words have been removed.
        // Skip the first character.
        offset = lengths[i++];
      }
      if (i < length && wordstr[offset] != 0) {
        if (!last_char_was_newline) {
          *ptr++ = ' ';
        } else {
          last_char_was_newline = false;
        }
        for (; i < length; offset += lengths[i++]) {
          if (wordstr[offset] == ' ' || wordstr[offset] == kTesseractReject) {
            *ptr++ = kUNLVReject;
            last_char_was_tilde = true;
          } else {
            if (word->reject_map[i].rejected()) {
              *ptr++ = kUNLVSuspect;
            }
            UNICHAR ch(wordstr + offset, lengths[i]);
            int uni_ch = ch.first_uni();
            for (int j = 0; kUniChs[j] != 0; ++j) {
              if (kUniChs[j] == uni_ch) {
                uni_ch = kLatinChs[j];
                break;
              }
            }
            if (uni_ch <= 0xff) {
              *ptr++ = static_cast<char>(uni_ch);
              last_char_was_tilde = false;
            } else {
              *ptr++ = kUNLVReject;
              last_char_was_tilde = true;
            }
          }
        }
      }
    }
    if (word->word->flag(W_EOL) && !last_char_was_newline) {
      /* Add a new line output */
      *ptr++ = '\n';
      tilde_crunch_written = false;
      last_char_was_newline = true;
      last_char_was_tilde = false;
    }
  }
  *ptr++ = '\n';
  *ptr = '\0';
  return result;
}

#ifndef DISABLED_LEGACY_ENGINE

/**
 * Detect the orientation of the input image and apparent script (alphabet).
 * orient_deg is the detected clockwise rotation of the input image in degrees
 * (0, 90, 180, 270)
 * orient_conf is the confidence (15.0 is reasonably confident)
 * script_name is an ASCII string, the name of the script, e.g. "Latin"
 * script_conf is confidence level in the script
 * Returns true on success and writes values to each parameter as an output
 */
bool TessBaseAPI::DetectOrientationScript(int *orient_deg, float *orient_conf,
                                          const char **script_name, float *script_conf) {
  OSResults osr;

  bool osd = DetectOS(&osr);
  if (!osd) {
    return false;
  }

  int orient_id = osr.best_result.orientation_id;
  int script_id = osr.get_best_script(orient_id);
  if (orient_conf) {
    *orient_conf = osr.best_result.oconfidence;
  }
  if (orient_deg) {
    *orient_deg = orient_id * 90; // convert quadrant to degrees
  }

  if (script_name) {
    const char *script = osr.unicharset->get_script_from_script_id(script_id);

    *script_name = script;
  }

  if (script_conf) {
    *script_conf = osr.best_result.sconfidence;
  }

  return true;
}

/**
 * The recognized text is returned as a char* which is coded
 * as UTF8 and must be freed with the delete [] operator.
 * page_number is a 0-based page index that will appear in the osd file.
 */
char *TessBaseAPI::GetOsdText(int page_number) {
  int orient_deg;
  float orient_conf;
  const char *script_name;
  float script_conf;

  if (!DetectOrientationScript(&orient_deg, &orient_conf, &script_name, &script_conf)) {
    return nullptr;
  }

  // clockwise rotation needed to make the page upright
  int rotate = OrientationIdToValue(orient_deg / 90);

  std::stringstream stream;
  // Use "C" locale (needed for float values orient_conf and script_conf).
  stream.imbue(std::locale::classic());
  // Use fixed notation with 2 digits after the decimal point for float values.
  stream.precision(2);
  stream << std::fixed << "Page number: " << page_number << "\n"
         << "Orientation in degrees: " << orient_deg << "\n"
         << "Rotate: " << rotate << "\n"
         << "Orientation confidence: " << orient_conf << "\n"
         << "Script: " << script_name << "\n"
         << "Script confidence: " << script_conf << "\n";
  return copy_string(stream.str());
}

#endif // ndef DISABLED_LEGACY_ENGINE

/** Returns the average word confidence for Tesseract page result. */
int TessBaseAPI::MeanTextConf() {
  int *conf = AllWordConfidences();
  if (!conf) {
    return 0;
  }
  int sum = 0;
  int *pt = conf;
  while (*pt >= 0) {
    sum += *pt++;
  }
  if (pt != conf) {
    sum /= pt - conf;
  }
  delete[] conf;
  return sum;
}

/** Returns an array of all word confidences, terminated by -1. */
int *TessBaseAPI::AllWordConfidences() {
  if (tesseract_ == nullptr || (!recognition_done_ && Recognize(nullptr) < 0)) {
    return nullptr;
  }
  int n_word = 0;
  PAGE_RES_IT res_it(page_res_);
  for (res_it.restart_page(); res_it.word() != nullptr; res_it.forward()) {
    n_word++;
  }

  int *conf = new int[n_word + 1];
  n_word = 0;
  for (res_it.restart_page(); res_it.word() != nullptr; res_it.forward()) {
    WERD_RES *word = res_it.word();
    WERD_CHOICE *choice = word->best_choice;
    int w_conf = static_cast<int>(100 + 5 * choice->certainty());
    // This is the eq for converting Tesseract confidence to 1..100
    if (w_conf < 0) {
      w_conf = 0;
    }
    if (w_conf > 100) {
      w_conf = 100;
    }
    conf[n_word++] = w_conf;
  }
  conf[n_word] = -1;
  return conf;
}

#ifndef DISABLED_LEGACY_ENGINE
/**
 * Applies the given word to the adaptive classifier if possible.
 * The word must be SPACE-DELIMITED UTF-8 - l i k e t h i s , so it can
 * tell the boundaries of the graphemes.
 * Assumes that SetImage/SetRectangle have been used to set the image
 * to the given word. The mode arg should be PSM_SINGLE_WORD or
 * PSM_CIRCLE_WORD, as that will be used to control layout analysis.
 * The currently set PageSegMode is preserved.
 * Returns false if adaption was not possible for some reason.
 */
bool TessBaseAPI::AdaptToWordStr(PageSegMode mode, const char *wordstr) {
  int debug = 0;
  GetIntVariable("applybox_debug", &debug);
  bool success = true;
  PageSegMode current_psm = GetPageSegMode();
  SetPageSegMode(mode);
  SetVariable("classify_enable_learning", "0");
  const std::unique_ptr<const char[]> text(GetUTF8Text());
  if (debug) {
    tprintf("Trying to adapt \"%s\" to \"%s\"\n", text.get(), wordstr);
  }
  if (text != nullptr) {
    PAGE_RES_IT it(page_res_);
    WERD_RES *word_res = it.word();
    if (word_res != nullptr) {
      word_res->word->set_text(wordstr);
      // Check to see if text matches wordstr.
      int w = 0;
      int t;
      for (t = 0; text[t] != '\0'; ++t) {
        if (text[t] == '\n' || text[t] == ' ') {
          continue;
        }
        while (wordstr[w] == ' ') {
          ++w;
        }
        if (text[t] != wordstr[w]) {
          break;
        }
        ++w;
      }
      if (text[t] != '\0' || wordstr[w] != '\0') {
        // No match.
        delete page_res_;
        std::vector<TBOX> boxes;
        page_res_ = tesseract_->SetupApplyBoxes(boxes, block_list_);
        tesseract_->ReSegmentByClassification(page_res_);
        tesseract_->TidyUp(page_res_);
        PAGE_RES_IT pr_it(page_res_);
        if (pr_it.word() == nullptr) {
          success = false;
        } else {
          word_res = pr_it.word();
        }
      } else if (word_res->chopped_word == nullptr) {
        // Can't adapt to a word which was recognized by LSTM, as it has no
        // blobs for the adaptive classifier to learn from.
        success = false;
      } else {
        word_res->BestChoiceToCorrectText();
      }
      if (success) {
        tesseract_->EnableLearning = true;
        tesseract_->LearnWord(nullptr, word_res);
      }
    } else {
      success = false;
    }
  } else {
    success = false;
  }
  SetPageSegMode(current_psm);
  return success;
}
#endif // ndef DISABLED_LEGACY_ENGINE

/**
 * Free up recognition results and any stored image data, without actually
 * freeing any recognition data that would be time-consuming to reload.
 * Afterwards, you must call SetImage or TesseractRect before doing
 * any Recognize or Get* operation.
 */
void TessBaseAPI::Clear() {
  if (thresholder_ != nullptr) {
    thresholder_->Clear();
  }
  ClearResults();
  if (tesseract_ != nullptr) {
    SetInputImage(nullptr);
  }
}

/**
 * Close down tesseract and free up all memory. End() is equivalent to
 * destructing and reconstructing your TessBaseAPI.
 * Once End() has been used, none of the other API functions may be used
 * other than Init and anything declared above it in the class definition.
 */
void TessBaseAPI::End() {
  Clear();
  delete thresholder_;
  thresholder_ = nullptr;
  delete page_res_;
  page_res_ = nullptr;
  delete block_list_;
  block_list_ = nullptr;
  if (paragraph_models_ != nullptr) {
    for (auto model : *paragraph_models_) {
      delete model;
    }
    delete paragraph_models_;
    paragraph_models_ = nullptr;
  }
#ifndef DISABLED_LEGACY_ENGINE
  if (osd_tesseract_ == tesseract_) {
    osd_tesseract_ = nullptr;
  }
  delete osd_tesseract_;
  osd_tesseract_ = nullptr;
  delete equ_detect_;
  equ_detect_ = nullptr;
#endif // ndef DISABLED_LEGACY_ENGINE
  delete tesseract_;
  tesseract_ = nullptr;
  input_file_.clear();
  output_file_.clear();
  datapath_.clear();
  language_.clear();
}

// Clear any library-level memory caches.
// There are a variety of expensive-to-load constant data structures (mostly
// language dictionaries) that are cached globally -- surviving the Init()
// and End() of individual TessBaseAPI's.  This function allows the clearing
// of these caches.
void TessBaseAPI::ClearPersistentCache() {
  Dict::GlobalDawgCache()->DeleteUnusedDawgs();
}

/**
 * Check whether a word is valid according to Tesseract's language model
 * returns 0 if the word is invalid, non-zero if valid
 */
int TessBaseAPI::IsValidWord(const char *word) const {
  return tesseract_->getDict().valid_word(word);
}
// Returns true if utf8_character is defined in the UniCharset.
bool TessBaseAPI::IsValidCharacter(const char *utf8_character) const {
  return tesseract_->unicharset.contains_unichar(utf8_character);
}

// TODO(rays) Obsolete this function and replace with a more aptly named
// function that returns image coordinates rather than tesseract coordinates.
bool TessBaseAPI::GetTextDirection(int *out_offset, float *out_slope) {
  const std::unique_ptr<const PageIterator> it(AnalyseLayout());
  if (it == nullptr) {
    return false;
  }
  int x1, x2, y1, y2;
  it->Baseline(RIL_TEXTLINE, &x1, &y1, &x2, &y2);
  // Calculate offset and slope (NOTE: Kind of ugly)
  if (x2 <= x1) {
    x2 = x1 + 1;
  }
  // Convert the point pair to slope/offset of the baseline (in image coords.)
  *out_slope = static_cast<float>(y2 - y1) / (x2 - x1);
  *out_offset = static_cast<int>(y1 - *out_slope * x1);
  // Get the y-coord of the baseline at the left and right edges of the
  // textline's bounding box.
  int left, top, right, bottom;
  if (!it->BoundingBox(RIL_TEXTLINE, &left, &top, &right, &bottom)) {
    return false;
  }
  int left_y = IntCastRounded(*out_slope * left + *out_offset);
  int right_y = IntCastRounded(*out_slope * right + *out_offset);
  // Shift the baseline down so it passes through the nearest bottom-corner
  // of the textline's bounding box. This is the difference between the y
  // at the lowest (max) edge of the box and the actual box bottom.
  *out_offset += bottom - std::max(left_y, right_y);
  // Switch back to bottom-up tesseract coordinates. Requires negation of
  // the slope and height - offset for the offset.
  *out_slope = -*out_slope;
  *out_offset = rect_height_ - *out_offset;

  return true;
}

/** Sets Dict::letter_is_okay_ function to point to the given function. */
void TessBaseAPI::SetDictFunc(DictFunc f) {
  if (tesseract_ != nullptr) {
    tesseract_->getDict().letter_is_okay_ = f;
  }
}

/**
 * Sets Dict::probability_in_context_ function to point to the given
 * function.
 *
 * @param f A single function that returns the probability of the current
 * "character" (in general a utf-8 string), given the context of a previous
 * utf-8 string.
 */
void TessBaseAPI::SetProbabilityInContextFunc(ProbabilityInContextFunc f) {
  if (tesseract_ != nullptr) {
    tesseract_->getDict().probability_in_context_ = f;
    // Set it for the sublangs too.
    int num_subs = tesseract_->num_sub_langs();
    for (int i = 0; i < num_subs; ++i) {
      tesseract_->get_sub_lang(i)->getDict().probability_in_context_ = f;
    }
  }
}

/** Common code for setting the image. */
bool TessBaseAPI::InternalSetImage() {
  if (tesseract_ == nullptr) {
    tprintf("Please call Init before attempting to set an image.\n");
    return false;
  }
  if (thresholder_ == nullptr) {
    thresholder_ = new ImageThresholder;
  }
  ClearResults();
  return true;
}

/**
 * Run the thresholder to make the thresholded image, returned in pix,
 * which must not be nullptr. *pix must be initialized to nullptr, or point
 * to an existing pixDestroyable Pix.
 * The usual argument to Threshold is Tesseract::mutable_pix_binary().
 */
bool TessBaseAPI::Threshold(Pix **pix) {
  ASSERT_HOST(pix != nullptr);
  if (*pix != nullptr) {
    pixDestroy(pix);
  }
  thresholder_->GetImageSizes(&rect_left_, &rect_top_, &rect_width_, &rect_height_, &image_width_,
                              &image_height_);
  if (rect_width_ <= 0 || rect_height_ <= 0) {
    tprintf("Error: The rectangle to recognize is empty or outside of the image.\n");
    return false;
  }
  // Zero resolution messes up the algorithms, so make sure it is credible.
  int user_dpi = 0;
  GetIntVariable("user_defined_dpi", &user_dpi);
  int y_res = thresholder_->GetScaledYResolution();
  if (user_dpi && (user_dpi < kMinCredibleResolution || user_dpi > kMaxCredibleResolution)) {
    tprintf(
        "Warning: User defined image dpi is outside of expected range "
        "(%d - %d)!\n",
        kMinCredibleResolution, kMaxCredibleResolution);
  }
  // Always use user defined dpi
  if (user_dpi) {
    thresholder_->SetSourceYResolution(user_dpi);
  } else if (y_res < kMinCredibleResolution || y_res > kMaxCredibleResolution) {
    if (y_res != 0) {
      // Show warning only if a resolution was given.
      tprintf("Warning: Invalid resolution %d dpi. Using %d instead.\n",
              y_res, kMinCredibleResolution);
    }
    thresholder_->SetSourceYResolution(kMinCredibleResolution);
  }

  auto thresholding_method = static_cast<ThresholdMethod>(static_cast<int>(tesseract_->thresholding_method));

  if (thresholding_method == ThresholdMethod::Otsu) {
    Image pix_binary(*pix);
    if (!thresholder_->ThresholdToPix(&pix_binary)) {
      return false;
    }
    *pix = pix_binary;

    if (!thresholder_->IsBinary()) {
      tesseract_->set_pix_thresholds(thresholder_->GetPixRectThresholds());
      tesseract_->set_pix_grey(thresholder_->GetPixRectGrey());
    } else {
      tesseract_->set_pix_thresholds(nullptr);
      tesseract_->set_pix_grey(nullptr);
    }
  } else {
    auto [ok, pix_grey, pix_binary, pix_thresholds] = thresholder_->Threshold(this, thresholding_method);

    if (!ok) {
      return false;
    }
    *pix = pix_binary;

    tesseract_->set_pix_thresholds(pix_thresholds);
    tesseract_->set_pix_grey(pix_grey);
  }

  // Set the internal resolution that is used for layout parameters from the
  // estimated resolution, rather than the image resolution, which may be
  // fabricated, but we will use the image resolution, if there is one, to
  // report output point sizes.
  int estimated_res = ClipToRange(thresholder_->GetScaledEstimatedResolution(),
                                  kMinCredibleResolution, kMaxCredibleResolution);
  if (estimated_res != thresholder_->GetScaledEstimatedResolution()) {
    tprintf(
        "Estimated internal resolution %d out of range! "
        "Corrected to %d.\n",
        thresholder_->GetScaledEstimatedResolution(), estimated_res);
  }
  tesseract_->set_source_resolution(estimated_res);
  return true;
}

/** Find lines from the image making the BLOCK_LIST. */
int TessBaseAPI::FindLines() {
  if (thresholder_ == nullptr || thresholder_->IsEmpty()) {
    tprintf("Please call SetImage before attempting recognition.\n");
    return -1;
  }
  if (recognition_done_) {
    ClearResults();
  }
  if (!block_list_->empty()) {
    return 0;
  }
  if (tesseract_ == nullptr) {
    tesseract_ = new Tesseract;
#ifndef DISABLED_LEGACY_ENGINE
    tesseract_->InitAdaptiveClassifier(nullptr);
#endif
  }
  if (tesseract_->pix_binary() == nullptr && !Threshold(&tesseract_->mutable_pix_binary()->pix_)) {
    return -1;
  }

  tesseract_->PrepareForPageseg();

#ifndef DISABLED_LEGACY_ENGINE
  if (tesseract_->textord_equation_detect) {
    if (equ_detect_ == nullptr && !datapath_.empty()) {
      equ_detect_ = new EquationDetect(datapath_.c_str(), nullptr);
    }
    if (equ_detect_ == nullptr) {
      tprintf("Warning: Could not set equation detector\n");
    } else {
      tesseract_->SetEquationDetect(equ_detect_);
    }
  }
#endif // ndef DISABLED_LEGACY_ENGINE

  Tesseract *osd_tess = osd_tesseract_;
  OSResults osr;
#ifndef DISABLED_LEGACY_ENGINE
  if (PSM_OSD_ENABLED(tesseract_->tessedit_pageseg_mode) && osd_tess == nullptr) {
    if (strcmp(language_.c_str(), "osd") == 0) {
      osd_tess = tesseract_;
    } else {
      osd_tesseract_ = new Tesseract;
      TessdataManager mgr(reader_);
      if (datapath_.empty()) {
        tprintf(
            "Warning: Auto orientation and script detection requested,"
            " but data path is undefined\n");
        delete osd_tesseract_;
        osd_tesseract_ = nullptr;
      } else if (osd_tesseract_->init_tesseract(datapath_, "", "osd", OEM_TESSERACT_ONLY,
                                                nullptr, 0, nullptr, nullptr, false, &mgr) == 0) {
        osd_tess = osd_tesseract_;
        osd_tesseract_->set_source_resolution(thresholder_->GetSourceYResolution());
      } else {
        tprintf(
            "Warning: Auto orientation and script detection requested,"
            " but osd language failed to load\n");
        delete osd_tesseract_;
        osd_tesseract_ = nullptr;
      }
    }
  }
  if (osd_tess != nullptr && osd_tess != tesseract_) {
    osd_tess->min_characters_to_try.set_value(tesseract_->min_characters_to_try);
  }
#endif // ndef DISABLED_LEGACY_ENGINE

  if (tesseract_->SegmentPage(input_file_.c_str(), block_list_, osd_tess, &osr) < 0) {
    return -1;
  }

  // If Devanagari is being recognized, we use different images for page seg
  // and for OCR.
  tesseract_->PrepareForTessOCR(block_list_);
  return 0;
}

namespace {
// Multi-column (newspaper) support. See RecognizeMultiColumn below.

// A single candidate gutter: the line x + slope * (y - height / 2) in
// full-resolution pixels (a gutter is only vertical if the page has no skew),
// and its strength (the number of gutter pixels along that line at half
// resolution).
struct GutterX {
  int x;
  int strength;
  double slope;
  // The x coordinate of the gutter in row y of an image of the given height.
  int XAtY(int y, int height) const {
    return x + static_cast<int>(std::lround(slope * (y - height / 2)));
  }
};

// Number of horizontal bands of the page for which the gutter pixels are
// counted per pixel column, and the slopes (dx / dy) which are tried for a
// gutter: up to about 3 degrees of skew.
const int kGutterBands = 32;
const double kMaxGutterSlope = 0.05;
const double kGutterSlopeStep = 0.0025;
// A gutter must be free of text over this fraction of the page height.
// Measured on the 101 double pages of the ground truth reichsanzeiger-gt
// (character error rate of the text lines 26.95 % without the column
// recognition): 0.7 and 0.8 give nearly the same result (5.24 %, 5.40 %),
// 0.9 misses gutters which are crossed by headings (6.74 %).
const double kMinGutterHeightFraction = 0.80;
// Minimum width of a column as a fraction of the image width. A scan of two
// newspaper pages with five columns each has columns of about 8 %.
const double kMinColumnWidthFraction = 0.07;

// Detect the vertical gutters that separate the columns of a newspaper page,
// working at half resolution (the morphological structuring elements are
// scale-tuned for that). Ported from Leptonica's newspaper_reg.c: the vertical
// and horizontal rules are opened out and removed, the remaining text image is
// re-binarised with a local (rank) threshold -- which is what makes the
// detection robust to faint, variable-intensity rules -- then inverted so the
// ink-free gutters become the foreground, opened into vertical strokes,
// and dilated. A narrow group of lines (vertical, or slanted a little for a
// page with skew) which are gutter over most of the page height is a gutter
// candidate; a minimum-column-width post-filter then rejects edge printing
// artifacts, next-page slivers and the gaps inside tables, which would
// otherwise create a too-narrow column. Returns an empty vector for a
// single-column (or too-irregular) page.
std::vector<GutterX> DetectColumnGutters(Pix *page) {
  std::vector<GutterX> gutters;
  if (page == nullptr) {
    return gutters;
  }
  const int w0 = pixGetWidth(page);
  const int h0 = pixGetHeight(page);
  if (w0 < 100 || h0 < 100) {
    return gutters;
  }

  // Work at half resolution.
  Pix *half = pixScale(page, 0.5f, 0.5f);
  int spp = pixGetSpp(half);
  int dep = pixGetDepth(half);
  Pix *grey = nullptr;
  if (spp > 1) {
    grey = pixConvertRGBToGray(half, 0.3f, 0.59f, 0.11f);
  } else if (dep != 8) {
    grey = pixConvertTo8(half, dep == 16);
  } else {
    grey = pixClone(half);
  }
  Pix *ink = pixThresholdToBinary(grey, 128); // dark (ink) = 1.
  const int w = pixGetWidth(ink);
  const int h = pixGetHeight(ink);

  // Remove the vertical, then the horizontal, rules (open -> fill -> xor out).
  Pix *vlines = pixMorphSequence(ink, "o1.50", 0);
  Pix *vfull = pixSeedfillBinary(nullptr, vlines, ink, 8);
  Pix *notv = pixXor(nullptr, ink, vfull);
  Pix *hlines = pixMorphSequence(notv, "o50.1", 0);
  Pix *hfull = pixSeedfillBinary(nullptr, hlines, notv, 8);
  Pix *text = pixXor(nullptr, notv, hfull);

  // Local (rank) re-binarisation: robust to variable-intensity rules.
  Pix *rank = pixReduceRankBinaryCascade(text, 1, 1, 0, 0);
  pixInvert(rank, rank); // gutters (low ink) become foreground.

  // Open into vertical gutter strokes, then dilate into a mask.
  Pix *strokes = pixMorphSequence(rank, "o1.50", 0);
  Pix *mask = pixExpandBinaryPower2(strokes, 4);

  // Gutter candidates: lines which are gutter over most of the page height,
  // in a narrow group, not at the page edge. The gutter pixels are counted
  // along slanted lines too, because the gutters of a page with a little skew
  // are not vertical: a vertical line through such a gutter is free over a
  // part of the height only and cuts off the ends of the text lines above or
  // below. A projection is used instead of the connected components of the
  // mask: a component also contains the white areas which touch the gutter
  // (the ends of short lines, which are all on the left side of a gutter), so
  // the centre of its bounding box lies inside the text of the left column,
  // and two gutters which are connected through such areas form a single
  // component.
  std::vector<GutterX> cands;
  const int emargin = (int)(0.05 * w);
  // The mask can be a few pixels narrower than w (reduced and expanded by 4).
  const int mask_width = pixGetWidth(mask);
  const int mask_height = pixGetHeight(mask);
  // Count the gutter pixels of each pixel column in horizontal bands.
  std::vector<std::vector<int>> band_sums(kGutterBands, std::vector<int>(mask_width, 0));
  std::vector<double> band_mid_y(kGutterBands, 0.0);
  for (int b = 0; b < kGutterBands; ++b) {
    const int y0 = static_cast<int>(static_cast<int64_t>(mask_height) * b / kGutterBands);
    const int y1 = static_cast<int>(static_cast<int64_t>(mask_height) * (b + 1) / kGutterBands);
    band_mid_y[b] = (y0 + y1) / 2.0 - mask_height / 2.0;
    if (y1 <= y0) {
      continue;
    }
    Box *band_box = boxCreate(0, y0, mask_width, y1 - y0);
    Pix *band = pixClipRectangle(mask, band_box, nullptr);
    Numa *sums = band != nullptr ? pixCountPixelsByColumn(band) : nullptr;
    if (sums != nullptr) {
      for (int x = 0; x < mask_width; ++x) {
        l_int32 count = 0;
        numaGetIValue(sums, x, &count);
        band_sums[b][x] = count;
      }
    }
    numaDestroy(&sums);
    pixDestroy(&band);
    boxDestroy(&band_box);
  }
  // For each pixel column (at half of the height) the best count along a
  // line through it, and the slope of that line.
  std::vector<int> best_count(mask_width, 0);
  std::vector<double> best_slope(mask_width, 0.0);
  const int num_slopes = static_cast<int>(std::lround(kMaxGutterSlope / kGutterSlopeStep));
  std::vector<int> line_count(mask_width);
  for (int k = 0; k <= 2 * num_slopes; ++k) {
    // Try the slopes 0, +step, -step, +2 * step, ... so that the vertical
    // line wins a tie.
    const double slope = ((k + 1) / 2) * kGutterSlopeStep * ((k & 1) ? 1 : -1);
    std::fill(line_count.begin(), line_count.end(), 0);
    for (int b = 0; b < kGutterBands; ++b) {
      const int shift = static_cast<int>(std::lround(slope * band_mid_y[b]));
      const int first_x = std::max(0, -shift);
      const int last_x = std::min(mask_width, mask_width - shift);
      for (int x = first_x; x < last_x; ++x) {
        line_count[x] += band_sums[b][x + shift];
      }
    }
    for (int x = 0; x < mask_width; ++x) {
      if (line_count[x] > best_count[x]) {
        best_count[x] = line_count[x];
        best_slope[x] = slope;
      }
    }
  }
  auto column_count = [&best_count, mask_width](int x) {
    return x >= 0 && x < mask_width ? best_count[x] : 0;
  };
  const int min_count = (int)(kMinGutterHeightFraction * h);
  for (int x = 0; x < mask_width; ++x) {
    if (column_count(x) < min_count) {
      continue;
    }
    // [x, end) is a run of gutter columns.
    int end = x + 1;
    int peak = column_count(x);
    int peak_x = x;
    while (end < mask_width && column_count(end) >= min_count) {
      if (column_count(end) > peak) {
        peak = column_count(end);
        peak_x = end;
      }
      ++end;
    }
    // Cut in the middle of the columns which are (nearly) as free as the best
    // one: the lower flanks of the run are the ends of short lines.
    const int near_peak = peak - peak / 20;
    int first = x;
    while (column_count(first) < near_peak) {
      ++first;
    }
    int last = end - 1;
    while (column_count(last) < near_peak) {
      --last;
    }
    x = end;
    if (last - first + 1 > 0.05 * w) {
      continue;
    }
    const int cx = (first + last + 1) / 2;
    if (cx < emargin || cx > w - emargin) {
      continue;
    }
    cands.push_back(GutterX{cx * 2, peak, best_slope[peak_x]});
  }

  // Sort by x, then drop any gutter that would leave a column narrower than
  // the minimum real-column width (rejects edge artifacts / slivers).
  std::sort(cands.begin(), cands.end(),
            [](const GutterX &a, const GutterX &b) { return a.x < b.x; });
  const double minw = kMinColumnWidthFraction * w0;
  for (;;) {
    if (cands.empty()) {
      break;
    }
    double worst = 1e18;
    int worst_edge = -1; // -1 => left edge, cands.size() => right edge
    if (cands[0].x < worst) {
      worst = cands[0].x;
      worst_edge = -1;
    }
    for (size_t i = 1; i < cands.size(); ++i) {
      double gap = cands[i].x - cands[i - 1].x;
      if (gap < worst) {
        worst = gap;
        worst_edge = (int)i;
      }
    }
    if (w0 - cands.back().x < worst) {
      worst = w0 - cands.back().x;
      worst_edge = (int)cands.size();
    }
    if (worst >= minw) {
      break;
    }
    int drop;
    if (worst_edge == -1) {
      drop = 0;
    } else if (worst_edge == (int)cands.size()) {
      drop = (int)cands.size() - 1;
    } else {
      // Interior narrow gap: drop the weaker of its two gutters; on a tie
      // drop the left one.
      drop = (cands[worst_edge].strength < cands[worst_edge - 1].strength)
                 ? worst_edge
                 : worst_edge - 1;
    }
    cands.erase(cands.begin() + drop);
  }

  gutters = std::move(cands);

  pixDestroy(&mask);
  pixDestroy(&strokes);
  pixDestroy(&rank);
  pixDestroy(&text);
  pixDestroy(&hfull);
  pixDestroy(&hlines);
  pixDestroy(&notv);
  pixDestroy(&vfull);
  pixDestroy(&vlines);
  pixDestroy(&ink);
  pixDestroy(&grey);
  pixDestroy(&half);
  return gutters;
}

// Move the rejected (noise) blobs of a word, which WERD::move skips but which
// the bounding boxes of the word, its row and its block include.
void MoveRejectedBlobs(WERD *word, const ICOORD &vec) {
  C_BLOB_IT it(word->rej_cblob_list());
  for (it.mark_cycle_pt(); !it.cycled_list(); it.forward()) {
    it.data()->move(vec);
  }
}

// Shift a column's recognised blocks and the results of its recognition right
// by dx pixels in the image, so that all of its geometry is in full-page
// coordinates. The coordinates of a block are rotated against the image if
// its text is vertical or if the page is not upright (re_rotation() turns
// them back), so the shift is rotated the other way for each block.
// Moving the blobs of the words in the rows is not sufficient: a row also
// keeps its bounding box (used for the paragraph box and the baseline) and
// its baseline, a block keeps its outline and its polygon, and the results
// keep the words which were made from several words of a row (nearly all
// words of the LSTM recognizer, they are not in the word list of the row) and
// the boxes of the symbols.
void ShiftColumnGeometry(BLOCK_LIST *blocks, PAGE_RES *page_res, int dx) {
  if (dx == 0) {
    return;
  }
  const ICOORD image_vec(dx, 0);
  // The shift in the coordinates of a block.
  auto block_vec = [&image_vec](const BLOCK *block) {
    ICOORD vec(image_vec);
    const FCOORD re_rotation = block->re_rotation();
    vec.rotate(FCOORD(re_rotation.x(), -re_rotation.y()));
    return vec;
  };
  BLOCK_IT b_it(blocks);
  for (b_it.mark_cycle_pt(); !b_it.cycled_list(); b_it.forward()) {
    BLOCK *block = b_it.data();
    const ICOORD vec = block_vec(block);
    block->pdblk.move(vec);
    if (block->pdblk.poly_block() != nullptr) {
      block->pdblk.poly_block()->move(vec);
    }
    ROW_IT r_it(block->row_list());
    for (r_it.mark_cycle_pt(); !r_it.cycled_list(); r_it.forward()) {
      ROW *row = r_it.data();
      // Moves the words, the bounding box and the baseline.
      row->move(vec);
      WERD_IT w_it(row->word_list());
      for (w_it.mark_cycle_pt(); !w_it.cycled_list(); w_it.forward()) {
        MoveRejectedBlobs(w_it.data(), vec);
      }
    }
  }
  BLOCK_RES_IT br_it(&page_res->block_res_list);
  for (br_it.mark_cycle_pt(); !br_it.cycled_list(); br_it.forward()) {
    const ICOORD vec = block_vec(br_it.data()->block);
    ROW_RES_IT rr_it(&br_it.data()->row_res_list);
    for (rr_it.mark_cycle_pt(); !rr_it.cycled_list(); rr_it.forward()) {
      WERD_RES_IT wr_it(&rr_it.data()->word_res_list);
      for (wr_it.mark_cycle_pt(); !wr_it.cycled_list(); wr_it.forward()) {
        WERD_RES *word_res = wr_it.data();
        // A combination owns its word, all other words were moved with
        // their row.
        if (word_res->combination && word_res->word != nullptr) {
          word_res->word->move(vec);
          MoveRejectedBlobs(word_res->word, vec);
        }
        // The iterators take the boxes of the symbols as they are, in the
        // coordinates of the image. (The legacy engine makes them so. Those
        // of the LSTM recognizer are in the coordinates of the block, which
        // is the same unless the block is rotated.)
        if (word_res->box_word != nullptr) {
          for (unsigned i = 0; i < word_res->box_word->length(); ++i) {
            TBOX box = word_res->box_word->BlobBox(i);
            box.move(image_vec);
            word_res->box_word->ChangeBox(i, box);
          }
        }
      }
    }
  }
}

// Counts the rows of a column's blocks, and those of them which are upside
// down in the image.
void CountUpsideDownRows(BLOCK_LIST *blocks, int *rows, int *upside_down) {
  BLOCK_IT b_it(blocks);
  for (b_it.mark_cycle_pt(); !b_it.cycled_list(); b_it.forward()) {
    BLOCK *block = b_it.data();
    const int num_rows = block->row_list()->length();
    *rows += num_rows;
    if (block->re_rotation().x() < -0.5f) {
      *upside_down += num_rows;
    }
  }
}

// The words of a column of a page tell whether it was read in the right
// orientation, where the orientation detection is not sure. Text which is
// read in the wrong orientation gives words with a low confidence, and
// hardly any good word: a word of at least kMinGoodWordLength characters with
// a confidence of at least kMinColumnConfidence (on the scale from 0 to 100
// of TessBaseAPI::AllWordConfidences).
// A column which is not sure of its orientation is read with the opposite
// orientation too if the mean confidence of its words is lower than
// kMinColumnConfidence. The other reading is taken if it has clearly more
// good words: kMinGoodWordsGain more than kGoodWordsFactor times as many.
// Else the first reading is kept: there are columns which read as well in
// both orientations (tables of figures, text lines in two directions), and
// columns with too few words to tell.
// For 536 columns of 240 newspaper pages which were read in both
// orientations, the mean confidence was 66 to 96 in the right one and 27 to
// 45 in the wrong one, which had at most 47 good words and at most 0.38
// times as many as the right one.
const double kMinColumnConfidence = 60.0;
const unsigned kMinGoodWordLength = 3;
const double kGoodWordsFactor = 1.5;
const int kMinGoodWordsGain = 5;

// What the words of the results of a column say about how well it was read.
struct ColumnWords {
  // The mean confidence of the words, or -1 if there is no word.
  double mean_confidence = -1.0;
  // The number of good words.
  int num_good = 0;
};

// Returns the statistics of the words of the results of a column. Only
// words with text count: a word which was not recognised, like those of a
// block which is not text, has a confidence which says nothing.
ColumnWords CountColumnWords(PAGE_RES *page_res) {
  ColumnWords result;
  if (page_res == nullptr) {
    return result;
  }
  double sum = 0.0;
  int num_words = 0;
  PAGE_RES_IT res_it(page_res);
  for (res_it.restart_page(); res_it.word() != nullptr; res_it.forward()) {
    const WERD_RES *word = res_it.word();
    const WERD_CHOICE *choice = word->best_choice;
    if (word->tess_failed || choice == nullptr || choice->empty()) {
      continue;
    }
    const double confidence =
        ClipToRange(100.0 + 5.0 * choice->certainty(), 0.0, 100.0);
    sum += confidence;
    ++num_words;
    if (choice->length() >= kMinGoodWordLength &&
        confidence >= kMinColumnConfidence) {
      ++result.num_good;
    }
  }
  if (num_words > 0) {
    result.mean_confidence = sum / num_words;
  }
  return result;
}

} // namespace

/**
 * Multi-column (newspaper) recognition. Detects the vertical gutters that
 * separate columns, recognises each column independently -- so that words from
 * adjacent columns are never interleaved -- and merges the per-column results
 * into a single page result in column-major reading order (the natural order
 * for a newspaper body).
 *
 * Each column is cut out full-height along its gutters, which need not be
 * vertical, and recognised with its own thresholded image, then its block
 * geometry is shifted right by the left edge of the cut-out so that bounding
 * boxes line up in full-page coordinates. The full-page
 * thresholded image is restored before returning so the renderers convert
 * boxes correctly.
 *
 * With orientation detection (PSM_AUTO_OSD) the orientation of each column is
 * detected on its own, as a page can have parts with different orientations.
 * A column which is not sure of its orientation takes the orientation of the
 * columns before it which are sure (see ColumnOrientations), and it is
 * recognised a second time with the opposite orientation if its words are
 * poor: the reading with clearly more good words is kept.
 *
 * Returns 1 if the page was recognised by columns, and 0 if it was not split
 * (no gutter is found: single-column or too-irregular page, or no column has
 * text); in that case the caller should fall back to the normal recognition
 * path. Returns -1 if the recognition of a column failed or was stopped by
 * the monitor, as Recognize does for the page.
 */
int TessBaseAPI::RecognizeMultiColumn(ETEXT_DESC *monitor) {
  if (tesseract_ == nullptr || thresholder_ == nullptr) {
    return 0;
  }
  if (tesseract_->pix_binary() == nullptr &&
      !Threshold(&tesseract_->mutable_pix_binary()->pix_)) {
    return 0;
  }
  // Everything below works in the coordinate system of the (possibly
  // sub-)rectangle that has been requested, because the renderers convert
  // crop-relative boxes back to original-image coordinates by adding
  // rect_left_/rect_top_.
  const int rl = rect_left_;
  const int rt = rect_top_;
  const int rw = rect_width_;
  const int rh = rect_height_;

  std::vector<GutterX> gutters = DetectColumnGutters(tesseract_->pix_binary());
  const int n = (int)gutters.size();
  if (n < 1) {
    return 0;
  }

  const int ncols = n + 1;

  // The whole source image, from which the columns are cut. A column lies
  // between two gutters which need not be vertical, so it is not a rectangle
  // of the page: it is cut out with its bounding rectangle, and the parts of
  // that rectangle which belong to the neighbouring columns are painted
  // white.
  thresholder_->SetRectangle(0, 0, image_width_, image_height_);
  Image full_pix = thresholder_->GetPixRect();
  // The columns are cut from an image without a colormap, in which white is
  // known: with a colormap it can be any index.
  Image cut_pix;
  if (full_pix != nullptr) {
    cut_pix = pixGetColormap(full_pix) != nullptr
                  ? Image(pixRemoveColormap(full_pix, REMOVE_CMAP_BASED_ON_SRC))
                  : full_pix.clone();
  }
  if (cut_pix == nullptr) {
    full_pix.destroy();
    thresholder_->SetRectangle(rl, rt, rw, rh);
    return 0;
  }
  // SetImage takes the resolution from the image, which need not be the
  // resolution of the page (SetSourceResolution, user_defined_dpi), so it is
  // set again for each image.
  const int source_yres = thresholder_->GetSourceYResolution();
  // x coordinate (in rectangle coordinates) of the left edge of column c, or
  // of the right edge of column c - 1, in row y.
  auto edge_at = [&gutters, n, rw, rh](int c, int y) {
    if (c <= 0) {
      return 0;
    }
    if (c > n) {
      return rw;
    }
    return ClipToRange(gutters[c - 1].XAtY(y, rh), 0, rw);
  };

  // Same one-time per-page configuration the normal flow performs.
  tesseract_->SetBlackAndWhitelist();

  // The results of a column.
  struct Column {
    BLOCK_LIST *blocks = nullptr; // owns the column's recognised blocks
    PAGE_RES *res = nullptr;      // results (text in WERD_RES)
    // The results of the orientation detection for the column (see
    // ColumnOrientations).
    bool detected = false;
    bool sure = false;
    int orientation = 0;
  };
  std::vector<Column> columns(ncols);
  ColumnOrientations orientations;

  auto delete_results = [this](Column *column) {
    // It can point to a word of the results.
    tesseract_->prev_word_best_choice_ = nullptr;
    delete column->res;
    column->res = nullptr;
    delete column->blocks;
    column->blocks = nullptr;
  };

  // Recognises column c with the given orientation id, or with the
  // orientation which the layout analysis detects for it if the id is
  // negative, and sets the results. Returns false if the column cannot be
  // recognised, or if the monitor stops the recognition.
  auto recognise_column = [&](int c, int orientation, Column *column) {
    const int x0 = std::min(edge_at(c, 0), edge_at(c, rh - 1));
    const int cw = std::max(edge_at(c + 1, 0), edge_at(c + 1, rh - 1)) - x0;
    if (cw <= 0) {
      return true;
    }
    Box *col_box = boxCreate(rl + x0, rt, cw, rh);
    Pix *col_pix = pixClipRectangle(cut_pix, col_box, nullptr);
    boxDestroy(&col_box);
    if (col_pix == nullptr) {
      return true;
    }
    // Paint the parts white which lie beyond the gutters.
    const l_int32 white = pixGetDepth(col_pix) == 1 ? PIX_CLR : PIX_SET;
    const int kRowStep = 8;
    for (int y = 0; y < rh; y += kRowStep) {
      const int mid_y = std::min(rh - 1, y + kRowStep / 2);
      const int left = edge_at(c, mid_y) - x0;
      if (left > 0) {
        pixRasterop(col_pix, 0, y, left, kRowStep, white, nullptr, 0, 0);
      }
      const int right = std::max(0, edge_at(c + 1, mid_y) - x0);
      if (right < cw) {
        pixRasterop(col_pix, right, y, cw - right, kRowStep, white, nullptr, 0, 0);
      }
    }
    // The column replaces the source image for now. ClearResults clears
    // block_list_ / page_res_ and the working pix. block_list_ is guaranteed
    // empty here (the previous column's blocks were extracted out below), so
    // FindLines will re-segment.
    thresholder_->SetImage(col_pix);
    thresholder_->SetSourceYResolution(source_yres);
    pixDestroy(&col_pix);
    ClearResults();
    // The layout analysis detects the orientation of the column, unless it is
    // given. If it is not sure, it takes the orientation of the columns so
    // far which are.
    orientations.detected = false;
    orientations.forced_orientation = orientation;
    tesseract_->set_column_orientations(&orientations);
    const bool found_lines =
        Threshold(&tesseract_->mutable_pix_binary()->pix_) && FindLines() == 0;
    tesseract_->set_column_orientations(nullptr);
    if (!found_lines) {
      return false;
    }
    column->detected = orientations.detected;
    column->sure = orientations.sure;
    column->orientation = orientations.orientation;
    if (block_list_->empty()) {
      return true;
    }
    // Recognise this column with its own (full-height) thresholded image.
    column->res = new PAGE_RES(tesseract_->AnyLSTMLang(), block_list_,
                               &tesseract_->prev_word_best_choice_);
    // If it is stopped by the monitor, the results of this column are kept, as
    // the normal flow keeps those of the page.
    const bool recognised =
        tesseract_->recog_all_words(column->res, monitor, nullptr, nullptr, 0);

    // Move the recognised blocks out of the shared block_list_ into an owned
    // list so they survive the next column's ClearResults (which clears the
    // member block_list_). The PAGE_RES's WERD_RES point into these blocks.
    column->blocks = new BLOCK_LIST;
    {
      BLOCK_IT from(block_list_);
      BLOCK_IT to(column->blocks);
      for (from.mark_cycle_pt(); !from.cycled_list(); from.forward()) {
        to.add_to_end(from.extract());
      }
    }
    // Bring the column's boxes into rectangle coordinates. (Full-height crops
    // keep y in rectangle coordinates already, so only x needs shifting.)
    ShiftColumnGeometry(column->blocks, column->res, x0);
    return recognised;
  };

  // Set if a column cannot be recognised, or if the monitor stops the
  // recognition: the columns after it are not recognised.
  bool failed = false;
  for (int c = 0; c < ncols && !failed; ++c) {
    Column &column = columns[c];
    failed = !recognise_column(c, -1, &column);
    if (failed || !column.detected || column.sure) {
      continue;
    }
    // The column is not sure of its orientation: it has taken the
    // orientation of the sure columns before it, or the one which the
    // detection chooses for a page with such a result. The recognition can
    // tell what the detection cannot. So a column which was read poorly is
    // read with the opposite orientation too, and the better reading is kept.
    const ColumnWords words = CountColumnWords(column.res);
    if (words.mean_confidence < 0.0 ||
        words.mean_confidence >= kMinColumnConfidence) {
      continue;
    }
    const int other_orientation = column.orientation ^ 2;
    Column other;
    failed = !recognise_column(c, other_orientation, &other);
    if (!failed) {
      const ColumnWords other_words = CountColumnWords(other.res);
      const bool better = other_words.num_good >=
                          kGoodWordsFactor * words.num_good + kMinGoodWordsGain;
      tprintf(
          "OSD: %d good words with orientation %d and %d with orientation "
          "%d, using orientation: %d\n",
          words.num_good, column.orientation, other_words.num_good,
          other_orientation, better ? other_orientation : column.orientation);
      if (better) {
        std::swap(column, other);
      }
    }
    delete_results(&other);
  }
  cut_pix.destroy();

  std::vector<BLOCK_LIST *> col_blocks; // owns each column's recognised blocks
  std::vector<PAGE_RES *> col_page_res; // per-column results (text in WERD_RES)
  col_blocks.reserve(ncols);
  col_page_res.reserve(ncols);
  int num_rows = 0;
  int num_upside_down_rows = 0;
  for (const auto &column : columns) {
    if (column.res != nullptr) {
      CountUpsideDownRows(column.blocks, &num_rows, &num_upside_down_rows);
      col_blocks.push_back(column.blocks);
      col_page_res.push_back(column.res);
    }
  }

  // Remove what the last column left: its images, and its blocks if it could
  // not be recognised.
  ClearResults();
  // Put the whole source image back, and restore the rectangle thresholded
  // image and rect so the renderers convert boxes into the correct
  // (rectangle) coordinates. Re-thresholding the full rectangle reproduces
  // exactly the state the normal single-page flow leaves (full rectangle pix
  // + rect_*), and the merged blobs are already in rectangle coordinates.
  thresholder_->SetImage(full_pix);
  thresholder_->SetSourceYResolution(source_yres);
  full_pix.destroy();
  thresholder_->SetRectangle(rl, rt, rw, rh);
  if (!Threshold(&tesseract_->mutable_pix_binary()->pix_)) {
    // Without the image there is nothing which the results can be used with.
    tesseract_->prev_word_best_choice_ = nullptr;
    for (auto *res : col_page_res) {
      delete res;
    }
    for (auto *own : col_blocks) {
      delete own;
    }
    ClearResults();
    return -1;
  }
  if (col_page_res.empty()) {
    // No column has text. block_list_ is empty, so the FindLines() of the
    // normal single-page recognition path will segment the whole page.
    return failed ? -1 : 0;
  }
  // The columns of a page which is upside down are read from right to left.
  if (2 * num_upside_down_rows > num_rows) {
    std::reverse(col_page_res.begin(), col_page_res.end());
    std::reverse(col_blocks.begin(), col_blocks.end());
  }

  // Merge the per-column results into a single page result, in column-major
  // reading order (the per-column block lists are already top-to-bottom).
  page_res_ = new PAGE_RES();
  page_res_->prev_word_best_choice = &tesseract_->prev_word_best_choice_;
  for (auto *res : col_page_res) {
    {
      BLOCK_RES_IT src(&res->block_res_list);
      BLOCK_RES_IT dst(&page_res_->block_res_list);
      for (src.mark_cycle_pt(); !src.cycled_list(); src.forward()) {
        dst.add_to_end(src.extract());
      }
    }
    page_res_->char_count += res->char_count;
    page_res_->rej_count += res->rej_count;
    delete res; // frees the per-column results; blocks live on in col_blocks.
  }

  // Hand the blocks back to the shared block_list_ so that the next
  // ClearResults() frees them (page_res_ holds non-owning references to them).
  for (auto *own : col_blocks) {
    BLOCK_IT from(own);
    BLOCK_IT to(block_list_);
    for (from.mark_cycle_pt(); !from.cycled_list(); from.forward()) {
      to.add_to_end(from.extract());
    }
    delete own;
  }
  recognition_done_ = true;
  tesseract_->set_auto_columns_used(static_cast<int>(col_page_res.size()));
  if (failed) {
    return -1;
  }
  // Mirror the normal flow's paragraph detection, now run on the merged,
  // column-major page. Without the text (paragraph_text_based off) the normal
  // flow runs it before the recognition; it does not need the text, so it can
  // run here too.
  bool wait_for_text = true;
  GetBoolVariable("paragraph_text_based", &wait_for_text);
  DetectParagraphs(wait_for_text);
  return 1;
}

/**
 * Return average gradient of lines on page.
 */
float TessBaseAPI::GetGradient() {
  return tesseract_->gradient();
}

/** Delete the pageres and clear the block list ready for a new page. */
void TessBaseAPI::ClearResults() {
  if (tesseract_ != nullptr) {
    tesseract_->Clear();
  }
  delete page_res_;
  page_res_ = nullptr;
  recognition_done_ = false;
  if (block_list_ == nullptr) {
    block_list_ = new BLOCK_LIST;
  } else {
    block_list_->clear();
  }
  if (paragraph_models_ != nullptr) {
    for (auto model : *paragraph_models_) {
      delete model;
    }
    delete paragraph_models_;
    paragraph_models_ = nullptr;
  }
}

/**
 * Return the length of the output text string, as UTF8, assuming
 * liberally two spacing marks after each word (as paragraphs end with two
 * newlines), and assuming a single character reject marker for each rejected
 * character.
 * Also return the number of recognized blobs in blob_count.
 */
int TessBaseAPI::TextLength(int *blob_count) const {
  if (tesseract_ == nullptr || page_res_ == nullptr) {
    return 0;
  }

  PAGE_RES_IT page_res_it(page_res_);
  int total_length = 2;
  int total_blobs = 0;
  // Iterate over the data structures to extract the recognition result.
  for (page_res_it.restart_page(); page_res_it.word() != nullptr; page_res_it.forward()) {
    WERD_RES *word = page_res_it.word();
    WERD_CHOICE *choice = word->best_choice;
    if (choice != nullptr) {
      total_blobs += choice->length() + 2;
      total_length += choice->unichar_string().length() + 2;
      for (unsigned i = 0; i < word->reject_map.length(); ++i) {
        if (word->reject_map[i].rejected()) {
          ++total_length;
        }
      }
    }
  }
  if (blob_count != nullptr) {
    *blob_count = total_blobs;
  }
  return total_length;
}

#ifndef DISABLED_LEGACY_ENGINE
/**
 * Estimates the Orientation And Script of the image.
 * Returns true if the image was processed successfully.
 */
bool TessBaseAPI::DetectOS(OSResults *osr) {
  if (tesseract_ == nullptr) {
    return false;
  }
  if (tesseract_->PreTrainedTemplates == nullptr) {
    // Orientation and script detection classifies with the legacy classifier
    // of the primary language. Without its templates (for example the
    // tessdata_fast or tessdata_best model of a language other than osd, or
    // layout analysis only) the detector gets no script information.
    tprintf("Error: OSD requires a model for the legacy engine, e.g. osd.traineddata\n");
    return false;
  }
  ClearResults();
  if (tesseract_->pix_binary() == nullptr && !Threshold(&tesseract_->mutable_pix_binary()->pix_)) {
    return false;
  }

  if (input_file_.empty()) {
    input_file_ = kInputFile;
  }
  return orientation_and_script_detection(input_file_.c_str(), osr, tesseract_) > 0;
}
#endif // #ifndef DISABLED_LEGACY_ENGINE

void TessBaseAPI::set_min_orientation_margin(double margin) {
  tesseract_->min_orientation_margin.set_value(margin);
}

/**
 * Return text orientation of each block as determined in an earlier page layout
 * analysis operation. Orientation is returned as the number of ccw 90-degree
 * rotations (in [0..3]) required to make the text in the block upright
 * (readable). Note that this may not necessary be the block orientation
 * preferred for recognition (such as the case of vertical CJK text).
 *
 * Also returns whether the text in the block is believed to have vertical
 * writing direction (when in an upright page orientation).
 *
 * The returned array is of length equal to the number of text blocks, which may
 * be less than the total number of blocks. The ordering is intended to be
 * consistent with GetTextLines().
 */
void TessBaseAPI::GetBlockTextOrientations(int **block_orientation, bool **vertical_writing) {
  delete[] * block_orientation;
  *block_orientation = nullptr;
  delete[] * vertical_writing;
  *vertical_writing = nullptr;
  BLOCK_IT block_it(block_list_);

  block_it.move_to_first();
  int num_blocks = 0;
  for (block_it.mark_cycle_pt(); !block_it.cycled_list(); block_it.forward()) {
    if (!block_it.data()->pdblk.poly_block()->IsText()) {
      continue;
    }
    ++num_blocks;
  }
  if (!num_blocks) {
    tprintf("WARNING: Found no blocks\n");
    return;
  }
  *block_orientation = new int[num_blocks];
  *vertical_writing = new bool[num_blocks];
  block_it.move_to_first();
  int i = 0;
  for (block_it.mark_cycle_pt(); !block_it.cycled_list(); block_it.forward()) {
    if (!block_it.data()->pdblk.poly_block()->IsText()) {
      continue;
    }
    FCOORD re_rotation = block_it.data()->re_rotation();
    float re_theta = re_rotation.angle();
    FCOORD classify_rotation = block_it.data()->classify_rotation();
    float classify_theta = classify_rotation.angle();
    double rot_theta = -(re_theta - classify_theta) * 2.0 / M_PI;
    if (rot_theta < 0) {
      rot_theta += 4;
    }
    int num_rotations = static_cast<int>(rot_theta + 0.5);
    (*block_orientation)[i] = num_rotations;
    // The classify_rotation is non-zero only if the text has vertical
    // writing direction.
    (*vertical_writing)[i] = classify_rotation.y() != 0.0f;
    ++i;
  }
}

void TessBaseAPI::DetectParagraphs(bool after_text_recognition) {
  int debug_level = 0;
  GetIntVariable("paragraph_debug_level", &debug_level);
  if (paragraph_models_ == nullptr) {
    paragraph_models_ = new std::vector<ParagraphModel *>;
  }
  MutableIterator *result_it = GetMutableIterator();
  do { // Detect paragraphs for this block
    std::vector<ParagraphModel *> models;
    ::tesseract::DetectParagraphs(debug_level, after_text_recognition, result_it, &models);
    paragraph_models_->insert(paragraph_models_->end(), models.begin(), models.end());
  } while (result_it->Next(RIL_BLOCK));
  delete result_it;
}

/** This method returns the string form of the specified unichar. */
const char *TessBaseAPI::GetUnichar(int unichar_id) const {
  return tesseract_->unicharset.id_to_unichar(unichar_id);
}

/** Return the pointer to the i-th dawg loaded into tesseract_ object. */
const Dawg *TessBaseAPI::GetDawg(int i) const {
  if (tesseract_ == nullptr || i >= NumDawgs()) {
    return nullptr;
  }
  return tesseract_->getDict().GetDawg(i);
}

/** Return the number of dawgs loaded into tesseract_ object. */
int TessBaseAPI::NumDawgs() const {
  return tesseract_ == nullptr ? 0 : tesseract_->getDict().NumDawgs();
}

/** Escape a char string - replace <>&"' with HTML codes. */
std::string HOcrEscape(const char *text) {
  std::string ret;
  const char *ptr;
  for (ptr = text; *ptr; ptr++) {
    switch (*ptr) {
      case '<':
        ret += "&lt;";
        break;
      case '>':
        ret += "&gt;";
        break;
      case '&':
        ret += "&amp;";
        break;
      case '"':
        ret += "&quot;";
        break;
      case '\'':
        ret += "&#39;";
        break;
      default:
        ret += *ptr;
    }
  }
  return ret;
}

} // namespace tesseract
