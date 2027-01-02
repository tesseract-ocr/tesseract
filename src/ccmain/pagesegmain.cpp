/**********************************************************************
 * File:        pagesegmain.cpp
 * Description: Top-level page segmenter for Tesseract.
 * Author:      Ray Smith
 *
 * (C) Copyright 2008, Google Inc.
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

#ifdef _WIN32
#  ifndef unlink
#    include <io.h>
#  endif
#else
#  include <unistd.h>
#endif // _WIN32

// Include automatically generated configuration file if running autoconf.
#ifdef HAVE_CONFIG_H
#  include "config_auto.h"
#endif

#include "blobbox.h"
#include "blread.h"
#include "colfind.h"
#include "debugpixa.h"
#ifndef DISABLED_LEGACY_ENGINE
#  include "equationdetect.h"
#endif
#include <tesseract/osdetect.h>
#include <chrono>
#include "image.h"     // for Image
#include "imagedata.h" // for ImageData
#include "imagefind.h"
#include "linefind.h"
#include "lstmrecognizer.h" // for LSTMRecognizer
#include "makerow.h"
#include "networkio.h" // for NetworkIO
#include "neurallines.h"
#include "tabvector.h"
#include "tesseractclass.h"
#include "tessvars.h"
#include "textord.h"
#include "tordmain.h"
#include "wordseg.h"

namespace tesseract {

// Max erosions to perform in removing an enclosing circle.
const int kMaxCircleErosions = 8;

// Helper to remove an enclosing circle from an image.
// If there isn't one, then the image will most likely get badly mangled.
// The returned pix must be pixDestroyed after use. nullptr may be returned
// if the image doesn't meet the trivial conditions that it uses to determine
// success.
static Image RemoveEnclosingCircle(Image pixs) {
  Image pixsi = pixInvert(nullptr, pixs);
  Image pixc = pixCreateTemplate(pixs);
  pixSetOrClearBorder(pixc, 1, 1, 1, 1, PIX_SET);
  pixSeedfillBinary(pixc, pixc, pixsi, 4);
  pixInvert(pixc, pixc);
  pixsi.destroy();
  Image pixt = pixs & pixc;
  l_int32 max_count;
  pixCountConnComp(pixt, 8, &max_count);
  // The count has to go up before we start looking for the minimum.
  l_int32 min_count = INT32_MAX;
  Image pixout = nullptr;
  for (int i = 1; i < kMaxCircleErosions; i++) {
    pixt.destroy();
    pixErodeBrick(pixc, pixc, 3, 3);
    pixt = pixs & pixc;
    l_int32 count;
    pixCountConnComp(pixt, 8, &count);
    if (i == 1 || count > max_count) {
      max_count = count;
      min_count = count;
    } else if (count < min_count) {
      min_count = count;
      pixout.destroy();
      pixout = pixt.copy(); // Save the best.
    } else {
      break; // We have passed by the best.
    }
  }
  pixt.destroy();
  pixc.destroy();
  return pixout;
}

#ifndef DISABLED_LEGACY_ENGINE
// A column of a page which is recognised column by column (see
// ColumnOrientations) is sure of its orientation if the score of its best
// orientation exceeds the score of every other one by kSureOrientationMargins
// times min_orientation_margin, and by kOrientationMarginPerBlob for each
// blob which was evaluated.
// The margin has to grow with the number of blobs because the scores are
// sums over the blobs, which drift apart even where the text cannot tell two
// orientations from each other. For the columns of horizontal text of 240
// newspaper pages with 1,000 blobs or more, the scores for 90 and for 270
// degrees differed by 14 or more for every eighth column and by up to 50,
// but by no more than 0.012 for each blob.
const double kSureOrientationMargins = 2.0;
const double kOrientationMarginPerBlob = 0.014;
#endif // ndef DISABLED_LEGACY_ENGINE

/**
 * Segment the page according to the current value of tessedit_pageseg_mode.
 * pix_binary_ is used as the source image and should not be nullptr.
 * On return the blocks list owns all the constructed page layout.
 */
