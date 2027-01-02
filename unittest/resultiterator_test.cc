
#include <tesseract/baseapi.h>
#include <tesseract/resultiterator.h>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>
#include "image.h"      // for Image
#include "pageres.h"
#include "scrollview.h"

#include "include_gunit.h"
#include "log.h" // for LOG

namespace tesseract {

class TestLTRResultIterator : public LTRResultIterator {
 public:
  using LTRResultIterator::LTRResultIterator;

  explicit TestLTRResultIterator(const LTRResultIterator &src) : LTRResultIterator(src) {}

  WERD_RES *CurrentWord() const { return it_->word(); }

  void SetCurrentWordBestChoiceNull() {
    if (it_ != nullptr && it_->word() != nullptr) {
      it_->word()->best_choice = nullptr;
    }
  }
};

// Unlike TestLTRResultIterator, this keeps the concrete ResultIterator,
// so the tests run the code of ResultIterator and not that of its base class.
class TestResultIterator : public ResultIterator {
 public:
  explicit TestResultIterator(const ResultIterator &src) : ResultIterator(src) {}

  WERD_RES *CurrentWord() const { return it_->word(); }
};

// Returns the text of the given iterator at the given level and frees the
// buffer. A missing text gives an empty string.
template <class Iterator>
static std::string TextOf(const Iterator &it, PageIteratorLevel level) {
  std::unique_ptr<char[]> text(it.GetUTF8Text(level));
  return text ? std::string(text.get()) : std::string();
}

// Returns the directions of all words of the page in left to right order,
// which is not the reading order of the given iterator for RTL text.
static std::vector<StrongScriptDirection> WordDirections(
    const ResultIterator &it) {
  std::vector<StrongScriptDirection> dirs;
  TestLTRResultIterator ltr(it);
  ltr.Begin();
  if (ltr.Empty(RIL_WORD)) {
    return dirs;
  }
  do {
    dirs.push_back(ltr.WordDirection());
  } while (ltr.Next(RIL_WORD));
  return dirs;
}

// DEFINE_string(tess_config, "", "config file for tesseract");
// DEFINE_bool(visual_test, false, "Runs a visual test using scrollview");

// The fixture for testing Tesseract.
class ResultIteratorTest : public testing::Test {
protected:
  std::string TestDataNameToPath(const std::string &name) {
    return file::JoinPath(TESTING_DIR, name);
  }
  std::string TessdataPath() {
    return file::JoinPath(TESSDATA_DIR, "");
  }
  std::string OutputNameToPath(const std::string &name) {
    file::MakeTmpdir();
    return file::JoinPath(FLAGS_test_tmpdir, name);
  }

  ResultIteratorTest() {
    src_pix_ = nullptr;
  }
  ~ResultIteratorTest() override = default;

  void SetImage(const char *filename, const char *language = "eng",
                OcrEngineMode oem = tesseract::OEM_TESSERACT_ONLY) {
    src_pix_ = pixRead(TestDataNameToPath(filename).c_str());
    api_.Init(TessdataPath().c_str(), language, oem);
    //    if (!FLAGS_tess_config.empty())
    //      api_.ReadConfigFile(FLAGS_tess_config.c_str());
    api_.SetPageSegMode(tesseract::PSM_AUTO);
    api_.SetImage(src_pix_);
    src_pix_.destroy();
    src_pix_ = api_.GetInputImage();
  }

  // A rectangle of a test image which holds one word.
  struct WordClip {
    const char *filename;
    int x, y, width, height;
  };

  // Sets up api_ for a single line which is composed of the given words, from
  // left to right, on a white background.  Composing the line fixes the
  // scripts of its words, which a crop of a page of one script cannot do.
  void SetLineOfWords(const char *language,
                      const std::vector<WordClip> &clips) {
    const int kMargin = 10;
    // A gap which is clearly wider than a space keeps the words apart and
    // lets each of them be recognized on its own.
    const int kGap = 50;
    std::vector<Image> words;
    auto destroy_words = [&words]() {
      for (auto &word : words) {
        word.destroy();
      }
    };
    int width = 2 * kMargin - kGap;
    int height = 0;
    for (const auto &clip : clips) {
      Image pix = pixRead(TestDataNameToPath(clip.filename).c_str());
      if (pix == nullptr) {
        destroy_words();
        FAIL() << clip.filename;
      }
      // Blend a transparent background with white, as TessBaseAPI does.
      Image opaque = pixRemoveAlpha(pix);
      pix.destroy();
      if (opaque == nullptr) {
        destroy_words();
        FAIL() << clip.filename;
      }
      Image grey = pixConvertTo8(opaque, 0);
      opaque.destroy();
      if (grey == nullptr) {
        destroy_words();
        FAIL() << clip.filename;
      }
      Box *box = boxCreate(clip.x, clip.y, clip.width, clip.height);
      Image word = pixClipRectangle(grey, box, nullptr);
      boxDestroy(&box);
      grey.destroy();
      if (word == nullptr) {
        destroy_words();
        FAIL() << clip.filename;
      }
      words.push_back(word);
      width += clip.width + kGap;
      height = std::max(height, clip.height);
    }
    Image line = pixCreate(width, height + 2 * kMargin, 8);
    pixSetAll(line);
    int x = kMargin;
    for (auto &word : words) {
      pixRasterop(line, x, kMargin, pixGetWidth(word), pixGetHeight(word),
                  PIX_SRC, word, 0, 0);
      x += pixGetWidth(word) + kGap;
      word.destroy();
    }
    ASSERT_EQ(
        0, api_.Init(TessdataPath().c_str(), language, tesseract::OEM_DEFAULT));
    api_.SetPageSegMode(tesseract::PSM_SINGLE_LINE);
    api_.SetImage(line);
    line.destroy();
  }

