// File:        pdf_bidi.h
// Description: Bidirectional text for the PDF text layer
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#ifndef TESSERACT_API_PDF_BIDI_H_
#define TESSERACT_API_PDF_BIDI_H_

#include <tesseract/unichar.h> // for char32

#include <algorithm> // for std::upper_bound, std::reverse, std::fill
#include <cstdint>
#include <iterator> // for std::begin, std::end
#include <vector>

namespace tesseract {

// Bidi character types of UAX #9 which are needed for recognized text.
enum BidiType : uint8_t { kL, kR, kAL, kEN, kES, kET, kAN, kCS, kNSM, kBN, kWS, kON };

struct BidiRange {
  char32 lo, hi;
  BidiType type;
};

// Sorted, non-overlapping ranges of the characters whose bidi type is not L,
// generated from the Unicode Character Database (16.0.0) for the BMP and the
// supplementary right-to-left blocks. The types S and B are listed as WS, the
// explicit formatting characters as BN. Nonspacing marks are listed as NSM in
// the blocks of combining diacritical marks and of the right-to-left scripts
// (U+0300-036F, 0483-0489, 0591-08FF, 1AB0-1AFF, 1DC0-1DFF, 20D0-20FF, FB1E,
// FE00-FE0F, FE20-FE2F, 10800-10FFF, 1E800-1EFFF). Elsewhere (e.g. Indic
// scripts) they are listed as L, which gives the same order, because rule W1
// gives a mark the type of the character before it, but such marks keep the
// width of other characters in the text layer.
// clang-format off
inline constexpr BidiRange kBidiRanges[] = {
    {0x0000, 0x0008, kBN}, {0x0009, 0x000D, kWS}, {0x000E, 0x001B, kBN}, {0x001C, 0x0020, kWS},
    {0x0021, 0x0022, kON}, {0x0023, 0x0025, kET}, {0x0026, 0x002A, kON}, {0x002B, 0x002B, kES},
    {0x002C, 0x002C, kCS}, {0x002D, 0x002D, kES}, {0x002E, 0x002F, kCS}, {0x0030, 0x0039, kEN},
    {0x003A, 0x003A, kCS}, {0x003B, 0x0040, kON}, {0x005B, 0x0060, kON}, {0x007B, 0x007E, kON},
    {0x007F, 0x0084, kBN}, {0x0085, 0x0085, kWS}, {0x0086, 0x009F, kBN}, {0x00A0, 0x00A0, kCS},
    {0x00A1, 0x00A1, kON}, {0x00A2, 0x00A5, kET}, {0x00A6, 0x00A9, kON}, {0x00AB, 0x00AC, kON},
    {0x00AD, 0x00AD, kBN}, {0x00AE, 0x00AF, kON}, {0x00B0, 0x00B1, kET}, {0x00B2, 0x00B3, kEN},
    {0x00B4, 0x00B4, kON}, {0x00B6, 0x00B8, kON}, {0x00B9, 0x00B9, kEN}, {0x00BB, 0x00BF, kON},
    {0x00D7, 0x00D7, kON}, {0x00F7, 0x00F7, kON}, {0x02B9, 0x02BA, kON}, {0x02C2, 0x02CF, kON},
    {0x02D2, 0x02DF, kON}, {0x02E5, 0x02ED, kON}, {0x02EF, 0x02FF, kON}, {0x0300, 0x036F, kNSM},
    {0x0374, 0x0375, kON}, {0x037E, 0x037E, kON}, {0x0384, 0x0385, kON}, {0x0387, 0x0387, kON},
    {0x03F6, 0x03F6, kON}, {0x0483, 0x0489, kNSM}, {0x058A, 0x058A, kON}, {0x058D, 0x058E, kON},
    {0x058F, 0x058F, kET}, {0x0591, 0x05BD, kNSM}, {0x05BE, 0x05BE, kR}, {0x05BF, 0x05BF, kNSM},
    {0x05C0, 0x05C0, kR}, {0x05C1, 0x05C2, kNSM}, {0x05C3, 0x05C3, kR}, {0x05C4, 0x05C5, kNSM},
    {0x05C6, 0x05C6, kR}, {0x05C7, 0x05C7, kNSM}, {0x05D0, 0x05EA, kR}, {0x05EF, 0x05F4, kR},
    {0x0600, 0x0605, kAN}, {0x0606, 0x0607, kON}, {0x0608, 0x0608, kAL}, {0x0609, 0x060A, kET},
    {0x060B, 0x060B, kAL}, {0x060C, 0x060C, kCS}, {0x060D, 0x060D, kAL}, {0x060E, 0x060F, kON},
    {0x0610, 0x061A, kNSM}, {0x061B, 0x064A, kAL}, {0x064B, 0x065F, kNSM}, {0x0660, 0x0669, kAN},
    {0x066A, 0x066A, kET}, {0x066B, 0x066C, kAN}, {0x066D, 0x066F, kAL}, {0x0670, 0x0670, kNSM},
    {0x0671, 0x06D5, kAL}, {0x06D6, 0x06DC, kNSM}, {0x06DD, 0x06DD, kAN}, {0x06DE, 0x06DE, kON},
    {0x06DF, 0x06E4, kNSM}, {0x06E5, 0x06E6, kAL}, {0x06E7, 0x06E8, kNSM}, {0x06E9, 0x06E9, kON},
    {0x06EA, 0x06ED, kNSM}, {0x06EE, 0x06EF, kAL}, {0x06F0, 0x06F9, kEN}, {0x06FA, 0x070D, kAL},
    {0x070F, 0x0710, kAL}, {0x0711, 0x0711, kNSM}, {0x0712, 0x072F, kAL}, {0x0730, 0x074A, kNSM},
    {0x074D, 0x07A5, kAL}, {0x07A6, 0x07B0, kNSM}, {0x07B1, 0x07B1, kAL}, {0x07C0, 0x07EA, kR},
    {0x07EB, 0x07F3, kNSM}, {0x07F4, 0x07F5, kR}, {0x07F6, 0x07F9, kON}, {0x07FA, 0x07FA, kR},
    {0x07FD, 0x07FD, kNSM}, {0x07FE, 0x0815, kR}, {0x0816, 0x0819, kNSM}, {0x081A, 0x081A, kR},
    {0x081B, 0x0823, kNSM}, {0x0824, 0x0824, kR}, {0x0825, 0x0827, kNSM}, {0x0828, 0x0828, kR},
    {0x0829, 0x082D, kNSM}, {0x0830, 0x083E, kR}, {0x0840, 0x0858, kR}, {0x0859, 0x085B, kNSM},
    {0x085E, 0x085E, kR}, {0x0860, 0x086A, kAL}, {0x0870, 0x088E, kAL}, {0x0890, 0x0891, kAN},
    {0x0897, 0x089F, kNSM}, {0x08A0, 0x08C9, kAL}, {0x08CA, 0x08E1, kNSM}, {0x08E2, 0x08E2, kAN},
    {0x08E3, 0x08FF, kNSM}, {0x09F2, 0x09F3, kET}, {0x09FB, 0x09FB, kET}, {0x0AF1, 0x0AF1, kET},
    {0x0BF3, 0x0BF8, kON}, {0x0BF9, 0x0BF9, kET}, {0x0BFA, 0x0BFA, kON}, {0x0C78, 0x0C7E, kON},
    {0x0E3F, 0x0E3F, kET}, {0x0F3A, 0x0F3D, kON}, {0x1390, 0x1399, kON}, {0x1400, 0x1400, kON},
    {0x1680, 0x1680, kWS}, {0x169B, 0x169C, kON}, {0x17DB, 0x17DB, kET}, {0x17F0, 0x17F9, kON},
    {0x1800, 0x180A, kON}, {0x180E, 0x180E, kBN}, {0x1940, 0x1940, kON}, {0x1944, 0x1945, kON},
    {0x19DE, 0x19FF, kON}, {0x1AB0, 0x1ACE, kNSM}, {0x1DC0, 0x1DFF, kNSM}, {0x1FBD, 0x1FBD, kON},
    {0x1FBF, 0x1FC1, kON}, {0x1FCD, 0x1FCF, kON}, {0x1FDD, 0x1FDF, kON}, {0x1FED, 0x1FEF, kON},
    {0x1FFD, 0x1FFE, kON}, {0x2000, 0x200A, kWS}, {0x200B, 0x200D, kBN}, {0x200F, 0x200F, kR},
    {0x2010, 0x2027, kON}, {0x2028, 0x2029, kWS}, {0x202A, 0x202E, kBN}, {0x202F, 0x202F, kCS},
    {0x2030, 0x2034, kET}, {0x2035, 0x2043, kON}, {0x2044, 0x2044, kCS}, {0x2045, 0x205E, kON},
    {0x205F, 0x205F, kWS}, {0x2060, 0x2064, kBN}, {0x2066, 0x206F, kBN}, {0x2070, 0x2070, kEN},
    {0x2074, 0x2079, kEN}, {0x207A, 0x207B, kES}, {0x207C, 0x207E, kON}, {0x2080, 0x2089, kEN},
    {0x208A, 0x208B, kES}, {0x208C, 0x208E, kON}, {0x20A0, 0x20C0, kET}, {0x20D0, 0x20F0, kNSM},
    {0x2100, 0x2101, kON}, {0x2103, 0x2106, kON}, {0x2108, 0x2109, kON}, {0x2114, 0x2114, kON},
    {0x2116, 0x2118, kON}, {0x211E, 0x2123, kON}, {0x2125, 0x2125, kON}, {0x2127, 0x2127, kON},
    {0x2129, 0x2129, kON}, {0x212E, 0x212E, kET}, {0x213A, 0x213B, kON}, {0x2140, 0x2144, kON},
    {0x214A, 0x214D, kON}, {0x2150, 0x215F, kON}, {0x2189, 0x218B, kON}, {0x2190, 0x2211, kON},
    {0x2212, 0x2212, kES}, {0x2213, 0x2213, kET}, {0x2214, 0x2335, kON}, {0x237B, 0x2394, kON},
    {0x2396, 0x2429, kON}, {0x2440, 0x244A, kON}, {0x2460, 0x2487, kON}, {0x2488, 0x249B, kEN},
    {0x24EA, 0x26AB, kON}, {0x26AD, 0x27FF, kON}, {0x2900, 0x2B73, kON}, {0x2B76, 0x2B95, kON},
    {0x2B97, 0x2BFF, kON}, {0x2CE5, 0x2CEA, kON}, {0x2CF9, 0x2CFF, kON}, {0x2E00, 0x2E5D, kON},
    {0x2E80, 0x2E99, kON}, {0x2E9B, 0x2EF3, kON}, {0x2F00, 0x2FD5, kON}, {0x2FF0, 0x2FFF, kON},
    {0x3000, 0x3000, kWS}, {0x3001, 0x3004, kON}, {0x3008, 0x3020, kON}, {0x3030, 0x3030, kON},
    {0x3036, 0x3037, kON}, {0x303D, 0x303F, kON}, {0x309B, 0x309C, kON}, {0x30A0, 0x30A0, kON},
    {0x30FB, 0x30FB, kON}, {0x31C0, 0x31E5, kON}, {0x31EF, 0x31EF, kON}, {0x321D, 0x321E, kON},
    {0x3250, 0x325F, kON}, {0x327C, 0x327E, kON}, {0x32B1, 0x32BF, kON}, {0x32CC, 0x32CF, kON},
    {0x3377, 0x337A, kON}, {0x33DE, 0x33DF, kON}, {0x33FF, 0x33FF, kON}, {0x4DC0, 0x4DFF, kON},
    {0xA490, 0xA4C6, kON}, {0xA60D, 0xA60F, kON}, {0xA673, 0xA673, kON}, {0xA67E, 0xA67F, kON},
    {0xA700, 0xA721, kON}, {0xA788, 0xA788, kON}, {0xA828, 0xA82B, kON}, {0xA838, 0xA839, kET},
    {0xA874, 0xA877, kON}, {0xAB6A, 0xAB6B, kON}, {0xFB1D, 0xFB1D, kR}, {0xFB1E, 0xFB1E, kNSM},
    {0xFB1F, 0xFB28, kR}, {0xFB29, 0xFB29, kES}, {0xFB2A, 0xFB36, kR}, {0xFB38, 0xFB3C, kR},
    {0xFB3E, 0xFB3E, kR}, {0xFB40, 0xFB41, kR}, {0xFB43, 0xFB44, kR}, {0xFB46, 0xFB4F, kR},
    {0xFB50, 0xFBC2, kAL}, {0xFBD3, 0xFD3D, kAL}, {0xFD3E, 0xFD4F, kON}, {0xFD50, 0xFD8F, kAL},
    {0xFD92, 0xFDC7, kAL}, {0xFDCF, 0xFDCF, kON}, {0xFDF0, 0xFDFC, kAL}, {0xFDFD, 0xFDFF, kON},
    {0xFE00, 0xFE0F, kNSM}, {0xFE10, 0xFE19, kON}, {0xFE20, 0xFE2F, kNSM}, {0xFE30, 0xFE4F, kON},
    {0xFE50, 0xFE50, kCS}, {0xFE51, 0xFE51, kON}, {0xFE52, 0xFE52, kCS}, {0xFE54, 0xFE54, kON},
    {0xFE55, 0xFE55, kCS}, {0xFE56, 0xFE5E, kON}, {0xFE5F, 0xFE5F, kET}, {0xFE60, 0xFE61, kON},
    {0xFE62, 0xFE63, kES}, {0xFE64, 0xFE66, kON}, {0xFE68, 0xFE68, kON}, {0xFE69, 0xFE6A, kET},
    {0xFE6B, 0xFE6B, kON}, {0xFE70, 0xFE74, kAL}, {0xFE76, 0xFEFC, kAL}, {0xFEFF, 0xFEFF, kBN},
    {0xFF01, 0xFF02, kON}, {0xFF03, 0xFF05, kET}, {0xFF06, 0xFF0A, kON}, {0xFF0B, 0xFF0B, kES},
    {0xFF0C, 0xFF0C, kCS}, {0xFF0D, 0xFF0D, kES}, {0xFF0E, 0xFF0F, kCS}, {0xFF10, 0xFF19, kEN},
    {0xFF1A, 0xFF1A, kCS}, {0xFF1B, 0xFF20, kON}, {0xFF3B, 0xFF40, kON}, {0xFF5B, 0xFF65, kON},
    {0xFFE0, 0xFFE1, kET}, {0xFFE2, 0xFFE4, kON}, {0xFFE5, 0xFFE6, kET}, {0xFFE8, 0xFFEE, kON},
    {0xFFF9, 0xFFFD, kON}, {0x10800, 0x10805, kR}, {0x10808, 0x10808, kR}, {0x1080A, 0x10835, kR},
    {0x10837, 0x10838, kR}, {0x1083C, 0x1083C, kR}, {0x1083F, 0x10855, kR}, {0x10857, 0x1089E, kR},
    {0x108A7, 0x108AF, kR}, {0x108E0, 0x108F2, kR}, {0x108F4, 0x108F5, kR}, {0x108FB, 0x1091B, kR},
    {0x1091F, 0x1091F, kON}, {0x10920, 0x10939, kR}, {0x1093F, 0x1093F, kR}, {0x10980, 0x109B7, kR},
    {0x109BC, 0x109CF, kR}, {0x109D2, 0x10A00, kR}, {0x10A01, 0x10A03, kNSM},
    {0x10A05, 0x10A06, kNSM}, {0x10A0C, 0x10A0F, kNSM}, {0x10A10, 0x10A13, kR},
    {0x10A15, 0x10A17, kR}, {0x10A19, 0x10A35, kR}, {0x10A38, 0x10A3A, kNSM},
    {0x10A3F, 0x10A3F, kNSM}, {0x10A40, 0x10A48, kR}, {0x10A50, 0x10A58, kR},
    {0x10A60, 0x10A9F, kR}, {0x10AC0, 0x10AE4, kR}, {0x10AE5, 0x10AE6, kNSM},
    {0x10AEB, 0x10AF6, kR}, {0x10B00, 0x10B35, kR}, {0x10B39, 0x10B3F, kON}, {0x10B40, 0x10B55, kR},
    {0x10B58, 0x10B72, kR}, {0x10B78, 0x10B91, kR}, {0x10B99, 0x10B9C, kR}, {0x10BA9, 0x10BAF, kR},
    {0x10C00, 0x10C48, kR}, {0x10C80, 0x10CB2, kR}, {0x10CC0, 0x10CF2, kR}, {0x10CFA, 0x10CFF, kR},
    {0x10D00, 0x10D23, kAL}, {0x10D24, 0x10D27, kNSM}, {0x10D30, 0x10D39, kAN},
    {0x10D40, 0x10D49, kAN}, {0x10D4A, 0x10D65, kR}, {0x10D69, 0x10D6D, kNSM},
    {0x10D6E, 0x10D6E, kON}, {0x10D6F, 0x10D85, kR}, {0x10D8E, 0x10D8F, kR},
    {0x10E60, 0x10E7E, kAN}, {0x10E80, 0x10EA9, kR}, {0x10EAB, 0x10EAC, kNSM},
    {0x10EAD, 0x10EAD, kR}, {0x10EB0, 0x10EB1, kR}, {0x10EC2, 0x10EC4, kAL},
    {0x10EFC, 0x10EFF, kNSM}, {0x10F00, 0x10F27, kR}, {0x10F30, 0x10F45, kAL},
    {0x10F46, 0x10F50, kNSM}, {0x10F51, 0x10F59, kAL}, {0x10F70, 0x10F81, kR},
    {0x10F82, 0x10F85, kNSM}, {0x10F86, 0x10F89, kR}, {0x10FB0, 0x10FCB, kR},
    {0x10FE0, 0x10FF6, kR}, {0x1E800, 0x1E8C4, kR}, {0x1E8C7, 0x1E8CF, kR},
    {0x1E8D0, 0x1E8D6, kNSM}, {0x1E900, 0x1E943, kR}, {0x1E944, 0x1E94A, kNSM},
    {0x1E94B, 0x1E94B, kR}, {0x1E950, 0x1E959, kR}, {0x1E95E, 0x1E95F, kR}, {0x1EC71, 0x1ECB4, kAL},
    {0x1ED01, 0x1ED3D, kAL}, {0x1EE00, 0x1EE03, kAL}, {0x1EE05, 0x1EE1F, kAL},
    {0x1EE21, 0x1EE22, kAL}, {0x1EE24, 0x1EE24, kAL}, {0x1EE27, 0x1EE27, kAL},
    {0x1EE29, 0x1EE32, kAL}, {0x1EE34, 0x1EE37, kAL}, {0x1EE39, 0x1EE39, kAL},
    {0x1EE3B, 0x1EE3B, kAL}, {0x1EE42, 0x1EE42, kAL}, {0x1EE47, 0x1EE47, kAL},
    {0x1EE49, 0x1EE49, kAL}, {0x1EE4B, 0x1EE4B, kAL}, {0x1EE4D, 0x1EE4F, kAL},
    {0x1EE51, 0x1EE52, kAL}, {0x1EE54, 0x1EE54, kAL}, {0x1EE57, 0x1EE57, kAL},
    {0x1EE59, 0x1EE59, kAL}, {0x1EE5B, 0x1EE5B, kAL}, {0x1EE5D, 0x1EE5D, kAL},
    {0x1EE5F, 0x1EE5F, kAL}, {0x1EE61, 0x1EE62, kAL}, {0x1EE64, 0x1EE64, kAL},
    {0x1EE67, 0x1EE6A, kAL}, {0x1EE6C, 0x1EE72, kAL}, {0x1EE74, 0x1EE77, kAL},
    {0x1EE79, 0x1EE7C, kAL}, {0x1EE7E, 0x1EE7E, kAL}, {0x1EE80, 0x1EE89, kAL},
    {0x1EE8B, 0x1EE9B, kAL}, {0x1EEA1, 0x1EEA3, kAL}, {0x1EEA5, 0x1EEA9, kAL},
    {0x1EEAB, 0x1EEBB, kAL}, {0x1EEF0, 0x1EEF1, kON},
};
// clang-format on

inline BidiType GetBidiType(char32 c) {
  const auto *end = std::end(kBidiRanges);
  const auto *r = std::upper_bound(std::begin(kBidiRanges), end, c,
                                   [](char32 v, const BidiRange &range) { return v < range.lo; });
  if (r != std::begin(kBidiRanges) && c <= (r - 1)->hi) {
    return (r - 1)->type;
  }
  return kL;
}

// Strong direction of a resolved type for rule N1 (numbers count as R).
inline BidiType StrongOf(BidiType t) {
  return t == kL ? kL : kR;
}

// Returns the embedding levels of the characters of a line, given as their
// bidi types in reading order, in a paragraph of the given direction. This is
// the Unicode Bidirectional Algorithm (UAX #9), rules W1-W7, N1-N2, I1-I2 and
// L1 (whitespace at the end of the line). A recognized line has no explicit
// embeddings. The bracket pair rule N0 is not applied: it would change words
// like "f(x)" in a right-to-left paragraph, but pdf.js does not apply it
// either, so without N0 such words come back unchanged there.
inline std::vector<int> BidiLevels(std::vector<BidiType> t, bool rtl) {
  const int n = t.size();
  const BidiType sos = rtl ? kR : kL;
  // L1 below needs the whitespace at the end of the line.
  int trailing_ws = n;
  while (trailing_ws > 0 && (t[trailing_ws - 1] == kWS || t[trailing_ws - 1] == kBN)) {
    --trailing_ws;
  }
  // W1: a mark (or a format character) gets the type of the character before.
  for (int i = 0; i < n; ++i) {
    if (t[i] == kNSM || t[i] == kBN) {
      t[i] = i == 0 ? sos : t[i - 1];
    }
  }
  // W2: a European number after Arabic letters is an Arabic number.
  // W3: Arabic letters are R.
  BidiType last_strong = sos;
  for (int i = 0; i < n; ++i) {
    if (t[i] == kL || t[i] == kR || t[i] == kAL) {
      last_strong = t[i];
    } else if (t[i] == kEN && last_strong == kAL) {
      t[i] = kAN;
    }
  }
  for (auto &type : t) {
    if (type == kAL) {
      type = kR;
    }
  }
  // W4: a single separator between two numbers of the same kind joins them.
  for (int i = 1; i + 1 < n; ++i) {
    if (t[i - 1] == kEN && t[i + 1] == kEN && (t[i] == kES || t[i] == kCS)) {
      t[i] = kEN;
    } else if (t[i - 1] == kAN && t[i + 1] == kAN && t[i] == kCS) {
      t[i] = kAN;
    }
  }
  // W5: terminators next to a European number become part of it.
  for (int i = 0; i < n;) {
    if (t[i] != kET) {
      ++i;
      continue;
    }
    int j = i;
    while (j < n && t[j] == kET) {
      ++j;
    }
    if ((i > 0 && t[i - 1] == kEN) || (j < n && t[j] == kEN)) {
      std::fill(t.begin() + i, t.begin() + j, kEN);
    }
    i = j;
  }
  // W6: other separators and terminators are neutral.
  // W7: a European number after left-to-right text is L.
  last_strong = sos;
  for (int i = 0; i < n; ++i) {
    if (t[i] == kES || t[i] == kET || t[i] == kCS) {
      t[i] = kON;
    } else if (t[i] == kL || t[i] == kR) {
      last_strong = t[i];
    } else if (t[i] == kEN && last_strong == kL) {
      t[i] = kL;
    }
  }
  // N1, N2: neutrals between text of the same direction get that direction,
  // other neutrals the paragraph direction.
  for (int i = 0; i < n;) {
    if (t[i] != kWS && t[i] != kON) {
      ++i;
      continue;
    }
    int j = i;
    while (j < n && (t[j] == kWS || t[j] == kON)) {
      ++j;
    }
    const BidiType before = i == 0 ? sos : StrongOf(t[i - 1]);
    const BidiType after = j == n ? sos : StrongOf(t[j]);
    std::fill(t.begin() + i, t.begin() + j, before == after ? before : sos);
    i = j;
  }
  // I1, I2: embedding levels.
  std::vector<int> level(n);
  for (int i = 0; i < n; ++i) {
    if (rtl) {
      level[i] = t[i] == kR ? 1 : 2;
    } else {
      level[i] = t[i] == kR ? 1 : (t[i] == kEN || t[i] == kAN) ? 2 : 0;
    }
  }
  // L1: whitespace at the end of the line gets the paragraph level.
  std::fill(level.begin() + trailing_ws, level.end(), rtl ? 1 : 0);
  return level;
}

// Returns the left-to-right (visual) order of characters with the given
// embedding levels, as indices into them: rule L2 of UAX #9, which reverses,
// from the highest level down to the lowest odd level, every run of
// characters at that level or higher. For the characters of one word of a
// line this gives their order in the word, because they are a contiguous
// part of the line.
inline std::vector<int> VisualOrder(const std::vector<int> &level) {
  const int n = level.size();
  std::vector<int> order(n);
  for (int i = 0; i < n; ++i) {
    order[i] = i;
  }
  const int max_level = n == 0 ? 0 : *std::max_element(level.begin(), level.end());
  for (int k = max_level; k >= 1; --k) {
    for (int i = 0; i < n;) {
      if (level[order[i]] < k) {
        ++i;
        continue;
      }
      int j = i;
      while (j < n && level[order[j]] >= k) {
        ++j;
      }
      std::reverse(order.begin() + i, order.begin() + j);
      i = j;
    }
  }
  return order;
}

} // namespace tesseract

#endif // TESSERACT_API_PDF_BIDI_H_
