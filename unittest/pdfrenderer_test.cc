// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include <tesseract/baseapi.h>
#include <tesseract/renderer.h>

#include "include_gunit.h"
#include "../src/api/pdf_bidi.h"

#include <allheaders.h> // for zlibUncompress

#include <tesseract/unichar.h>

#include <algorithm> // for std::equal
#include <cctype>    // for isdigit
#include <cmath>     // for std::abs
#include <cstdlib>   // for strtoul
#include <filesystem>
#include <fstream>
#include <iterator> // for std::istreambuf_iterator
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace tesseract {

namespace {

// Writes a PDF file without pages and returns its contents.
std::string MakeEmptyPdf() {
  std::error_code ec;
  std::filesystem::create_directories(FLAGS_test_tmpdir, ec);
  const std::string outputbase = std::string(FLAGS_test_tmpdir) + "/pdfrenderer_test";
  {
    // The data directory has no pdf.ttf, so the built-in font is used.
    TessPDFRenderer renderer(outputbase.c_str(), FLAGS_test_tmpdir, true);
    EXPECT_TRUE(renderer.BeginDocument("pdfrenderer_test"));
    EXPECT_TRUE(renderer.EndDocument());
  }
  std::ifstream input(outputbase + ".pdf", std::ios::in | std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(input), {});
}

// Returns the number at the start of the given text, or -1 if there is none.
long ParseNumber(const std::string &text, size_t pos = 0) {
  if (pos >= text.size() || text[pos] < '0' || text[pos] > '9') {
    return -1;
  }
  return strtol(text.c_str() + pos, nullptr, 10);
}

// Gets the value of a 2 byte code written like <01FF>.
bool ParseCode(const std::string &token, unsigned *code) {
  if (token.size() != 6 || token.front() != '<' || token.back() != '>') {
    return false;
  }
  char *end;
  *code = strtoul(token.c_str() + 1, &end, 16);
  return end == token.c_str() + 5;
}

// Returns the decoded stream of the object with the given number.
// Fails if the stream does not have the size given by /Length.
std::string GetStream(const std::string &pdf, int objnum) {
  const std::string header = "\n" + std::to_string(objnum) + " 0 obj\n";
  const std::string length_key = "/Length ";
  const std::string stream_key = "stream\n";
  const std::string end_key = "endstream\n";
  auto pos = pdf.find(header);
  if (pos == std::string::npos) {
    ADD_FAILURE() << "No object " << objnum;
    return "";
  }
  const auto dictionary = pos;
  pos = pdf.find(length_key, pos);
  if (pos == std::string::npos) {
    ADD_FAILURE() << "No /Length in object " << objnum;
    return "";
  }
  const long length = ParseNumber(pdf, pos + length_key.size());
  pos = pdf.find(stream_key, pos);
  if (length < 0 || pos == std::string::npos) {
    ADD_FAILURE() << "No stream in object " << objnum;
    return "";
  }
  const bool compressed =
      pdf.substr(dictionary, pos - dictionary).find("/FlateDecode") != std::string::npos;
  pos += stream_key.size();
  EXPECT_EQ(pdf.compare(pos + length, end_key.size(), end_key), 0)
      << "Wrong /Length " << length << " in object " << objnum;
  if (!compressed) {
    return pdf.substr(pos, length);
  }
  size_t size = 0;
  l_uint8 *data =
      zlibUncompress(reinterpret_cast<l_uint8 *>(const_cast<char *>(pdf.data())) + pos, length, &size);
  if (data == nullptr) {
    ADD_FAILURE() << "Cannot decode the stream of object " << objnum;
    return "";
  }
  const std::string stream(reinterpret_cast<const char *>(data), size);
  lept_free(data);
  return stream;
}

// Returns the cell widths of the /W array of the glyphless font, as a map
// from CID to width (only CIDs which are listed).
std::vector<std::pair<unsigned, long>> GetFontWidths(const std::string &pdf) {
  std::vector<std::pair<unsigned, long>> widths;
  const auto font = pdf.find("\n4 0 obj\n");
  if (font == std::string::npos) {
    ADD_FAILURE() << "No font object";
    return widths;
  }
  const auto pos = pdf.find("/W [", font);
  const auto end = pdf.find("]", pos);
  if (pos == std::string::npos || end == std::string::npos || end > pdf.find("endobj", font)) {
    ADD_FAILURE() << "No /W array in the font";
    return widths;
  }
  std::istringstream array(pdf.substr(pos + 4, end - pos - 4));
  long first, last, width;
  while (array >> first >> last >> width) {
    for (long cid = first; cid <= last; cid++) {
      widths.emplace_back(cid, width);
    }
  }
  return widths;
}

// Returns the text of a hexadecimal UTF-16BE string like <05D005D1>.
std::vector<char32> DecodeUtf16(const std::string &hex) {
  std::vector<char32> text;
  for (size_t i = 0; i + 4 <= hex.size(); i += 4) {
    char32 unit = std::stoul(hex.substr(i, 4), nullptr, 16);
    if (unit >= 0xDC00 && unit <= 0xDFFF && !text.empty() && text.back() >= 0xD800 &&
        text.back() <= 0xDBFF) {
      text.back() = 0x10000 + ((text.back() - 0xD800) << 10) + (unit - 0xDC00);
    } else {
      text.push_back(unit);
    }
  }
  return text;
}

// Collapses runs of spaces and removes them at both ends.
std::string NormalizeSpaces(const std::string &text) {
  std::string result;
  for (char c : text) {
    if (c == ' ' || c == '\n') {
      if (!result.empty() && result.back() != ' ') {
        result += ' ';
      }
    } else {
      result += c;
    }
  }
  while (!result.empty() && result.back() == ' ') {
    result.pop_back();
  }
  return result;
}

} // namespace

// Tests that the ToUnicode CMap of the glyphless font maps each 2 byte code
// to the same UTF-16 code unit with ranges which are allowed by the PDF
// standard (https://github.com/tesseract-ocr/tesseract/issues/4718).
TEST(PDFRendererTest, ToUnicodeRanges) {
  const std::string pdf = MakeEmptyPdf();
  ASSERT_NE(pdf.find("/ToUnicode 6 0 R"), std::string::npos);
  std::istringstream cmap(GetStream(pdf, 6));

  const unsigned kNumCodes = 0x10000;
  // A block must not have more than 100 ranges (Adobe Technical Note #5014).
  const int kMaxRangesPerBlock = 100;
  std::vector<long> unicode(kNumCodes, -1);
  int num_blocks = 0;
  std::string token;
  std::string previous;
  while (cmap >> token) {
    if (token == "beginbfrange") {
      num_blocks++;
      int num_ranges = 0;
      std::string first;
      std::string last;
      std::string destination;
      while (cmap >> first && first != "endbfrange") {
        ASSERT_TRUE(cmap >> last >> destination);
        num_ranges++;
        unsigned code1;
        unsigned code2;
        unsigned unicode1;
        ASSERT_TRUE(ParseCode(first, &code1)) << first;
        ASSERT_TRUE(ParseCode(last, &code2)) << last;
        ASSERT_TRUE(ParseCode(destination, &unicode1)) << destination;
        ASSERT_LE(code1, code2);
        const std::string range = first + " " + last + " " + destination;
        // Only the last byte of the code changes in a range.
        EXPECT_EQ(code1 >> 8, code2 >> 8) << range;
        // Only the last byte of the destination is incremented, so it must
        // not exceed 255 for the last code (ISO 32000-1, 9.10.3).
        EXPECT_LE((unicode1 & 0xFF) + (code2 - code1), 255U) << range;
        for (unsigned code = code1; code <= code2; code++) {
          EXPECT_EQ(unicode[code], -1) << "Code in more than one range: " << range;
          unicode[code] = unicode1 + (code - code1);
        }
      }
      EXPECT_EQ(first, "endbfrange");
      EXPECT_EQ(num_ranges, ParseNumber(previous));
      EXPECT_LE(num_ranges, kMaxRangesPerBlock);
    }
    previous = token;
  }
  EXPECT_GT(num_blocks, 0);
  unsigned num_wrong_codes = 0;
  for (unsigned code = 0; code < kNumCodes; code++) {
    if (unicode[code] != static_cast<long>(code)) {
      num_wrong_codes++;
    }
  }
  EXPECT_EQ(num_wrong_codes, 0U);
}

// Tests that each entry of the cross reference table gives the position of
// its object.
TEST(PDFRendererTest, CrossReferenceTable) {
  const std::string pdf = MakeEmptyPdf();
  const std::string startxref_key = "startxref\n";
  const std::string xref_key = "xref\n0 ";
  const size_t kEntrySize = 20;
  auto pos = pdf.rfind(startxref_key);
  ASSERT_NE(pos, std::string::npos);
  const long xref = ParseNumber(pdf, pos + startxref_key.size());
  ASSERT_GE(xref, 0);
  ASSERT_EQ(pdf.compare(xref, xref_key.size(), xref_key), 0);
  const long num_objects = ParseNumber(pdf, xref + xref_key.size());
  // The file has at least the 8 objects of the catalog, the pages and the font.
  ASSERT_GT(num_objects, 8);
  pos = pdf.find('\n', xref + xref_key.size());
  ASSERT_NE(pos, std::string::npos);
  pos++;
  ASSERT_LE(pos + num_objects * kEntrySize, pdf.size());
  EXPECT_EQ(pdf.substr(pos, kEntrySize), "0000000000 65535 f \n");
  for (long objnum = 1; objnum < num_objects; objnum++) {
    const std::string entry = pdf.substr(pos + objnum * kEntrySize, kEntrySize);
    EXPECT_EQ(entry.substr(10), " 00000 n \n") << "Object " << objnum;
    const long offset = ParseNumber(entry);
    ASSERT_GE(offset, 0) << "Object " << objnum;
    const std::string header = std::to_string(objnum) + " 0 obj\n";
    EXPECT_EQ(pdf.compare(offset, header.size(), header), 0) << "Object " << objnum;
  }
}

// Tests that combining marks have no width in the glyphless font, so that
// text extraction does not see a gap after them, and that letters keep the
// default width.
TEST(PDFRendererTest, CombiningMarksHaveNoWidth) {
  const std::string pdf = MakeEmptyPdf();
  const auto widths = GetFontWidths(pdf);
  auto width_of = [&widths](unsigned cid) {
    for (const auto &entry : widths) {
      if (entry.first == cid) {
        return entry.second;
      }
    }
    return -1L; // default width
  };
  EXPECT_EQ(width_of(0x0301), 0);  // combining acute accent
  EXPECT_EQ(width_of(0x05B7), 0);  // Hebrew point patah
  EXPECT_EQ(width_of(0x05BC), 0);  // Hebrew point dagesh
  EXPECT_EQ(width_of(0x064B), 0);  // Arabic fathatan
  EXPECT_EQ(width_of(0x0651), 0);  // Arabic shadda
  EXPECT_EQ(width_of(0x200C), 0);  // zero width non-joiner
  EXPECT_EQ(width_of(0x0041), -1); // Latin A
  EXPECT_EQ(width_of(0x05D0), -1); // Hebrew alef
  EXPECT_EQ(width_of(0x0627), -1); // Arabic alef
  EXPECT_EQ(width_of(0x0661), -1); // Arabic-Indic digit one

  // The widths must agree with the font program: characters without width
  // use a glyph without width (GID 2), all others the normal glyph (GID 1).
  const std::string cidtogidmap = GetStream(pdf, 5);
  ASSERT_EQ(cidtogidmap.size(), 2U << 16);
  auto gid_of = [&cidtogidmap](unsigned cid) {
    return (static_cast<unsigned char>(cidtogidmap[2 * cid]) << 8) |
           static_cast<unsigned char>(cidtogidmap[2 * cid + 1]);
  };
  for (const auto &entry : widths) {
    EXPECT_EQ(gid_of(entry.first), entry.second == 0 ? 2 : 1) << "CID " << entry.first;
  }
  EXPECT_EQ(gid_of(0x0041), 1);
  EXPECT_EQ(gid_of(0x05D0), 1);
}

// Tests that a bilevel image is not inverted in the PDF. The image data is
// either raster data from Leptonica, where 1 is black and which needs
// /Decode [1 0], or CCITT G4 data, which must not have it. Leptonica writes
// raster data if the name is that of a PNG file and G4 data for other names
// like stdin (https://github.com/tesseract-ocr/tesseract/issues/2059).
TEST(PDFRendererTest, BilevelImageIsNotInverted) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "eng");
  std::error_code ec;
  std::filesystem::create_directories(FLAGS_test_tmpdir, ec);
  const std::string outputbase =
      std::string(FLAGS_test_tmpdir) + "/pdfrenderer_bilevel_test";
  const std::string png = outputbase + ".png";
  // A white page with a black bar.
  Pix *pix = pixCreate(400, 200, 1);
  pixRasterop(pix, 100, 90, 200, 20, PIX_SET, nullptr, 0, 0);
  ASSERT_EQ(pixWrite(png.c_str(), pix, IFF_PNG), 0);

  TessBaseAPI api;
  ASSERT_EQ(api.Init(TESSDATA_DIR, "eng"), 0);
  for (const std::string &name : {png, std::string("stdin")}) {
    for (const int format : {IFF_PNG, IFF_UNKNOWN}) {
      pixSetInputFormat(pix, format);
      {
        TessPDFRenderer renderer(outputbase.c_str(), FLAGS_test_tmpdir);
        ASSERT_TRUE(renderer.BeginDocument("pdfrenderer_bilevel_test"));
        ASSERT_TRUE(
            api.ProcessPage(pix, 0, name.c_str(), nullptr, 0, &renderer));
        ASSERT_TRUE(renderer.EndDocument());
      }
      std::ifstream input(outputbase + ".pdf", std::ios::in | std::ios::binary);
      const std::string pdf(std::istreambuf_iterator<char>(input), {});
      const auto pos = pdf.find("/Subtype /Image");
      ASSERT_NE(pos, std::string::npos);
      const std::string image =
          pdf.substr(pos, pdf.find("stream\n", pos) - pos);
      EXPECT_NE(image.find("/BitsPerComponent 1\n"), std::string::npos)
          << image;
      const bool is_raster = image.find("/FlateDecode") != std::string::npos;
      const bool is_g4 = image.find("/CCITTFaxDecode") != std::string::npos;
      EXPECT_NE(is_raster, is_g4) << image;
      const bool has_decode = image.find("/Decode [1 0]") != std::string::npos;
      EXPECT_EQ(has_decode, is_raster)
          << name << ", input format " << format << "\n"
          << image;
    }
  }
  pixDestroy(&pix);
}

