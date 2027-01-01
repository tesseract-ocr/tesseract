///////////////////////////////////////////////////////////////////////
// File:        thresholder.cpp
// Description: Base API for thresholding images in tesseract.
// Author:      Ray Smith
//
// (C) Copyright 2008, Google Inc.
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

// Include automatically generated configuration file
#ifdef HAVE_CONFIG_H
#  include "config_auto.h"
#endif

#include "image.h"   // for Image
#include "otsuthr.h"
#include "thresholder.h"

#if defined(TESSERACT_THRESHOLD_NEON)
#  include <arm_neon.h>
#endif
#include "tprintf.h" // for tprintf

#include <tesseract/baseapi.h> // for api->GetIntVariable()

#include <algorithm> // for std::clamp, std::max, std::min
#include <cstdint>   // for uint32_t
#include <cstring>
#include <tuple>

namespace tesseract {

ImageThresholder::ImageThresholder()
    : pix_(nullptr)
    , image_width_(0)
    , image_height_(0)
    , pix_channels_(0)
    , pix_wpl_(0)
    , scale_(1)
    , yres_(300)
    , estimated_res_(300) {
  SetRectangle(0, 0, 0, 0);
}

ImageThresholder::~ImageThresholder() {
  Clear();
}

// Destroy the Pix if there is one, freeing memory.
void ImageThresholder::Clear() {
  pix_.destroy();
}

// Return true if no image has been set.
bool ImageThresholder::IsEmpty() const {
  return pix_ == nullptr;
}

// SetImage makes a copy of all the image data, so it may be deleted
// immediately after this call.
// Greyscale of 8 and color of 24 or 32 bits per pixel may be given.
// Palette color images will not work properly and must be converted to
// 24 bit.
// Binary images of 1 bit per pixel may also be given but they must be
// byte packed with the MSB of the first byte being the first pixel, and a
// one pixel is WHITE. For binary images set bytes_per_pixel=0.
void ImageThresholder::SetImage(const unsigned char *imagedata, int width, int height,
                                int bytes_per_pixel, int bytes_per_line) {
  int bpp = bytes_per_pixel * 8;
  if (bpp == 0) {
    bpp = 1;
  }
  Image pix = pixCreate(width, height, bpp == 24 ? 32 : bpp);
  if (pix == nullptr) {
    // pixCreate fails if Leptonica does not support the size or the depth.
    tprintf("Error: Cannot convert RAW image of size (%d, %d) with bpp = %d to Pix\n",
            width, height, bpp);
    // Leave the thresholder empty instead of keeping the previous image.
    Clear();
    image_width_ = 0;
    image_height_ = 0;
    Init();
    return;
  }
  l_uint32 *data = pixGetData(pix);
  int wpl = pixGetWpl(pix);
  switch (bpp) {
    case 1:
      for (int y = 0; y < height; ++y, data += wpl, imagedata += bytes_per_line) {
        for (int x = 0; x < width; ++x) {
          if (imagedata[x / 8] & (0x80 >> (x % 8))) {
            Image::clearDataBit(data, x);
          } else {
            Image::setDataBit(data, x);
          }
        }
      }
      break;

    case 8:
      // Greyscale just copies the bytes in the right order.
      for (int y = 0; y < height; ++y, data += wpl, imagedata += bytes_per_line) {
        for (int x = 0; x < width; ++x) {
          Image::setDataByte(data, x, imagedata[x]);
        }
      }
      break;

    case 24:
      // Put the colors in the correct places in the line buffer.
      for (int y = 0; y < height; ++y, imagedata += bytes_per_line) {
        for (int x = 0; x < width; ++x, ++data) {
          Image::setDataByte(data, COLOR_RED, imagedata[3 * x]);
          Image::setDataByte(data, COLOR_GREEN, imagedata[3 * x + 1]);
          Image::setDataByte(data, COLOR_BLUE, imagedata[3 * x + 2]);
        }
      }
      break;

    case 32:
      // Maintain byte order consistency across different endianness.
      for (int y = 0; y < height; ++y, imagedata += bytes_per_line, data += wpl) {
        for (int x = 0; x < width; ++x) {
          data[x] = (imagedata[x * 4] << 24) | (imagedata[x * 4 + 1] << 16) |
                    (imagedata[x * 4 + 2] << 8) | imagedata[x * 4 + 3];
        }
      }
      break;

    default:
      tprintf("Cannot convert RAW image to Pix with bpp = %d\n", bpp);
  }
  SetImage(pix);
  pix.destroy();
}

// Store the coordinates of the rectangle to process for later use.
// Doesn't actually do any thresholding.
// The rectangle is clipped to the image, as the thresholding code reads
// rect_width_ x rect_height_ pixels from the source image without checking.
void ImageThresholder::SetRectangle(int left, int top, int width, int height) {
  const int64_t right = std::min<int64_t>(static_cast<int64_t>(left) + width, image_width_);
  const int64_t bottom = std::min<int64_t>(static_cast<int64_t>(top) + height, image_height_);
  rect_left_ = std::clamp(left, 0, image_width_);
  rect_top_ = std::clamp(top, 0, image_height_);
  rect_width_ = static_cast<int>(std::max<int64_t>(right - rect_left_, 0));
  rect_height_ = static_cast<int>(std::max<int64_t>(bottom - rect_top_, 0));
}

// Get enough parameters to be able to rebuild bounding boxes in the
// original image (not just within the rectangle).
// Left and top are enough with top-down coordinates, but
// the height of the rectangle and the image are needed for bottom-up.
void ImageThresholder::GetImageSizes(int *left, int *top, int *width, int *height, int *imagewidth,
                                     int *imageheight) {
  *left = rect_left_;
  *top = rect_top_;
  *width = rect_width_;
  *height = rect_height_;
  *imagewidth = image_width_;
  *imageheight = image_height_;
}

// Pix vs raw, which to use? Pix is the preferred input for efficiency,
// since raw buffers are copied.
// SetImage for Pix clones its input, so the source pix may be pixDestroyed
// immediately after, but may not go away until after the Thresholder has
// finished with it.
void ImageThresholder::SetImage(const Image pix) {
  if (pix_ != nullptr) {
    pix_.destroy();
  }
  Image src = pix;
  int depth;
  pixGetDimensions(src, &image_width_, &image_height_, &depth);
  // Convert the image as necessary so it is one of binary, plain RGB, or
  // 8 bit with no colormap. Guarantee that we always end up with our own copy,
  // not just a clone of the input.
  if (depth > 1 && depth < 8) {
    pix_ = pixConvertTo8(src, false);
  } else if (depth == 24) {
    // Packed 24 bpp is not plain RGB: most Leptonica functions
    // (e.g. pixRotateOrth) only accept RGB with 32 bpp.
    pix_ = pixConvert24To32(src);
  } else {
    pix_ = src.copy();
  }
  depth = pixGetDepth(pix_);
  pix_channels_ = depth / 8;
  pix_wpl_ = pixGetWpl(pix_);
  scale_ = 1;
  estimated_res_ = yres_ = pixGetYRes(pix_);
  Init();
}

/*----------------------------------------------------------------------*
 *                  Non-linear contrast normalization                   *
 *----------------------------------------------------------------------*/
/*!
 * \brief   pixNLNorm()
 *
 * \param[in]    pixs          8 or 32 bpp
 * \param[out]   ptresh        l_int32 global threshold value
 * \return       pixd          8 bpp grayscale, or NULL on error
 *
 * <pre>
 * Notes:
 *      (1) This composite operation is good for adaptively removing
 *          dark background. Adaption of Thomas Breuel's nlbin version
 *          from ocropus.
 *      (2) A good thresholder together NLNorm is WAN
 * </pre>
 */
Pix *ImageThresholder::pixNLNorm(Pix *pixs, int *pthresh) {
  l_int32 d, thresh, w1, h1, w2, h2, fgval, bgval;
  l_uint32 black_val, white_val;
  l_float32 factor, threshpos, avefg, avebg;
  PIX *pixg, *pixd, *pixd2;
  BOX *pixbox;
  NUMA *na;

  PROCNAME("pixNLNorm");

  if (!pixs || (d = pixGetDepth(pixs)) < 8) {
    return (PIX *)ERROR_PTR("pixs undefined or d < 8 bpp", procName, NULL);
  }
  if (d == 32) {
    // ITU-R 601-2 luma
    pixg = pixConvertRGBToGray(pixs, 0.299, 0.587, 0.114);
    // Legacy converting
    // pixg = pixConvertRGBToGray(pixs, 0.3, 0.4, 0.3);
  } else {
    pixg = pixConvertTo8(pixs, 0);
  }

  /// Normalize contrast
  //  pixGetBlackOrWhiteVal(pixg, L_GET_BLACK_VAL, &black_val);
  //  if (black_val>0) pixAddConstantGray(pixg, -1 * black_val);
  //  pixGetBlackOrWhiteVal(pixg, L_GET_WHITE_VAL, &white_val);
  //  if (white_val<255) pixMultConstantGray(pixg, (255. / white_val));
  pixd = pixMaxDynamicRange(pixg, L_LINEAR_SCALE);
  pixDestroy(&pixg);
  pixg = pixCopy(nullptr, pixd);
  pixDestroy(&pixd);

  /// Calculate flat version
  pixGetDimensions(pixg, &w1, &h1, NULL);
  pixd = pixScaleGeneral(pixg, 0.5, 0.5, 0.0, 0);
  pixd2 = pixRankFilter(pixd, 20, 2, 0.8);
  pixDestroy(&pixd);
  pixd = pixRankFilter(pixd2, 2, 20, 0.8);
  pixDestroy(&pixd2);
  pixGetDimensions(pixd, &w2, &h2, NULL);
  pixd2 = pixScaleGrayLI(pixd, (l_float32)w1 / (l_float32)w2,
                         (l_float32)h1 / (l_float32)h2);
  pixDestroy(&pixd);
  pixInvert(pixd2, pixd2);
  pixAddGray(pixg, pixg, pixd2);
  pixDestroy(&pixd2);

  /// Local contrast enhancement
  //  Ignore a border of 10 % and get a mean threshold,
  //  background and foreground value
  pixbox = boxCreate(w1 * 0.1, h1 * 0.1, w1 * 0.9, h1 * 0.9);
  na = pixGetGrayHistogramInRect(pixg, pixbox, 1);
  numaSplitDistribution(na, 0.1, &thresh, &avefg, &avebg, NULL, NULL, NULL);
  boxDestroy(&pixbox);
  numaDestroy(&na);

  /// Subtract by a foreground value and multiply by factor to
  //  set a background value to 255
  fgval = (l_int32)(avefg + 0.5);
  bgval = (l_int32)(avebg + 0.5);
  threshpos = (l_float32)(thresh - fgval) / (bgval - fgval);
  // Todo: fgval or fgval + slightly offset
  fgval = fgval; // + (l_int32) ((thresh - fgval)*.25);
  bgval = bgval +
          (l_int32)std::min((l_int32)((bgval - thresh) * .5), (255 - bgval));
  factor = 255. / (bgval - fgval);
  if (pthresh) {
    *pthresh = (l_int32)threshpos * factor - threshpos * .1;
  }
  pixAddConstantGray(pixg, -1 * fgval);
  pixMultConstantGray(pixg, factor);
  
  return pixg;
}

/*----------------------------------------------------------------------*
 *                          Thresholding                                *
 *----------------------------------------------------------------------*/

std::tuple<bool, Image, Image, Image> ImageThresholder::Threshold(
                                                      TessBaseAPI *api,
                                                      ThresholdMethod method) {
  Image pix_binary = nullptr;
  Image pix_thresholds = nullptr;

  // Layout analysis stores coordinates as TDimension (int16_t), so larger
  // images must be refused here just like in ThresholdToPix.
  if (image_width_ > INT16_MAX || image_height_ > INT16_MAX) {
    tprintf("Image too large: (%d, %d)\n", image_width_, image_height_);
    return std::make_tuple(false, nullptr, nullptr, nullptr);
  }

  if (pix_channels_ == 0) {
    // We have a binary image, but it still has to be copied, as this API
    // allows the caller to modify the output.
    Image original = GetPixRect();
    pix_binary = original.copy();
    original.destroy();
    return std::make_tuple(true, nullptr, pix_binary, nullptr);
  }

  auto pix_grey = GetPixRectGrey();

  int r;

  l_int32 pix_w, pix_h;
  pixGetDimensions(pix_, &pix_w, &pix_h, nullptr);

  bool thresholding_debug;
  api->GetBoolVariable("thresholding_debug", &thresholding_debug);
  if (thresholding_debug) {
    tprintf("\nimage width: %d  height: %d  ppi: %d\n", pix_w, pix_h, yres_);
  }

  if (method == ThresholdMethod::Sauvola && pix_w > 6 && pix_h > 6) {
    // pixSauvolaBinarizeTiled requires half_window_size >= 2.
    // Therefore window_size must be at least 4 which requires
    // pix_w and pix_h to be at least 7.
    int window_size;
    double window_size_factor;
    api->GetDoubleVariable("thresholding_window_size", &window_size_factor);
    window_size = window_size_factor * yres_;
    window_size = std::max(7, window_size);
    window_size = std::min(pix_w < pix_h ? pix_w - 3 : pix_h - 3, window_size);
    int half_window_size = window_size / 2;

    // factor for image division into tiles; >= 1
    l_int32 nx, ny;
    // tiles size will be approx. 250 x 250 pixels
    nx = std::max(1, (pix_w + 125) / 250);
    ny = std::max(1, (pix_h + 125) / 250);
    auto xrat = pix_w / nx;
    auto yrat = pix_h / ny;
    if (xrat < half_window_size + 2) {
      nx = pix_w / (half_window_size + 2);
    }
    if (yrat < half_window_size + 2) {
      ny = pix_h / (half_window_size + 2);
    }

    double kfactor;
    api->GetDoubleVariable("thresholding_kfactor", &kfactor);
    kfactor = std::max(0.0, kfactor);

    if (thresholding_debug) {
      tprintf("window size: %d  kfactor: %.3f  nx:%d  ny: %d\n", window_size, kfactor, nx, ny);
    }

    r = pixSauvolaBinarizeTiled(pix_grey, half_window_size, kfactor, nx, ny,
                                static_cast<PIX **>(pix_thresholds),
                                static_cast<PIX **>(pix_binary));
  } else { // if (method == ThresholdMethod::LeptonicaOtsu)
    int tile_size;
    double tile_size_factor;
    api->GetDoubleVariable("thresholding_tile_size", &tile_size_factor);
    tile_size = tile_size_factor * yres_;
    tile_size = std::max(16, tile_size);

    int smooth_size;
    double smooth_size_factor;
    api->GetDoubleVariable("thresholding_smooth_kernel_size",
                         &smooth_size_factor);
    smooth_size_factor = std::max(0.0, smooth_size_factor);
    smooth_size = smooth_size_factor * yres_;
    int half_smooth_size = smooth_size / 2;

    double score_fraction;
    api->GetDoubleVariable("thresholding_score_fraction", &score_fraction);

    if (thresholding_debug) {
      tprintf("tile size: %d  smooth_size: %d  score_fraction: %.2f\n", tile_size, smooth_size, score_fraction);
    }

    r = pixOtsuAdaptiveThreshold(pix_grey, tile_size, tile_size,
                                 half_smooth_size, half_smooth_size,
                                 score_fraction,
                                 static_cast<PIX **>(pix_thresholds),
                                 static_cast<PIX **>(pix_binary));
  }

  bool ok = (r == 0);
  return std::make_tuple(ok, pix_grey, pix_binary, pix_thresholds);
}

// Threshold the source image as efficiently as possible to the output Pix.
// Creates a Pix and sets pix to point to the resulting pointer.
// Caller must use pixDestroy to free the created Pix.
/// Returns false on error.
bool ImageThresholder::ThresholdToPix(Image *pix) {
  if (image_width_ > INT16_MAX || image_height_ > INT16_MAX) {
    tprintf("Image too large: (%d, %d)\n", image_width_, image_height_);
    return false;
  }
  // Handle binary image
  if (pix_channels_ == 0) {
    // We have a binary image, but it still has to be copied, as this API
    // allows the caller to modify the output.
    Image original = GetPixRect();
    *pix = original.copy();
    original.destroy();
    return true;
  }
  // Handle colormaps
  Image src = pix_;
  if (pixGetColormap(src)) {
    src = pixRemoveColormap(src, REMOVE_CMAP_BASED_ON_SRC);
    if (src == nullptr) {
      // A colormap with non-grey entries expands to 32 bpp, which can exceed
      // the Leptonica image size limit even when the 8 bpp source fits.
      tprintf("Failed to remove colormap: (%d, %d)\n", image_width_, image_height_);
      return false;
    }
  }
  OtsuThresholdRectToPix(src, pix);
  if (src != pix_) {
    src.destroy();
  }
  return true;
}

// Gets a pix that contains an 8 bit threshold value at each pixel. The
// returned pix may be an integer reduction of the binary image such that
// the scale factor may be inferred from the ratio of the sizes, even down
// to the extreme of a 1x1 pixel thresholds image.
// Ideally the 8 bit threshold should be the exact threshold used to generate
// the binary image in ThresholdToPix, but this is not a hard constraint.
// Returns nullptr if the input is binary. PixDestroy after use.
Image ImageThresholder::GetPixRectThresholds() {
  if (IsBinary()) {
    return nullptr;
  }
  Image pix_grey = GetPixRectGrey();
  int width = pixGetWidth(pix_grey);
  int height = pixGetHeight(pix_grey);
  std::vector<int> thresholds;
  std::vector<int> hi_values;
  OtsuThreshold(pix_grey, 0, 0, width, height, thresholds, hi_values);
  pix_grey.destroy();
  Image pix_thresholds = pixCreate(width, height, 8);
  int threshold = thresholds[0] > 0 ? thresholds[0] : 128;
  pixSetAllArbitrary(pix_thresholds, threshold);
  return pix_thresholds;
}

// Common initialization shared between SetImage methods.
void ImageThresholder::Init() {
  SetRectangle(0, 0, image_width_, image_height_);
}

// Get a clone/copy of the source image rectangle.
// The returned Pix must be pixDestroyed.
// This function will be used in the future by the page layout analysis, and
// the layout analysis that uses it will only be available with Leptonica,
// so there is no raw equivalent.
Image ImageThresholder::GetPixRect() {
  if (IsFullImage()) {
    // Just clone the whole thing.
    return pix_.clone();
  } else {
    // Crop to the given rectangle.
    Box *box = boxCreate(rect_left_, rect_top_, rect_width_, rect_height_);
    Image cropped = pixClipRectangle(pix_, box, nullptr);
    boxDestroy(&box);
    return cropped;
  }
}

// Get a clone/copy of the source image rectangle, reduced to greyscale,
// and at the same resolution as the output binary.
// The returned Pix must be pixDestroyed.
// Provided to the classifier to extract features from the greyscale image.
Image ImageThresholder::GetPixRectGrey() {
  auto pix = GetPixRect(); // May have to be reduced to grey.
  int depth = pixGetDepth(pix);
  if (depth != 8 || pixGetColormap(pix)) {
    if (depth == 24) {
      auto tmp = pixConvert24To32(pix);
      pix.destroy();
      pix = tmp;
    }
    auto result = pixConvertTo8(pix, false);
    pix.destroy();
    return result;
  }
  return pix;
}

// Get a clone/copy of the source image rectangle, reduced to normalized greyscale,
// and at the same resolution as the output binary.
// The returned Pix must be pixDestroyed.
// Provided to the classifier to extract features from the greyscale image.
Image ImageThresholder::GetPixNormRectGrey() {
  auto pix = GetPixRect();
  auto result = ImageThresholder::pixNLNorm(pix, nullptr);
  pix.destroy();
  return result;
}

// Otsu thresholds the rectangle, taking the rectangle from *this.
void ImageThresholder::OtsuThresholdRectToPix(Image src_pix, Image *out_pix) const {
  std::vector<int> thresholds;
  std::vector<int> hi_values;

  int num_channels = OtsuThreshold(src_pix, rect_left_, rect_top_, rect_width_, rect_height_,
                                   thresholds, hi_values);
  ThresholdRectToPix(src_pix, num_channels, thresholds, hi_values, out_pix);
}

/// Threshold the rectangle, taking everything except the src_pix
/// from the class, using thresholds/hi_values to the output pix.
/// NOTE that num_channels is the size of the thresholds and hi_values
// arrays and also the bytes per pixel in src_pix.
#if defined(TESSERACT_THRESHOLD_NEON)
// NEON path of ThresholdRectToPix for one 8-bit channel. A pixel is black when
// (pixel > threshold) == black_if_greater, exactly as the scalar loop decides.
// Leptonica stores 8-bit pixels big-endian within each 32-bit word and 1-bit
// pixels MSB-first, so 32 source pixels become one destination word.
void ImageThresholder::ThresholdRowsGray8NEON(const uint32_t *srcdata,
                                              int src_wpl, uint32_t *pixdata,
                                              int wpl, int threshold,
                                              bool black_if_greater) const {
  const uint8x16_t vthr =
      vdupq_n_u8(static_cast<uint8_t>(threshold < 0     ? 0
                                      : threshold > 255 ? 255
                                                        : threshold));
  static const uint8_t kBitWeights[16] = {128, 64, 32, 16, 8, 4, 2, 1,
                                          128, 64, 32, 16, 8, 4, 2, 1};
  const uint8x16_t weights = vld1q_u8(kBitWeights);
  // Source bytes of a row in pixel order: byte-reverse each 32-bit word (the
  // little-endian equivalent of GET_DATA_BYTE's n ^ 3 addressing).
  const int w0 = rect_left_ >> 2;
  const int off = rect_left_ & 3;
  const int nbytes = ((off + rect_width_ + 3) >> 2) << 2;
  std::vector<uint8_t> tmp(nbytes + 32);
  const uint8_t *row = tmp.data() + off;
  for (int y = 0; y < rect_height_; ++y) {
    const uint32_t *linedata = srcdata + (y + rect_top_) * src_wpl;
    const uint8_t *src8 = reinterpret_cast<const uint8_t *>(linedata + w0);
    int k = 0;
    for (; k + 16 <= nbytes; k += 16) {
      vst1q_u8(&tmp[k], vrev32q_u8(vld1q_u8(src8 + k)));
    }
    for (; k < nbytes; k += 4) {
      tmp[k] = src8[k + 3];
      tmp[k + 1] = src8[k + 2];
      tmp[k + 2] = src8[k + 1];
      tmp[k + 3] = src8[k];
    }
    uint32_t *pixline = pixdata + y * wpl;
    int x = 0;
    for (; x + 32 <= rect_width_; x += 32) {
      uint8x16_t a = vld1q_u8(row + x);
      uint8x16_t b = vld1q_u8(row + x + 16);
      uint8x16_t ma, mb;
      if (threshold < 0) {
        ma = vdupq_n_u8(0xff);
        mb = ma;
      } else if (threshold > 255) {
        ma = vdupq_n_u8(0);
        mb = ma;
      } else {
        ma = vcgtq_u8(a, vthr);
        mb = vcgtq_u8(b, vthr);
      }
      if (!black_if_greater) {
        ma = vmvnq_u8(ma);
        mb = vmvnq_u8(mb);
      }
      ma = vandq_u8(ma, weights);
      mb = vandq_u8(mb, weights);
      const uint32_t b0 = vaddv_u8(vget_low_u8(ma));
      const uint32_t b1 = vaddv_u8(vget_high_u8(ma));
      const uint32_t b2 = vaddv_u8(vget_low_u8(mb));
      const uint32_t b3 = vaddv_u8(vget_high_u8(mb));
      pixline[x >> 5] = (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
    }
    for (; x < rect_width_; ++x) {
      const int pixel = row[x];
      if ((pixel > threshold) == black_if_greater) {
        Image::setDataBit(pixline, x);
      } else {
        Image::clearDataBit(pixline, x);
      }
    }
  }
}
#endif

#if defined(TESSERACT_THRESHOLD_NEON)
// NEON path of ThresholdRectToPix for 32 bpp images (num_channels == 4): a
// pixel is black if any channel c with hi_values[c] >= 0 has (pixel >
// thresholds[c]) == (hi_values[c] == 0), as in the scalar loop. Channel c of a
// pixel is byte (c ^ 3) of its little-endian word, so vld4q deinterleaves 16
// pixels into per-channel vectors.
void ImageThresholder::ThresholdRowsRGBA32NEON(
    const uint32_t *srcdata, int src_wpl, uint32_t *pixdata, int wpl,
    const std::vector<int> &thresholds,
    const std::vector<int> &hi_values) const {
  static const uint8_t kBitWeights[16] = {128, 64, 32, 16, 8, 4, 2, 1,
                                          128, 64, 32, 16, 8, 4, 2, 1};
  const uint8x16_t weights = vld1q_u8(kBitWeights);
  uint8x16_t thr[4];
  for (int c = 0; c < 4; ++c) {
    thr[c] =
        vdupq_n_u8(static_cast<uint8_t>(hi_values[c] >= 0 ? thresholds[c] : 0));
  }
  auto black16 = [&](const uint8_t *p) {
    const uint8x16x4_t v = vld4q_u8(p);
    uint8x16_t black = vdupq_n_u8(0);
    for (int c = 0; c < 4; ++c) {
      if (hi_values[c] < 0) {
        continue;
      }
      uint8x16_t m = vcgtq_u8(v.val[c ^ 3], thr[c]);
      if (hi_values[c] != 0) {
        m = vmvnq_u8(m);
      }
      black = vorrq_u8(black, m);
    }
    const uint8x16_t w = vandq_u8(black, weights);
    return (static_cast<uint32_t>(vaddv_u8(vget_low_u8(w))) << 8) |
           vaddv_u8(vget_high_u8(w));
  };
  for (int y = 0; y < rect_height_; ++y) {
    const uint32_t *linedata = srcdata + (y + rect_top_) * src_wpl;
    const uint8_t *src8 =
        reinterpret_cast<const uint8_t *>(linedata + rect_left_);
    uint32_t *pixline = pixdata + y * wpl;
    int x = 0;
    for (; x + 32 <= rect_width_; x += 32) {
      pixline[x >> 5] =
          (black16(src8 + 4 * x) << 16) | black16(src8 + 4 * x + 64);
    }
    for (; x < rect_width_; ++x) {
      bool white_result = true;
      for (int ch = 0; ch < 4; ++ch) {
        int pixel = Image::getDataByte(linedata, (x + rect_left_) * 4 + ch);
        if (hi_values[ch] >= 0 &&
            (pixel > thresholds[ch]) == (hi_values[ch] == 0)) {
          white_result = false;
          break;
        }
      }
      if (white_result) {
        Image::clearDataBit(pixline, x);
      } else {
        Image::setDataBit(pixline, x);
      }
    }
  }
}
#endif

void ImageThresholder::ThresholdRectToPix(Image src_pix, int num_channels, const std::vector<int> &thresholds,
                                          const std::vector<int> &hi_values, Image *pix) const {
  *pix = pixCreate(rect_width_, rect_height_, 1);
  uint32_t *pixdata = pixGetData(*pix);
  int wpl = pixGetWpl(*pix);
  int src_wpl = pixGetWpl(src_pix);
  uint32_t *srcdata = pixGetData(src_pix);
  pixSetXRes(*pix, pixGetXRes(src_pix));
  pixSetYRes(*pix, pixGetYRes(src_pix));
#if defined(TESSERACT_THRESHOLD_NEON)
  if (num_channels == 1 && hi_values[0] >= 0) {
    ThresholdRowsGray8NEON(srcdata, src_wpl, pixdata, wpl, thresholds[0],
                           hi_values[0] == 0);
    return;
  }
  if (num_channels == 4 && [&] {
        for (int c = 0; c < 4; ++c) {
          if (hi_values[c] >= 0 && (thresholds[c] < 0 || thresholds[c] > 255)) {
            return false;
          }
        }
        return true;
      }()) {
    ThresholdRowsRGBA32NEON(srcdata, src_wpl, pixdata, wpl, thresholds,
                            hi_values);
    return;
  }
#endif
  for (int y = 0; y < rect_height_; ++y) {
    const uint32_t *linedata = srcdata + (y + rect_top_) * src_wpl;
    uint32_t *pixline = pixdata + y * wpl;
    for (int x = 0; x < rect_width_; ++x) {
      bool white_result = true;
      for (int ch = 0; ch < num_channels; ++ch) {
        int pixel = Image::getDataByte(linedata, (x + rect_left_) * num_channels + ch);
        if (hi_values[ch] >= 0 && (pixel > thresholds[ch]) == (hi_values[ch] == 0)) {
          white_result = false;
          break;
        }
      }
      if (white_result) {
        Image::clearDataBit(pixline, x);
      } else {
        Image::setDataBit(pixline, x);
      }
    }
  }
}

} // namespace tesseract.
