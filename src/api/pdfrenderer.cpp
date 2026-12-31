///////////////////////////////////////////////////////////////////////
// File:        pdfrenderer.cpp
// Description: PDF rendering interface to inject into TessBaseAPI
//
// (C) Copyright 2011, Google Inc.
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

// Include automatically generated configuration file if running autoconf.
#ifdef HAVE_CONFIG_H
#  include "config_auto.h"
#endif

#include "pdf_ttf.h"
#include "tprintf.h"
#include "helpers.h" // for Swap, copy_string
#include "image.h"   // for Leptonica (lept_free, ...)

#include <tesseract/baseapi.h>
#include <tesseract/publictypes.h> // for PTIsTextType()
#include <tesseract/renderer.h>
#include <algorithm> // for std::min
#include <cmath>
#include <cstring>
#include <fstream>   // for std::ifstream
#include <iterator>  // for std::begin, std::end
#include <locale>    // for std::locale::classic
#include <memory>    // std::unique_ptr
#include <sstream>   // for std::stringstream
#include <string_view>
#include <vector>

using namespace std::literals;

#ifndef NDEBUG
#define DEBUG_PDF
#endif
#ifdef DEBUG_PDF
#define NO_PDF_COMPRESSION
#endif

/*

Design notes from Ken Sharp, with light editing.

We think one solution is a font with a single glyph (.notdef) and a
CIDToGIDMap which maps all the CIDs to 0. That map would then be
stored as a stream in the PDF file, and when flat compressed should
be pretty small. The font, of course, will be approximately the same
size as the one you currently use.

I'm working on such a font now, the CIDToGIDMap is trivial, you just
create a stream object which contains 128k bytes (2 bytes per possible
CID and your CIDs range from 0 to 65535) and where you currently have
"/CIDToGIDMap /Identity" you would have "/CIDToGIDMap <object> 0 R".

Note that if, in future, you were to use a different (ie not 2 byte)
CMap for character codes you could trivially extend the CIDToGIDMap.

The following is an explanation of how some of the font stuff works,
this may be too simple for you in which case please accept my
apologies, its hard to know how much knowledge someone has. You can
skip all this anyway, its just for information.

The font embedded in a PDF file is usually intended just to be
rendered, but extensions allow for at least some ability to locate (or
copy) text from a document. This isn't something which was an original
goal of the PDF format, but its been retro-fitted, presumably due to
popular demand.

To do this reliably the PDF file must contain a ToUnicode CMap, a
device for mapping character codes to Unicode code points. If one of
these is present, then this will be used to convert the character
codes into Unicode values. If its not present then the reader will
fall back through a series of heuristics to try and guess the
result. This is, as you would expect, prone to failure.

This doesn't concern you of course, since you always write a ToUnicode
CMap, so because you are writing the text in text rendering mode 3 it
would seem that you don't really need to worry about this, but in the
PDF spec you cannot have an isolated ToUnicode CMap, it has to be
attached to a font, so in order to get even copy/paste to work you
need to define a font.

This is what leads to problems, tools like pdfwrite assume that they
are going to be able to (or even have to) modify the font entries, so
they require that the font being embedded be valid, and to be honest
the font Tesseract embeds isn't valid (for this purpose).


To see why lets look at how text is specified in a PDF file:

(Test) Tj

Now that looks like text but actually it isn't. Each of those bytes is
a 'character code'. When it comes to rendering the text a complex
sequence of events takes place, which converts the character code into
'something' which the font understands. Its entirely possible via
character mappings to have that text render as 'Sftu'

For simple fonts (PostScript type 1), we use the character code as the
index into an Encoding array (256 elements), each element of which is
a glyph name, so this gives us a glyph name. We then consult the
CharStrings dictionary in the font, that's a complex object which
contains pairs of keys and values, you can use the key to retrieve a
given value. So we have a glyph name, we then use that as the key to
the dictionary and retrieve the associated value. For a type 1 font,
the value is a glyph program that describes how to draw the glyph.

For CIDFonts, its a little more complicated. Because CIDFonts can be
large, using a glyph name as the key is unreasonable (it would also
lead to unfeasibly large Encoding arrays), so instead we use a 'CID'
as the key. CIDs are just numbers.

But.... We don't use the character code as the CID. What we do is use
a CMap to convert the character code into a CID. We then use the CID
to key the CharStrings dictionary and proceed as before. So the 'CMap'
is the equivalent of the Encoding array, but its a more compact and
flexible representation.

Note that you have to use the CMap just to find out how many bytes
constitute a character code, and it can be variable. For example you
can say if the first byte is 0x00->0x7f then its just one byte, if its
0x80->0xf0 then its 2 bytes and if its 0xf0->0xff then its 3 bytes. I
have seen CMaps defining character codes up to 5 bytes wide.

Now that's fine for 'PostScript' CIDFonts, but its not sufficient for
TrueType CIDFonts. The thing is that TrueType fonts are accessed using
a Glyph ID (GID) (and the LOCA table) which may well not be anything
like the CID. So for this case PDF includes a CIDToGIDMap. That maps
the CIDs to GIDs, and we can then use the GID to get the glyph
description from the GLYF table of the font.

So for a TrueType CIDFont, character-code->CID->GID->glyf-program.

Looking at the PDF file I was supplied with we see that it contains
text like :

<0x0075> Tj

So we start by taking the character code (117) and look it up in the
CMap. Well you don't supply a CMap, you just use the Identity-H one
which is predefined. So character code 117 maps to CID 117. Then we
use the CIDToGIDMap, again you don't supply one, you just use the
predefined 'Identity' map. So CID 117 maps to GID 117. But the font we
were supplied with only contains 116 glyphs.

Now for Latin that's not a huge problem, you can just supply a bigger
font. But for more complex languages that *is* going to be more of a
problem. Either you need to supply a font which contains glyphs for
all the possible CID->GID mappings, or we need to think laterally.

Our solution using a TrueType CIDFont is to intervene at the
CIDToGIDMap stage and convert all the CIDs to GID 0. Then we have a
font with just one glyph, the .notdef glyph at GID 0. This is what I'm
looking into now.

It would also be possible to have a 'PostScript' (ie type 1 outlines)
CIDFont which contained 1 glyph, and a CMap which mapped all character
codes to CID 0. The effect would be the same.

Its possible (I haven't checked) that the PostScript CIDFont and
associated CMap would be smaller than the TrueType font and associated
CIDToGIDMap.

--- in a followup ---

OK there is a small problem there, if I use GID 0 then Acrobat gets
upset about it and complains it cannot extract the font. If I set the
CIDToGIDMap so that all the entries are 1 instead, it's happy. Totally
mad......

*/

