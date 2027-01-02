// (C) Copyright 2017, Google Inc.
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "include_gunit.h"

#include "cycletimer.h" // for CycleTimer
#include "hocrrenderer_internal.h"
#include "image.h"      // for Image
#include "log.h"        // for LOG
#include "ocrblock.h"   // for class BLOCK
#include "pageres.h"
#include "tesseractclass.h" // for Tesseract

#include <tesseract/baseapi.h>
#include <tesseract/ocrclass.h> // for ETEXT_DESC
#include <tesseract/renderer.h>

#include "gmock/gmock-matchers.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <regex>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace tesseract {

using ::testing::ContainsRegex;
using ::testing::ElementsAre;
using ::testing::HasSubstr;
using ::testing::Not;

static const char *langs[] = {"eng", "vie", "hin", "ara", nullptr};
static const char *image_files[] = {"HelloGoogle.tif", "viet.tif", "raaj.tif", "arabic.tif",
                                    nullptr};
static const char *gt_text[] = {"Hello Google", "\x74\x69\xe1\xba\xbf\x6e\x67",
                                "\xe0\xa4\xb0\xe0\xa4\xbe\xe0\xa4\x9c",
                                "\xd8\xa7\xd9\x84\xd8\xb9\xd8\xb1\xd8\xa8\xd9\x8a", nullptr};

class FriendlyTessBaseAPI : public tesseract::TessBaseAPI {
  FRIEND_TEST(TesseractTest, LSTMGeometryTest);
  FRIEND_TEST(TesseractTest, NoWordWithoutSymbolsAfterCancel);
  FRIEND_TEST(TesseractTest, OutputOfWordsWithoutResult);

public:
  int FindLines() {
    return TessBaseAPI::FindLines();
  }
  Tesseract *osd_tesseract() const {
    return osd_tesseract_;
  }
  bool recognition_done() const {
    return recognition_done_;
  }
};

std::string GetCleanedTextResult(tesseract::TessBaseAPI *tess, Image pix) {
  tess->SetImage(pix);
  char *result = tess->GetUTF8Text();
  std::string ocr_result = result;
  delete[] result;
  trim(ocr_result);
  return ocr_result;
}

// The fixture for testing Tesseract.
class TesseractTest : public testing::Test {
protected:
  static std::string TestDataNameToPath(const std::string &name) {
    return file::JoinPath(TESTING_DIR, name);
  }
  static std::string TessdataPath() {
    return TESSDATA_DIR;
  }
};

// Test static TessBaseAPI (like it is used by tesserocr).
TEST_F(TesseractTest, StaticTessBaseAPI) {
  static tesseract::TessBaseAPI api;
  api.End();
}

// Tests that Tesseract gets exactly the right answer on phototest.
TEST_F(TesseractTest, BasicTesseractTest) {
  tesseract::TessBaseAPI api;
  std::string truth_text;
  std::string ocr_text;
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_TESSERACT_ONLY) != -1) {
    Image src_pix = pixRead(TestDataNameToPath("phototest.tif").c_str());
    CHECK(src_pix);
    ocr_text = GetCleanedTextResult(&api, src_pix);
    CHECK_OK(
        file::GetContents(TestDataNameToPath("phototest.gold.txt"), &truth_text, file::Defaults()));
    trim(truth_text);
    EXPECT_STREQ(truth_text.c_str(), ocr_text.c_str());
    src_pix.destroy();
  } else {
    // eng.traineddata not found.
    GTEST_SKIP();
  }
}

// Tests the budget for the blob classifications of the legacy engine
// (chop_max_classifications_pass).
TEST_F(TesseractTest, ClassificationBudgetTest) {
#ifdef DISABLED_LEGACY_ENGINE
  // Skip test because the legacy engine is missing.
  GTEST_SKIP();
#else
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  // Returns true if the legacy engine can be used with the given languages.
  auto has_legacy_model = [](const char *languages) {
    tesseract::TessBaseAPI api;
    return api.Init(TessdataPath().c_str(), languages, tesseract::OEM_TESSERACT_ONLY) == 0;
  };
  if (!has_legacy_model("eng")) {
    // eng.traineddata without legacy model.
    GTEST_SKIP();
  }
  // Returns the text of phototest which the legacy engine gets with the given
  // languages. A budget which is not nullptr is set for the first language.
  auto recognize = [](const char *languages, const char *budget) {
    tesseract::TessBaseAPI api;
    CHECK_EQ(0, api.Init(TessdataPath().c_str(), languages, tesseract::OEM_TESSERACT_ONLY));
    if (budget != nullptr) {
      CHECK(api.SetVariable("chop_max_classifications_pass", budget));
    }
    Image src_pix = pixRead(TestDataNameToPath("phototest.tif").c_str());
    CHECK(src_pix);
    std::string text = GetCleanedTextResult(&api, src_pix);
    src_pix.destroy();
    return text;
  };
  auto count_words = [](const std::string &text) {
    std::istringstream stream(text);
    std::string word;
    int count = 0;
    while (stream >> word) {
      ++count;
    }
    return count;
  };

  // The default budget does not limit the recognition of a normal page.
  const std::string full_text = recognize("eng", nullptr);
  const int full_words = count_words(full_text);
  EXPECT_GT(full_words, 50);
  EXPECT_EQ(full_text, recognize("eng", "1000000"));

  // Without budget, the legacy engine does not recognize anything.
  EXPECT_EQ(0, count_words(recognize("eng", "0")));

  // A small budget is used up after some words. These words keep their
  // text, although the budget is no longer sufficient for the second pass.
  const int limited_words = count_words(recognize("eng", "100"));
  EXPECT_GT(limited_words, 0);
  EXPECT_LT(limited_words, full_words);

  // The budget is per language, so a second language without limit takes
  // over when the budget of the first language is used up.
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "deu");
  // Probe deu on its own: Init("eng+deu") would succeed if eng loads even
  // when deu (a secondary language) fails, so the multilingual test below
  // would run against English alone and fail spuriously.
  if (!has_legacy_model("deu")) {
    // deu.traineddata without legacy model.
    GTEST_SKIP();
  }
  EXPECT_GE(count_words(recognize("eng+deu", "100")) * 10, full_words * 9);
#endif
}

// With matcher_reliable_adaptive_result > 0 the legacy engine can accept the
// result of the adaptive classifier and then only matches the ambiguities of
// that result (Classify::AmbigClassifier), which used to write to a nullptr.
TEST_F(TesseractTest, ReliableAdaptiveResultTest) {
#ifdef DISABLED_LEGACY_ENGINE
  // Skip test because the legacy engine is missing.
  GTEST_SKIP();
#else
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  tesseract::TessBaseAPI api;
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_TESSERACT_ONLY) != 0) {
    // eng.traineddata without legacy model.
    GTEST_SKIP();
  }
  ASSERT_TRUE(api.SetVariable("matcher_reliable_adaptive_result", "1"));
  Image src_pix = pixRead(TestDataNameToPath("phototest.tif").c_str());
  CHECK(src_pix);
  const std::string text = GetCleanedTextResult(&api, src_pix);
  src_pix.destroy();
  EXPECT_FALSE(text.empty());
#endif
}

// Test that api.GetComponentImages() will return a set of images for
// paragraphs even if text recognition was not run.
TEST_F(TesseractTest, IteratesParagraphsEvenIfNotDetected) {
  tesseract::TessBaseAPI api;
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_TESSERACT_ONLY) != -1) {
    api.SetPageSegMode(tesseract::PSM_SINGLE_BLOCK);
    api.SetVariable("paragraph_debug_level", "3");
#if 0 // TODO: b622.png is missing
    Pix* src_pix = pixRead(TestDataNameToPath("b622.png").c_str());
    CHECK(src_pix);
    api.SetImage(src_pix);
    Boxa* para_boxes =
        api.GetComponentImages(tesseract::RIL_PARA, true, nullptr, nullptr);
    EXPECT_TRUE(para_boxes != nullptr);
    Boxa* block_boxes =
        api.GetComponentImages(tesseract::RIL_BLOCK, true, nullptr, nullptr);
    EXPECT_TRUE(block_boxes != nullptr);
    // TODO(eger): Get paragraphs out of this page pre-text.
    EXPECT_GE(boxaGetCount(para_boxes), boxaGetCount(block_boxes));
    boxaDestroy(&block_boxes);
    boxaDestroy(&para_boxes);
    src_pix.destroy();
#endif
  } else {
    // eng.traineddata not found.
    GTEST_SKIP();
  }
}

// We should get hOCR output and not seg fault, even if the api caller doesn't
// call SetInputName().
TEST_F(TesseractTest, HOCRWorksWithoutSetInputName) {
  tesseract::TessBaseAPI api;
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_TESSERACT_ONLY) == -1) {
    // eng.traineddata not found.
    GTEST_SKIP();
  }
  Image src_pix = pixRead(TestDataNameToPath("HelloGoogle.tif").c_str());
  CHECK(src_pix);
  api.SetImage(src_pix);
  char *result = api.GetHOCRText(0);
  EXPECT_TRUE(result != nullptr);
  EXPECT_THAT(result, HasSubstr("Hello"));
  EXPECT_THAT(result, HasSubstr("<div class='ocr_page'"));
  delete[] result;
  src_pix.destroy();
}