// Recognizes an image and writes it as a text-only PDF. Returns the
// recognized text lines (without directional marks) and, for each text line
// of the PDF, its characters in the order of the content stream. Fails if a
// text matrix is reflected.
static void RenderRightToLeft(const char *image, const char *language,
                              std::vector<std::string> *lines,
                              std::vector<std::vector<char32>> *pdf_lines,
                              bool logical_order = false) {
  TessBaseAPI api;
  ASSERT_EQ(api.Init(TESSDATA_DIR, language), 0);
  if (logical_order) {
    ASSERT_TRUE(api.SetVariable("pdf_rtl_logical_order", "1"));
  }
  Pix *src = pixRead((std::string(TESTING_DIR) + "/" + image).c_str());
  ASSERT_NE(src, nullptr);
  api.SetImage(src);
  pixDestroy(&src);
  ASSERT_EQ(api.Recognize(nullptr), 0);
  {
    std::unique_ptr<ResultIterator> it(api.GetIterator());
    ASSERT_NE(it, nullptr);
    ASSERT_FALSE(it->ParagraphIsLtr());
    do {
      std::unique_ptr<char[]> text(it->GetUTF8Text(RIL_TEXTLINE));
      std::vector<char32> line;
      for (char32 code : UNICHAR::UTF8ToUTF32(text.get())) {
        if (code != 0x200E && code != 0x200F) { // directional marks
          line.push_back(code);
        }
      }
      lines->push_back(NormalizeSpaces(UNICHAR::UTF32ToUTF8(line)));
    } while (it->Next(RIL_TEXTLINE));
  }

  std::error_code ec;
  std::filesystem::create_directories(FLAGS_test_tmpdir, ec);
  const std::string outputbase = std::string(FLAGS_test_tmpdir) + "/pdfrenderer_rtl_test";
  {
    TessPDFRenderer renderer(outputbase.c_str(), FLAGS_test_tmpdir, true);
    ASSERT_TRUE(renderer.BeginDocument("pdfrenderer_rtl_test"));
    ASSERT_TRUE(renderer.AddImage(&api));
    ASSERT_TRUE(renderer.EndDocument());
  }
  std::ifstream input(outputbase + ".pdf", std::ios::in | std::ios::binary);
  const std::string pdf(std::istreambuf_iterator<char>(input), {});
  const auto contents = pdf.find("/Contents ");
  ASSERT_NE(contents, std::string::npos);
  std::istringstream tokens(GetStream(pdf, ParseNumber(pdf, contents + 10)));

  // A text line starts with a new text matrix (Tm) or a move (Td) to
  // another line; the words of a line are on its baseline.
  std::vector<std::string> operands;
  std::vector<char32> pdf_line;
  auto end_line = [&pdf_line, pdf_lines]() {
    if (!pdf_line.empty()) {
      pdf_lines->push_back(pdf_line);
      pdf_line.clear();
    }
  };
  std::string token;
  while (tokens >> token) {
    if (token == "Tm") {
      ASSERT_GE(operands.size(), 6U);
      // Only the old layout reflects the text matrix of right-to-left words
      if (!logical_order) {
        EXPECT_GT(std::stod(operands[operands.size() - 6]), 0) << "Reflected text matrix";
      }
      end_line();
    } else if (token == "Td") {
      ASSERT_GE(operands.size(), 2U);
      if (std::abs(std::stod(operands.back())) > 0.5) {
        end_line();
      }
    } else if (token == "ET") {
      end_line();
    } else if (token.size() > 2 && token.front() == '<' && token.back() == '>') {
      const auto text = DecodeUtf16(token.substr(1, token.size() - 2));
      pdf_line.insert(pdf_line.end(), text.begin(), text.end());
    }
    operands.push_back(token);
  }
  end_line();
}