namespace tesseract {

// If the font is 10 pts, nominal character width is 5 pts
static const int kCharWidth = 2;

// Glyph of the glyphless font which takes no space, for combining marks
// and other characters without width (see IsZeroWidth).
static const int kZeroWidthGlyph = 2;

// Used for memory allocation. A codepoint must take no more than this
// many bytes, when written in the PDF way. e.g. "<0063>" for the
// letter 'c'
static const int kMaxBytesPerCodepoint = 20;

/**********************************************************************
 * PDF Renderer interface implementation
 **********************************************************************/
TessPDFRenderer::TessPDFRenderer(const char *outputbase, const char *datadir, bool textonly)
    : TessResultRenderer(outputbase, "pdf"), datadir_(datadir) {
  obj_ = 0;
  textonly_ = textonly;
  offsets_.push_back(0);
}

void TessPDFRenderer::AppendPDFObjectDIY(size_t objectsize) {
  offsets_.push_back(objectsize + offsets_.back());
  obj_++;
}

void TessPDFRenderer::AppendPDFObject(const char *data) {
  AppendPDFObjectDIY(strlen(data));
  AppendString(data);
}

// Helper function to prevent us from accidentally writing
// scientific notation to an HOCR or PDF file. Besides, three
// decimal points are all you really need.
static double prec(double x) {
  double kPrecision = 1000.0;
  double a = round(x * kPrecision) / kPrecision;
  if (a == -0) {
    return 0;
  }
  return a;
}

static long dist2(int x1, int y1, int x2, int y2) {
  return (x2 - x1) * (x2 - x1) + (y2 - y1) * (y2 - y1);
}

// Viewers like evince can get really confused during copy-paste when
// the baseline wanders around. So I've decided to project every word
// onto the (straight) line baseline. All numbers are in the native
// PDF coordinate system, which has the origin in the bottom left and
// the unit is points, which is 1/72 inch. Tesseract reports baselines
// left-to-right no matter what the reading order is. The text layer is
// written left-to-right too (see VisualOrder), except for right-to-left
// words with pdf_rtl_logical_order, which need the word baseline in reading
// order, so we do that conversion here. Returns the word's baseline origin
// and length.
static void GetWordBaseline(int writing_direction, int ppi, int height, int word_x1, int word_y1,
                            int word_x2, int word_y2, int line_x1, int line_y1, int line_x2,
                            int line_y2, double *x0, double *y0, double *length) {
  if (writing_direction == WRITING_DIRECTION_RIGHT_TO_LEFT) {
    std::swap(word_x1, word_x2);
    std::swap(word_y1, word_y2);
  }
  double word_length;
  double x, y;
  {
    double l2 = dist2(line_x1, line_y1, line_x2, line_y2);
    if (l2 == 0) {
      x = line_x1;
      y = line_y1;
    } else {
      int px = word_x1;
      int py = word_y1;
      double t = ((px - line_x2) * (line_x2 - line_x1) + (py - line_y2) * (line_y2 - line_y1)) / l2;
      x = line_x2 + t * (line_x2 - line_x1);
      y = line_y2 + t * (line_y2 - line_y1);
    }
    word_length = sqrt(static_cast<double>(dist2(word_x1, word_y1, word_x2, word_y2)));
    word_length = word_length * 72.0 / ppi;
    x = x * 72 / ppi;
    y = height - (y * 72.0 / ppi);
  }
  *x0 = x;
  *y0 = y;
  *length = word_length;
}

// Compute coefficients for an affine matrix describing the rotation
// of the text. This matrix will set the coordinate system for placing
// text in the PDF file. Right-to-left text is written in visual order
// (see VisualOrder), so it is not reflected, except for right-to-left
// words with pdf_rtl_logical_order, which are reflected over the Y-axis.
//
//                           RTL
// [ x' ] = [ a b ][ x ] = [-1 0 ] [ cos sin ][ x ]
// [ y' ]   [ c d ][ y ]   [ 0 1 ] [-sin cos ][ y ]
//
// TODO(jbreiden) Consider using the vertical PDF writing mode.
static void AffineMatrix(int writing_direction, int line_x1, int line_y1, int line_x2, int line_y2,
                         double *a, double *b, double *c, double *d) {
  double theta =
      atan2(static_cast<double>(line_y1 - line_y2), static_cast<double>(line_x2 - line_x1));
  *a = cos(theta);
  *b = sin(theta);
  *c = -sin(theta);
  *d = cos(theta);
  if (writing_direction == WRITING_DIRECTION_RIGHT_TO_LEFT) {
    *a = -*a;
    *b = -*b;
  }
}

// There are some really awkward PDF viewers in the wild, such as
// 'Preview' which ships with the Mac. They do a better job with text
// selection and highlighting when given perfectly flat baseline
// instead of very slightly tilted. We clip small tilts to appease
// these viewers. I chose this threshold large enough to absorb noise,
// but small enough that lines probably won't cross each other if the
// whole page is tilted at almost exactly the clipping threshold.
static void ClipBaseline(int ppi, int x1, int y1, int x2, int y2, int *line_x1, int *line_y1,
                         int *line_x2, int *line_y2) {
  *line_x1 = x1;
  *line_y1 = y1;
  *line_x2 = x2;
  *line_y2 = y2;
  int rise = abs(y2 - y1) * 72;
  int run = abs(x2 - x1) * 72;
  if (rise < 2 * ppi && 2 * ppi < run) {
    *line_y1 = *line_y2 = (y1 + y2) / 2;
  }
}

static bool CodepointToUtf16be(int code, char utf16[kMaxBytesPerCodepoint]) {
  if ((code > 0xD7FF && code < 0xE000) || code > 0x10FFFF) {
    tprintf("Dropping invalid codepoint %d\n", code);
    return false;
  }
  if (code < 0x10000) {
    snprintf(utf16, kMaxBytesPerCodepoint, "%04X", code);
  } else {
    int a = code - 0x010000;
    int high_surrogate = (0x03FF & (a >> 10)) + 0xD800;
    int low_surrogate = (0x03FF & a) + 0xDC00;
    snprintf(utf16, kMaxBytesPerCodepoint, "%04X%04X", high_surrogate, low_surrogate);
  }
  return true;
}

// Text extraction in PDF viewers (search, copy and paste, screen readers)
// works on the positions of the glyphs: a line is put together from glyphs
// which follow each other from left to right, and the Unicode Bidirectional
// Algorithm (UAX #9) then turns that visual order into reading order. This
// is how PDF files from word processors and browsers are made, so the text
// layer is written the same way: the characters of a word, and the words
// of a line with right-to-left text, from left to right. A reflected text
// matrix with characters in reading order, as used before, is reversed
// again by most viewers (https://github.com/tesseract-ocr/tesseract/issues/238).

// Bidi character types of UAX #9 which are needed for one recognized word.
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
static const BidiRange kBidiRanges[] = {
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

static BidiType GetBidiType(char32 c) {
  const auto *end = std::end(kBidiRanges);
  const auto *r = std::upper_bound(std::begin(kBidiRanges), end, c,
                                   [](char32 v, const BidiRange &range) { return v < range.lo; });
  if (r != std::begin(kBidiRanges) && c <= (r - 1)->hi) {
    return (r - 1)->type;
  }
  return kL;
}

// Strong direction of a resolved type for rule N1 (numbers count as R).
static BidiType StrongOf(BidiType t) {
  return t == kL ? kL : kR;
}

// Characters which take no space: combining marks and format characters
// such as ZERO WIDTH NON-JOINER. Text extraction (e.g. in pdf.js) assumes
// that and would see a gap after each of them otherwise. Only the BMP is
// covered, because other characters are written as two UTF-16 codes.
static bool IsZeroWidth(char32 code, BidiType type) {
  return code <= 0xFFFF && (type == kNSM || type == kBN);
}

// Returns the left-to-right (visual) order of the characters of a word, given
// as their bidi types in reading order, as indices into the word. The word
// (with the space after it) is in a paragraph of the given direction. This is
// the Unicode Bidirectional Algorithm (UAX #9), rules W1-W7, N1-N2, I1-I2 and
// L2, with the paragraph direction at both ends of the word. A recognized word
// has no explicit embeddings. The bracket pair rule N0 is not applied: it would
// change words like "f(x)" in a right-to-left paragraph, but pdf.js does not
// apply it either, so without N0 such words come back unchanged there.
static std::vector<int> VisualOrder(std::vector<BidiType> t, bool rtl) {
  const int n = t.size();
  const BidiType sos = rtl ? kR : kL;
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
  int max_level = 0;
  for (int i = 0; i < n; ++i) {
    if (rtl) {
      level[i] = t[i] == kR ? 1 : 2;
    } else {
      level[i] = t[i] == kR ? 1 : (t[i] == kEN || t[i] == kAN) ? 2 : 0;
    }
    max_level = std::max(max_level, level[i]);
  }
  // L2: from the highest level down to the lowest odd level, reverse every
  // run of characters at that level or higher.
  std::vector<int> order(n);
  for (int i = 0; i < n; ++i) {
    order[i] = i;
  }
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

char *TessPDFRenderer::GetPDFTextObjects(TessBaseAPI *api, double width, double height) {
  double ppi = api->GetSourceYResolution();

  // The text layer of Tesseract 5.5 and earlier: right-to-left words in
  // reading order with a reflected text matrix. Viewers which reorder the
  // text themselves (e.g. PDFium) handle that too; most others do not.
  bool rtl_logical_order = false;
  api->GetBoolVariable("pdf_rtl_logical_order", &rtl_logical_order);

  // These initial conditions are all arbitrary and will be overwritten
  double old_x = 0.0, old_y = 0.0;
  int old_fontsize = 0;
  tesseract::WritingDirection old_direction = WRITING_DIRECTION_LEFT_TO_RIGHT;
  // Words without a strong direction get the direction of the word before
  tesseract::WritingDirection previous_direction = WRITING_DIRECTION_LEFT_TO_RIGHT;
  bool new_block = true;
  double a = 1;
  double b = 0;
  double c = 0;
  double d = 1;

  std::stringstream pdf_str;
  // Use "C" locale (needed for double values prec()).
  pdf_str.imbue(std::locale::classic());
  // Use 8 digits for double values.
  pdf_str.precision(8);

  // TODO(jbreiden) This marries the text and image together.
  // Slightly cleaner from an abstraction standpoint if this were to
  // live inside a separate text object.
  pdf_str << "q " << prec(width) << " 0 0 " << prec(height) << " 0 0 cm";
  if (!textonly_) {
    pdf_str << " /Im1 Do";
  }
  pdf_str << " Q\n";

  int line_x1 = 0;
  int line_y1 = 0;
  int line_x2 = 0;
  int line_y2 = 0;

  // The words of a text line are collected and written when the line is
  // complete, because a line with right-to-left text is written in visual
  // order.
  struct PdfWord {
    double x, y;   // origin of the word's baseline
    double length; // length of the word's baseline
    int fontsize;
    std::string text; // UTF-16BE representation
    int text_len;     // characters which take space, without the space after the word
    bool has_text;    // characters other than the space after the word
    bool rtl;         // right-to-left text or paragraph
    bool space_first; // the space after the word comes first in visual order
    tesseract::WritingDirection direction; // for the text matrix
  };
  std::vector<PdfWord> line;
  bool vertical_line = false;

  const std::unique_ptr</*non-const*/ ResultIterator> res_it(api->GetIterator());
  while (!res_it->Empty(RIL_BLOCK)) {
    if (res_it->IsAtBeginningOf(RIL_BLOCK)) {
      auto block_type = res_it->BlockType();
      if (!PTIsTextType(block_type)) {
        // ignore non-text blocks
        res_it->Next(RIL_BLOCK);
        continue;
      }
      pdf_str << "BT\n3 Tr"; // Begin text object, use invisible ink
      old_fontsize = 0;      // Every block will declare its fontsize
      new_block = true;      // Every block will declare its affine matrix
    }

    if (res_it->IsAtBeginningOf(RIL_TEXTLINE)) {
      int x1, y1, x2, y2;
      res_it->Baseline(RIL_TEXTLINE, &x1, &y1, &x2, &y2);
      ClipBaseline(ppi, x1, y1, x2, y2, &line_x1, &line_y1, &line_x2, &line_y2);
    }

    if (res_it->Empty(RIL_WORD)) {
      res_it->Next(RIL_WORD);
      continue;
    }

    // Vertical text keeps the order of the recognized text.
    bool vertical;
    {
      tesseract::Orientation orientation;
      tesseract::WritingDirection writing_direction;
      tesseract::TextlineOrder textline_order;
      float deskew_angle;
      res_it->Orientation(&orientation, &writing_direction, &textline_order, &deskew_angle);
      vertical = writing_direction == WRITING_DIRECTION_TOP_TO_BOTTOM;
    }
    const bool paragraph_rtl = !res_it->ParagraphIsLtr();

    PdfWord word;
    word.direction = WRITING_DIRECTION_LEFT_TO_RIGHT;
    if (rtl_logical_order && !vertical) {
      switch (res_it->WordDirection()) {
        case DIR_LEFT_TO_RIGHT:
          word.direction = WRITING_DIRECTION_LEFT_TO_RIGHT;
          break;
        case DIR_RIGHT_TO_LEFT:
          word.direction = WRITING_DIRECTION_RIGHT_TO_LEFT;
          break;
        default:
          word.direction = previous_direction;
      }
      previous_direction = word.direction;
    }

    // Where is word origin and how long is it?
    {
      int word_x1, word_y1, word_x2, word_y2;
      res_it->Baseline(RIL_WORD, &word_x1, &word_y1, &word_x2, &word_y2);
      GetWordBaseline(word.direction, ppi, height, word_x1, word_y1, word_x2, word_y2, line_x1,
                      line_y1, line_x2, line_y2, &word.x, &word.y, &word.length);
    }

    // Adjust font size on a per word granularity. We've found that for
    // in Arabic, Tesseract will happily return a fontsize of zero,
    // so we make up a default number to protect ourselves.
    {
      bool bold, italic, underlined, monospace, serif, smallcaps;
      int font_id;
      res_it->WordFontAttributes(&bold, &italic, &underlined, &monospace, &serif, &smallcaps,
                                 &word.fontsize, &font_id);
      const int kDefaultFontsize = 8;
      if (word.fontsize <= 0) {
        word.fontsize = kDefaultFontsize;
      }
    }

    bool last_word_in_line = res_it->IsAtFinalElement(RIL_TEXTLINE, RIL_WORD);
    bool last_word_in_block = res_it->IsAtFinalElement(RIL_BLOCK, RIL_WORD);
    std::vector<char32> codes;
    do {
      const std::unique_ptr<const char[]> grapheme(res_it->GetUTF8Text(RIL_SYMBOL));
      if (grapheme && grapheme[0] != '\0') {
        for (char32 code : UNICHAR::UTF8ToUTF32(grapheme.get())) {
          // The result iterator adds directional marks (LRM, RLM, ALM)
          // for plain text. The text layer is in visual order instead.
          if (rtl_logical_order || (code != 0x200E && code != 0x200F && code != 0x061C)) {
            codes.push_back(code);
          }
        }
      }
      res_it->Next(RIL_SYMBOL);
    } while (!res_it->Empty(RIL_BLOCK) && !res_it->IsAtBeginningOf(RIL_WORD));
    // The space after the word is written, but not counted for the
    // stretch, so that it falls into the gap before the next word.
    const bool space_after = res_it->IsAtBeginningOf(RIL_WORD);
    if (space_after) {
      codes.push_back(' ');
    }

    const int n = codes.size();
    std::vector<BidiType> types(n);
    word.rtl = paragraph_rtl;
    for (int i = 0; i < n; ++i) {
      types[i] = GetBidiType(codes[i]);
      word.rtl = word.rtl || types[i] == kR || types[i] == kAL || types[i] == kAN;
    }
    std::vector<int> order(n);
    for (int i = 0; i < n; ++i) {
      order[i] = i;
    }
    if (!vertical && !rtl_logical_order) {
      order = VisualOrder(types, paragraph_rtl);
    }
    // In a right-to-left paragraph the space after the word is on its left.
    word.space_first = !vertical && !rtl_logical_order && paragraph_rtl && space_after;
    word.text_len = 0;
    word.has_text = false;
    {
      char utf16[kMaxBytesPerCodepoint];
      for (int i : order) {
        if (CodepointToUtf16be(codes[i], utf16)) {
          word.text += utf16;
          if (!(space_after && i == n - 1)) {
            word.has_text = true;
            if (!IsZeroWidth(codes[i], types[i])) {
              word.text_len++;
            }
          }
        }
      }
    }
    line.push_back(word);
    vertical_line = vertical;

    if (last_word_in_line || last_word_in_block) {
      double la, lb, lc, ld;
      AffineMatrix(WRITING_DIRECTION_LEFT_TO_RIGHT, line_x1, line_y1, line_x2, line_y2, &la, &lb,
                   &lc, &ld);
      auto position = [la, lb](const PdfWord &w) { return w.x * la + w.y * lb; };
      const bool rtl_line =
          !vertical_line && !rtl_logical_order &&
          std::any_of(line.begin(), line.end(), [](const PdfWord &w) { return w.rtl; });
      if (rtl_line) {
        // Text extraction puts a line together only from glyphs which follow
        // each other from left to right, in one font size and without large
        // steps back; otherwise the line falls apart into pieces which are
        // then joined in visual order. So the words of the line are written
        // from left to right, in one font size, and a word ends a little
        // before the next one even if their boxes overlap (as they can in
        // connected scripts).
        std::stable_sort(line.begin(), line.end(), [&position](const PdfWord &l, const PdfWord &r) {
          return position(l) < position(r);
        });
        std::vector<int> sizes;
        for (const auto &w : line) {
          sizes.push_back(w.fontsize);
        }
        std::nth_element(sizes.begin(), sizes.begin() + sizes.size() / 2, sizes.end());
        const int fontsize = sizes[sizes.size() / 2];
        for (size_t k = 0; k < line.size(); ++k) {
          line[k].fontsize = fontsize;
          if (k + 1 < line.size()) {
            const double limit = position(line[k + 1]) - 0.15 * fontsize - position(line[k]);
            if (line[k].length > limit) {
              line[k].length = std::max(limit, 0.5 * line[k].length);
            }
          }
        }
      }
      for (const auto &w : line) {
        double x = w.x;
        double y = w.y;
        // A word of combining marks only is still written (with no width).
        const int text_len = std::max(w.text_len, 1);
        if (w.space_first && w.length > 0 && w.has_text) {
          // Start one character earlier, so that the space is in the gap
          // before the word and the word's characters cover the word.
          const double advance = w.length / text_len;
          x -= advance * la;
          y -= advance * lb;
        }
        if (w.direction != old_direction || new_block) {
          AffineMatrix(w.direction, line_x1, line_y1, line_x2, line_y2, &a, &b, &c, &d);
          pdf_str << " " << prec(a) // . This affine matrix
                  << " " << prec(b) // . sets the coordinate
                  << " " << prec(c) // . system for all
                  << " " << prec(d) // . text that follows.
                  << " " << prec(x) // .
                  << " " << prec(y) // .
                  << (" Tm ");      // Place cursor absolutely
          new_block = false;
        } else {
          double dx = x - old_x;
          double dy = y - old_y;
          pdf_str << " " << prec(dx * a + dy * b) << " " << prec(dx * c + dy * d)
                  << (" Td "); // Relative moveto
        }
        old_x = x;
        old_y = y;
        old_direction = w.direction;

        if (w.fontsize != old_fontsize) {
          pdf_str << "/f-0-0 " << w.fontsize << " Tf ";
          old_fontsize = w.fontsize;
#ifdef DEBUG_PDF
          pdf_str << "\n";
#endif
        }
        if (w.length > 0 && w.has_text) {
          double h_stretch = kCharWidth * prec(100.0 * w.length / (w.fontsize * text_len));
          pdf_str << h_stretch << " Tz"; // horizontal stretch
          pdf_str << " [ <" << w.text    // UTF-16BE representation
                  << "> ] TJ";           // show the text
#ifdef DEBUG_PDF
          pdf_str << "\n";
#endif
        }
      }
      line.clear();
    }
    if (last_word_in_line) {
      pdf_str << " \n";
    }
    if (last_word_in_block) {
      pdf_str << "ET\n"; // end the text object
    }
  }
  return copy_string(pdf_str.str());
}

// Returns true if glyph kZeroWidthGlyph of the given TrueType font exists
// and has no advance width. A pdf.ttf from an older tessdata directory
// lacks it; the built-in font is used instead then.
static bool HasZeroWidthGlyph(const uint8_t *font, size_t size) {
  auto u16 = [font, size](size_t pos) {
    return pos + 2 <= size ? (font[pos] << 8) | font[pos + 1] : -1;
  };
  auto u32 = [&u16](size_t pos) {
    const int hi = u16(pos);
    const int lo = u16(pos + 2);
    return hi < 0 || lo < 0 ? size_t(0) : (size_t(hi) << 16) | size_t(lo);
  };
  int num_glyphs = -1;
  int num_metrics = -1;
  size_t hmtx = 0;
  const int num_tables = u16(4);
  for (int i = 0; i < num_tables; i++) {
    const size_t record = 12 + 16 * i;
    if (record + 16 > size) {
      return false;
    }
    const std::string tag(reinterpret_cast<const char *>(font + record), 4);
    const size_t offset = u32(record + 8);
    if (tag == "maxp") {
      num_glyphs = u16(offset + 4);
    } else if (tag == "hhea") {
      num_metrics = u16(offset + 34);
    } else if (tag == "hmtx") {
      hmtx = offset;
    }
  }
  if (num_glyphs <= kZeroWidthGlyph || num_metrics <= 0 || hmtx == 0) {
    return false;
  }
  return u16(hmtx + 4 * std::min(kZeroWidthGlyph, num_metrics - 1)) == 0;
}

bool TessPDFRenderer::BeginDocumentHandler() {
  AppendPDFObject("%PDF-1.5\n%\xDE\xAD\xBE\xEB\n");

  // CATALOG
  AppendPDFObject(
      "1 0 obj\n"
      "<<\n"
      "  /Type /Catalog\n"
      "  /Pages 2 0 R\n"
      ">>\nendobj\n");

  // We are reserving object #2 for the /Pages
  // object, which I am going to create and write
  // at the end of the PDF file.
  AppendPDFObject("");

  // TYPE0 FONT
  AppendPDFObject(
      "3 0 obj\n"
      "<<\n"
      "  /BaseFont /GlyphLessFont\n"
      "  /DescendantFonts [ 4 0 R ]\n" // CIDFontType2 font
      "  /Encoding /Identity-H\n"
      "  /Subtype /Type0\n"
      "  /ToUnicode 6 0 R\n" // ToUnicode
      "  /Type /Font\n"
      ">>\n"
      "endobj\n");

  // CIDFONTTYPE2
  std::stringstream stream;
  // Use "C" locale (needed for int values larger than 999).
  stream.imbue(std::locale::classic());
  stream << "4 0 obj\n"
            "<<\n"
            "  /BaseFont /GlyphLessFont\n"
            "  /CIDToGIDMap 5 0 R\n" // CIDToGIDMap
            "  /CIDSystemInfo\n"
            "  <<\n"
            "     /Ordering (Identity)\n"
            "     /Registry (Adobe)\n"
            "     /Supplement 0\n"
            "  >>\n"
            "  /FontDescriptor 7 0 R\n" // Font descriptor
            "  /Subtype /CIDFontType2\n"
            "  /Type /Font\n"
            "  /DW "
         << (1000 / kCharWidth) << "\n";
  // Characters without width (see IsZeroWidth) use a glyph without width.
  stream << "  /W [";
  for (const auto &range : kBidiRanges) {
    if (IsZeroWidth(range.hi, range.type)) {
      stream << " " << range.lo << " " << range.hi << " 0";
    }
  }
  stream << " ]\n"
            ">>\n"
            "endobj\n";
  AppendPDFObject(stream.str().c_str());

  // CIDTOGIDMAP
  const int kCIDToGIDMapSize = 2 * (1 << 16);
  const std::unique_ptr<unsigned char[]> cidtogidmap(new unsigned char[kCIDToGIDMapSize]);
  for (int i = 0; i < kCIDToGIDMapSize; i++) {
    cidtogidmap[i] = (i % 2) ? 1 : 0;
  }
  for (const auto &range : kBidiRanges) {
    if (IsZeroWidth(range.hi, range.type)) {
      for (char32 cid = range.lo; cid <= range.hi; cid++) {
        cidtogidmap[2 * cid + 1] = kZeroWidthGlyph;
      }
    }
  }
  size_t len = kCIDToGIDMapSize;
#ifndef NO_PDF_COMPRESSION
  auto comp = zlibCompress(cidtogidmap.get(), kCIDToGIDMapSize, &len);
#endif
  stream.str("");
  stream << "5 0 obj\n"
            "<<\n"
            "  /Length "
         << len
         << ""
#ifndef NO_PDF_COMPRESSION
            " /Filter /FlateDecode"
#endif
            "\n"
            ">>\n"
            "stream\n"
            ;
  AppendString(stream.str().c_str());
  long objsize = stream.str().size();
#ifndef NO_PDF_COMPRESSION
  AppendData(reinterpret_cast<char *>(comp), len);
#else
  AppendData(reinterpret_cast<char *>(cidtogidmap.get()), len);
#endif
  objsize += len;
#ifndef NO_PDF_COMPRESSION
  lept_free(comp);
#endif
  objsize += AppendData("endstream\n"sv);
  objsize += AppendData("endobj\n"sv);
  AppendPDFObjectDIY(objsize);

  // TOUNICODE
  // The CID of a character is its UTF-16 code unit, so each code maps to
  // itself. A range may only increment the last byte of its destination
  // (ISO 32000-1, 9.10.3), so each value of the first byte needs its own
  // range, and a block must not have more than 100 ranges (Adobe Technical
  // Note #5014).
  std::stringstream cmap;
  // Use "C" locale (needed for int values larger than 999).
  cmap.imbue(std::locale::classic());
  cmap << "/CIDInit /ProcSet findresource begin\n"
          "12 dict begin\n"
          "begincmap\n"
          "/CIDSystemInfo\n"
          "<<\n"
          "  /Registry (Adobe)\n"
          "  /Ordering (UCS)\n"
          "  /Supplement 0\n"
          ">> def\n"
          "/CMapName /Adobe-Identity-UCS def\n"
          "/CMapType 2 def\n"
          "1 begincodespacerange\n"
          "<0000> <FFFF>\n"
          "endcodespacerange\n";
  const int kNumRanges = 256;
  const int kMaxRangesPerBlock = 100;
  for (int first = 0; first < kNumRanges; first += kMaxRangesPerBlock) {
    const int end = std::min(first + kMaxRangesPerBlock, kNumRanges);
    cmap << (end - first) << " beginbfrange\n";
    for (int high = first; high < end; high++) {
      char range[32];
      snprintf(range, sizeof(range), "<%02X00> <%02XFF> <%02X00>\n", high, high, high);
      cmap << range;
    }
    cmap << "endbfrange\n";
  }
  cmap << "endcmap\n"
          "CMapName currentdict /CMap defineresource pop\n"
          "end\n"
          "end\n";
  const std::string tounicode = cmap.str();
  len = tounicode.size();
#ifndef NO_PDF_COMPRESSION
  // Leptonica 1.80 declares zlibCompress's first parameter as non-const
  // l_uint8 *, while 1.81+ declares it const. zlibCompress only reads
  // its input, so casting away const supports both signatures.
  comp = zlibCompress(reinterpret_cast<l_uint8 *>(const_cast<char *>(tounicode.data())),
                      tounicode.size(), &len);
  if (comp == nullptr) {
    return false;
  }
#endif
  stream.str("");
  stream << "6 0 obj\n"
            "<< /Length "
         << len
         << ""
#ifndef NO_PDF_COMPRESSION
            " /Filter /FlateDecode"
#endif
            " >>\n"
            "stream\n";
  AppendString(stream.str().c_str());
  objsize = stream.str().size();
#ifndef NO_PDF_COMPRESSION
  AppendData(reinterpret_cast<char *>(comp), len);
  lept_free(comp);
#else
  AppendData(tounicode.data(), len);
#endif
  objsize += len;
  objsize += AppendData("endstream\n"sv);
  objsize += AppendData("endobj\n"sv);
  AppendPDFObjectDIY(objsize);

  // FONT DESCRIPTOR
  stream.str("");
  stream << "7 0 obj\n"
            "<<\n"
            "  /Ascent 1000\n"
            "  /CapHeight 1000\n"
            "  /Descent -1\n" // Spec says must be negative
            "  /Flags 5\n"    // FixedPitch + Symbolic
            "  /FontBBox  [ 0 0 "
         << (1000 / kCharWidth)
         << " 1000 ]\n"
            "  /FontFile2 8 0 R\n"
            "  /FontName /GlyphLessFont\n"
            "  /ItalicAngle 0\n"
            "  /StemV 80\n"
            "  /Type /FontDescriptor\n"
            ">>\n"
            "endobj\n";
  AppendPDFObject(stream.str().c_str());

  stream.str("");
  stream << datadir_.c_str() << "/pdf.ttf";
  const uint8_t *font;
  std::ifstream input(stream.str().c_str(), std::ios::in | std::ios::binary);
  std::vector<unsigned char> buffer(std::istreambuf_iterator<char>(input), {});
  auto size = buffer.size();
  if (size && HasZeroWidthGlyph(buffer.data(), size)) {
    font = buffer.data();
  } else {
#if !defined(NDEBUG)
    tprintf("Cannot use file \"%s\"!\nUsing internal glyphless font.\n", stream.str().c_str());
#endif
    font = pdf_ttf;
    size = sizeof(pdf_ttf);
  }

  // FONTFILE2
  stream.str("");
  stream << "8 0 obj\n"
            "<<\n"
            "  /Length "
         << size
         << "\n"
            "  /Length1 "
         << size
         << "\n"
            ">>\n"
            "stream\n";
  AppendString(stream.str().c_str());
  objsize = stream.str().size();
  AppendData(reinterpret_cast<const char *>(font), size);
  objsize += size;
  objsize += AppendData("endstream\n"sv);
  objsize += AppendData("endobj\n"sv);
  AppendPDFObjectDIY(objsize);
  return true;
}

bool TessPDFRenderer::imageToPDFObj(Pix *pix, const char *filename, long int objnum,
                                    char **pdf_object, long int *pdf_object_size,
                                    const int jpg_quality) {
  if (!pdf_object_size || !pdf_object) {
    return false;
  }
  *pdf_object = nullptr;
  *pdf_object_size = 0;
  if (!filename && !pix) {
    return false;
  }

  L_Compressed_Data *cid = nullptr;
  auto sad = l_generateCIDataForPdf(filename, pix, jpg_quality, &cid);

  if (sad || !cid) {
    l_CIDataDestroy(&cid);
    return false;
  }

  const char *group4 = "";
  const char *filter;
  switch (cid->type) {
    case L_FLATE_ENCODE:
      filter = "/FlateDecode";
      break;
    case L_JPEG_ENCODE:
      filter = "/DCTDecode";
      break;
    case L_G4_ENCODE:
      filter = "/CCITTFaxDecode";
      group4 = "    /K -1\n";
      break;
    case L_JP2K_ENCODE:
      filter = "/JPXDecode";
      break;
    default:
      l_CIDataDestroy(&cid);
      return false;
  }

  // Maybe someday we will accept RGBA but today is not that day.
  // It requires creating an /SMask for the alpha channel.
  // http://stackoverflow.com/questions/14220221
  std::stringstream colorspace;
  // Use "C" locale (needed for int values larger than 999).
  colorspace.imbue(std::locale::classic());
  if (cid->ncolors > 0) {
    colorspace << "  /ColorSpace [ /Indexed /DeviceRGB " << (cid->ncolors - 1) << " "
               << cid->cmapdatahex << " ]\n";
  } else {
    switch (cid->spp) {
      case 1:
        if (cid->bps == 1 && pixGetInputFormat(pix) == IFF_PNG) {
          colorspace.str(
              "  /ColorSpace /DeviceGray\n"
              "  /Decode [1 0]\n");
        } else {
          colorspace.str("  /ColorSpace /DeviceGray\n");
        }
        break;
      case 3:
        colorspace.str("  /ColorSpace /DeviceRGB\n");
        break;
      default:
        l_CIDataDestroy(&cid);
        return false;
    }
  }

  int predictor = (cid->predictor) ? 14 : 1;

  // IMAGE
  std::stringstream b1;
  // Use "C" locale (needed for int values larger than 999).
  b1.imbue(std::locale::classic());
  b1 << objnum
     << " 0 obj\n"
        "<<\n"
        "  /Length "
     << cid->nbytescomp
     << "\n"
        "  /Subtype /Image\n";

  std::stringstream b2;
  // Use "C" locale (needed for int values larger than 999).
  b2.imbue(std::locale::classic());
  b2 << "  /Width " << cid->w
     << "\n"
        "  /Height "
     << cid->h
     << "\n"
        "  /BitsPerComponent "
     << cid->bps
     << "\n"
        "  /Filter "
     << filter
     << "\n"
        "  /DecodeParms\n"
        "  <<\n"
        "    /Predictor "
     << predictor
     << "\n"
        "    /Colors "
     << cid->spp << "\n"
     << group4 << "    /Columns " << cid->w
     << "\n"
        "    /BitsPerComponent "
     << cid->bps
     << "\n"
        "  >>\n"
        ">>\n"
        "stream\n";

  const char *b3 =
      "endstream\n"
      "endobj\n";

  size_t b1_len = b1.str().size();
  size_t b2_len = b2.str().size();
  size_t b3_len = strlen(b3);
  size_t colorspace_len = colorspace.str().size();

  *pdf_object_size = b1_len + colorspace_len + b2_len + cid->nbytescomp + b3_len;
  *pdf_object = new char[*pdf_object_size];

  char *p = *pdf_object;
  memcpy(p, b1.str().c_str(), b1_len);
  p += b1_len;
  memcpy(p, colorspace.str().c_str(), colorspace_len);
  p += colorspace_len;
  memcpy(p, b2.str().c_str(), b2_len);
  p += b2_len;
  memcpy(p, cid->datacomp, cid->nbytescomp);
  p += cid->nbytescomp;
  memcpy(p, b3, b3_len);
  l_CIDataDestroy(&cid);
  return true;
}

bool TessPDFRenderer::AddImageHandler(TessBaseAPI *api) {
  // The text layer needs recognition results, but page_res_ may only hold
  // layout analysis results here (ProcessPage skips recognition for
  // PSM_AUTO_ONLY and PSM_OSD_ONLY), so run it like the Get*Text functions do.
  if ((api->page_res_ == nullptr || !api->recognition_done_) && api->Recognize(nullptr) < 0) {
    return false;
  }
  Pix *pix = api->GetInputImage();
  const char *filename = api->GetInputName();
  int ppi = api->GetSourceYResolution();
  if (!pix || ppi <= 0) {
    return false;
  }
  double width = pixGetWidth(pix) * 72.0 / ppi;
  double height = pixGetHeight(pix) * 72.0 / ppi;

  std::stringstream xobject;
  // Use "C" locale (needed for int values larger than 999).
  xobject.imbue(std::locale::classic());
  if (!textonly_) {
    xobject << "/XObject << /Im1 " << (obj_ + 2) << " 0 R >>\n";
  }

  // PAGE
  std::stringstream stream;
  // Use "C" locale (needed for double values width and height).
  stream.imbue(std::locale::classic());
  stream.precision(2);
  stream << std::fixed << obj_
         << " 0 obj\n"
            "<<\n"
            "  /Type /Page\n"
            "  /Parent 2 0 R\n" // Pages object
            "  /MediaBox [0 0 "
         << width << " " << height
         << "]\n"
            "  /Contents "
         << (obj_ + 1)
         << " 0 R\n" // Contents object
            "  /Resources\n"
            "  <<\n"
            "    "
         << xobject.str() << // Image object
      "    /ProcSet [ /PDF /Text /ImageB /ImageI /ImageC ]\n"
      "    /Font << /f-0-0 3 0 R >>\n" // Type0 Font
      "  >>\n"
      ">>\n"
      "endobj\n";
  pages_.push_back(obj_);
  AppendPDFObject(stream.str().c_str());

  // CONTENTS
  const std::unique_ptr<char[]> pdftext(GetPDFTextObjects(api, width, height));
  const size_t pdftext_len = strlen(pdftext.get());
  size_t len = pdftext_len;
#ifndef NO_PDF_COMPRESSION
  auto comp_pdftext = zlibCompress(reinterpret_cast<unsigned char *>(pdftext.get()), pdftext_len, &len);
#endif
  stream.str("");
  stream << obj_
         << " 0 obj\n"
            "<<\n"
            "  /Length "
         << len
         << ""
#ifndef NO_PDF_COMPRESSION
            " /Filter /FlateDecode"
#endif
            "\n"
            ">>\n"
            "stream\n"
            ;
  AppendString(stream.str().c_str());
  long objsize = stream.str().size();
#ifndef NO_PDF_COMPRESSION
  AppendData(reinterpret_cast<char *>(comp_pdftext), len);
#else
  AppendData(reinterpret_cast<char *>(pdftext.get()), len);
#endif
  objsize += len;
#ifndef NO_PDF_COMPRESSION
  lept_free(comp_pdftext);
#endif
  objsize += AppendData("endstream\n"sv);
  objsize += AppendData("endobj\n"sv);
  AppendPDFObjectDIY(objsize);

  if (!textonly_) {
    char *pdf_object = nullptr;
    int jpg_quality;
    api->GetIntVariable("jpg_quality", &jpg_quality);
    if (!imageToPDFObj(pix, filename, obj_, &pdf_object, &objsize, jpg_quality)) {
      return false;
    }
    AppendData(pdf_object, objsize);
    AppendPDFObjectDIY(objsize);
    delete[] pdf_object;
  }
  return true;
}

bool TessPDFRenderer::EndDocumentHandler() {
  // We reserved the /Pages object number early, so that the /Page
  // objects could refer to their parent. We finally have enough
  // information to go fill it in. Using lower level calls to manipulate
  // the offset record in two spots, because we are placing objects
  // out of order in the file.

  // PAGES
  const long int kPagesObjectNumber = 2;
  offsets_[kPagesObjectNumber] = offsets_.back(); // manipulation #1
  std::stringstream stream;
  // Use "C" locale (needed for int values larger than 999).
  stream.imbue(std::locale::classic());
  stream << kPagesObjectNumber << " 0 obj\n<<\n  /Type /Pages\n  /Kids [ ";
  AppendString(stream.str().c_str());
  size_t pages_objsize = stream.str().size();
  for (const auto &page : pages_) {
    stream.str("");
    stream << page << " 0 R ";
    AppendString(stream.str().c_str());
    pages_objsize += stream.str().size();
  }
  stream.str("");
  stream << "]\n  /Count " << pages_.size() << "\n>>\nendobj\n";
  AppendString(stream.str().c_str());
  pages_objsize += stream.str().size();
  offsets_.back() += pages_objsize; // manipulation #2

  // INFO
  std::string utf16_title = "FEFF"; // byte_order_marker
  std::vector<char32> unicodes = UNICHAR::UTF8ToUTF32(title());
  char utf16[kMaxBytesPerCodepoint];
  for (char32 code : unicodes) {
    if (CodepointToUtf16be(code, utf16)) {
      utf16_title += utf16;
    }
  }

  char *datestr = l_getFormattedDate();
  stream.str("");
  stream << obj_
         << " 0 obj\n"
            "<<\n"
            "  /Producer (Tesseract "
         << tesseract::TessBaseAPI::Version()
         << ")\n"
            "  /CreationDate (D:"
         << datestr
         << ")\n"
            "  /Title <"
         << utf16_title.c_str()
         << ">\n"
            ">>\n"
            "endobj\n";
  lept_free(datestr);
  AppendPDFObject(stream.str().c_str());
  stream.str("");
  stream << "xref\n0 " << obj_ << "\n0000000000 65535 f \n";
  AppendString(stream.str().c_str());
  for (int i = 1; i < obj_; i++) {
    stream.str("");
    stream.width(10);
    stream.fill('0');
    stream << offsets_[i] << " 00000 n \n";
    AppendString(stream.str().c_str());
  }
  stream.str("");
  stream << "trailer\n<<\n  /Size " << obj_
         << "\n"
            "  /Root 1 0 R\n" // catalog
            "  /Info "
         << (obj_ - 1)
         << " 0 R\n" // info
            ">>\nstartxref\n"
         << offsets_.back() << "\n%%EOF\n";
  AppendString(stream.str().c_str());
  return true;
}
} // namespace tesseract