  // Rebuilds the image using the binary images at the given level, and
  // EXPECTs that the number of pixels in the xor of the rebuilt image with
  // the original is at most max_diff.
  void VerifyRebuild(int max_diff, PageIteratorLevel level, PageIterator *it) {
    it->Begin();
    int width = pixGetWidth(src_pix_);
    int height = pixGetHeight(src_pix_);
    int depth = pixGetDepth(src_pix_);
    Image pix = pixCreate(width, height, depth);
    EXPECT_TRUE(depth == 1 || depth == 8);
    if (depth == 8) {
      pixSetAll(pix);
    }
    do {
      int left, top, right, bottom;
      PageIteratorLevel im_level = level;
      // If the return is false, it is a non-text block so get the block image.
      if (!it->BoundingBox(level, &left, &top, &right, &bottom)) {
        im_level = tesseract::RIL_BLOCK;
        EXPECT_TRUE(it->BoundingBox(im_level, &left, &top, &right, &bottom));
      }
      LOG(INFO) << "BBox: [L:" << left << ", T:" << top << ", R:" << right << ", B:" << bottom
                << "]"
                << "\n";
      Image block_pix;
      if (depth == 1) {
        block_pix = it->GetBinaryImage(im_level);
        pixRasterop(pix, left, top, right - left, bottom - top, PIX_SRC ^ PIX_DST, block_pix, 0, 0);
      } else {
        block_pix = it->GetImage(im_level, 2, src_pix_, &left, &top);
        pixRasterop(pix, left, top, pixGetWidth(block_pix), pixGetHeight(block_pix),
                    PIX_SRC & PIX_DST, block_pix, 0, 0);
      }
      CHECK(block_pix != nullptr);
      block_pix.destroy();
    } while (it->Next(level));
    //    if (base::GetFlag(FLAGS_v) >= 1)
    //      pixWrite(OutputNameToPath("rebuilt.png").c_str(), pix, IFF_PNG);
    pixRasterop(pix, 0, 0, width, height, PIX_SRC ^ PIX_DST, src_pix_, 0, 0);
    if (depth == 8) {
      Image binary_pix = pixThresholdToBinary(pix, 128);
      pix.destroy();
      pixInvert(binary_pix, binary_pix);
      pix = binary_pix;
    }
    //    if (base::GetFlag(FLAGS_v) >= 1)
    //      pixWrite(OutputNameToPath("rebuiltxor.png").c_str(), pix, IFF_PNG);
    l_int32 pixcount;
    pixCountPixels(pix, &pixcount, nullptr);
    if (pixcount > max_diff) {
      std::string outfile = OutputNameToPath("failedxor.png");
      LOG(INFO) << "outfile = " << outfile << "\n";
      pixWrite(outfile.c_str(), pix, IFF_PNG);
    }
    pix.destroy();
    LOG(INFO) << "At level " << level << ": pix diff = " << pixcount << "\n";
    EXPECT_LE(pixcount, max_diff);
    //    if (base::GetFlag(FLAGS_v) > 1) CHECK_LE(pixcount, max_diff);
  }

  // Rebuilds the text from the iterator strings at the given level, and
  // EXPECTs that the rebuild string exactly matches the truth string.
  void VerifyIteratorText(const std::string &truth, PageIteratorLevel level, ResultIterator *it) {
    LOG(INFO) << "Text Test Level " << level << "\n";
    it->Begin();
    std::string result;
    do {
      char *text = it->GetUTF8Text(level);
      result += text;
      delete[] text;
      if ((level == tesseract::RIL_WORD || level == tesseract::RIL_SYMBOL) &&
          it->IsAtFinalElement(tesseract::RIL_WORD, level)) {
        if (it->IsAtFinalElement(tesseract::RIL_TEXTLINE, level)) {
          result += '\n';
        } else {
          result += ' ';
        }
        if (it->IsAtFinalElement(tesseract::RIL_PARA, level) &&
            !(it->IsAtFinalElement(tesseract::RIL_BLOCK, level))) {
          result += '\n';
        }
      }
    } while (it->Next(level));
    EXPECT_STREQ(truth.c_str(), result.c_str()) << "Rebuild failed at Text Level " << level;
  }

  void VerifyRebuilds(int block_limit, int para_limit, int line_limit, int word_limit,
                      int symbol_limit, PageIterator *it, PageIteratorLevel maxlevel=tesseract::RIL_SYMBOL) {
    VerifyRebuild(block_limit, tesseract::RIL_BLOCK, it);
    VerifyRebuild(para_limit, tesseract::RIL_PARA, it);
    VerifyRebuild(line_limit, tesseract::RIL_TEXTLINE, it);
    VerifyRebuild(word_limit, tesseract::RIL_WORD, it);
    if (maxlevel == tesseract::RIL_SYMBOL) {
      VerifyRebuild(symbol_limit, maxlevel, it);
    }
  }

  void VerifyAllText(const std::string &truth, ResultIterator *it) {
    VerifyIteratorText(truth, tesseract::RIL_BLOCK, it);
    VerifyIteratorText(truth, tesseract::RIL_PARA, it);
    VerifyIteratorText(truth, tesseract::RIL_TEXTLINE, it);
    VerifyIteratorText(truth, tesseract::RIL_WORD, it);
    VerifyIteratorText(truth, tesseract::RIL_SYMBOL, it);
  }

  // Verifies that ResultIterator::CalculateTextlineOrder() produces the right
  // results given an array of word directions (word_dirs[num_words]), an
  // expected output reading order
  // (expected_reading_order[num_reading_order_entries]) and a given reading
  // context (ltr or rtl).
  void ExpectTextlineReadingOrder(bool in_ltr_context, const StrongScriptDirection *word_dirs,
                                  int num_words, int *expected_reading_order,
                                  int num_reading_order_entries) const {
    std::vector<StrongScriptDirection> gv_word_dirs;
    for (int i = 0; i < num_words; i++) {
      gv_word_dirs.push_back(word_dirs[i]);
    }

    std::vector<int> calculated_order;
    ResultIterator::CalculateTextlineOrder(in_ltr_context, gv_word_dirs, &calculated_order);
    // STL vector can be used with EXPECT_EQ, so convert...
    std::vector<int> correct_order(expected_reading_order,
                                   expected_reading_order + num_reading_order_entries);
    EXPECT_EQ(correct_order, calculated_order);
  }

  // Verify that ResultIterator::CalculateTextlineOrder() produces sane output
  // for a given array of word_dirs[num_words] in ltr or rtl context.
  // Sane means that the output contains some permutation of the indices
  // 0..[num_words - 1] interspersed optionally with negative (marker) values.
  void VerifySaneTextlineOrder(bool in_ltr_context, const StrongScriptDirection *word_dirs,
                               int num_words) const {
    std::vector<StrongScriptDirection> gv_word_dirs;
    for (int i = 0; i < num_words; i++) {
      gv_word_dirs.push_back(word_dirs[i]);
    }

    std::vector<int> output;
    ResultIterator::CalculateTextlineOrder(in_ltr_context, gv_word_dirs, &output);
    ASSERT_GE(output.size(), num_words);
    std::vector<int> output_copy(output);
    std::sort(output_copy.begin(), output_copy.end());
    bool sane = true;
    unsigned j = 0;
    while (j < output_copy.size() && output_copy[j] < 0) {
      j++;
    }
    for (int i = 0; i < num_words; i++, j++) {
      if (output_copy[j] != i) {
        sane = false;
        break;
      }
    }
    if (j != output_copy.size()) {
      sane = false;
    }
    if (!sane) {
      std::vector<int> empty;
      EXPECT_EQ(output, empty) << " permutation of 0.." << num_words - 1 << " not found in "
                               << (in_ltr_context ? "ltr" : "rtl") << " context.";
    }
  }