// The bbox of the hOCR page element must be "x0 y0 x1 y1" even if a
// rectangle was set (i.e. right and bottom, not width and height).
TEST_F(TesseractTest, HOCRPageBboxWithRectangle) {
  tesseract::TessBaseAPI api;
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  if (api.Init(TessdataPath().c_str(), "eng") == -1) {
    // eng.traineddata not found.
    GTEST_SKIP();
  }
  Image src_pix = pixRead(TestDataNameToPath("HelloGoogle.tif").c_str());
  CHECK(src_pix);
  api.SetImage(src_pix);
  api.SetRectangle(10, 5, 100, 40);
  char *result = api.GetHOCRText(0);
  ASSERT_TRUE(result != nullptr);
  EXPECT_THAT(result, HasSubstr("; bbox 10 5 110 45; ppageno 0;"));
  delete[] result;
  src_pix.destroy();
}

// hOCR output should contain baseline info for upright textlines.
TEST_F(TesseractTest, HOCRContainsBaseline) {
  tesseract::TessBaseAPI api;
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_TESSERACT_ONLY) == -1) {
    // eng.traineddata not found.
    GTEST_SKIP();
  }
  Image src_pix = pixRead(TestDataNameToPath("HelloGoogle.tif").c_str());
  CHECK(src_pix);
  api.SetInputName("HelloGoogle.tif");
  api.SetImage(src_pix);
  char *result = api.GetHOCRText(0);
  EXPECT_TRUE(result != nullptr);
  EXPECT_THAT(result, HasSubstr("Hello"));
  EXPECT_TRUE(std::regex_search(
      result, std::regex{"<span class='ocr_line'[^>]* baseline [-.0-9]+ [-.0-9]+"}));

  delete[] result;
  src_pix.destroy();
}

// Empty model lists produce no metadata, and an empty document stays well
// formed without language metadata.
TEST_F(TesseractTest, HOCRHeaderWithoutLanguages) {
  EXPECT_TRUE(FormatHOcrLanguageMetaTags({}).empty());
  EXPECT_TRUE(FormatHOcrLanguageMetaTags({""}).empty());
  EXPECT_TRUE(FormatHOcrLanguageMetaTags({"osd", "equ"}).empty());

  file::MakeTmpdir();
  const std::string outputbase =
      file::JoinPath(FLAGS_test_tmpdir, "hocr_empty_doc_test");
  const std::string hocr_file = outputbase + ".hocr";
  {
    TessHOcrRenderer renderer(outputbase.c_str());
    ASSERT_TRUE(renderer.happy());
    ASSERT_TRUE(renderer.BeginDocument("title"));
    ASSERT_TRUE(renderer.EndDocument());
  } // The destructor closes the output file.
  std::string doc;
  ASSERT_TRUE(file::GetContents(hocr_file, &doc, file::Defaults()));
  std::remove(hocr_file.c_str());
  EXPECT_THAT(doc, HasSubstr("<meta name='ocr-capabilities'"));
  EXPECT_THAT(doc, HasSubstr(" </head>\n <body>\n </body>\n</html>\n"));
  EXPECT_THAT(doc, Not(HasSubstr("ocr-langs")));
  EXPECT_THAT(doc, Not(HasSubstr("ocr-scripts")));
}

// Language models become ISO 639-1 / BCP 47 codes and script models become
// ISO 15924 codes, stripping any directory prefix such as script/.
TEST_F(TesseractTest, HOCRHeaderLanguagesAndScripts) {
  const std::string meta = FormatHOcrLanguageMetaTags(
      {"eng", "fra", "script/Latin", "script/Fraktur", "Arabic", "Cyrillic",
       "Devanagari", "Canadian_Aboriginal", "Vietnamese"});
  EXPECT_THAT(meta, HasSubstr("  <meta name='ocr-langs' content='en fr' />\n"));
  EXPECT_THAT(meta, HasSubstr("  <meta name='ocr-scripts' "
                              "content='Latn Latf Arab Cyrl Deva Cans' />\n"));
  EXPECT_LT(meta.find("ocr-langs"), meta.find("ocr-scripts"));
}

// A list of script models gives no ocr-langs tag, and the reverse. osd and equ
// are omitted from both lists.
TEST_F(TesseractTest, HOCRHeaderOmitsEmptyTags) {
  const std::string scripts_only =
      FormatHOcrLanguageMetaTags({"script/Latin", "osd", "equ"});
  EXPECT_EQ(scripts_only, "  <meta name='ocr-scripts' content='Latn' />\n");

  const std::string langs_only =
      FormatHOcrLanguageMetaTags({"deu", "osd", "equ"});
  EXPECT_EQ(langs_only, "  <meta name='ocr-langs' content='de' />\n");
}

// Stock compound models, three-letter codes without ISO 639-1 equivalents, and
// simplified/traditional Chinese map to standard codes. Unmapped names (custom
// models or names like san_serif) map to unknown.
TEST_F(TesseractTest, HOCRHeaderCompoundAndSpecialModelNames) {
  const std::string stock_compounds = FormatHOcrLanguageMetaTags(
      {"deu_latf", "kur_ara", "uzb_cyrl", "aze_cyrl", "srp_latn",
       "chi_sim_vert", "chi_tra_vert", "jpn_vert", "kor_vert", "ita_old",
       "spa_old", "tgl"});
  EXPECT_EQ(stock_compounds,
            "  <meta name='ocr-langs' "
            "content='de ku uz az sr zh-Hans zh-Hant ja ko it es tl' />\n");

  const std::string three_letter = FormatHOcrLanguageMetaTags(
      {"grc", "enm", "frm", "ceb", "chr", "fil", "syr", "chi_sim", "chi_tra"});
  EXPECT_EQ(three_letter,
            "  <meta name='ocr-langs' "
            "content='grc enm frm ceb chr fil syr zh-Hans zh-Hant' />\n");

  EXPECT_EQ(FormatHOcrLanguageMetaTags({"german_print"}),
            "  <meta name='ocr-langs' content='unknown' />\n");
  EXPECT_EQ(FormatHOcrLanguageMetaTags({"san_serif"}),
            "  <meta name='ocr-langs' content='unknown' />\n");
}

// Duplicate codes are removed from both lists while preserving first-seen
// order, including unknown.
TEST_F(TesseractTest, HOCRHeaderRemovesDuplicates) {
  EXPECT_EQ(FormatHOcrLanguageMetaTags({"deu", "frk", "deu_latf"}),
            "  <meta name='ocr-langs' content='de' />\n");
  EXPECT_EQ(FormatHOcrLanguageMetaTags(
                {"chi_sim", "chi_sim_vert", "chi_tra", "chi_tra_vert"}),
            "  <meta name='ocr-langs' content='zh-Hans zh-Hant' />\n");
  EXPECT_EQ(
      FormatHOcrLanguageMetaTags({"Latin", "script/Latin", "HanS", "HanS_vert",
                                  "HanT", "HanT_vert", "Hangul", "Hangul_vert",
                                  "Japanese", "Japanese_vert"}),
      "  <meta name='ocr-scripts' content='Latn Hans Hant Hang Jpan' />\n");
  EXPECT_EQ(FormatHOcrLanguageMetaTags(
                {"custom_model", "eng", "san_serif", "another_custom"}),
            "  <meta name='ocr-langs' content='unknown en' />\n");
}

// Special characters in unmapped model names never leak into the meta tag, and
// HOcrEscape escapes XML/HTML metacharacters.
TEST_F(TesseractTest, HOCRHeaderEscapesLanguages) {
  const std::string meta =
      FormatHOcrLanguageMetaTags({"a&b", "'c'", "<d>", "\"e\""});
  EXPECT_EQ(meta, "  <meta name='ocr-langs' content='unknown' />\n");
  EXPECT_EQ(HOcrEscape("a&b 'c' <d> \"e\""),
            "a&amp;b &#39;c&#39; &lt;d&gt; &quot;e&quot;");
}