// Tests that right-to-left text is written in visual order with a text
// matrix which is not reflected, which is how PDF viewers expect it for
// search and copy and paste (https://github.com/tesseract-ocr/tesseract/issues/238).
// The Hebrew test page has only right-to-left text and neutral characters,
// so the characters of each line read backwards must give the recognized line.
TEST(PDFRendererTest, RightToLeftTextInVisualOrder) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "heb");
  std::vector<std::string> lines;
  std::vector<std::vector<char32>> pdf_lines;
  ASSERT_NO_FATAL_FAILURE(RenderRightToLeft("hebrew.png", "heb", &lines, &pdf_lines));
  ASSERT_GT(lines.size(), 3U);
  std::vector<std::string> logical_lines;
  for (const auto &visual : pdf_lines) {
    const std::vector<char32> logical(visual.rbegin(), visual.rend());
    logical_lines.push_back(NormalizeSpaces(UNICHAR::UTF32ToUTF8(logical)));
  }
  EXPECT_EQ(logical_lines, lines);
}

// Tests that pdf_rtl_logical_order writes the old layout: right-to-left words
// in reading order with a reflected text matrix, so that the characters of
// each line in the order of the content stream give the recognized line.
TEST(PDFRendererTest, RightToLeftTextInLogicalOrder) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "heb");
  std::vector<std::string> lines;
  std::vector<std::vector<char32>> pdf_lines;
  ASSERT_NO_FATAL_FAILURE(RenderRightToLeft("hebrew.png", "heb", &lines, &pdf_lines, true));
  ASSERT_GT(lines.size(), 3U);
  std::vector<std::string> logical_lines;
  for (const auto &text : pdf_lines) {
    std::vector<char32> codes;
    for (char32 code : text) {
      if (code != 0x200E && code != 0x200F) { // directional marks
        codes.push_back(code);
      }
    }
    logical_lines.push_back(NormalizeSpaces(UNICHAR::UTF32ToUTF8(codes)));
  }
  EXPECT_EQ(logical_lines, lines);
}