  // Objects declared here can be used by all tests in the test case for Foo.
  Image src_pix_; // Borrowed from api_. Do not destroy.
  std::string ocr_text_;
  tesseract::TessBaseAPI api_;
};

// Tests layout analysis output (and scrollview) on the UNLV page numbered
// 8087_054.3G.tif. (Dubrovnik), but only if --visual_test is true.
//
// TEST_F(ResultIteratorTest, VisualTest) {
//  if (!FLAGS_visual_test) return;
//  const char* kIms[] = {"8087_054.3G.tif", "8071_093.3B.tif", nullptr};
//  for (int i = 0; kIms[i] != nullptr; ++i) {
//    SetImage(kIms[i]);
//    // Just run layout analysis.
//    PageIterator* it = api_.AnalyseLayout();
//    EXPECT_FALSE(it == nullptr);
//    // Make a scrollview window for the display.
//    int width = pixGetWidth(src_pix_);
//    int height = pixGetHeight(src_pix_);
//    ScrollView* win =
//        new ScrollView(kIms[i], 100, 100, width / 2, height / 2, width, height);
//    win->Image(src_pix_, 0, 0);
//    it->Begin();
//    ScrollView::Color color = ScrollView::RED;
//    win->Brush(ScrollView::NONE);
//    do {
//      Pta* pts = it->BlockPolygon();
//      if (pts != nullptr) {
//        win->Pen(color);
//        int num_pts = ptaGetCount(pts);
//        l_float32 x, y;
//        ptaGetPt(pts, num_pts - 1, &x, &y);
//        win->SetCursor(static_cast<int>(x), static_cast<int>(y));
//        for (int p = 0; p < num_pts; ++p) {
//          ptaGetPt(pts, p, &x, &y);
//          win->DrawTo(static_cast<int>(x), static_cast<int>(y));
//        }
//      }
//      ptaDestroy(&pts);
//    } while (it->Next(tesseract::RIL_BLOCK));
//    win->Update();
//    delete win->AwaitEvent(SVET_DESTROY);
//    delete win;
//    delete it;
//  }
//}

// Tests that Tesseract gets exactly the right answer on phototest.
TEST_F(ResultIteratorTest, EasyTest) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  SetImage("phototest.tif");
  // Just run layout analysis.
  PageIterator *p_it = api_.AnalyseLayout();
  EXPECT_FALSE(p_it == nullptr);
  // Check iterator position.
  EXPECT_TRUE(p_it->IsAtBeginningOf(tesseract::RIL_BLOCK));
  // This should be a single block.
  EXPECT_FALSE(p_it->Next(tesseract::RIL_BLOCK));
  EXPECT_FALSE(p_it->IsAtBeginningOf(tesseract::RIL_BLOCK));

  // The images should rebuild almost perfectly.
  LOG(INFO) << "Verifying image rebuilds 1 (pageiterator)"
            << "\n";
  VerifyRebuilds(10, 10, 0, 0, 0, p_it);
  delete p_it;

  char *result = api_.GetUTF8Text();
  ocr_text_ = result;
  delete[] result;
  ResultIterator *r_it = api_.GetIterator();
  // The images should rebuild almost perfectly.
  LOG(INFO) << "Verifying image rebuilds 2a (resultiterator)"
            << "\n";
  VerifyRebuilds(8, 8, 0, 0, 40, r_it, tesseract::RIL_WORD);
  // Test the text.
  LOG(INFO) << "Verifying text rebuilds 1 (resultiterator)"
            << "\n";
  VerifyAllText(ocr_text_, r_it);

  // The images should rebuild almost perfectly.
  LOG(INFO) << "Verifying image rebuilds 2b (resultiterator)"
            << "\n";
  VerifyRebuilds(8, 8, 0, 0, 40, r_it, tesseract::RIL_WORD);

  r_it->Begin();
  // Test baseline of the first line.
  int x1, y1, x2, y2;
  r_it->Baseline(tesseract::RIL_TEXTLINE, &x1, &y1, &x2, &y2);
  LOG(INFO) << "Baseline ("
     << x1 << ',' << y1 << ")->(" << x2 << ',' << y2 << ")\n";
  // Make sure we have a decent vector.
  EXPECT_GE(x2, x1 + 400);
  // The point 200,116 should be very close to the baseline.
  // (x3,y3) is the vector from (x1,y1) to (200,116)
  int x3 = 200 - x1;
  int y3 = 116 - y1;
  x2 -= x1;
  y2 -= y1;
  // The cross product (x2,y1)x(x3,y3) should be small.
  int product = x2 * y3 - x3 * y2;
  EXPECT_LE(abs(product), x2);

  // Test font attributes for each word.
  do {
    float confidence = r_it->Confidence(tesseract::RIL_WORD);
#ifndef DISABLED_LEGACY_ENGINE
    int pointsize, font_id;
    bool bold, italic, underlined, monospace, serif, smallcaps;
    const char *font = r_it->WordFontAttributes(&bold, &italic, &underlined, &monospace, &serif,
                                                &smallcaps, &pointsize, &font_id);
    EXPECT_GE(confidence, 80.0f);
#endif
    char *word_str = r_it->GetUTF8Text(tesseract::RIL_WORD);

#ifdef DISABLED_LEGACY_ENGINE
    LOG(INFO) << "Word " << word_str << ", conf " << confidence << "\n";
#else
    LOG(INFO) << "Word " << word_str << " in font " << font
      << ", id " << font_id << ", size " << pointsize
      << ", conf " << confidence << "\n";
#endif // def DISABLED_LEGACY_ENGINE
    delete[] word_str;
#ifndef DISABLED_LEGACY_ENGINE
    EXPECT_FALSE(bold);
    EXPECT_FALSE(italic);
    EXPECT_FALSE(underlined);
    EXPECT_FALSE(monospace);
    EXPECT_FALSE(serif);
    // The text is about 31 pixels high.  Above we say the source is 200 ppi,
    // which translates to:
    // 31 pixels / textline * (72 pts / inch) / (200 pixels / inch) = 11.16 pts
    EXPECT_GE(pointsize, 11.16 - 1.50);
    EXPECT_LE(pointsize, 11.16 + 1.50);
#endif // def DISABLED_LEGACY_ENGINE
  } while (r_it->Next(tesseract::RIL_WORD));
  delete r_it;
}

// Tests image rebuild on the UNLV page numbered 8087_054.3B.tif. (Dubrovnik)
TEST_F(ResultIteratorTest, ComplexTest) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  SetImage("8087_054.3B.tif");
  // Just run layout analysis.
  PageIterator *it = api_.AnalyseLayout();
  EXPECT_FALSE(it == nullptr);
  // The images should rebuild almost perfectly.
  VerifyRebuilds(2073, 2073, 2080, 2081, 2090, it);
  delete it;
}