// End-to-end check that TessHOcrRenderer reads loaded languages from
// TessBaseAPI and emits ocr-langs before closing </head>.
TEST_F(TesseractTest, HOCRRendererWritesInitLanguages) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  tesseract::TessBaseAPI api;
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng"));

  Image pix = pixCreate(100, 50, 8);
  ASSERT_TRUE(pix);
  pixSetAll(pix);
  api.SetImage(pix);
  pix.destroy();

  file::MakeTmpdir();
  const std::string outputbase =
      file::JoinPath(FLAGS_test_tmpdir, "hocr_renderer_langs_test");
  const std::string hocr_file = outputbase + ".hocr";
  {
    TessHOcrRenderer renderer(outputbase.c_str());
    ASSERT_TRUE(renderer.happy());
    ASSERT_TRUE(renderer.BeginDocument("title"));
    ASSERT_TRUE(renderer.AddImage(&api));
    ASSERT_TRUE(renderer.EndDocument());
  } // The destructor closes the output file.

  std::string hocr;
  ASSERT_TRUE(file::GetContents(hocr_file, &hocr, file::Defaults()));
  std::remove(hocr_file.c_str());

  const size_t cap_pos = hocr.find("<meta name='ocr-capabilities'");
  const size_t lang_pos = hocr.find("<meta name='ocr-langs' content='en' />");
  const size_t head_end = hocr.find("</head>");
  ASSERT_NE(cap_pos, std::string::npos);
  ASSERT_NE(lang_pos, std::string::npos);
  ASSERT_NE(head_end, std::string::npos);
  EXPECT_LT(cap_pos, lang_pos);
  EXPECT_LT(lang_pos, head_end);
  EXPECT_THAT(hocr, HasSubstr(" <body>\n"));
  EXPECT_THAT(hocr, HasSubstr(" </body>\n</html>\n"));
}

// Tests that all output formats return valid results on an empty page.
// Regression test for https://github.com/tesseract-ocr/tesseract/issues/4112
TEST_F(TesseractTest, EmptyPageOutputConsistency) {
  FriendlyTessBaseAPI api;
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_LSTM_ONLY) == -1) {
    // eng.traineddata not found.
    GTEST_SKIP();
  }
  // Create a blank white image (no text to detect).
  Image blank_pix = pixCreate(200, 200, 8);
  CHECK(blank_pix);
  pixSetAll(blank_pix);
  api.SetImage(blank_pix);
  EXPECT_EQ(api.Recognize(nullptr), 0);
  EXPECT_TRUE(api.recognition_done());

  // All output formats should return non-null, even on an empty page.
  char *hocr = api.GetHOCRText(0);
  EXPECT_TRUE(hocr != nullptr);
  delete[] hocr;

  char *utf8 = api.GetUTF8Text();
  EXPECT_TRUE(utf8 != nullptr);
  delete[] utf8;

  char *tsv = api.GetTSVText(0);
  EXPECT_TRUE(tsv != nullptr);
  delete[] tsv;

  blank_pix.destroy();
}

// Tests that a failed Recognize() is not marked as done, so that the functions
// which call Recognize() if needed fail too instead of using a missing result.
TEST_F(TesseractTest, FailedRecognizeNotMarkedDone) {
#ifdef DISABLED_LEGACY_ENGINE
  // Skip test because tessedit_resegment_from_boxes is ignored.
  GTEST_SKIP();
#else
  FriendlyTessBaseAPI api;
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_LSTM_ONLY) == -1) {
    // eng.traineddata not found.
    GTEST_SKIP();
  }
  // A white page with a row of hollow black boxes, so that layout analysis
  // finds a text line to recognize.
  Image text_pix = pixCreate(600, 120, 8);
  CHECK(text_pix);
  pixSetAll(text_pix);
  for (int x = 20; x < 560; x += 36) {
    Box *box = boxCreate(x, 30, 22, 44);
    pixRenderBox(text_pix, box, 4, L_CLEAR_PIXELS);
    boxDestroy(&box);
  }
  // Resegmenting from boxes fails because there is no box file.
  EXPECT_TRUE(api.SetVariable("tessedit_resegment_from_boxes", "1"));
  api.SetImage(text_pix);
  api.SetInputName("no_such_box_file.tif");
  EXPECT_EQ(-1, api.Recognize(nullptr));
  EXPECT_FALSE(api.recognition_done());

  EXPECT_EQ(nullptr, api.GetUTF8Text());
  EXPECT_EQ(0, api.MeanTextConf());
  EXPECT_EQ(nullptr, api.AllWordConfidences());
  EXPECT_EQ(nullptr, api.GetBoxText(0));
  EXPECT_EQ(nullptr, api.GetUNLVText());

  text_pix.destroy();
#endif
}

// Tests that Tesseract gets exactly the right answer on some page numbers.
TEST_F(TesseractTest, AdaptToWordStrTest) {
#ifdef DISABLED_LEGACY_ENGINE
  // Skip test because TessBaseAPI::AdaptToWordStr is missing.
  GTEST_SKIP();
#else
  static const char *kTrainingPages[] = {"136.tif", "256.tif", "410.tif", "432.tif", "540.tif",
                                         "692.tif", "779.tif", "793.tif", "808.tif", "815.tif",
                                         "12.tif",  "12.tif",  nullptr};
  static const char *kTrainingText[] = {"1 3 6", "2 5 6", "4 1 0", "4 3 2", "5 4 0",
                                        "6 9 2", "7 7 9", "7 9 3", "8 0 8", "8 1 5",
                                        "1 2",   "1 2",   nullptr};
  static const char *kTestPages[] = {"324.tif", "433.tif", "12.tif", nullptr};
  static const char *kTestText[] = {"324", "433", "12", nullptr};
  tesseract::TessBaseAPI api;
  std::string truth_text;
  std::string ocr_text;
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_TESSERACT_ONLY) == -1) {
    // eng.traineddata not found.
    GTEST_SKIP();
  }
  api.SetVariable("matcher_sufficient_examples_for_prototyping", "1");
  api.SetVariable("classify_class_pruner_threshold", "220");
  // Train on the training text.
  for (int i = 0; kTrainingPages[i] != nullptr; ++i) {
    std::string image_file = TestDataNameToPath(kTrainingPages[i]);
    Image src_pix = pixRead(image_file.c_str());
    CHECK(src_pix);
    api.SetImage(src_pix);
    EXPECT_TRUE(api.AdaptToWordStr(tesseract::PSM_SINGLE_WORD, kTrainingText[i]))
        << "Failed to adapt to text \"" << kTrainingText[i] << "\" on image " << image_file;
    src_pix.destroy();
  }
  // Test the test text.
  api.SetVariable("tess_bn_matching", "1");
  api.SetPageSegMode(tesseract::PSM_SINGLE_WORD);
  for (int i = 0; kTestPages[i] != nullptr; ++i) {
    Image src_pix = pixRead(TestDataNameToPath(kTestPages[i]).c_str());
    CHECK(src_pix);
    ocr_text = GetCleanedTextResult(&api, src_pix);
    trim(truth_text);
    EXPECT_STREQ(kTestText[i], ocr_text.c_str());
    src_pix.destroy();
  }
#endif
}

// Tests that AdaptToWordStr fails cleanly (instead of crashing) when LSTM
// recognized the word as the given text. Such a word has no blobs for the
// adaptive classifier of the legacy engine to learn from.
TEST_F(TesseractTest, AdaptToWordStrFailsForLSTMWord) {
#ifdef DISABLED_LEGACY_ENGINE
  // Skip test because TessBaseAPI::AdaptToWordStr is missing.
  GTEST_SKIP();
#else
  tesseract::TessBaseAPI api;
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_LSTM_ONLY) == -1) {
    // eng.traineddata not found.
    GTEST_SKIP();
  }
  Image src_pix = pixRead(TestDataNameToPath("HelloGoogle.tif").c_str());
  CHECK(src_pix);
  api.SetPageSegMode(tesseract::PSM_SINGLE_WORD);
  // Teach the text which LSTM reads, as space-delimited UTF-8 characters.
  std::string ocr_text = GetCleanedTextResult(&api, src_pix);
  ASSERT_FALSE(ocr_text.empty());
  std::string word_str;
  for (char ch : ocr_text) {
    if (ch == ' ' || ch == '\n') {
      continue;
    }
    if (!word_str.empty() && (ch & 0xc0) != 0x80) {
      word_str += ' ';
    }
    word_str += ch;
  }
  EXPECT_FALSE(api.AdaptToWordStr(tesseract::PSM_SINGLE_WORD, word_str.c_str()));
  // The recognition results are still those of LSTM.
  char *result = api.GetUTF8Text();
  ASSERT_TRUE(result != nullptr);
  std::string text_after = result;
  delete[] result;
  trim(text_after);
  EXPECT_EQ(ocr_text, text_after);
  src_pix.destroy();
#endif
}