int Tesseract::SegmentPage(const char *input_file, BLOCK_LIST *blocks, Tesseract *osd_tess,
                           OSResults *osr) {
  ASSERT_HOST(pix_binary_ != nullptr);
  int width = pixGetWidth(pix_binary_);
  int height = pixGetHeight(pix_binary_);
  // Get page segmentation mode.
  auto pageseg_mode = static_cast<PageSegMode>(static_cast<int>(tessedit_pageseg_mode));
  neural_row_lines_.clear();
  neural_pix_.destroy();
  for (auto &lang : sub_langs_) {
    lang->neural_row_lines_.clear();
    lang->neural_pix_.destroy();
  }
  // Only the LSTM recognizer can read the lines of the network.
  if (textord_neural_lines && lstm_recognizer_ != nullptr &&
      tessedit_ocr_engine_mode != OEM_TESSERACT_ONLY &&
      PSM_BLOCK_FIND_ENABLED(pageseg_mode) && blocks->empty() &&
      NeuralSegmentPage(pageseg_mode, blocks)) {
    // The other languages recognize the same line images.
    for (auto &lang : sub_langs_) {
      lang->neural_row_lines_ = neural_row_lines_;
      lang->neural_pix_ =
          neural_pix_ != nullptr ? neural_pix_.clone() : Image();
      lang->neural_origin_ = neural_origin_;
    }
    return 0;
  }
  // If a UNLV zone file can be found, use that instead of segmentation.
  if (!PSM_COL_FIND_ENABLED(pageseg_mode) && input_file != nullptr && input_file[0] != '\0') {
    std::string name = input_file;
    auto lastdot = name.find_last_of('.');
    if (lastdot != std::string::npos) {
      name.resize(lastdot);
    }
    read_unlv_file(name, width, height, blocks);
  }
  if (blocks->empty()) {
    // No UNLV file present. Work according to the PageSegMode.
    // First make a single block covering the whole image.
    BLOCK_IT block_it(blocks);
    auto *block = new BLOCK("", true, 0, 0, 0, 0, width, height);
    block->set_right_to_left(right_to_left());
    block_it.add_to_end(block);
  } else {
    // UNLV file present. Use PSM_SINGLE_BLOCK.
    pageseg_mode = PSM_SINGLE_BLOCK;
  }
  // The diacritic_blobs holds noise blobs that may be diacritics. They
  // are separated out on areas of the image that seem noisy and short-circuit
  // the layout process, going straight from the initial partition creation
  // right through to after word segmentation, where they are added to the
  // rej_cblobs list of the most appropriate word. From there classification
  // will determine whether they are used.
  BLOBNBOX_LIST diacritic_blobs;
  int auto_page_seg_ret_val = 0;
  TO_BLOCK_LIST to_blocks;
  if (PSM_OSD_ENABLED(pageseg_mode) || PSM_BLOCK_FIND_ENABLED(pageseg_mode) ||
      PSM_SPARSE(pageseg_mode)) {
    auto_page_seg_ret_val =
        AutoPageSeg(pageseg_mode, blocks, &to_blocks,
                    enable_noise_removal ? &diacritic_blobs : nullptr, osd_tess, osr);
    if (pageseg_mode == PSM_OSD_ONLY) {
      return auto_page_seg_ret_val;
    }
    // To create blobs from the image region bounds uncomment this line:
    //  to_blocks.clear();  // Uncomment to go back to the old mode.
  } else {
    deskew_ = FCOORD(1.0f, 0.0f);
    reskew_ = FCOORD(1.0f, 0.0f);
    if (pageseg_mode == PSM_CIRCLE_WORD) {
      Image pixcleaned = RemoveEnclosingCircle(pix_binary_);
      if (pixcleaned != nullptr) {
        pix_binary_.destroy();
        pix_binary_ = pixcleaned;
      }
    }
  }

  if (auto_page_seg_ret_val < 0) {
    return -1;
  }

  if (blocks->empty()) {
    if (textord_debug_tabfind) {
      tprintf("Empty page\n");
    }
    return 0; // AutoPageSeg found an empty page.
  }
  bool splitting = pageseg_devanagari_split_strategy != ShiroRekhaSplitter::NO_SPLIT;
  bool cjk_mode = textord_use_cjk_fp_model;

  textord_.TextordPage(pageseg_mode, reskew_, width, height, pix_binary_, pix_thresholds_,
                       pix_grey_, splitting || cjk_mode, &diacritic_blobs, blocks, &to_blocks, &gradient_);
  return auto_page_seg_ret_val;
}

// The cores of the lines cover a fifth of an upright page of text in the
// first pass of the line detection network, but less than a hundredth of a
// page which lies on its side. A page is looked at after a quarter turn if
// they cover less than kNeuralMinMaskFraction of it, which is also so for an
// upright page with little text, and it is taken to lie on its side if they
// then cover kNeuralTurnedFactor times as much.
const float kNeuralMinMaskFraction = 0.03f;
const float kNeuralTurnedFactor = 3.0f;
// The least part of a page which the cores of the lines must cover after a
// quarter turn.
const float kNeuralMinTurnedFraction = 0.0001f;
// Number of lines which are read both ways to find out whether the page is
// upside down, and the least number of them which gives an answer.
const int kNeuralOrientationLines = 12;
const int kNeuralMinOrientationLines = 3;
// The page is upside down if the mean output of the recognizer for these
// lines is larger by this much after a half turn. For 300 upright newspaper
// pages which the recognizer could read it was smaller by 0.13 or more, and
// for upside down pages larger by 0.24 or more. For a page in a typeface
// which the recognizer could not read it was larger by 0.01.
const float kNeuralOrientationMargin = 0.05f;
// and if it is no less than this, which it is not if neither way is right.
const float kNeuralMinOrientationOutput = 0.7f;
// Lines which are this many times wider than high tell the skew of the page.
const float kNeuralSkewLineAspect = 15.0f;

/**
 * Returns true if the lines, which were found in pix, are read better after
 * a half turn. Some of the widest lines are read both ways.
 */
