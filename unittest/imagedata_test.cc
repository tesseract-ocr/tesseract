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

#include <string>
#include <utility> // for std::move
#include <vector>

#include <allheaders.h> // for pixCreate, pixEqual

#include "image.h"
#include "imagedata.h"
#include "serialis.h" // for TFile
#include "include_gunit.h"
#include "log.h"

namespace tesseract {

// Tests the caching mechanism of DocumentData/ImageData.

class ImagedataTest : public ::testing::Test {
protected:
  void SetUp() override {
    std::locale::global(std::locale(""));
    file::MakeTmpdir();
  }

  ImagedataTest() = default;

  // Creates a fake DocumentData, writes it to a file, and returns the filename.
  std::string MakeFakeDoc(int num_pages, unsigned doc_id, std::vector<std::string> *page_texts) {
    // The size of the fake images that we will use.
    const int kImageSize = 1048576;
    // Not using a real image here - just an array of zeros! We are just testing
    // that the truth text matches.
    std::vector<char> fake_image(kImageSize, 0);
    DocumentData write_doc("My document");
    for (int p = 0; p < num_pages; ++p) {
      // Make some fake text that is different for each page and save it.
      char text[80];
      snprintf(text, sizeof(text), "Page %d of %d in doc %u", p, num_pages, doc_id);
      page_texts->push_back(text);
      // Make an imagedata and put it in the document.
      ImageData *imagedata = ImageData::Build("noname", p, "eng", fake_image.data(),
                                              fake_image.size(), (*page_texts)[p].c_str(), nullptr);
      EXPECT_EQ(kImageSize, imagedata->MemoryUsed());
      write_doc.AddPageToDocument(imagedata);
    }
    // Write it to a file.
    std::string filename =
        file::JoinPath(FLAGS_test_tmpdir, "documentdata");
    filename += std::to_string(doc_id) + ".lstmf";
    EXPECT_TRUE(write_doc.SaveDocument(filename.c_str(), nullptr));
    return filename;
  }
};

TEST_F(ImagedataTest, CachesProperly) {
  // This test verifies that Imagedata can be stored in a DocumentData and a
  // collection of them is cached correctly given limited memory.
  // Number of pages to put in the fake document.
  const int kNumPages = 12;
  // Allowances to read the document. Big enough for 1, 3, 0, all pages.
  const int kMemoryAllowances[] = {2000000, 4000000, 1000000, 100000000, 0};
  // Order in which to read the pages, with some sequential and some seeks.
  const int kPageReadOrder[] = {0, 1, 2, 3, 8, 4, 5, 6, 7, 11, 10, 9, -1};

  std::vector<std::string> page_texts;
  std::string filename = MakeFakeDoc(kNumPages, 0, &page_texts);
  // Now try getting it back with different memory allowances and check that
  // the pages can still be read.
  for (int m = 0; kMemoryAllowances[m] > 0; ++m) {
    DocumentData read_doc("My document");
    EXPECT_TRUE(read_doc.LoadDocument(filename.c_str(), 0, kMemoryAllowances[m], nullptr));
    LOG(ERROR) << "Allowance = " << kMemoryAllowances[m];
    // Read the pages in a specific order.
    for (int p = 0; kPageReadOrder[p] >= 0; ++p) {
      int page = kPageReadOrder[p];
      const ImageData *imagedata = read_doc.GetPage(page);
      EXPECT_NE(nullptr, imagedata);
      // EXPECT_NE(reinterpret_cast<ImageData*>(nullptr), imagedata);
      // Check that this is the right page.
      EXPECT_STREQ(page_texts[page].c_str(), imagedata->transcription().c_str());
    }
  }
}

TEST_F(ImagedataTest, KeepsPixUntilSerialized) {
  // This test verifies that an ImageData which was made from a Pix keeps
  // that Pix without encoding it, and that the image survives a round trip
  // through a file.
  const int kWidth = 100;
  const int kHeight = 40;
  Image pix = pixCreate(kWidth, kHeight, 8);
  ASSERT_NE(pix, nullptr);
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      pixSetPixel(pix, x, y, (3 * x + 5 * y) % 256);
    }
  }
  Image expected = pix.copy();
  // The ImageData takes the ownership of pix.
  auto *imagedata = new ImageData(false, pix);
  EXPECT_EQ(int64_t{4} * pixGetWpl(pix) * kHeight, imagedata->MemoryUsed());
  // GetPix returns a new reference to the same image.
  Image shared = imagedata->GetPix();
  EXPECT_EQ(static_cast<Pix *>(pix), static_cast<Pix *>(shared));
  shared.destroy();
  l_int32 same = 0;
  // Write it to a file.
  DocumentData write_doc("My document");
  write_doc.AddPageToDocument(imagedata);
  std::string filename = file::JoinPath(FLAGS_test_tmpdir, "pixdata.lstmf");
  ASSERT_TRUE(write_doc.SaveDocument(filename.c_str(), nullptr));
  // Read it back and compare the images.
  DocumentData read_doc("My document");
  ASSERT_TRUE(read_doc.LoadDocument(filename.c_str(), 0, 0, nullptr));
  const ImageData *read_data = read_doc.GetPage(0);
  ASSERT_NE(nullptr, read_data);
  Image read_pix = read_data->GetPix();
  ASSERT_NE(read_pix, nullptr);
  same = 0;
  EXPECT_EQ(0, pixEqual(read_pix, expected, &same));
  EXPECT_EQ(1, same);
  read_pix.destroy();
  // Reading into an ImageData which holds a pix replaces that pix.
  ImageData replaced(false, pixCreate(kWidth / 2, kHeight / 2, 8));
  TFile fp;
  int pages = 0;
  uint8_t non_null = 0;
  ASSERT_TRUE(fp.Open(filename.c_str(), nullptr));
  ASSERT_TRUE(fp.DeSerializeSize(&pages));
  ASSERT_EQ(1, pages);
  ASSERT_TRUE(fp.DeSerialize(&non_null));
  ASSERT_NE(0, non_null);
  ASSERT_TRUE(replaced.DeSerialize(&fp));
  Image replaced_pix = replaced.GetPix();
  ASSERT_NE(replaced_pix, nullptr);
  same = 0;
  EXPECT_EQ(0, pixEqual(replaced_pix, expected, &same));
  EXPECT_EQ(1, same);
  replaced_pix.destroy();
  // Setting the pix which is already held must neither use it after it was
  // destroyed nor destroy it twice.
  Image held = expected.copy();
  ImageData same_pix(false, held);
  same_pix.SetPix(held);
  Image stored = same_pix.GetPix();
  ASSERT_NE(stored, nullptr);
  same = 0;
  EXPECT_EQ(0, pixEqual(stored, expected, &same));
  EXPECT_EQ(1, same);
  stored.destroy();
  expected.destroy();
}