// Tests that restarting at a paragraph preserves the current paragraph while
// iterating a page with multiple blocks and paragraphs.
TEST_F(ResultIteratorTest, RestartParagraphTest) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  SetImage("8087_054.3B.tif");
  ASSERT_EQ(api_.Recognize(nullptr), 0);
  ResultIterator *it = api_.GetIterator();
  ASSERT_NE(it, nullptr);
  do {
    int left;
    int top;
    int right;
    int bottom;
    ASSERT_TRUE(it->BoundingBox(tesseract::RIL_PARA, &left, &top, &right, &bottom));
    char *paragraph_text = it->GetUTF8Text(tesseract::RIL_PARA);

    ResultIterator paragraph_start(*it);
    paragraph_start.RestartParagraph();
    EXPECT_TRUE(paragraph_start.IsAtBeginningOf(tesseract::RIL_PARA));
    int start_left;
    int start_top;
    int start_right;
    int start_bottom;
    ASSERT_TRUE(paragraph_start.BoundingBox(tesseract::RIL_PARA, &start_left, &start_top,
                                            &start_right, &start_bottom));
    EXPECT_EQ(left, start_left);
    EXPECT_EQ(top, start_top);
    EXPECT_EQ(right, start_right);
    EXPECT_EQ(bottom, start_bottom);
    char *start_text = paragraph_start.GetUTF8Text(tesseract::RIL_PARA);
    EXPECT_STREQ(paragraph_text, start_text);
    delete[] paragraph_text;
    delete[] start_text;
  } while (it->Next(tesseract::RIL_WORD));
  delete it;
}

// Tests that copying a layout-only iterator (no recognition, so symbols are
// blobs) preserves its position within the word at every symbol.
TEST_F(ResultIteratorTest, CopyLayoutIteratorTest) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  SetImage("phototest.tif");
  PageIterator *it = api_.AnalyseLayout();
  ASSERT_NE(it, nullptr);
  PageIterator assigned(*it);
  bool has_next = true;
  while (has_next) {
    int left;
    int top;
    int right;
    int bottom;
    ASSERT_TRUE(it->BoundingBox(tesseract::RIL_SYMBOL, &left, &top, &right, &bottom));

    PageIterator copy(*it);
    EXPECT_EQ(it->Cmp(copy), 0);
    int copy_left;
    int copy_top;
    int copy_right;
    int copy_bottom;
    ASSERT_TRUE(copy.BoundingBox(tesseract::RIL_SYMBOL, &copy_left, &copy_top, &copy_right,
                                 &copy_bottom));
    EXPECT_EQ(left, copy_left);
    EXPECT_EQ(top, copy_top);
    EXPECT_EQ(right, copy_right);
    EXPECT_EQ(bottom, copy_bottom);
    EXPECT_EQ(it->IsAtBeginningOf(tesseract::RIL_WORD), copy.IsAtBeginningOf(tesseract::RIL_WORD));
    EXPECT_EQ(it->IsAtFinalElement(tesseract::RIL_WORD, tesseract::RIL_SYMBOL),
              copy.IsAtFinalElement(tesseract::RIL_WORD, tesseract::RIL_SYMBOL));
    EXPECT_EQ(it->IsAtFinalElement(tesseract::RIL_TEXTLINE, tesseract::RIL_SYMBOL),
              copy.IsAtFinalElement(tesseract::RIL_TEXTLINE, tesseract::RIL_SYMBOL));

    assigned = *it;
    EXPECT_EQ(it->Cmp(assigned), 0);
    ASSERT_TRUE(assigned.BoundingBox(tesseract::RIL_SYMBOL, &copy_left, &copy_top, &copy_right,
                                     &copy_bottom));
    EXPECT_EQ(left, copy_left);
    EXPECT_EQ(top, copy_top);
    EXPECT_EQ(right, copy_right);
    EXPECT_EQ(bottom, copy_bottom);

    // Stepping the copy must land where stepping the original lands.
    has_next = it->Next(tesseract::RIL_SYMBOL);
    EXPECT_EQ(copy.Next(tesseract::RIL_SYMBOL), has_next);
    if (has_next) {
      EXPECT_EQ(it->Cmp(copy), 0);
    }
  }
  delete it;
}

// Tests image rebuild on the UNLV page numbered 8087_054.3G.tif. (Dubrovnik)
TEST_F(ResultIteratorTest, GreyTest) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  SetImage("8087_054.3G.tif");
  // Just run layout analysis.
  PageIterator *it = api_.AnalyseLayout();
  EXPECT_FALSE(it == nullptr);
  // The images should rebuild almost perfectly.
  VerifyRebuilds(600, 600, 600, 600, 600, it);
  delete it;
}

// Tests GetImage with a rectangle that does not start at the image origin.
TEST_F(ResultIteratorTest, GetImageWithRectangleTest) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  SetImage("phototest.tif");
  api_.SetRectangle(200, 100, 400, 300);
  ASSERT_EQ(api_.Recognize(nullptr), 0);
  std::unique_ptr<ResultIterator> it(api_.GetIterator());
  ASSERT_TRUE(it != nullptr);
  int words = 0;
  do {
    int left, top, right, bottom;
    ASSERT_TRUE(
        it->BoundingBox(tesseract::RIL_WORD, &left, &top, &right, &bottom));
    int img_left, img_top;
    Image pix =
        it->GetImage(tesseract::RIL_WORD, 0, src_pix_, &img_left, &img_top);
    ASSERT_TRUE(pix != nullptr) << "word at " << left << "," << top;
    EXPECT_EQ(left, img_left);
    EXPECT_EQ(top, img_top);
    EXPECT_EQ(right - left, pixGetWidth(pix));
    EXPECT_EQ(bottom - top, pixGetHeight(pix));
    pix.destroy();
    ++words;
  } while (it->Next(tesseract::RIL_WORD));
  EXPECT_GT(words, 0);

  // The block mask must keep the text of each block.
  it->Begin();
  do {
    int left, top;
    Image pix = it->GetImage(tesseract::RIL_BLOCK, 0, src_pix_, &left, &top);
    ASSERT_TRUE(pix != nullptr);
    Box *box = boxCreate(left, top, pixGetWidth(pix), pixGetHeight(pix));
    Image crop = pixClipRectangle(src_pix_, box, nullptr);
    boxDestroy(&box);
    l_int32 masked_pixels = 0;
    l_int32 crop_pixels = 0;
    pixCountPixels(pix, &masked_pixels, nullptr);
    pixCountPixels(crop, &crop_pixels, nullptr);
    EXPECT_EQ(crop_pixels, masked_pixels);
    crop.destroy();
    pix.destroy();
  } while (it->Next(tesseract::RIL_BLOCK));
}