bool Tesseract::NeuralLinesUpsideDown(Pix *pix,
                                      const std::vector<NeuralLine> &lines) {
  if (lstm_recognizer_ == nullptr || lines.empty()) {
    return false;
  }
  std::vector<size_t> widest(lines.size());
  for (size_t i = 0; i < lines.size(); ++i) {
    widest[i] = i;
  }
  std::stable_sort(widest.begin(), widest.end(), [&lines](size_t a, size_t b) {
    return lines[a].right - lines[a].left > lines[b].right - lines[b].left;
  });
  // The widest lines of all are often rules or parts of pictures: use lines
  // from the wider half.
  const size_t half = (lines.size() + 1) / 2;
  const size_t step = std::max<size_t>(1, half / kNeuralOrientationLines);
  double upright = 0.0, turned = 0.0;
  int num_lines = 0;
  for (size_t i = step / 2; i < half && num_lines < kNeuralOrientationLines;
       i += step) {
    TBOX pixel_box;
    std::unique_ptr<ImageData> im_data(
        GetNeuralLineImage(pix, lines[widest[i]], &pixel_box));
    if (im_data == nullptr) {
      continue;
    }
    float means[2] = {0.0f, 0.0f};
    bool ok = true;
    for (int down = 0; down < 2 && ok; ++down) {
      float scale_factor, min_output, sd;
      NetworkIO inputs, outputs;
      ok = lstm_recognizer_->RecognizeLine(*im_data, 0.0f, false, false,
                                           down != 0, &scale_factor, &inputs,
                                           &outputs);
      if (ok) {
        lstm_recognizer_->OutputStats(outputs, &min_output, &means[down], &sd);
      }
    }
    if (ok) {
      upright += means[0];
      turned += means[1];
      ++num_lines;
    }
  }
  if (num_lines < kNeuralMinOrientationLines) {
    return false;
  }
  if (textord_neural_lines_debug > 0) {
    tprintf(
        "Line detection network: mean output of %d lines %.3f, after a half "
        "turn %.3f\n",
        num_lines, upright / num_lines, turned / num_lines);
  }
  return turned > upright + kNeuralOrientationMargin * num_lines &&
         turned >= kNeuralMinOrientationOutput * num_lines;
}

// Part of the height of a line which lies below the baseline, if the image
// of the line does not show it.
const float kNeuralDescenderFraction = 0.17f;
// The baseline is looked for in this lower part of a line.
const float kNeuralBaselineZone = 0.6f;
// Number of black pixels per column of a line from which its image is used
// for the baseline.
const float kNeuralMinBaselinePixels = 2.0f;

// Returns the distance of the baseline of a line above its lower edge in
// pixels. Most characters stand on the baseline, so the number of black
// pixels in the rows of the line falls most from the row above the baseline
// to the row below it. binary is the upright page.
static float NeuralBaselineDrop(Image binary, const NeuralLine &line) {
  const size_t num_points = line.x.size();
  double mean_height = 0.0;
  for (size_t k = 0; k < num_points; ++k) {
    mean_height += line.lower[k] - line.upper[k];
  }
  mean_height /= std::max<size_t>(1, num_points);
  const float fallback =
      static_cast<float>(kNeuralDescenderFraction * mean_height);
  if (binary == nullptr || num_points < 2) {
    return fallback;
  }
  const int width = pixGetWidth(binary);
  const int height = pixGetHeight(binary);
  const int wpl = pixGetWpl(binary);
  const l_uint32 *data = pixGetData(binary);
  const int num_rows = static_cast<int>(kNeuralBaselineZone * mean_height);
  if (num_rows < 5) {
    return fallback;
  }
  // rows[d] counts the black pixels which are d + 1 pixels above the lower
  // edge.
  std::vector<int> rows(num_rows, 0);
  int num_columns = 0;
  int64_t num_black = 0;
  for (size_t k = 0; k + 1 < num_points; ++k) {
    const float x0 = line.x[k];
    const float x1 = line.x[k + 1];
    const int first = std::max(0, static_cast<int>(std::ceil(x0)));
    const int last = std::min(width - 1, static_cast<int>(std::ceil(x1)) - 1);
    for (int x = first; x <= last; ++x) {
      const float lower = line.lower[k] + (line.lower[k + 1] - line.lower[k]) *
                                              (x - x0) / (x1 - x0);
      const int bottom = IntCastRounded(lower);
      ++num_columns;
      for (int d = 0; d < num_rows; ++d) {
        const int y = bottom - 1 - d;
        if (y >= 0 && y < height && GET_DATA_BIT(data + y * wpl, x)) {
          ++rows[d];
          ++num_black;
        }
      }
    }
  }
  if (num_black < kNeuralMinBaselinePixels * num_columns) {
    return fallback;
  }
  int best_drop = -1;
  int best_fall = 0;
  for (int d = 2; d + 1 < num_rows; ++d) {
    const int fall = rows[d] + rows[d + 1] - rows[d - 1] - rows[d - 2];
    if (fall > best_fall) {
      best_fall = fall;
      best_drop = d;
    }
  }
  if (best_drop < 0) {
    return fallback;
  }
  // Round lower ends of characters make the fall start a row early.
  if (2 * rows[best_drop - 1] > rows[best_drop + 1]) {
    --best_drop;
  }
  return static_cast<float>(best_drop);
}