// A very low image must not be scaled to the target height when that gives
// a line which is far too wide.
TEST_F(ImagedataTest, PreScaleRefusesTooWideResult) {
  const int kTargetHeight = 36;
  const int kMaxHeight = 48;
  ImageData low_image;
  low_image.SetPix(pixCreate(24000, 1, 1));
  float scale = 0.0f;
  int width = 0;
  int height = 0;
  Image pix = low_image.PreScale(kTargetHeight, kMaxHeight, &scale, &width, &height, nullptr);
  EXPECT_TRUE(pix == nullptr);
  pix.destroy();
  // A normal line and a low line which is not too wide are still scaled.
  ImageData line_image;
  line_image.SetPix(pixCreate(3000, 12, 1));
  pix = line_image.PreScale(kTargetHeight, kMaxHeight, &scale, &width, &height, nullptr);
  ASSERT_NE(pix, nullptr);
  EXPECT_EQ(width, 9000);
  EXPECT_EQ(height, kTargetHeight);
  EXPECT_FLOAT_EQ(scale, 3.0f);
  pix.destroy();
  ImageData small_image;
  small_image.SetPix(pixCreate(3000, 1, 1));
  pix = small_image.PreScale(kTargetHeight, kMaxHeight, &scale, &width, &height, nullptr);
  ASSERT_NE(pix, nullptr);
  EXPECT_EQ(width, 3000 * kTargetHeight);
  pix.destroy();
}

TEST_F(ImagedataTest, CachesMultiDocs) {
  // This test verifies that DocumentCache works to store multiple DocumentData
  // and the two caching strategies read images in the right order.
  // Number of pages in each document.
  const std::vector<int> kNumPages = {6, 5, 7};
  std::vector<std::vector<std::string>> page_texts;
  std::vector<std::string> filenames;
  for (size_t d = 0; d < kNumPages.size(); ++d) {
    page_texts.emplace_back(std::vector<std::string>());
    std::string filename = MakeFakeDoc(kNumPages[d], d, &page_texts.back());
    filenames.push_back(std::move(filename));
  }
  // Now try getting them back with different cache strategies and check that
  // the pages come out in the right order.
  DocumentCache robin_cache(8000000);
  robin_cache.LoadDocuments(filenames, tesseract::CS_ROUND_ROBIN, nullptr);
  DocumentCache serial_cache(8000000);
  serial_cache.LoadDocuments(filenames, tesseract::CS_SEQUENTIAL, nullptr);
  for (int p = 0; p <= 21; ++p) {
    LOG(INFO) << "Page " << p;
    const ImageData *robin_data = robin_cache.GetPageBySerial(p);
    const ImageData *serial_data = serial_cache.GetPageBySerial(p);
    CHECK(robin_data != nullptr);
    CHECK(serial_data != nullptr);
    int robin_doc = p % kNumPages.size();
    int robin_page = p / kNumPages.size() % kNumPages[robin_doc];
    // Check that this is the right page.
    EXPECT_STREQ(page_texts[robin_doc][robin_page].c_str(), robin_data->transcription().c_str());
    int serial_doc = p / kNumPages[0] % kNumPages.size();
    int serial_page = p % kNumPages[0] % kNumPages[serial_doc];
    EXPECT_STREQ(page_texts[serial_doc][serial_page].c_str(), serial_data->transcription().c_str());
  }
}

} // namespace tesseract