// A rectangle that extends beyond the image must be clipped to the image.
// Thresholding reads rect_width_ x rect_height_ pixels from the source image
// and used to read past its end.
TEST_F(TesseractTest, SetRectangleIsClippedToImage) {
  Image src_pix = pixCreate(100, 60, 8);
  CHECK(src_pix);
  pixSetAll(src_pix);
  Box *box = boxCreate(10, 10, 30, 20);
  pixClearInRect(src_pix, box);
  boxDestroy(&box);
  struct TestCase {
    int left, top, width, height;
    int expected_width, expected_height;
  };
  const TestCase cases[] = {
      {10, 10, 20, 20, 20, 20},         // Inside the image: unchanged.
      {80, 40, 50, 50, 20, 20},         // Beyond the right and bottom edges.
      {-10, -10, 30, 30, 20, 20},       // Beyond the left and top edges.
      {90, 0, 1000000000, 60, 10, 60},  // Huge width must not overflow.
  };
  for (const auto &test : cases) {
    tesseract::TessBaseAPI api;
    api.InitForAnalysePage();
    api.SetImage(src_pix);
    api.SetRectangle(test.left, test.top, test.width, test.height);
    Pix *thresholded = api.GetThresholdedImage();
    ASSERT_NE(nullptr, thresholded);
    EXPECT_EQ(test.expected_width, pixGetWidth(thresholded));
    EXPECT_EQ(test.expected_height, pixGetHeight(thresholded));
    pixDestroy(&thresholded);
  }
  // An empty rectangle, or one that is entirely outside of the image, cannot
  // be recognized: this must fail cleanly.
  const int empty_rects[][4] = {
      {0, 0, 0, 0}, {10, 10, 0, 20}, {200, 200, 10, 10}, {-50, 0, 20, 20}};
  for (const auto &rect : empty_rects) {
    tesseract::TessBaseAPI api;
    api.InitForAnalysePage();
    api.SetImage(src_pix);
    api.SetRectangle(rect[0], rect[1], rect[2], rect[3]);
    EXPECT_EQ(nullptr, api.GetThresholdedImage());
  }
  src_pix.destroy();
}

// SetImage takes its own copy of the image and must not change the image of
// the caller. It used to remove the alpha channel of a PNG image in place.
TEST_F(TesseractTest, SetImageKeepsImageWithAlpha) {
  // A half transparent black image, as it comes from a PNG file.
  const l_uint32 kPixel = 0x00000080;
  Image src_pix = pixCreate(100, 60, 32);
  CHECK(src_pix);
  pixSetAllArbitrary(src_pix, kPixel);
  pixSetSpp(src_pix, 4);
  pixSetInputFormat(src_pix, IFF_PNG);
  pixSetText(src_pix, "comment");
  tesseract::TessBaseAPI api;
  api.InitForAnalysePage();
  api.SetImage(src_pix);
  // The image of the caller is unchanged.
  EXPECT_EQ(4, pixGetSpp(src_pix));
  l_uint32 pixel = 0;
  pixGetPixel(src_pix, 50, 30, &pixel);
  EXPECT_EQ(kPixel, pixel);
  ASSERT_NE(nullptr, pixGetText(src_pix));
  EXPECT_STREQ("comment", pixGetText(src_pix));
  // The input image has no alpha channel: black was blended with white.
  Pix *input_pix = api.GetInputImage();
  ASSERT_NE(nullptr, input_pix);
  EXPECT_EQ(3, pixGetSpp(input_pix));
  l_int32 red = 0, green = 0, blue = 0;
  pixGetRGBPixel(input_pix, 50, 30, &red, &green, &blue);
  EXPECT_NEAR(127, red, 2);
  EXPECT_NEAR(127, green, 2);
  EXPECT_NEAR(127, blue, 2);
  src_pix.destroy();
}

// Tests that LSTM gets exactly the right answer on phototest.
TEST_F(TesseractTest, BasicLSTMTest) {
  tesseract::TessBaseAPI api;
  std::string truth_text;
  std::string ocr_text;
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_LSTM_ONLY) == -1) {
    // eng.traineddata not found.
    GTEST_SKIP();
  }
  Image src_pix = pixRead(TestDataNameToPath("phototest_2.tif").c_str());
  CHECK(src_pix);
  ocr_text = GetCleanedTextResult(&api, src_pix);
  CHECK_OK(
      file::GetContents(TestDataNameToPath("phototest.gold.txt"), &truth_text, file::Defaults()));
  trim(truth_text);
  EXPECT_STREQ(truth_text.c_str(), ocr_text.c_str());
  src_pix.destroy();
}

// Test that LSTM's character bounding boxes are properly converted to
// Tesseract structures. Note that we can't guarantee that LSTM's
// character boxes fall completely within Tesseract's word box because
// the baseline denormalization/normalization transforms may introduce
// errors due to float/int conversions (e.g., see OUTLINE::move() in
// ccstruct/poutline.h) Instead, we do a loose check.
TEST_F(TesseractTest, LSTMGeometryTest) {
  FriendlyTessBaseAPI api;
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_LSTM_ONLY) == -1) {
    // eng.traineddata not found.
    GTEST_SKIP();
  }
  // Read the image after the checks which can skip the test.
  Image src_pix = pixRead(TestDataNameToPath("deslant.tif").c_str());
  api.SetImage(src_pix);
  ASSERT_EQ(api.Recognize(nullptr), 0);

  const PAGE_RES *page_res = api.GetPageRes();
  PAGE_RES_IT page_res_it(const_cast<PAGE_RES *>(page_res));
  page_res_it.restart_page();
  BLOCK *block = page_res_it.block()->block;
  CHECK(block);

  // extract word and character boxes for each word
  for (page_res_it.restart_page(); page_res_it.word() != nullptr; page_res_it.forward()) {
    WERD_RES *word = page_res_it.word();
    CHECK(word);
    CHECK(word->best_choice);
    CHECK_GT(word->best_choice->length(), 0);
    CHECK(word->word);
    CHECK(word->box_word);
    // tesseract's word box
    TBOX tess_blob_box;
    tess_blob_box = word->word->bounding_box();
    tess_blob_box.rotate(block->re_rotation());
    // verify that each of LSTM's character boxes lies close to within
    // tesseract's word box
    for (unsigned i = 0; i < word->box_word->length(); ++i) {
      TBOX lstm_blob_box = word->box_word->BlobBox(i);
      // LSTM character box should not spill out of tesseract word box
      // by more than a few pixels in any direction
      EXPECT_LT(tess_blob_box.left() - lstm_blob_box.left(), 5);
      EXPECT_LT(lstm_blob_box.right() - tess_blob_box.right(), 5);
      EXPECT_LT(tess_blob_box.bottom() - lstm_blob_box.bottom(), 5);
      EXPECT_LT(lstm_blob_box.top() - tess_blob_box.top(), 5);
    }
  }
  src_pix.destroy();
}

// Tests that min_characters_to_try reaches the separate OSD engine, including
// when the variable changes after that engine has been created.
TEST_F(TesseractTest, OsdEngineUsesMinCharactersToTry) {
#ifdef DISABLED_LEGACY_ENGINE
  // Skip test because the separate OSD engine requires the legacy engine.
  GTEST_SKIP();
#else
  FriendlyTessBaseAPI api;
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_LSTM_ONLY) == -1) {
    // eng.traineddata not found.
    GTEST_SKIP();
  }
  api.SetPageSegMode(tesseract::PSM_AUTO_OSD);
  ASSERT_TRUE(api.SetVariable("min_characters_to_try", "1"));

  auto pix_deleter = [](Pix *pix) { pixDestroy(&pix); };
  std::unique_ptr<Pix, decltype(pix_deleter)> src_pix(
      pixRead(TestDataNameToPath("phototest.tif").c_str()), pix_deleter);
  ASSERT_TRUE(src_pix != nullptr);

  api.SetImage(src_pix.get());
  ASSERT_EQ(0, api.FindLines());
  Tesseract *osd_tess = api.osd_tesseract();
  if (osd_tess == nullptr) {
    // osd.traineddata not found.
    GTEST_SKIP();
  }
  // Ensure a separate OSD engine was actually created, so that the value
  // checks below verify propagation to a distinct engine.
  ASSERT_NE(osd_tess, api.tesseract());
  EXPECT_EQ(1, static_cast<int>(osd_tess->min_characters_to_try));

  ASSERT_TRUE(api.SetVariable("min_characters_to_try", "2"));
  api.SetImage(src_pix.get());
  ASSERT_EQ(0, api.FindLines());
  ASSERT_EQ(osd_tess, api.osd_tesseract());
  EXPECT_EQ(2, static_cast<int>(osd_tess->min_characters_to_try));
#endif
}

// Orientation and script detection needs a model for the legacy engine of the
// primary language. Without one it must fail instead of throwing an exception.
TEST_F(TesseractTest, DetectOrientationScriptNeedsLegacyModel) {
#ifdef DISABLED_LEGACY_ENGINE
  // Skip test because TessBaseAPI::DetectOrientationScript is missing.
  GTEST_SKIP();
#else
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "osd");
  Image src_pix = pixRead(TestDataNameToPath("phototest.tif").c_str());
  CHECK(src_pix);
  // Each case initializes the API with the given language, or skips Init.
  for (int test_case = 0; test_case < 3; ++test_case) {
    tesseract::TessBaseAPI api;
    switch (test_case) {
      case 0: // LSTM only model.
        ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_LSTM_ONLY));
        break;
      case 1: // The primary language has no legacy model, a secondary one has.
        // osd has no LSTM model, so it falls back to the legacy engine, while
        // eng is loaded without its legacy model even if the file has one.
        ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng+osd", tesseract::OEM_LSTM_ONLY));
        break;
      default: // Layout analysis only.
        api.InitForAnalysePage();
        break;
    }
    api.SetImage(src_pix);
    int orient_deg = -1;
    float orient_conf = 0;
    const char *script_name = nullptr;
    float script_conf = 0;
    EXPECT_FALSE(
        api.DetectOrientationScript(&orient_deg, &orient_conf, &script_name, &script_conf))
        << "case " << test_case;
  }
  src_pix.destroy();