// Tests that numbers in right-to-left text keep their left-to-right order in
// the text layer (Unicode Bidirectional Algorithm), unlike the letters.
TEST(PDFRendererTest, NumbersInRightToLeftText) {
  REQUIRE_TRAINEDDATA(TESSDATA_DIR, "heb");
  std::vector<std::string> lines;
  std::vector<std::vector<char32>> pdf_lines;
  ASSERT_NO_FATAL_FAILURE(RenderRightToLeft("hebtypo.jpg", "heb", &lines, &pdf_lines));
  ASSERT_EQ(pdf_lines.size(), lines.size());
  int num_numbers = 0;
  for (size_t i = 0; i < lines.size(); i++) {
    const std::string visual = UNICHAR::UTF32ToUTF8(pdf_lines[i]);
    const std::string &line = lines[i];
    for (size_t pos = 0; pos < line.size();) {
      if (!isdigit(static_cast<unsigned char>(line[pos]))) {
        pos++;
        continue;
      }
      size_t end = pos;
      while (end < line.size() && isdigit(static_cast<unsigned char>(line[end]))) {
        end++;
      }
      const std::string number = line.substr(pos, end - pos);
      if (number.size() > 1 && !std::equal(number.begin(), number.end(), number.rbegin())) {
        num_numbers++;
        EXPECT_NE(visual.find(number), std::string::npos) << number << " in line " << i;
      }
      pos = end;
    }
  }
  EXPECT_GT(num_numbers, 3);
}