/**
 * Page segmentation with the line detection network: each line which the
 * network finds becomes a row with a single word, which the LSTM recognizer
 * reads as a whole line. Lines one below the other make a block.
 * With orientation detection (pageseg_mode), a page which lies on its side
 * or is upside down is turned before its lines are looked for.
 */
bool Tesseract::NeuralSegmentPage(PageSegMode pageseg_mode,
                                  BLOCK_LIST *blocks) {
  if (neural_line_finder_ == nullptr) {
    std::string filename = textord_neural_lines_model.c_str();
    if (filename.find('/') == std::string::npos &&
        filename.find('\\') == std::string::npos) {
      filename = datadir + filename;
    }
    auto finder = std::make_unique<NeuralLineFinder>();
    if (!finder->Init(filename)) {
      tprintf(
          "Warning: no line detection network, using the normal page "
          "segmentation\n");
      textord_neural_lines.set_value(false);
      return false;
    }
    neural_line_finder_ = std::move(finder);
  }
  std::vector<NeuralLine> lines;
  std::vector<NeuralImage> images;
  const auto start_time = std::chrono::steady_clock::now();
  // Number of quarter turns clockwise which make the page upright.
  int quarter_turns = 0;
  Image turned_pix;
  if (PSM_OSD_ENABLED(pageseg_mode)) {
    if (!neural_line_finder_->FindLines(BestPix(), &lines,
                                        kNeuralMinMaskFraction, &images)) {
      return false;
    }
    if (lines.empty()) {
      // Little text or text which is not horizontal.
      const float min_fraction = std::max(
          kNeuralMinTurnedFraction,
          kNeuralTurnedFactor * neural_line_finder_->last_mask_fraction());
      turned_pix = pixRotateOrth(BestPix(), 1);
      if (turned_pix != nullptr &&
          neural_line_finder_->FindLines(turned_pix, &lines, min_fraction,
                                         &images) &&
          !lines.empty()) {
        quarter_turns = 1;
      } else {
        turned_pix.destroy();
        if (!neural_line_finder_->FindLines(BestPix(), &lines, 0.0f, &images)) {
          return false;
        }
      }
    }
    if (NeuralLinesUpsideDown(turned_pix != nullptr ? turned_pix : BestPix(),
                              lines)) {
      quarter_turns += 2;
      turned_pix.destroy();
      turned_pix = pixRotateOrth(BestPix(), quarter_turns);
      if (turned_pix == nullptr ||
          !neural_line_finder_->FindLines(turned_pix, &lines, 0.0f, &images)) {
        turned_pix.destroy();
        return false;
      }
    }
  } else if (!neural_line_finder_->FindLines(BestPix(), &lines, 0.0f,
                                             &images)) {
    return false;
  }
  neural_pix_ = turned_pix;
  // Size of the upright page.
  const int width = quarter_turns % 2 == 0 ? ImageWidth() : ImageHeight();
  const int height = quarter_turns % 2 == 0 ? ImageHeight() : ImageWidth();
  // The coordinates of the blocks are those of the image, turned about its
  // lower left corner until the text is upright.
  static const FCOORD kReRotations[4] = {FCOORD(1.0f, 0.0f), FCOORD(0.0f, 1.0f),
                                         FCOORD(-1.0f, 0.0f),
                                         FCOORD(0.0f, -1.0f)};
  const FCOORD re_rotation = kReRotations[quarter_turns];
  neural_origin_ =
      ICOORD(quarter_turns >= 2 ? width : 0,
             quarter_turns == 0 || quarter_turns == 3 ? height : 0);
  const int origin_x = neural_origin_.x();
  const int origin_y = neural_origin_.y();
  if (textord_neural_lines_debug > 0) {
    const std::chrono::duration<double> seconds =
        std::chrono::steady_clock::now() - start_time;
    tprintf(
        "Line detection network: %zu lines, %zu images, scale %.3f, %d quarter "
        "turns, %.1f s\n",
        lines.size(), images.size(), neural_line_finder_->last_scale(),
        quarter_turns, seconds.count());
  }
  auto clip_x = [width, origin_x](float x) {
    return ClipToRange(IntCastRounded(x), 0, width) - origin_x;
  };
  auto clip_y = [height, origin_y](float y) {
    return origin_y - ClipToRange(IntCastRounded(y), 0, height);
  };
  // Slopes of the baselines of the wide lines, for the skew of the page.
  std::vector<double> slopes;
  // The upright binary page, which shows where the characters stand.
  Image binary = pixRotateOrth(pix_binary_, quarter_turns);
  BLOCK_IT block_it(blocks);
  for (size_t first = 0; first < lines.size();) {
    size_t end = first + 1;
    while (end < lines.size() && lines[end].block == lines[first].block) {
      ++end;
    }
    TBOX block_box;
    for (size_t i = first; i < end; ++i) {
      const NeuralLine &line = lines[i];
      block_box += TBOX(clip_x(line.left), clip_y(line.bottom),
                        clip_x(line.right), clip_y(line.top));
    }
    auto *block =
        new BLOCK("", true, 0, 0, block_box.left(), block_box.bottom(),
                  block_box.right(), block_box.top());
    block->set_right_to_left(right_to_left());
    block->set_re_rotation(re_rotation);
    ROW_IT row_it(block->row_list());
    for (size_t i = first; i < end; ++i) {
      const NeuralLine &line = lines[i];
      const TBOX box(clip_x(line.left), clip_y(line.bottom), clip_x(line.right),
                     clip_y(line.top));
      if (box.width() < 2 || box.height() < 2) {
        continue;
      }
      if (textord_neural_lines_debug > 1) {
        tprintf("Line %zu block %d:", i, line.block);
        for (size_t k = 0; k < line.x.size(); ++k) {
          tprintf(" %.1f,%.1f,%.1f", line.x[k], line.upper[k], line.lower[k]);
        }
        tprintf("\n");
      }
      // The baseline is a straight line through the lower edge, raised to
      // where the characters stand. The first and the last point were moved
      // outwards along the x axis, which makes a line that is not level look
      // more level than it is: they are left out if enough points remain.
      const float drop = NeuralBaselineDrop(binary, line);
      const size_t num_points = line.x.size();
      const size_t skip = num_points >= 4 ? 1 : 0;
      const size_t n = num_points - 2 * skip;
      double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0, line_height = 0.0;
      for (size_t k = skip; k < num_points - skip; ++k) {
        line_height += line.lower[k] - line.upper[k];
      }
      line_height /= n;
      for (size_t k = skip; k < num_points - skip; ++k) {
        const double x = line.x[k] - origin_x;
        // As in NeuralBaseline.
        const double y =
            origin_y - (line.lower[k] - drop -
                        0.25 * (line.lower[k] - line.upper[k] - line_height));
        sx += x;
        sy += y;
        sxx += x * x;
        sxy += x * y;
      }
      const double denominator = n * sxx - sx * sx;
      const double slope =
          denominator > 0.0 ? (n * sxy - sx * sy) / denominator : 0.0;
      if (line.right - line.left >= kNeuralSkewLineAspect * line_height) {
        slopes.push_back(slope);
      }
      std::vector<int32_t> xstarts = {box.left()};
      std::vector<double> coeffs;
      // A line which is not straight gets a baseline of several straight
      // parts, which meet at the points of NeuralBaseline.
      const std::vector<std::pair<float, float>> points =
          NeuralBaseline(line, drop);
      for (size_t k = 0; points.size() > 2 && k + 1 < points.size(); ++k) {
        const double x0 = points[k].first - origin_x;
        const double x1 = points[k + 1].first - origin_x;
        const double y0 = origin_y - points[k].second;
        const double y1 = origin_y - points[k + 1].second;
        const int x_end =
            k + 2 < points.size() ? IntCastRounded(x1) : box.right();
        if (x1 <= x0 || x_end <= xstarts.back() || x_end > box.right()) {
          continue;
        }
        const double part_slope = (y1 - y0) / (x1 - x0);
        coeffs.insert(coeffs.end(), {0.0, part_slope, y0 - part_slope * x0});
        xstarts.push_back(x_end);
      }
      if (xstarts.back() != box.right()) {
        xstarts.assign(2, box.left());
        xstarts[1] = box.right();
        coeffs = {0.0, slope, (sy - slope * sx) / n};
      }
      auto *row = new ROW(static_cast<int32_t>(xstarts.size()) - 1,
                          xstarts.data(), coeffs.data(), 0.5f * line_height,
                          0.25f * line_height, -0.25f * line_height, 0,
                          std::max(1, IntCastRounded(line_height / 3)));
      C_BLOB_LIST blobs;
      C_BLOB_IT blob_it(&blobs);
      blob_it.add_after_then_move(C_BLOB::FakeBlob(box));
      auto *word = new WERD(&blobs, 0, nullptr);
      word->set_flag(W_BOL, true);
      word->set_flag(W_EOL, true);
      WERD_IT word_it(row->word_list());
      word_it.add_after_then_move(word);
      row->recalc_bounding_box();
      row_it.add_after_then_move(row);
      neural_row_lines_.emplace(row, line);
    }
    if (block->row_list()->empty()) {
      delete block;
    } else {
      block->compute_row_margins();
      block_it.add_after_then_move(block);
    }
    first = end;
  }
  binary.destroy();
  // Each image gets a block of its own after the text. The text lines inside
  // an image are kept, because an image may show text.
  if (!block_it.empty()) {
    block_it.move_to_last();
  }
  for (const NeuralImage &image : images) {
    const TBOX box(clip_x(image.left), clip_y(image.bottom),
                   clip_x(image.right), clip_y(image.top));
    if (box.width() < 2 || box.height() < 2) {
      continue;
    }
    auto *block = new BLOCK("", true, 0, 0, box.left(), box.bottom(),
                            box.right(), box.top());
    block->pdblk.set_poly_block(new POLY_BLOCK(box, PT_FLOWING_IMAGE));
    block->set_right_to_left(right_to_left());
    block->set_re_rotation(re_rotation);
    // A block which is not text has one row with one word.
    int32_t xstarts[2] = {box.left(), box.right()};
    double coeffs[3] = {0.0, 0.0, static_cast<double>(box.bottom())};
    const float box_height = box.height();
    auto *row = new ROW(1, xstarts, coeffs, box_height / 2.0f,
                        box_height / 4.0f, box_height / 4.0f, 0, 1);
    C_BLOB_LIST blobs;
    C_BLOB_IT blob_it(&blobs);
    blob_it.add_after_then_move(C_BLOB::FakeBlob(box));
    WERD_IT word_it(row->word_list());
    word_it.add_after_then_move(new WERD(&blobs, 0, nullptr));
    row->recalc_bounding_box();
    ROW_IT row_it(block->row_list());
    row_it.add_after_then_move(row);
    block_it.add_after_then_move(block);
  }
  // The skew of the page is that of the median of its wide lines.
  gradient_ = 0.0f;
  if (!slopes.empty()) {
    const auto middle = slopes.begin() + slopes.size() / 2;
    std::nth_element(slopes.begin(), middle, slopes.end());
    gradient_ = static_cast<float>(*middle);
  }
  reskew_ = FCOORD(1.0f, gradient_);
  reskew_.normalise();
  deskew_ = FCOORD(reskew_.x(), -reskew_.y());
  block_it.set_to_list(blocks);
  for (block_it.mark_cycle_pt(); !block_it.cycled_list(); block_it.forward()) {
    block_it.data()->set_skew(reskew_);
  }
  return true;
}