#endif
}

TEST_F(TesseractTest, InitConfigOnlyTest) {
  // Languages for testing initialization.
  const char *langs[] = {"eng", "chi_tra", "jpn", "vie"};
  for (const char *lang : langs) {
    REQUIRE_TRAINEDDATA(TESSDATA_DIR, lang);
  }
  std::unique_ptr<tesseract::TessBaseAPI> api;
  CycleTimer timer;
  for (auto &lang : langs) {
    api = std::make_unique<tesseract::TessBaseAPI>();
    timer.Restart();
    EXPECT_EQ(0, api->Init(TessdataPath().c_str(), lang, tesseract::OEM_TESSERACT_ONLY));
    timer.Stop();
    LOG(INFO) << "Lang " << lang << " took " << timer.GetInMs() << "ms in regular init";
  }
  // Init variables to set for config-only initialization.
  std::vector<std::string> vars_vec, vars_values;
  vars_vec.emplace_back("tessedit_init_config_only");
  vars_values.emplace_back("1");
  LOG(INFO) << "Switching to config only initialization:";
  for (auto &lang : langs) {
    api = std::make_unique<tesseract::TessBaseAPI>();
    timer.Restart();
    EXPECT_EQ(0, api->Init(TessdataPath().c_str(), lang, tesseract::OEM_TESSERACT_ONLY, nullptr, 0,
                           &vars_vec, &vars_values, false));
    timer.Stop();
    LOG(INFO) << "Lang " << lang << " took " << timer.GetInMs() << "ms in config-only init";
  }
}

// Tests that recognition fails cleanly (instead of crashing) when no language
// data is loaded. Init without a language loads nothing, and the result of a
// failed Init is often not checked.
TEST_F(TesseractTest, RecognizeWithoutLanguage) {
  // A white page with a row of hollow black boxes, so that layout analysis
  // finds a text line to recognize.
  Image text_pix = pixCreate(600, 120, 8);
  CHECK(text_pix);
  pixSetAll(text_pix);
  for (int x = 20; x < 560; x += 36) {
    Box *box = boxCreate(x, 30, 22, 44);
    pixRenderBox(text_pix, box, 4, L_CLEAR_PIXELS);
    boxDestroy(&box);
  }
  {
    tesseract::TessBaseAPI api;
    EXPECT_EQ(0, api.Init(TessdataPath().c_str(), nullptr));
    api.SetImage(text_pix);
    EXPECT_EQ(-1, api.Recognize(nullptr));
    EXPECT_EQ(nullptr, api.GetUTF8Text());
  }
  {
    tesseract::TessBaseAPI api;
    EXPECT_EQ(-1, api.Init(TessdataPath().c_str(), "no_such_language"));
    api.SetImage(text_pix);
    EXPECT_EQ(-1, api.Recognize(nullptr));
    EXPECT_EQ(nullptr, api.GetUTF8Text());
  }
  text_pix.destroy();
}

// Tests that Init drops the results of the last page when it replaces the
// Tesseract object, which it does if the language, the engine mode or the
// data path changes, and also if it fails then. The results point into the
// old object, so GetUTF8Text has to recognize the image again.
TEST_F(TesseractTest, InitClearsResultsOfOldEngine) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  // A white page with a row of hollow black boxes, so that layout analysis
  // finds a text line to recognize.
  Image text_pix = pixCreate(600, 120, 8);
  CHECK(text_pix);
  pixSetAll(text_pix);
  for (int x = 20; x < 560; x += 36) {
    Box *box = boxCreate(x, 30, 22, 44);
    pixRenderBox(text_pix, box, 4, L_CLEAR_PIXELS);
    boxDestroy(&box);
  }
  FriendlyTessBaseAPI api;
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_DEFAULT));
  api.SetImage(text_pix);
  EXPECT_EQ(0, api.Recognize(nullptr));
  EXPECT_TRUE(api.recognition_done());
  // Another engine mode.
  EXPECT_EQ(0, api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_LSTM_ONLY));
  EXPECT_FALSE(api.recognition_done());
  char *text = api.GetUTF8Text();
  EXPECT_TRUE(text != nullptr);
  delete[] text;
  EXPECT_TRUE(api.recognition_done());
  // Another language, which cannot be loaded.
  EXPECT_EQ(-1, api.Init(TessdataPath().c_str(), "no_such_language"));
  EXPECT_FALSE(api.recognition_done());
  EXPECT_EQ(nullptr, api.GetUTF8Text());
  text_pix.destroy();
}

// Tests that Init loads the requested languages again if only the first of
// the previously loaded languages is requested (issue #4777).
TEST_F(TesseractTest, InitWithFirstOfPreviousLanguages) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "deu");
  tesseract::TessBaseAPI api;
  std::vector<std::string> langs;
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng+deu"));
  api.GetLoadedLanguagesAsVector(&langs);
  EXPECT_THAT(langs, ElementsAre("eng", "deu"));
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng"));
  api.GetLoadedLanguagesAsVector(&langs);
  EXPECT_THAT(langs, ElementsAre("eng"));
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "deu+eng"));
  api.GetLoadedLanguagesAsVector(&langs);
  EXPECT_THAT(langs, ElementsAre("deu", "eng"));
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng"));
  api.GetLoadedLanguagesAsVector(&langs);
  EXPECT_THAT(langs, ElementsAre("eng"));
}

// Tests that creating training data (the lstm.train config) still works: it
// sets tessedit_init_config_only, so no unicharset is loaded, but needs no
// model to turn the line boxes into an .lstmf file.
TEST_F(TesseractTest, TrainLineRecognizerWithoutModel) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  const std::string image_file = TestDataNameToPath("trainingtimesline.tif");
  const std::string output_base = file::JoinPath(FLAGS_test_tmpdir, "trainingtimesline");
  const std::string lstmf_file = output_base + ".lstmf";
  file::MakeTmpdir();
  std::remove(lstmf_file.c_str());
  Image pix = pixRead(image_file.c_str());
  ASSERT_TRUE(pix != nullptr);
  std::vector<std::string> vars_vec = {"tessedit_init_config_only",
                                       "tessedit_train_line_recognizer"};
  std::vector<std::string> vars_values = {"1", "1"};
  tesseract::TessBaseAPI api;
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_DEFAULT, nullptr, 0,
                        &vars_vec, &vars_values, false));
  api.SetPageSegMode(tesseract::PSM_SINGLE_BLOCK);
  api.SetImage(pix);
  api.SetInputName(image_file.c_str());
  api.SetOutputName(output_base.c_str());
  EXPECT_EQ(0, api.Recognize(nullptr));
  EXPECT_TRUE(std::filesystem::exists(lstmf_file));
  std::remove(lstmf_file.c_str());
  pix.destroy();
}

// Tests that the engine left behind by a failed Init is not taken for the
// result of the last valid initialization (or of a retry) by the next Init.
TEST_F(TesseractTest, InitAfterFailedInitStartsAgain) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  tesseract::TessBaseAPI api;
  std::vector<std::string> loaded_langs;
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng"));
  EXPECT_EQ(-1, api.Init(TessdataPath().c_str(), "no_such_lang"));
  EXPECT_EQ(-1, api.Init(TessdataPath().c_str(), "no_such_lang"));
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng"));
  api.GetLoadedLanguagesAsVector(&loaded_langs);
  ASSERT_EQ(1u, loaded_langs.size());
  EXPECT_EQ("eng", loaded_langs[0]);
  EXPECT_STREQ("eng", api.GetInitLanguagesAsString());
}

// Tests if two instances of Tesseract/LSTM can co-exist in the same thread.
// NOTE: This is not an exhaustive test and current support for multiple
// instances in Tesseract is fragile. This test is intended largely as a means
// of detecting and guarding against the existing support being possibly broken
// by future CLs. TessBaseAPI instances are initialized using the default
// OEM_DEFAULT mode.
TEST(TesseractInstanceTest, TestMultipleTessInstances) {
  int num_langs = 0;
  while (langs[num_langs] != nullptr) {
    ++num_langs;
  }

  const std::string kTessdataPath = TESSDATA_DIR;

  // Check for all models before an image is read, because the images
  // would be leaked if the test is skipped later.
  for (int i = 0; i < num_langs; ++i) {
    REQUIRE_TRAINEDDATA(TESSDATA_DIR, langs[i]);
  }

  // Preload images and verify that OCR is correct on them individually.
  std::vector<Image > pix(num_langs);
  for (int i = 0; i < num_langs; ++i) {
    std::string tracestring = "Single instance test with lang = ";
    tracestring += langs[i];
    SCOPED_TRACE(tracestring);
    std::string path = file::JoinPath(TESTING_DIR, image_files[i]);
    pix[i] = pixRead(path.c_str());
    QCHECK(pix[i] != nullptr) << "Could not read " << path;

    tesseract::TessBaseAPI tess;
    EXPECT_EQ(0, tess.Init(kTessdataPath.c_str(), langs[i]));
    std::string ocr_result = GetCleanedTextResult(&tess, pix[i]);
    EXPECT_STREQ(gt_text[i], ocr_result.c_str());
  }

  // Process the images in all pairwise combinations of associated languages.
  std::string ocr_result[2];
  for (int i = 0; i < num_langs; ++i) {
    for (int j = i + 1; j < num_langs; ++j) {
      tesseract::TessBaseAPI tess1, tess2;
      tess1.Init(kTessdataPath.c_str(), langs[i]);
      tess2.Init(kTessdataPath.c_str(), langs[j]);

      ocr_result[0] = GetCleanedTextResult(&tess1, pix[i]);
      ocr_result[1] = GetCleanedTextResult(&tess2, pix[j]);

      EXPECT_FALSE(strcmp(gt_text[i], ocr_result[0].c_str()) ||
                   strcmp(gt_text[j], ocr_result[1].c_str()))
          << "OCR failed on language pair " << langs[i] << "-" << langs[j];
    }
  }

  for (int i = 0; i < num_langs; ++i) {
    pix[i].destroy();
  }
}