// Tests that higher-level iteration lands at both the logical and physical
// start of each LTR object, including when constructed from an interior word.
TEST_F(ResultIteratorTest, IteratorLevelStartsTest) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  SetImage("8087_054.3B.tif");
  char *text = api_.GetUTF8Text();
  delete[] text;

  const PageIteratorLevel levels[] = {RIL_BLOCK, RIL_PARA, RIL_TEXTLINE};
  for (const auto level : levels) {
    ResultIterator *it = api_.GetIterator();
    ASSERT_NE(nullptr, it);
    int count = 0;
    do {
      EXPECT_TRUE(it->IsAtBeginningOf(level));
      EXPECT_TRUE(it->PageIterator::IsAtBeginningOf(level));
      ++count;
    } while (it->Next(level));
    EXPECT_GT(count, 1);
    delete it;
  }

  ResultIterator *it = api_.GetIterator();
  ASSERT_NE(nullptr, it);
  while (it->PageIterator::IsAtBeginningOf(RIL_TEXTLINE)) {
    ASSERT_TRUE(it->Next(RIL_WORD));
  }
  EXPECT_FALSE(it->IsAtBeginningOf(RIL_TEXTLINE));
  EXPECT_FALSE(it->PageIterator::IsAtBeginningOf(RIL_TEXTLINE));

  ResultIterator *paragraph_start = ResultIterator::StartOfParagraph(*it);
  ASSERT_NE(nullptr, paragraph_start);
  EXPECT_TRUE(paragraph_start->IsAtBeginningOf(RIL_PARA));
  EXPECT_TRUE(paragraph_start->PageIterator::IsAtBeginningOf(RIL_PARA));
  delete paragraph_start;
  delete it;
}

// Tests that RTL iteration remains at logical starts even when those differ
// from the physical left-to-right starts used by PageIterator.
TEST_F(ResultIteratorTest, RightToLeftIteratorStartsTest) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "heb");
  SetImage("hebrew.png", "heb", tesseract::OEM_DEFAULT);
  char *text = api_.GetUTF8Text();
  ASSERT_NE(nullptr, text);
  std::string truth(text);
  delete[] text;

  ResultIterator *it = api_.GetIterator();
  ASSERT_NE(nullptr, it);
  ASSERT_FALSE(it->ParagraphIsLtr());
  int line_count = 0;
  int logical_only_starts = 0;
  do {
    EXPECT_TRUE(it->IsAtBeginningOf(RIL_TEXTLINE));
    if (!it->PageIterator::IsAtBeginningOf(RIL_TEXTLINE)) {
      ++logical_only_starts;
    }
    ++line_count;
  } while (it->Next(RIL_TEXTLINE));
  EXPECT_GT(line_count, 1);
  EXPECT_GT(logical_only_starts, 0);

  VerifyAllText(truth, it);
  delete it;
}

// Tests that a short line of an RTL language is read right to left when it
// holds as many Latin words as RTL ones.  Such a line has no majority
// direction, and neither of the two first-line heuristics applies: the
// leftmost word is Latin and the rightmost word is not.  The direction used to
// fall back to LTR, which moved the Latin words to the front of the line.
// hebrew.png has no Latin word, so the line is composed of the word "text" of
// phototest.tif on the left and a Hebrew word of hebrew.png on the right.
// This also pins the trade-off for an LTR caption that merely ends with an RTL
// word: under an RTL primary language the line is read RTL, with the RTL word
// first in reading order.
TEST_F(ResultIteratorTest, ParagraphDirectionTieFollowsPrimaryLanguageTest) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "heb");
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  ASSERT_NO_FATAL_FAILURE(SetLineOfWords(
      "heb+eng",
      {{"phototest.tif", 370, 88, 61, 32}, {"hebrew.png", 483, 34, 78, 32}}));
  ASSERT_EQ(api_.Recognize(nullptr), 0);
  std::unique_ptr<ResultIterator> it(api_.GetIterator());
  ASSERT_NE(it, nullptr);

  // The test only means something if the line really is the ambiguous case:
  // as many LTR as RTL words, and neither first-line heuristic applies.  The
  // recognized words depend on the model and on the build, so skip instead of
  // failing when this model does not produce that case.
  const std::vector<StrongScriptDirection> dirs = WordDirections(*it);
  if (dirs.empty()) {
    GTEST_SKIP() << "the line was not recognized as words";
  }
  const auto num_ltr = std::count(dirs.begin(), dirs.end(), DIR_LEFT_TO_RIGHT);
  const auto num_rtl = std::count(dirs.begin(), dirs.end(), DIR_RIGHT_TO_LEFT);
  if (num_rtl == 0 || num_ltr != num_rtl ||
      dirs.front() == DIR_RIGHT_TO_LEFT || dirs.back() == DIR_LEFT_TO_RIGHT) {
    GTEST_SKIP()
        << "this model does not recognize the line as the ambiguous case";
  }

  ASSERT_FALSE(it->ParagraphIsLtr());

  // Hebrew is written right to left, so the first word in reading order is
  // the rightmost one on the line, and it is Hebrew.  Reading the line as LTR
  // puts the Latin word first instead.
  std::unique_ptr<char[]> first_word(it->GetUTF8Text(RIL_WORD));
  ASSERT_NE(nullptr, first_word);
  ASSERT_NE('\0', first_word[0]);
  const auto *first_char =
      reinterpret_cast<const unsigned char *>(first_word.get());
  // Hebrew letters are all two bytes long and start with 0xD7.
  EXPECT_EQ(0xD7, first_char[0])
      << "first word is not Hebrew: " << first_word.get();
}

// Tests that a paragraph without any LTR or RTL word, like a line of numbers,
// keeps the left to right order of the image, also for an RTL language.  Zero
// LTR words against zero RTL words is a tie, too, but there is nothing which
// the direction of the primary language could put into the right order.  The
// line is composed of the number "12" of phototest.tif, twice.
TEST_F(ResultIteratorTest, ParagraphDirectionOfNeutralWordsIsLtrTest) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "heb");
  ASSERT_NO_FATAL_FAILURE(
      SetLineOfWords("heb", {{"phototest.tif", 247, 88, 39, 32},
                             {"phototest.tif", 247, 88, 39, 32}}));
  ASSERT_EQ(api_.Recognize(nullptr), 0);
  std::unique_ptr<ResultIterator> it(api_.GetIterator());
  ASSERT_NE(it, nullptr);

  // The test only means something if no word has a strong direction.  The
  // recognized words depend on the model and on the build, so skip instead of
  // failing when this model does not produce that case.
  const std::vector<StrongScriptDirection> dirs = WordDirections(*it);
  if (dirs.size() < 2 ||
      std::any_of(dirs.begin(), dirs.end(), [](StrongScriptDirection dir) {
        return dir != DIR_NEUTRAL;
      })) {
    GTEST_SKIP() << "this model does not recognize the line as neutral words";
  }

  EXPECT_TRUE(it->ParagraphIsLtr());

  // The first word in reading order is the leftmost one on the line.
  TestLTRResultIterator leftmost(*it);
  leftmost.Begin();
  int left, top, right, bottom;
  ASSERT_TRUE(leftmost.BoundingBox(RIL_WORD, &left, &top, &right, &bottom));
  int first_left;
  ASSERT_TRUE(it->BoundingBox(RIL_WORD, &first_left, &top, &right, &bottom));
  EXPECT_EQ(left, first_left);
}