/**
 * Auto page segmentation. Divide the page image into blocks of uniform
 * text linespacing and images.
 *
 * Resolution (in ppi) is derived from the input image.
 *
 * The output goes in the blocks list with corresponding TO_BLOCKs in the
 * to_blocks list.
 *
 * If !PSM_COL_FIND_ENABLED(pageseg_mode), then no attempt is made to divide
 * the image into columns, but multiple blocks are still made if the text is
 * of non-uniform linespacing.
 *
 * If diacritic_blobs is non-null, then diacritics/noise blobs, that would
 * confuse layout analysis by causing textline overlap, are placed there,
 * with the expectation that they will be reassigned to words later and
 * noise/diacriticness determined via classification.
 *
 * If osd (orientation and script detection) is true then that is performed
 * as well. If only_osd is true, then only orientation and script detection is
 * performed. If osd is desired, (osd or only_osd) then osr_tess must be
 * another Tesseract that was initialized especially for osd, and the results
 * will be output into osr (orientation and script result).
 */
int Tesseract::AutoPageSeg(PageSegMode pageseg_mode, BLOCK_LIST *blocks, TO_BLOCK_LIST *to_blocks,
                           BLOBNBOX_LIST *diacritic_blobs, Tesseract *osd_tess, OSResults *osr) {
  Image photomask_pix = nullptr;
  Image musicmask_pix = nullptr;
  // The blocks made by the ColumnFinder. Moved to blocks before return.
  BLOCK_LIST found_blocks;
  TO_BLOCK_LIST temp_blocks;

  ColumnFinder *finder = SetupPageSegAndDetectOrientation(
      pageseg_mode, blocks, osd_tess, osr, &temp_blocks, &photomask_pix,
      pageseg_apply_music_mask ? &musicmask_pix : nullptr);
  int result = 0;
  if (finder != nullptr) {
    TO_BLOCK_IT to_block_it(&temp_blocks);
    TO_BLOCK *to_block = to_block_it.data();
    if (musicmask_pix != nullptr) {
      // TODO(rays) pass the musicmask_pix into FindBlocks and mark music
      // blocks separately. For now combine with photomask_pix.
      photomask_pix |= musicmask_pix;
    }
#ifndef DISABLED_LEGACY_ENGINE
    if (equ_detect_) {
      finder->SetEquationDetect(equ_detect_);
    }
#endif // ndef DISABLED_LEGACY_ENGINE
    result = finder->FindBlocks(pageseg_mode, to_block,
                                photomask_pix, pix_thresholds_, pix_grey_, &pixa_debug_,
                                &found_blocks, diacritic_blobs, to_blocks);
    if (result >= 0) {
      finder->GetDeskewVectors(&deskew_, &reskew_);
    }
    delete finder;
  }
  photomask_pix.destroy();
  musicmask_pix.destroy();
  if (result < 0) {
    return result;
  }

  blocks->clear();
  BLOCK_IT block_it(blocks);
  // Move the found blocks to the input/output blocks.
  block_it.add_list_after(&found_blocks);
  return result;
}