// Tests whether Tesseract parameters are correctly set for the two instances.
TEST(TesseractInstanceTest, TestMultipleTessInstanceVariables) {
  std::string illegal_name = "an_illegal_name";
  std::string langs[2] = {"eng", "hin"};
  std::string int_param_name = "tessedit_pageseg_mode";
  int int_param[2] = {1, 2};
  std::string int_param_str[2] = {"1", "2"};
  std::string bool_param_name = "tessedit_ambigs_training";
  bool bool_param[2] = {false, true};
  std::string bool_param_str[2] = {"F", "T"};
  std::string str_param_name = "tessedit_char_blacklist";
  std::string str_param[2] = {"abc", "def"};
  std::string double_param_name = "segment_penalty_dict_frequent_word";
  std::string double_param_str[2] = {"0.01", "2"};
  double double_param[2] = {0.01, 2};

  const std::string kTessdataPath = TESSDATA_DIR;
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "hin");

  tesseract::TessBaseAPI tess1, tess2;
  for (int i = 0; i < 2; ++i) {
    tesseract::TessBaseAPI *api = (i == 0) ? &tess1 : &tess2;
    api->Init(kTessdataPath.c_str(), langs[i].c_str());
    api->SetVariable(illegal_name.c_str(), "none");
    api->SetVariable(int_param_name.c_str(), int_param_str[i].c_str());
    api->SetVariable(bool_param_name.c_str(), bool_param_str[i].c_str());
    api->SetVariable(str_param_name.c_str(), str_param[i].c_str());
    api->SetVariable(double_param_name.c_str(), double_param_str[i].c_str());
  }
  for (int i = 0; i < 2; ++i) {
    tesseract::TessBaseAPI *api = (i == 0) ? &tess1 : &tess2;
    EXPECT_FALSE(api->GetStringVariable(illegal_name.c_str()));
    int intvar;
    EXPECT_TRUE(api->GetIntVariable(int_param_name.c_str(), &intvar));
    EXPECT_EQ(int_param[i], intvar);
    bool boolvar;
    EXPECT_TRUE(api->GetBoolVariable(bool_param_name.c_str(), &boolvar));
    EXPECT_EQ(bool_param[i], boolvar);
    EXPECT_STREQ(str_param[i].c_str(), api->GetStringVariable(str_param_name.c_str()));
    double doublevar;
    EXPECT_TRUE(api->GetDoubleVariable(double_param_name.c_str(), &doublevar));
    EXPECT_EQ(double_param[i], doublevar);
  }
}

// Test that PAGE XML output properly closes all Page tags for multi-page documents.
TEST_F(TesseractTest, PAGEXMLMultiPageClosingTags) {
  tesseract::TessBaseAPI api;
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  if (api.Init(TessdataPath().c_str(), "eng") == -1) {
    GTEST_SKIP();
  }
  
  // Simulate two pages by calling GetPAGEText twice
  Image src_pix = pixRead(TestDataNameToPath("HelloGoogle.tif").c_str());
  CHECK(src_pix);
  api.SetInputName("page1.tif");
  api.SetImage(src_pix);
  
  char *page1 = api.GetPAGEText(0);
  ASSERT_TRUE(page1 != nullptr);
  
  // Each page should have exactly one opening and one closing Page tag
  std::string page1_str(page1);
  size_t open_count = 0;
  size_t close_count = 0;
  size_t pos = 0;
  
  // Count opening <Page tags
  while ((pos = page1_str.find("<Page", pos)) != std::string::npos) {
    open_count++;
    pos += 5;
  }
  
  // Count closing </Page> tags
  pos = 0;
  while ((pos = page1_str.find("</Page>", pos)) != std::string::npos) {
    close_count++;
    pos += 7;
  }
  
  // Each individual page output should have matching Page tags
  EXPECT_EQ(open_count, 1) << "Each page should have exactly one opening <Page tag";
  EXPECT_EQ(close_count, 1) << "Each page should have exactly one closing </Page> tag";
  EXPECT_EQ(open_count, close_count) << "Opening and closing Page tags should match";
  
  // Verify the closing tag is present and not part of PcGts
  EXPECT_THAT(page1_str, HasSubstr("</Page>"));
  EXPECT_THAT(page1_str, ::testing::Not(HasSubstr("</PcGts>"))) 
      << "Individual page output should not contain document envelope";
  
  delete[] page1;
  
  // Test a second page to ensure each page closes properly
  api.SetInputName("page2.tif");
  api.SetImage(src_pix);
  char *page2 = api.GetPAGEText(1);
  ASSERT_TRUE(page2 != nullptr);
  
  std::string page2_str(page2);
  open_count = 0;
  close_count = 0;
  pos = 0;
  
  while ((pos = page2_str.find("<Page", pos)) != std::string::npos) {
    open_count++;
    pos += 5;
  }
  
  pos = 0;
  while ((pos = page2_str.find("</Page>", pos)) != std::string::npos) {
    close_count++;
    pos += 7;
  }
  
  EXPECT_EQ(open_count, 1) << "Second page should have exactly one opening <Page tag";
  EXPECT_EQ(close_count, 1) << "Second page should have exactly one closing </Page> tag";
  
  delete[] page2;
  src_pix.destroy();
}

TEST_F(TesseractTest, PAGEEscapesImageFilename) {
  tesseract::TessBaseAPI api;
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_LSTM_ONLY) == -1) {
    GTEST_SKIP();
  }

  Image src_pix = pixRead(TestDataNameToPath("HelloGoogle.tif").c_str());
  ASSERT_TRUE(src_pix);
  api.SetInputName("alpha&beta.pgm");
  api.SetImage(src_pix);

  std::unique_ptr<const char[]> page(api.GetPAGEText(0));
  ASSERT_TRUE(page != nullptr);
  EXPECT_THAT(page.get(), HasSubstr("imageFilename=\"alpha&amp;beta.pgm\""));

  src_pix.destroy();
}

TEST_F(TesseractTest, ALTOEscapesFileName) {
  file::MakeTmpdir();
  const std::string output_base = file::JoinPath(FLAGS_test_tmpdir, "alto-escaped-input-name");
  tesseract::TessBaseAPI api;
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_LSTM_ONLY) == -1) {
    GTEST_SKIP();
  }

  Image src_pix = pixRead(TestDataNameToPath("HelloGoogle.tif").c_str());
  ASSERT_TRUE(src_pix);
  api.SetInputName("alpha&beta.pgm");
  api.SetImage(src_pix);

  {
    tesseract::TessAltoRenderer renderer(output_base.c_str());
    ASSERT_TRUE(renderer.BeginDocument("escaped input name"));
    ASSERT_TRUE(renderer.AddImage(&api));
    ASSERT_TRUE(renderer.EndDocument());
  }

  std::string alto;
  CHECK_OK(file::GetContents(output_base + ".xml", &alto, file::Defaults()));
  EXPECT_THAT(alto, HasSubstr("<fileName>alpha&amp;beta.pgm</fileName>"));

  src_pix.destroy();
}

TEST_F(TesseractTest, PAGERendererEscapesExternalRefAndImageFilename) {
  file::MakeTmpdir();
  const std::string output_base = file::JoinPath(FLAGS_test_tmpdir, "page-escaped-input-name");
  constexpr const char *kInputName = "https://example.test/image?a=1&b=2";
  tesseract::TessBaseAPI api;
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_LSTM_ONLY) == -1) {
    GTEST_SKIP();
  }

  Image src_pix = pixRead(TestDataNameToPath("HelloGoogle.tif").c_str());
  ASSERT_TRUE(src_pix);
  api.SetInputName(kInputName);
  api.SetImage(src_pix);

  {
    tesseract::TessPAGERenderer renderer(output_base.c_str());
    ASSERT_TRUE(renderer.BeginDocument("escaped input name"));
    ASSERT_TRUE(renderer.AddImage(&api));
    ASSERT_TRUE(renderer.EndDocument());
  }

  std::string page;
  CHECK_OK(file::GetContents(output_base + ".page.xml", &page, file::Defaults()));
  EXPECT_THAT(page,
              HasSubstr("externalRef=\"https://example.test/image?a=1&amp;b=2\""));
  EXPECT_THAT(page,
              HasSubstr("imageFilename=\"https://example.test/image?a=1&amp;b=2\""));

  src_pix.destroy();
}