// Tests that Tesseract gets smallcaps and dropcaps.
TEST_F(ResultIteratorTest, SmallCapDropCapTest) {
#ifdef DISABLED_LEGACY_ENGINE
  // Skip test as LSTM mode does not recognize smallcaps & dropcaps attributes.
  GTEST_SKIP();
#else
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  SetImage("8071_093.3B.tif");
  char *result = api_.GetUTF8Text();
  delete[] result;
  ResultIterator *r_it = api_.GetIterator();
  // Iterate over the words.
  int found_dropcaps = 0;
  int found_smallcaps = 0;
  int false_positives = 0;
  do {
    bool bold, italic, underlined, monospace, serif, smallcaps;
    int pointsize, font_id;
    r_it->WordFontAttributes(&bold, &italic, &underlined, &monospace, &serif, &smallcaps,
                             &pointsize, &font_id);
    char *word_str = r_it->GetUTF8Text(tesseract::RIL_WORD);
    if (word_str != nullptr) {
      LOG(INFO) << "Word " << word_str
        << " is " << (smallcaps ? "SMALLCAPS" : "Normal") << "\n";
      if (r_it->SymbolIsDropcap()) {
        ++found_dropcaps;
      }
      if (strcmp(word_str, "SHE") == 0 || strcmp(word_str, "MOPED") == 0 ||
          strcmp(word_str, "RALPH") == 0 || strcmp(word_str, "KINNEY") == 0 || // Not working yet.
          strcmp(word_str, "BENNETT") == 0) {
        EXPECT_TRUE(smallcaps) << word_str;
        ++found_smallcaps;
      } else {
        if (smallcaps) {
          ++false_positives;
        }
      }
      // No symbol other than the first of any word should be dropcap.
      ResultIterator s_it(*r_it);
      while (s_it.Next(tesseract::RIL_SYMBOL) && !s_it.IsAtBeginningOf(tesseract::RIL_WORD)) {
        if (s_it.SymbolIsDropcap()) {
          char *sym_str = s_it.GetUTF8Text(tesseract::RIL_SYMBOL);
          LOG(ERROR) << "Symbol " << sym_str << " of word " << word_str << " is dropcap";
          delete[] sym_str;
        }
        EXPECT_FALSE(s_it.SymbolIsDropcap());
      }
      delete[] word_str;
    }
  } while (r_it->Next(tesseract::RIL_WORD));
  delete r_it;
  EXPECT_EQ(1, found_dropcaps);
  EXPECT_GE(4, found_smallcaps);
  EXPECT_LE(false_positives, 3);
#endif // DISABLED_LEGACY_ENGINE
}

#if 0
// TODO(rays) uncomment on the next change to layout analysis.
// CL 22736106 breaks it, but it is fixed in the change when
// the textline finders start to collapse.

// Tests that Tesseract gets subscript and superscript.
// TODO(rays) This test is a bit feeble, due to bad textline finding on this
// image, so beef up the test a bit when we get less false positive subs.
TEST_F(ResultIteratorTest, SubSuperTest) {
  SetImage("0146_281.3B.tif");
  char* result = api_.GetUTF8Text();
  delete [] result;
  ResultIterator* r_it = api_.GetIterator();
  // Iterate over the symbols.
  // Accuracy isn't great, so just count up and expect a decent count of
  // positives and negatives.
  const char kAllowedSupers[] = "O0123456789-";
  int found_subs = 0;
  int found_supers = 0;
  int found_normal = 0;
  do {
    if (r_it->SymbolIsSubscript()) {
      ++found_subs;
    } else if (r_it->SymbolIsSuperscript()) {
      result = r_it->GetUTF8Text(tesseract::RIL_SYMBOL);
      if (strchr(kAllowedSupers, result[0]) == nullptr) {
        char* word = r_it->GetUTF8Text(tesseract::RIL_WORD);
        LOG(ERROR) << "Char " << result << " in word " << word << " is unexpected super!";
        delete [] word;
        EXPECT_TRUE(strchr(kAllowedSupers, result[0]) != nullptr);
      }
      delete [] result;
      ++found_supers;
    } else {
      ++found_normal;
    }
  } while (r_it->Next(tesseract::RIL_SYMBOL));
  delete r_it;
  LOG(INFO) << "Subs = " << found_subs << ", supers= " << found_supers
    << ", normal = " << found_normal << "\n";
  EXPECT_GE(found_subs, 25);
  EXPECT_GE(found_supers, 25);
  EXPECT_GE(found_normal, 1350);
}
#endif

static const StrongScriptDirection dL = DIR_LEFT_TO_RIGHT;
static const StrongScriptDirection dR = DIR_RIGHT_TO_LEFT;
static const StrongScriptDirection dN = DIR_NEUTRAL;

// Test that a sequence of words that could be interpreted to start from
// the left side left-to-right or from the right side right-to-left is
// interpreted appropriately in different contexts.
TEST_F(ResultIteratorTest, DualStartTextlineOrderTest) {
  const StrongScriptDirection word_dirs[] = {dL, dL, dN, dL, dN, dR, dR, dR};
  int reading_order_rtl_context[] = {7, 6, 5, 4, ResultIterator::kMinorRunStart,
                                     0, 1, 2, 3, ResultIterator::kMinorRunEnd};
  int reading_order_ltr_context[] = {
      0, 1, 2, 3, 4, ResultIterator::kMinorRunStart, 7, 6, 5, ResultIterator::kMinorRunEnd};

  ExpectTextlineReadingOrder(true, word_dirs, countof(word_dirs), reading_order_ltr_context,
                             countof(reading_order_ltr_context));
  ExpectTextlineReadingOrder(false, word_dirs, countof(word_dirs), reading_order_rtl_context,
                             countof(reading_order_rtl_context));
}

// Tests that clearly left-direction text (with no right-to-left indications)
// comes out strictly left to right no matter the context.
TEST_F(ResultIteratorTest, LeftwardTextlineOrderTest) {
  const StrongScriptDirection word_dirs[] = {dL, dL, dN, dL, dN, dN, dL, dL};
  // The order here is just left to right, nothing fancy.
  int reading_order_ltr_context[] = {0, 1, 2, 3, 4, 5, 6, 7};
  // In the strange event that this shows up in an RTL paragraph, nonetheless
  // just presume the whole thing is an LTR line.
  int reading_order_rtl_context[] = {ResultIterator::kMinorRunStart, 0, 1, 2, 3, 4, 5, 6, 7,
                                     ResultIterator::kMinorRunEnd};

  ExpectTextlineReadingOrder(true, word_dirs, countof(word_dirs), reading_order_ltr_context,
                             countof(reading_order_ltr_context));
  ExpectTextlineReadingOrder(false, word_dirs, countof(word_dirs), reading_order_rtl_context,
                             countof(reading_order_rtl_context));
}

// Test that right-direction text comes out strictly right-to-left in
// a right-to-left context.
TEST_F(ResultIteratorTest, RightwardTextlineOrderTest) {
  const StrongScriptDirection word_dirs[] = {dR, dR, dN, dR, dN, dN, dR, dR};
  // The order here is just right-to-left, nothing fancy.
  int reading_order_rtl_context[] = {7, 6, 5, 4, 3, 2, 1, 0};
  ExpectTextlineReadingOrder(false, word_dirs, countof(word_dirs), reading_order_rtl_context,
                             countof(reading_order_rtl_context));
}