// Helper adds all the scripts from sid_set converted to ids from osd_set to
// allowed_ids.
static void AddAllScriptsConverted(const UNICHARSET &sid_set, const UNICHARSET &osd_set,
                                   std::vector<int> *allowed_ids) {
  for (int i = 0; i < sid_set.get_script_table_size(); ++i) {
    if (i != sid_set.null_sid()) {
      const char *script = sid_set.get_script_from_script_id(i);
      allowed_ids->push_back(osd_set.get_script_id_from_name(script));
    }
  }
}

/**
 * Sets up auto page segmentation, determines the orientation, and corrects it.
 * Somewhat arbitrary chunk of functionality, factored out of AutoPageSeg to
 * facilitate testing.
 * photo_mask_pix is a pointer to a nullptr pointer that will be filled on
 * return with the leptonica photo mask, which must be pixDestroyed by the
 * caller. to_blocks is an empty list that will be filled with (usually a
 * single) block that is used during layout analysis. This ugly API is required
 * because of the possibility of a unlv zone file.
 * TODO(rays) clean this up.
 * See AutoPageSeg for other arguments.
 * The returned ColumnFinder must be deleted after use.
 */
ColumnFinder *Tesseract::SetupPageSegAndDetectOrientation(PageSegMode pageseg_mode,
                                                          BLOCK_LIST *blocks, Tesseract *osd_tess,
                                                          OSResults *osr, TO_BLOCK_LIST *to_blocks,
                                                          Image *photo_mask_pix,
                                                          Image *music_mask_pix) {
  int vertical_x = 0;
  int vertical_y = 1;
  TabVector_LIST v_lines;
  TabVector_LIST h_lines;

  ASSERT_HOST(pix_binary_ != nullptr);
  if (tessedit_dump_pageseg_images) {
    pixa_debug_.AddPix(pix_binary_, "PageSegInput");
  }
  // Leptonica is used to find the rule/separator lines in the input. The font
  // style pass needs the removed lines, because a long underline is one of
  // them.
  Image pix_with_lines = lstm_font_attributes ? pix_binary_.copy() : nullptr;
  LineFinder::FindAndRemoveLines(source_resolution_, textord_tabfind_show_vlines, pix_binary_,
                                 &vertical_x, &vertical_y, music_mask_pix, &v_lines, &h_lines);
  pix_removed_lines_.destroy();
  if (pix_with_lines != nullptr) {
    pixSubtract(pix_with_lines, pix_with_lines, pix_binary_);
    pix_removed_lines_ = pix_with_lines;
  }
  if (tessedit_dump_pageseg_images) {
    pixa_debug_.AddPix(pix_binary_, "NoLines");
  }
  // Leptonica is used to find a mask of the photo regions in the input.
  *photo_mask_pix = ImageFind::FindImages(pix_binary_, &pixa_debug_);
  if (tessedit_dump_pageseg_images) {
    Image pix_no_image_ = nullptr;
    if (*photo_mask_pix != nullptr) {
      pix_no_image_ = pixSubtract(nullptr, pix_binary_, *photo_mask_pix);
    } else {
      pix_no_image_ = pix_binary_.clone();
    }
    pixa_debug_.AddPix(pix_no_image_, "NoImages");
    pix_no_image_.destroy();
  }
  if (!PSM_COL_FIND_ENABLED(pageseg_mode)) {
    v_lines.clear();
  }

  // The rest of the algorithm uses the usual connected components.
  textord_.find_components(pix_binary_, blocks, to_blocks);

  TO_BLOCK_IT to_block_it(to_blocks);
  // There must be exactly one input block.
  // TODO(rays) handle new textline finding with a UNLV zone file.
  ASSERT_HOST(to_blocks->singleton());
  TO_BLOCK *to_block = to_block_it.data();
  TBOX blkbox = to_block->block->pdblk.bounding_box();
  ColumnFinder *finder = nullptr;
  int estimated_resolution = source_resolution_;
  if (source_resolution_ == kMinCredibleResolution) {
    // Try to estimate resolution from typical body text size.
    int res = IntCastRounded(to_block->line_size * kResolutionEstimationFactor);
    if (res > estimated_resolution && res < kMaxCredibleResolution) {
      estimated_resolution = res;
      tprintf("Estimating resolution as %d\n", estimated_resolution);
    }
  }

  if (to_block->line_size >= 2) {
    finder = new ColumnFinder(static_cast<int>(to_block->line_size), blkbox.botleft(),
                              blkbox.topright(), estimated_resolution, textord_use_cjk_fp_model,
                              textord_tabfind_aligned_gap_fraction, &v_lines, &h_lines, vertical_x,
                              vertical_y);

    finder->SetupAndFilterNoise(pageseg_mode, *photo_mask_pix, to_block);

  #ifndef DISABLED_LEGACY_ENGINE
    if (equ_detect_) {
      equ_detect_->LabelSpecialText(to_block);
    }
  #endif

    BLOBNBOX_CLIST osd_blobs;
    // osd_orientation is the number of 90 degree rotations to make the
    // characters upright. (See tesseract/osdetect.h for precise definition.)
    // We want the text lines horizontal, (vertical text indicates vertical
    // textlines) which may conflict (eg vertically written CJK).
    int osd_orientation = 0;
    bool vertical_text =
        textord_tabfind_force_vertical_text || pageseg_mode == PSM_SINGLE_BLOCK_VERT_TEXT;
    if (!vertical_text && textord_tabfind_vertical_text && PSM_ORIENTATION_ENABLED(pageseg_mode)) {
      vertical_text = finder->IsVerticallyAlignedText(textord_tabfind_vertical_text_ratio, to_block,
                                                      &osd_blobs);
    }

  #ifndef DISABLED_LEGACY_ENGINE
    if (PSM_OSD_ENABLED(pageseg_mode) && osd_tess != nullptr && osr != nullptr) {
      std::vector<int> osd_scripts;
      if (osd_tess != this) {
        // We are running osd as part of layout analysis, so constrain the
        // scripts to those allowed by *this.
        AddAllScriptsConverted(unicharset, osd_tess->unicharset, &osd_scripts);
        for (auto &lang : sub_langs_) {
          AddAllScriptsConverted(lang->unicharset, osd_tess->unicharset, &osd_scripts);
        }
      }
      int num_evaluated =
          os_detect_blobs(&osd_scripts, &osd_blobs, osr, osd_tess);
      if (pageseg_mode == PSM_OSD_ONLY) {
        delete finder;
        return nullptr;
      }
      // Not null if the image is a column of a page which is recognised
      // column by column.
      ColumnOrientations *columns = column_orientations_;
      bool sure_column = false;
      if (columns != nullptr && columns->forced_orientation < 0 &&
          num_evaluated > 0) {
        // Evaluate more blobs until the column is sure of its orientation, or
        // until no blob is left.
        int more_blobs = 0;
        do {
          num_evaluated += more_blobs;
          sure_column = osr->best_result.oconfidence >=
                        kSureOrientationMargins * min_orientation_margin +
                            kOrientationMarginPerBlob * num_evaluated;
          more_blobs = sure_column
                           ? 0
                           : os_detect_more_blobs(&osd_scripts, &osd_blobs,
                                                  num_evaluated, osr, osd_tess);
        } while (more_blobs > 0);
      }
      osd_orientation = osr->best_result.orientation_id;
      double osd_score = osr->orientations[osd_orientation];
      double osd_margin = min_orientation_margin * 2;
      for (int i = 0; i < 4; ++i) {
        if (i != osd_orientation && osd_score - osr->orientations[i] < osd_margin) {
          osd_margin = osd_score - osr->orientations[i];
        }
      }
      int best_script_id = osr->best_result.script_id;
      const char *best_script_str = osd_tess->unicharset.get_script_from_script_id(best_script_id);
      bool cjk = best_script_id == osd_tess->unicharset.han_sid() ||
                 best_script_id == osd_tess->unicharset.hiragana_sid() ||
                 best_script_id == osd_tess->unicharset.katakana_sid() ||
                 strcmp("Japanese", best_script_str) == 0 ||
                 strcmp("Korean", best_script_str) == 0 || strcmp("Hangul", best_script_str) == 0;
      if (cjk) {
        finder->set_cjk_script(true);
      }
      bool weak_margin = osd_margin < min_orientation_margin;
      if (columns != nullptr) {
        columns->detected = true;
        columns->sure = sure_column;
        if (columns->forced_orientation >= 0) {
          // The caller has decided.
          osd_orientation = columns->forced_orientation;
          weak_margin = false;
        } else if (sure_column) {
          // The column has its own orientation, which the columns after it
          // which are not sure take.
          columns->sure_blobs[osd_orientation] += osd_blobs.length();
          weak_margin = false;
        } else {
          // The column takes the orientation of the sure columns before it.
          // That needs a script which is written in horizontal lines only:
          // for other scripts the direction of the text lines does not tell
          // which orientations are possible.
          const int sure_orientation =
              cjk ? -1 : columns->Orientation(vertical_text);
          if (sure_orientation >= 0) {
            tprintf(
                "OSD: Margin %.2f for %d of %d blobs is not sure, "
                "using orientation of the sure columns: %d\n",
                osr->best_result.oconfidence, num_evaluated, osd_blobs.length(),
                sure_orientation);
            osd_orientation = sure_orientation;
            weak_margin = false;
          }
          // Else the margin decides as it does for a page.
        }
      }
      if (weak_margin) {
        // The margin is weak.
        if (!cjk && !vertical_text && osd_orientation == 2) {
          // upside down latin text is improbable with such a weak margin.
          tprintf(
              "OSD: Weak margin (%.2f), horiz textlines, not CJK: "
              "Don't rotate.\n",
              osd_margin);
          osd_orientation = 0;
        } else {
          tprintf(
              "OSD: Weak margin (%.2f) for %d blob text block, "
              "but using orientation anyway: %d\n",
              osd_margin, osd_blobs.length(), osd_orientation);
        }
      }
      if (columns != nullptr) {
        columns->orientation = osd_orientation;
      }
    }
  #endif // ndef DISABLED_LEGACY_ENGINE

    osd_blobs.shallow_clear();
    finder->CorrectOrientation(to_block, vertical_text, osd_orientation);
  }

  return finder;
}

} // namespace tesseract.