// Regression test for GHSA-vf7v-2h4f-6f4j: the PAGE XML renderer's
// AppendLinePolygon previously freed the caller-owned right-to-left polygon
// accumulator (leaving a dangling pointer in line_top_rtl_pts /
// line_bottom_rtl_pts). On a line containing at least two right-to-left
// words, the dangling pointer was read and freed again (use-after-free /
// double-free), and the stale coordinates were joined into the line polygon,
// which could trigger a heap-buffer-overflow in RecalcPolygonline.
// hebrew.png (already in the test data) has several RTL words per line; the
// CI "heb" model recognises them, so rendering it through GetPAGEText at
// word level with polygons enabled exercises the RTL branch of
// AppendLinePolygon. Under AddressSanitizer this call crashes on the
// unfixed code and is clean on the fixed code.
TEST_F(TesseractTest, PAGEXMLRightToLeftPolygon) {
  tesseract::TessBaseAPI api;
  if (api.Init(TessdataPath().c_str(), "heb") == -1) {
    GTEST_SKIP() << "heb.traineddata not found";
  }
  Image src_pix = pixRead(TestDataNameToPath("hebrew.png").c_str());
  ASSERT_TRUE(src_pix) << "Could not read hebrew.png";
  api.SetVariable("page_xml_polygon", "1");
  // Word level emits a readingDirection attribute per <Word>, which lets us
  // verify that RTL words were actually recognised (i.e. the buggy code path
  // was exercised). The double-free/UAF fires at both line and word level.
  api.SetVariable("page_xml_level", "1");
  api.SetInputName("hebrew.png");
  api.SetImage(src_pix);
  // SetImage clones the image (see ImageThresholder::SetImage), so the local
  // copy is no longer needed. Release it now rather than at the end so that
  // every early-return path (GTEST_SKIP / ASSERT) below also frees it and does
  // not leak the image under LeakSanitizer.
  src_pix.destroy();

  char *page = api.GetPAGEText(0);
  ASSERT_TRUE(page != nullptr);
  std::string page_str(page);
  delete[] page;

  // Confirm we actually exercised the right-to-left branch: at least one
  // word must be recognised with RTL reading direction. On the unfixed code,
  // the GetPAGEText call above already crashes under AddressSanitizer
  // before reaching this point. If the loaded model does not mark the
  // recognised characters as right-to-left, the buggy path is not exercised,
  // so skip rather than fail.
  size_t rtl_words = 0;
  size_t pos = 0;
  while ((pos = page_str.find("readingDirection=\"right-to-left\"", pos)) !=
         std::string::npos) {
    rtl_words++;
    pos += 28;
  }
  if (rtl_words == 0) {
    GTEST_SKIP() << "no right-to-left word recognised; RTL path not exercised";
  }
  // A line polygon should have been generated (this is the structure the
  // dangling pointer corrupted on the unfixed code).
  EXPECT_THAT(page_str, HasSubstr("<Coords points=\""));
}

// The PAGE schema allows the element Baseline for a text line, but not for a
// word. Word level output had one in each word, so the files were not valid.
TEST_F(TesseractTest, PAGEXMLWordHasNoBaseline) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  tesseract::TessBaseAPI api;
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng"));
  Image src_pix = pixRead(TestDataNameToPath("phototest.tif").c_str());
  ASSERT_TRUE(src_pix) << "Could not read phototest.tif";
  api.SetImage(src_pix);
  src_pix.destroy();
  for (const char *polygon : {"0", "1"}) {
    api.SetVariable("page_xml_polygon", polygon);
    api.SetVariable("page_xml_level", "1");
    std::unique_ptr<const char[]> page(api.GetPAGEText(0));
    ASSERT_TRUE(page != nullptr);
    const std::string page_str(page.get());
    auto count = [&page_str](const std::string &text) {
      size_t num = 0;
      for (size_t pos = page_str.find(text); pos != std::string::npos;
           pos = page_str.find(text, pos + 1)) {
        ++num;
      }
      return num;
    };
    EXPECT_GT(count("<Word "), 40u);
    EXPECT_GT(count("<TextLine "), 5u);
    // Each text line has a baseline, and there are no other baselines.
    EXPECT_EQ(count("<Baseline "), count("<TextLine "));
    // No baseline is inside a word.
    size_t num_words = 0;
    for (size_t pos = page_str.find("<Word "); pos != std::string::npos;
         pos = page_str.find("<Word ", pos + 1)) {
      const size_t end = page_str.find("</Word>", pos);
      ASSERT_NE(end, std::string::npos);
      EXPECT_EQ(page_str.substr(pos, end - pos).find("<Baseline"), std::string::npos)
          << page_str.substr(pos, end - pos);
      ++num_words;
    }
    EXPECT_EQ(num_words, count("<Word "));
    // Line level output is unchanged: no words, one baseline for each line.
    api.SetVariable("page_xml_level", "0");
    std::unique_ptr<const char[]> lines(api.GetPAGEText(0));
    ASSERT_TRUE(lines != nullptr);
    const std::string lines_str(lines.get());
    EXPECT_EQ(lines_str.find("<Word "), std::string::npos);
    EXPECT_NE(lines_str.find("<Baseline "), std::string::npos);
  }
}

// The PAGE schema does not allow a reading order without regions. A page
// without text had an empty one, so the file was not valid.
TEST_F(TesseractTest, PAGEXMLNoReadingOrderWithoutText) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  tesseract::TessBaseAPI api;
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng"));
  auto count = [](const std::string &text, const std::string &part) {
    size_t num = 0;
    for (size_t pos = text.find(part); pos != std::string::npos; pos = text.find(part, pos + 1)) {
      ++num;
    }
    return num;
  };

  // An image without text: 1 bit per pixel, all pixels white.
  Image blank_pix = pixCreate(400, 200, 1);
  ASSERT_TRUE(blank_pix);
  api.SetImage(blank_pix);
  blank_pix.destroy();
  std::unique_ptr<const char[]> blank(api.GetPAGEText(0));
  ASSERT_TRUE(blank != nullptr);
  const std::string blank_str(blank.get());
  EXPECT_EQ(count(blank_str, "<Page "), 1u);
  EXPECT_EQ(count(blank_str, "</Page>"), 1u);
  EXPECT_EQ(count(blank_str, "<TextRegion "), 0u);
  EXPECT_EQ(count(blank_str, "ReadingOrder"), 0u);
  EXPECT_EQ(count(blank_str, "OrderedGroup"), 0u);

  // An image with text still has a reading order with all text regions.
  Image src_pix = pixRead(TestDataNameToPath("phototest.tif").c_str());
  ASSERT_TRUE(src_pix) << "Could not read phototest.tif";
  api.SetImage(src_pix);
  src_pix.destroy();
  std::unique_ptr<const char[]> page(api.GetPAGEText(0));
  ASSERT_TRUE(page != nullptr);
  const std::string page_str(page.get());
  EXPECT_EQ(count(page_str, "<ReadingOrder>"), 1u);
  EXPECT_EQ(count(page_str, "</ReadingOrder>"), 1u);
  EXPECT_EQ(count(page_str, "<OrderedGroup "), 1u);
  EXPECT_GE(count(page_str, "<TextRegion "), 1u);
  EXPECT_EQ(count(page_str, "<RegionRefIndexed "), count(page_str, "<TextRegion "));
  // The reading order comes before the regions.
  EXPECT_LT(page_str.find("</ReadingOrder>"), page_str.find("<TextRegion "));
}