TEST_F(ResultIteratorTest, TextlineOrderSanityCheck) {
  // Iterate through all 7-word sequences and make sure that the output
  // contains each of the indices 0..6 exactly once.
  const int kNumWords(7);
  const int kNumCombos = 1 << (2 * kNumWords); // 4 ^ 7 combinations
  StrongScriptDirection word_dirs[kNumWords];
  for (int i = 0; i < kNumCombos; i++) {
    // generate the next combination.
    int tmp = i;
    for (auto &word_dir : word_dirs) {
      word_dir = static_cast<StrongScriptDirection>(tmp % 4);
      tmp = tmp / 4;
    }
    VerifySaneTextlineOrder(true, word_dirs, kNumWords);
    VerifySaneTextlineOrder(false, word_dirs, kNumWords);
  }
}

TEST_F(ResultIteratorTest, NullBestChoiceRegressionTest) {
  SetImage("phototest.tif");
  ASSERT_EQ(api_.Recognize(nullptr), 0);
  std::unique_ptr<ResultIterator> r_it(api_.GetIterator());
  ASSERT_NE(r_it, nullptr);

  std::vector<std::pair<std::string, TestLTRResultIterator>> words;
  for (TestLTRResultIterator it(*r_it); !it.Empty(RIL_WORD); it.Next(RIL_WORD)) {
    if (it.CurrentWord() == nullptr || it.CurrentWord()->best_choice == nullptr) {
      continue;
    }
    char *word = it.GetUTF8Text(RIL_WORD);
    if (word == nullptr) {
      continue;
    }
    words.emplace_back(word, TestLTRResultIterator(it));
    delete[] word;
  }
  ASSERT_GE(words.size(), 3);

  auto target = words[1];
  target.second.SetCurrentWordBestChoiceNull();
  EXPECT_EQ(nullptr, target.second.GetUTF8Text(RIL_WORD));
  EXPECT_EQ(nullptr, target.second.GetUTF8Text(RIL_SYMBOL));

  char *text = target.second.GetUTF8Text(RIL_TEXTLINE);
  ASSERT_NE(text, nullptr);
  std::string text_line(text);
  delete[] text;
  EXPECT_NE(text_line.find(words[2].first), std::string::npos)
      << "A null best_choice should not stop textline traversal";

  char *para_text = target.second.GetUTF8Text(RIL_PARA);
  ASSERT_NE(para_text, nullptr);
  std::string para(para_text);
  delete[] para_text;
  EXPECT_NE(para.find(words[2].first), std::string::npos)
      << "A null best_choice should not stop paragraph traversal";
}

// A word without best_choice in the middle of a text line must be skipped
// by ResultIterator, too: no text, no additional space, no confidence.
TEST_F(ResultIteratorTest, NullBestChoiceInTextlineTest) {
  SetImage("phototest.tif");
  ASSERT_EQ(api_.Recognize(nullptr), 0);
  std::unique_ptr<ResultIterator> r_it(api_.GetIterator());
  ASSERT_NE(r_it, nullptr);

  // Get the first three words of the first text line.
  const TestResultIterator line(*r_it);
  TestResultIterator second(line);
  ASSERT_TRUE(second.Next(RIL_WORD));
  TestResultIterator third(second);
  ASSERT_TRUE(third.Next(RIL_WORD));
  ASSERT_FALSE(third.IsAtBeginningOf(RIL_TEXTLINE));
  const std::string prefix =
      TextOf(line, RIL_WORD) + " " + TextOf(second, RIL_WORD) + " " + TextOf(third, RIL_WORD);
  const std::string without_second = TextOf(line, RIL_WORD) + " " + TextOf(third, RIL_WORD);

  // The text line without its second word, for both kinds of iterators.
  const TestLTRResultIterator ltr_line(line);
  const std::string text_line = TextOf(line, RIL_TEXTLINE);
  const std::string ltr_text_line = TextOf(ltr_line, RIL_TEXTLINE);
  ASSERT_EQ(0, text_line.compare(0, prefix.size(), prefix)) << text_line;
  ASSERT_EQ(0, ltr_text_line.compare(0, prefix.size(), prefix)) << ltr_text_line;
  const std::string expected = without_second + text_line.substr(prefix.size());
  const std::string ltr_expected = without_second + ltr_text_line.substr(prefix.size());

  WERD_RES *word = second.CurrentWord();
  ASSERT_NE(word, nullptr);
  WERD_CHOICE *best_choice = word->best_choice;
  ASSERT_NE(best_choice, nullptr);
  EXPECT_GT(second.Confidence(RIL_WORD), 0.0f);

  // A best_choice without any character has no symbol.
  WERD_CHOICE empty_choice(word->uch_set);
  word->best_choice = &empty_choice;
  EXPECT_EQ(nullptr, second.GetUTF8Text(RIL_SYMBOL));

  word->best_choice = nullptr;
  EXPECT_EQ(nullptr, second.GetUTF8Text(RIL_WORD));
  EXPECT_EQ(nullptr, second.GetUTF8Text(RIL_SYMBOL));
  EXPECT_EQ(0.0f, second.Confidence(RIL_WORD));
  EXPECT_EQ(0.0f, second.Confidence(RIL_SYMBOL));
  EXPECT_GT(line.Confidence(RIL_TEXTLINE), 0.0f);
  EXPECT_EQ(expected, TextOf(line, RIL_TEXTLINE));
  EXPECT_EQ(ltr_expected, TextOf(ltr_line, RIL_TEXTLINE));

  word->best_choice = best_choice;
  EXPECT_EQ(text_line, TextOf(line, RIL_TEXTLINE));
}