// Returns the characters of the word at [start, start + length) of a line in
// visual order, as the PDF renderer writes them: the bidi levels come from
// the whole line.
static std::u32string WordInLine(const std::u32string &line, size_t start, size_t length,
                                 bool rtl) {
  std::vector<BidiType> types;
  for (char32_t c : line) {
    types.push_back(GetBidiType(c));
  }
  const std::vector<int> levels = BidiLevels(types, rtl);
  const std::vector<int> order =
      VisualOrder(std::vector<int>(levels.begin() + start, levels.begin() + start + length));
  std::u32string word;
  for (int i : order) {
    word += line[start + i];
  }
  return word;
}

// Punctuation and spaces between two words get their direction from both.
TEST(PDFRendererTest, NeutralsBetweenWords) {
  // "Hello, World" in a right-to-left paragraph: the comma and the space are
  // on the right of "Hello".
  const std::u32string hebrew = U"\u05e9\u05dc\u05d5\u05dd Hello, World \u05e2\u05d5\u05dc\u05dd";
  EXPECT_EQ(WordInLine(hebrew, 5, 7, true), U"Hello, ");
  // "Hello, " followed by right-to-left text: the space is on the left.
  EXPECT_EQ(WordInLine(U"Hello, \u05e9\u05dc\u05d5\u05dd", 0, 7, true), U" ,Hello");
  // Two right-to-left words in a left-to-right paragraph: the comma and the
  // space are between them, on the left of the first word.
  const std::u32string latin = U"abc \u05e9\u05dc\u05d5\u05dd, \u05e2\u05d5\u05dc\u05dd def";
  EXPECT_EQ(WordInLine(latin, 4, 6, false), U" ,\u05dd\u05d5\u05dc\u05e9");
  EXPECT_EQ(WordInLine(latin, 10, 5, false), U"\u05dd\u05dc\u05d5\u05e2 ");
}

// A number after Arabic letters is an Arabic number (rule W2), also as a
// word of its own.
TEST(PDFRendererTest, NumbersAfterArabicWords) {
  const std::u32string marhaba = U"\u0645\u0631\u062d\u0628\u0627 ";
  EXPECT_EQ(WordInLine(marhaba + U"50% x", 6, 4, true), U" %50");
  EXPECT_EQ(WordInLine(marhaba + U"\u06f5\u06f0\u066a x", 6, 4, true), U" \u066a\u06f5\u06f0");
  EXPECT_EQ(WordInLine(marhaba + U"20-21 x", 6, 6, true), U" 21-20");
  // A number of its own after left-to-right text stays as it is.
  EXPECT_EQ(WordInLine(U"abc 50% x", 4, 4, true), U"50% ");
}

} // namespace tesseract