// A word which loses all its blobs as noise in the layout analysis gets a
// result without symbols. A complete recognition removes such words, but they
// stayed on the page when the recognition was cancelled or ran out of time.
// The PAGE renderer then accessed the heap out of bounds in RecalcPolygonline
// (reported by AddressSanitizer), and the coordinates of the text line and of
// the region started at 0,0.
TEST_F(TesseractTest, NoWordWithoutSymbolsAfterCancel) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  FriendlyTessBaseAPI api;
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng"));
  Image src_pix = pixRead(TestDataNameToPath("phototest.tif").c_str());
  ASSERT_TRUE(src_pix) << "Could not read phototest.tif";
  api.SetImage(src_pix);
  src_pix.destroy();

  // Take the blobs of the second word of a text line away.
  ASSERT_EQ(0, api.FindLines());
  WERD *word = nullptr;
  BLOCK_IT block_it(api.block_list_);
  for (block_it.mark_cycle_pt(); word == nullptr && !block_it.cycled_list(); block_it.forward()) {
    ROW_IT row_it(block_it.data()->row_list());
    for (row_it.mark_cycle_pt(); word == nullptr && !row_it.cycled_list(); row_it.forward()) {
      WERD_IT word_it(row_it.data()->word_list());
      if (word_it.length() > 2) {
        word = word_it.data_relative(1);
      }
    }
  }
  ASSERT_NE(word, nullptr);
  word->cblob_list()->clear();

  // Cancel the recognition at its first word.
  ETEXT_DESC monitor;
  monitor.cancel = [](void *, int) { return true; };
  EXPECT_EQ(-1, api.Recognize(&monitor));

  // All words of the partial result have symbols.
  std::unique_ptr<ResultIterator> it(api.GetIterator());
  ASSERT_NE(it, nullptr);
  int num_words = 0;
  do {
    if (!it->Empty(RIL_WORD)) {
      std::unique_ptr<const char[]> symbol(it->GetUTF8Text(RIL_SYMBOL));
      EXPECT_TRUE(symbol != nullptr);
      ++num_words;
    }
  } while (it->Next(RIL_WORD));
  EXPECT_GT(num_words, 2);

  for (const char *level : {"0", "1"}) {
    api.SetVariable("page_xml_level", level);
    std::unique_ptr<const char[]> page(api.GetPAGEText(0));
    ASSERT_TRUE(page != nullptr);
    const std::string page_str(page.get());
    EXPECT_NE(page_str.find("<TextLine "), std::string::npos);
    EXPECT_EQ(page_str.find("<Coords points=\"0,0"), std::string::npos) << page_str;
  }
}

// The modes for the training don't remove the words without result, so all
// functions which return the result must accept them.
TEST_F(TesseractTest, OutputOfWordsWithoutResult) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  FriendlyTessBaseAPI api;
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng"));
  Image src_pix = pixRead(TestDataNameToPath("phototest.tif").c_str());
  ASSERT_TRUE(src_pix) << "Could not read phototest.tif";
  api.SetImage(src_pix);
  src_pix.destroy();
  ASSERT_EQ(0, api.Recognize(nullptr));

  // The first word has no choice, and the second one has an empty choice.
  PAGE_RES_IT page_res_it(api.page_res_);
  WERD_RES *word = page_res_it.word();
  ASSERT_NE(word, nullptr);
  word->ClearWordChoices();
  word = page_res_it.forward();
  ASSERT_NE(word, nullptr);
  word->ClearWordChoices();
  auto *choice = new WERD_CHOICE(word->uch_set);
  word->LogNewRawChoice(choice);
  word->LogNewCookedChoice(1, false, choice);
  delete word->box_word;
  word->box_word = nullptr;

  using Text = std::unique_ptr<const char[]>;
  EXPECT_THAT(Text(api.GetUTF8Text()).get(), HasSubstr("quick"));
  EXPECT_THAT(Text(api.GetTSVText(0)).get(), HasSubstr("quick"));
  EXPECT_THAT(Text(api.GetHOCRText(0)).get(), HasSubstr("quick"));
  EXPECT_THAT(Text(api.GetAltoText(0)).get(), HasSubstr("quick"));
  EXPECT_THAT(Text(api.GetPAGEText(0)).get(), HasSubstr("quick"));
  EXPECT_THAT(Text(api.GetWordStrBoxText(0)).get(), HasSubstr("quick"));
  EXPECT_THAT(Text(api.GetUNLVText()).get(), HasSubstr("quick"));
  EXPECT_TRUE(Text(api.GetBoxText(0)) != nullptr);
  EXPECT_TRUE(Text(api.GetLSTMBoxText(0)) != nullptr);
  const std::unique_ptr<const int[]> confidences(api.AllWordConfidences());
  ASSERT_TRUE(confidences != nullptr);
  EXPECT_EQ(0, confidences[0]);
  EXPECT_GT(api.MeanTextConf(), 0);

  const std::unique_ptr<ResultIterator> it(api.GetIterator());
  for (int i = 0; i < 2; ++i) {
    EXPECT_EQ(0.0f, it->Confidence(RIL_SYMBOL));
    it->Next(RIL_WORD);
  }
  EXPECT_GT(it->Confidence(RIL_SYMBOL), 0.0f);
}

// The hOCR lang attribute carries the name the model was loaded under, which
// must be escaped like the other strings in the output (input name, font
// name, text). Install a copy of the eng model under a name that contains a
// markup character and check the attribute value.
TEST_F(TesseractTest, HOCREscapesRecognitionLanguage) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  file::MakeTmpdir();
  constexpr const char *kLang = "eng&test";
  // The model is binary data, so it cannot be copied as a string with
  // file::GetContents and file::SetContents.
  const std::string model =
      file::JoinPath(FLAGS_test_tmpdir, std::string(kLang) + ".traineddata");
  std::error_code ec;
  std::filesystem::copy_file(file::JoinPath(TessdataPath(), "eng.traineddata"), model,
                             std::filesystem::copy_options::overwrite_existing, ec);
  ASSERT_FALSE(ec) << ec.message();

  tesseract::TessBaseAPI api;
  ASSERT_EQ(0, api.Init(FLAGS_test_tmpdir, kLang, tesseract::OEM_LSTM_ONLY));
  Image src_pix = pixRead(TestDataNameToPath("HelloGoogle.tif").c_str());
  ASSERT_TRUE(src_pix);
  api.SetImage(src_pix);

  std::unique_ptr<const char[]> hocr(api.GetHOCRText(0));
  ASSERT_TRUE(hocr != nullptr);
  EXPECT_THAT(hocr.get(), HasSubstr("lang='eng&amp;test'"));
  EXPECT_THAT(hocr.get(), Not(HasSubstr("lang='eng&test'")));

  src_pix.destroy();
  api.End();
  std::filesystem::remove(model, ec);
}

// The document title (document_title parameter) goes into <title> and must be
// escaped too.
TEST_F(TesseractTest, HOCREscapesDocumentTitle) {
  file::MakeTmpdir();
  const std::string output_base = file::JoinPath(FLAGS_test_tmpdir, "hocr-escaped-title");
  tesseract::TessBaseAPI api;
  if (api.Init(TessdataPath().c_str(), "eng", tesseract::OEM_LSTM_ONLY) == -1) {
    GTEST_SKIP();
  }

  Image src_pix = pixRead(TestDataNameToPath("HelloGoogle.tif").c_str());
  ASSERT_TRUE(src_pix);
  api.SetInputName("HelloGoogle.tif");
  api.SetImage(src_pix);

  {
    tesseract::TessHOcrRenderer renderer(output_base.c_str());
    ASSERT_TRUE(renderer.BeginDocument("<b>title</b> & co"));
    ASSERT_TRUE(renderer.AddImage(&api));
    ASSERT_TRUE(renderer.EndDocument());
  }

  std::string hocr;
  CHECK_OK(file::GetContents(output_base + ".hocr", &hocr, file::Defaults()));
  EXPECT_THAT(hocr, HasSubstr("<title>&lt;b&gt;title&lt;/b&gt; &amp; co</title>"));

  src_pix.destroy();
}

// ProcessPage tries a page which failed again with the parameters from
// retry_config, and restores the old values after that. The old values were
// saved in a file made by PrintVariables and read back as a config file,
// which appended the description of each string parameter to its value.
TEST_F(TesseractTest, ProcessPageRestoresParamsAfterRetry) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  file::MakeTmpdir();
  const std::string retry_config = file::JoinPath(FLAGS_test_tmpdir, "retry-config");
  ASSERT_TRUE(file::WriteStringToFile("tessedit_char_blacklist xyz\ntessedit_pageseg_mode 6\n",
                                      retry_config));
  tesseract::TessBaseAPI api;
  ASSERT_EQ(0, api.Init(TessdataPath().c_str(), "eng"));
  ASSERT_TRUE(api.SetVariable("tessedit_char_whitelist", " abc"));
  ASSERT_TRUE(api.SetVariable("tessedit_char_blacklist", "q"));
  ASSERT_TRUE(api.SetVariable("textord_tabfind_aligned_gap_fraction", "0.123456789012345"));
  api.SetPageSegMode(tesseract::PSM_AUTO);

  // An image which is too wide for the layout analysis, so that Recognize
  // fails for it, also with the parameters from retry_config.
  Image wide_pix = pixCreate(INT16_MAX + 1, 1, 1);
  ASSERT_TRUE(wide_pix);
  EXPECT_FALSE(api.ProcessPage(wide_pix, 0, "wide", retry_config.c_str(), 0, nullptr));
  wide_pix.destroy();

  EXPECT_STREQ(" abc", api.GetStringVariable("tessedit_char_whitelist"));
  EXPECT_STREQ("q", api.GetStringVariable("tessedit_char_blacklist"));
  EXPECT_STREQ("", api.GetStringVariable("tessedit_char_unblacklist"));
  int psm = -1;
  EXPECT_TRUE(api.GetIntVariable("tessedit_pageseg_mode", &psm));
  EXPECT_EQ(tesseract::PSM_AUTO, psm);
  double fraction = 0.0;
  EXPECT_TRUE(api.GetDoubleVariable("textord_tabfind_aligned_gap_fraction", &fraction));
  EXPECT_EQ(0.123456789012345, fraction);
}

} // namespace tesseract