// A text line without any best_choice gives an empty line. It must neither
// add spaces nor remove the line separator of the previous text line.
TEST_F(ResultIteratorTest, NullBestChoiceTextlineTest) {
  SetImage("phototest.tif");
  ASSERT_EQ(api_.Recognize(nullptr), 0);
  std::unique_ptr<ResultIterator> r_it(api_.GetIterator());
  ASSERT_NE(r_it, nullptr);

  // The second text line must be neither the first nor the last one
  // of its paragraph.
  const TestResultIterator first_line(*r_it);
  TestResultIterator second_line(first_line);
  ASSERT_TRUE(second_line.Next(RIL_TEXTLINE));
  ASSERT_FALSE(second_line.IsAtBeginningOf(RIL_PARA));
  TestResultIterator third_line(second_line);
  ASSERT_TRUE(third_line.Next(RIL_TEXTLINE));
  ASSERT_FALSE(third_line.IsAtBeginningOf(RIL_PARA));

  // The paragraph with an empty second text line, for both kinds of iterators.
  const TestLTRResultIterator ltr_first_line(first_line);
  const TestLTRResultIterator ltr_second_line(second_line);
  const std::string lines = TextOf(first_line, RIL_TEXTLINE) + TextOf(second_line, RIL_TEXTLINE);
  const std::string ltr_lines =
      TextOf(ltr_first_line, RIL_TEXTLINE) + TextOf(ltr_second_line, RIL_TEXTLINE);
  const std::string para = TextOf(first_line, RIL_PARA);
  const std::string ltr_para = TextOf(ltr_first_line, RIL_PARA);
  ASSERT_EQ(0, para.compare(0, lines.size(), lines)) << para;
  ASSERT_EQ(0, ltr_para.compare(0, ltr_lines.size(), ltr_lines)) << ltr_para;
  const std::string expected =
      TextOf(first_line, RIL_TEXTLINE) + "\n" + para.substr(lines.size());
  const std::string ltr_expected =
      TextOf(ltr_first_line, RIL_TEXTLINE) + "\n" + ltr_para.substr(ltr_lines.size());

  // Remove the best_choice of all words of the second text line.
  std::vector<std::pair<WERD_RES *, WERD_CHOICE *>> saved;
  TestResultIterator it(second_line);
  do {
    WERD_RES *word = it.CurrentWord();
    ASSERT_NE(word, nullptr);
    saved.emplace_back(word, word->best_choice);
  } while (it.Next(RIL_WORD) && !it.IsAtBeginningOf(RIL_TEXTLINE));
  ASSERT_GE(saved.size(), 2u);
  for (auto &entry : saved) {
    entry.first->best_choice = nullptr;
  }

  EXPECT_EQ("\n", TextOf(second_line, RIL_TEXTLINE));
  EXPECT_EQ("\n", TextOf(ltr_second_line, RIL_TEXTLINE));
  EXPECT_EQ(0.0f, second_line.Confidence(RIL_TEXTLINE));
  EXPECT_EQ(expected, TextOf(first_line, RIL_PARA));
  EXPECT_EQ(ltr_expected, TextOf(ltr_first_line, RIL_PARA));

  for (auto &entry : saved) {
    entry.first->best_choice = entry.second;
  }
  EXPECT_EQ(para, TextOf(first_line, RIL_PARA));
}

// TODO: Missing image
TEST_F(ResultIteratorTest, DISABLED_NonNullChoicesTest) {
  SetImage("5318c4b679264.jpg");
  char *result = api_.GetUTF8Text();
  delete[] result;
  ResultIterator *r_it = api_.GetIterator();
  // Iterate over the words.
  do {
    char *word_str = r_it->GetUTF8Text(tesseract::RIL_WORD);
    if (word_str != nullptr) {
      LOG(INFO) << "Word " << word_str << ":\n";
      ResultIterator s_it = *r_it;
      do {
        tesseract::ChoiceIterator c_it(s_it);
        do {
          const char *char_str = c_it.GetUTF8Text();
          if (char_str == nullptr) {
            LOG(INFO) << "Null char choice"
                      << "\n";
          } else {
            LOG(INFO) << "Char choice " << char_str << "\n";
          }
          CHECK(char_str != nullptr);
        } while (c_it.Next());
      } while (!s_it.IsAtFinalElement(tesseract::RIL_WORD, tesseract::RIL_SYMBOL) &&
               s_it.Next(tesseract::RIL_SYMBOL));
      delete[] word_str;
    }
  } while (r_it->Next(tesseract::RIL_WORD));
  delete r_it;
}

// TODO: Missing image
TEST_F(ResultIteratorTest, NonNullConfidencesTest) {
  //  SetImage("line6.tiff");
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  SetImage("trainingitalline.tif");
  api_.SetPageSegMode(tesseract::PSM_SINGLE_BLOCK);
  // Force recognition so we can used the result iterator.
  // We don't care about the return from GetUTF8Text.
  char *result = api_.GetUTF8Text();
  delete[] result;
  ResultIterator *r_it = api_.GetIterator();
  // Iterate over the words.
  do {
    char *word_str = r_it->GetUTF8Text(tesseract::RIL_WORD);
    if (word_str != nullptr) {
      EXPECT_FALSE(r_it->Empty(tesseract::RIL_WORD));
      EXPECT_FALSE(r_it->Empty(tesseract::RIL_SYMBOL));
      ResultIterator s_it = *r_it;
      do {
        const char *char_str = s_it.GetUTF8Text(tesseract::RIL_SYMBOL);
        CHECK(char_str != nullptr);
        float confidence = s_it.Confidence(tesseract::RIL_SYMBOL);
        LOG(INFO) << "Char " << char_str << " has confidence " << confidence << "\n";
        delete[] char_str;
      } while (!s_it.IsAtFinalElement(tesseract::RIL_WORD, tesseract::RIL_SYMBOL) &&
               s_it.Next(tesseract::RIL_SYMBOL));
      delete[] word_str;
    } else {
      LOG(INFO) << "Empty word found"
                << "\n";
    }
  } while (r_it->Next(tesseract::RIL_WORD));
  delete r_it;
}

// A ChoiceIterator owns its iterator over the blob choices, so each copy
// needs its own. Copies are made for example by a vector which grows.
TEST_F(ResultIteratorTest, ChoiceIteratorCopyTest) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  SetImage("trainingitalline.tif");
  api_.SetPageSegMode(tesseract::PSM_SINGLE_BLOCK);
  ASSERT_EQ(api_.Recognize(nullptr), 0);
  std::unique_ptr<ResultIterator> r_it(api_.GetIterator());
  ASSERT_NE(r_it, nullptr);
  // The vector has no reserved space, so it moves its elements several times.
  std::vector<tesseract::ChoiceIterator> cache;
  std::vector<std::string> texts;
  std::vector<float> confidences;
  do {
    if (!r_it->Empty(tesseract::RIL_SYMBOL)) {
      tesseract::ChoiceIterator c_it(*r_it);
      const char *text = c_it.GetUTF8Text();
      texts.emplace_back(text != nullptr ? text : "");
      confidences.push_back(c_it.Confidence());
      cache.push_back(c_it);
    }
  } while (cache.size() < 40 && r_it->Next(tesseract::RIL_SYMBOL));
  ASSERT_GT(cache.size(), 8U);
  // The originals are gone, the copies still give the same choices.
  for (size_t i = 0; i < cache.size(); ++i) {
    const char *text = cache[i].GetUTF8Text();
    EXPECT_EQ(texts[i], text != nullptr ? text : "") << "symbol " << i;
    EXPECT_EQ(confidences[i], cache[i].Confidence()) << "symbol " << i;
  }
  // A copy moves on without its original, and an assignment replaces what
  // the target had.
  tesseract::ChoiceIterator target(cache[1]);
  target = cache[0];
  tesseract::ChoiceIterator &same = target;
  target = same;
  const char *text = target.GetUTF8Text();
  EXPECT_EQ(texts[0], text != nullptr ? text : "");
  EXPECT_EQ(confidences[0], target.Confidence());
  while (target.Next()) {
  }
  text = cache[0].GetUTF8Text();
  EXPECT_EQ(texts[0], text != nullptr ? text : "");
  EXPECT_EQ(confidences[0], cache[0].Confidence());
}

} // namespace tesseract
