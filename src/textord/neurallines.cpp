///////////////////////////////////////////////////////////////////////
// File:        neurallines.cpp
// Description: Text line detection with a small convolutional network.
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
///////////////////////////////////////////////////////////////////////

// The network is a small U-Net which was trained to mark the core of each
// text line of a page: the area of the line, shrunk at all sides so that
// neighbouring lines do not touch. The connected components of that mask
// are the lines. The page is looked at twice: a first time at a fixed small
// size only to learn how tall its lines are, and a second time scaled so
// that a line has the height the network was trained with.
//
// File format of the weights (all values little endian):
//   8 bytes  "TessNLin"
//   uint32   version (1)
//   float32  height of a text line in the input of the network, in pixels
//   uint32   number of convolutions (18)
//   for each convolution:
//     uint32   output channels, input channels, kernel size (1 or 3),
//              step (1 or 2), ReLU (0 or 1)
//     float32  weights [output][input][ky][kx], with batch normalization
//              folded in
//     float32  bias [output]

#include "neurallines.h"

#include "serialis.h" // for TFile
#include "tprintf.h"

#include <allheaders.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <numeric>

namespace tesseract {

// Largest number of channels and convolutions which a file may ask for.
const uint32_t kMaxChannels = 4096;
const uint32_t kNumLayers = 18;
// Number of convolutions of the branch for images, which may follow.
const uint32_t kNumImageLayers = 4;
// The branch for images starts at the output of this convolution.
const int kImageInput = 9;
// The size of the input of the network is a multiple of this.
const int kSizeUnit = 16;
// The first pass looks at the page with its longer side scaled to half of
// this many pixels at most.
const float kFirstPassSize = 4000.0f;
// The core of a line in the training data is this thick, in line heights.
const float kCoreThickness = 0.4f;
// The core was shrunk by these parts of its thickness at top and bottom, and
// at each end.
const float kGrowVertical = 0.75f;
const float kGrowHorizontal = 1.25f;
// Smallest area in pixels and width of a component which is a line.
const int kMinArea = 6;
const int kMinWidth = 2;
// An image is where the branch for images says so with at least this
// probability.
const float kImageThreshold = 0.98f;
// An image is at least this many line heights wide and high, and it fills at
// least this part of its bounding box.
const float kMinImageSize = 4.0f;
const float kMinImageFill = 0.5f;
// The box of an image grows by at most this many line heights on each side.
const float kImageGrowth = 1.5f;
// A box of an image at the edge of the page is removed if more than this part
// of its pixels is dark.
const float kMaxEdgeImageDark = 0.6f;
// Distance in pixels of the points of the edges of a line.
const int kPointStep = 24;
// The network works on bands of this many rows of the scaled page, with a
// margin of rows of the neighbouring bands as context. Both are multiples of
// kSizeUnit. A margin of 4 line heights changes very few lines.
const int kBandRows = 768;
const int kBandMargin = 64;
// More lines than this are not put into blocks: the tables for that would be
// too large.
const size_t kMaxOrderedLines = 20000;

void NeuralPlanes::Resize(int channels, int height, int width) {
  channels_ = channels;
  height_ = height;
  width_ = width;
  stride_ = static_cast<size_t>(width) + 2;
  data_.assign(static_cast<size_t>(channels) * (height + 2) * stride_, 0.0f);
}

// Tells the compiler that nothing else points to the same memory, which
// lets it use SIMD instructions for the loops.
#if defined(_MSC_VER)
#  define TESS_RESTRICT __restrict
#else
#  define TESS_RESTRICT __restrict__
#endif

// Adds the weighted sum of three neighbours of the input row to up to four
// output rows. p points to the left neighbour of the first pixel.
static void AddRow3(const float *TESS_RESTRICT p, int width, int step,
                    int num_out, const float *const *weights,
                    float *const *outs) {
  if (num_out == 4 && step == 1) {
    const float *w0 = weights[0], *w1 = weights[1], *w2 = weights[2],
                *w3 = weights[3];
    float *TESS_RESTRICT a0 = outs[0];
    float *TESS_RESTRICT a1 = outs[1];
    float *TESS_RESTRICT a2 = outs[2];
    float *TESS_RESTRICT a3 = outs[3];
    const float w00 = w0[0], w01 = w0[1], w02 = w0[2];
    const float w10 = w1[0], w11 = w1[1], w12 = w1[2];
    const float w20 = w2[0], w21 = w2[1], w22 = w2[2];
    const float w30 = w3[0], w31 = w3[1], w32 = w3[2];
#pragma omp simd
    for (int x = 0; x < width; ++x) {
      const float v0 = p[x], v1 = p[x + 1], v2 = p[x + 2];
      a0[x] += w00 * v0 + w01 * v1 + w02 * v2;
      a1[x] += w10 * v0 + w11 * v1 + w12 * v2;
      a2[x] += w20 * v0 + w21 * v1 + w22 * v2;
      a3[x] += w30 * v0 + w31 * v1 + w32 * v2;
    }
    return;
  }
  for (int k = 0; k < num_out; ++k) {
    const float w0 = weights[k][0], w1 = weights[k][1], w2 = weights[k][2];
    float *TESS_RESTRICT a = outs[k];
#pragma omp simd
    for (int x = 0; x < width; ++x) {
      const float *q = p + static_cast<size_t>(x) * step;
      a[x] += w0 * q[0] + w1 * q[1] + w2 * q[2];
    }
  }
}

void NeuralConv::Forward(const std::vector<const NeuralPlanes *> &inputs,
                         NeuralPlanes *output) const {
  const int in_height = inputs[0]->height();
  const int in_width = inputs[0]->width();
  const int height = (in_height - 1) / stride + 1;
  const int width = (in_width - 1) / stride + 1;
  output->Resize(out_channels, height, width);
  const int ksq = kernel * kernel;
  const int kBlock = 4;
  for (int y = 0; y < height; ++y) {
    for (int oc = 0; oc < out_channels; oc += kBlock) {
      const int num_out = std::min(kBlock, out_channels - oc);
      float *outs[kBlock];
      const float *wts[kBlock];
      for (int k = 0; k < num_out; ++k) {
        outs[k] = output->Row(oc + k, y);
        std::fill(outs[k], outs[k] + width, bias[oc + k]);
      }
      int ic_base = 0;
      for (const NeuralPlanes *input : inputs) {
        for (int ic = 0; ic < input->channels(); ++ic) {
          const size_t w_index = static_cast<size_t>(ic_base + ic) * ksq;
          if (kernel == 3) {
            for (int ky = 0; ky < 3; ++ky) {
              const float *p = input->Row(ic, y * stride + ky - 1) - 1;
              for (int k = 0; k < num_out; ++k) {
                wts[k] =
                    &weights[static_cast<size_t>(oc + k) * in_channels * ksq +
                             w_index + ky * 3];
              }
              AddRow3(p, width, stride, num_out, wts, outs);
            }
          } else {
            const float *TESS_RESTRICT p = input->Row(ic, y * stride);
            for (int k = 0; k < num_out; ++k) {
              const float w =
                  weights[static_cast<size_t>(oc + k) * in_channels + w_index];
              float *TESS_RESTRICT a = outs[k];
#pragma omp simd
              for (int x = 0; x < width; ++x) {
                a[x] += w * p[static_cast<size_t>(x) * stride];
              }
            }
          }
        }
        ic_base += input->channels();
      }
      if (relu) {
        for (int k = 0; k < num_out; ++k) {
          float *TESS_RESTRICT a = outs[k];
#pragma omp simd
          for (int x = 0; x < width; ++x) {
            a[x] = a[x] > 0.0f ? a[x] : 0.0f;
          }
        }
      }
    }
  }
}

void NeuralUpsample2(const NeuralPlanes &input, NeuralPlanes *output) {
  const int height = input.height();
  const int width = input.width();
  output->Resize(input.channels(), height * 2, width * 2);
  std::vector<float> mixed(width);
  for (int c = 0; c < input.channels(); ++c) {
    for (int oy = 0; oy < height * 2; ++oy) {
      // Output pixel oy has its centre at (oy + 0.5) / 2 - 0.5 of the input.
      const int iy = oy / 2;
      const int r0 = (oy & 1) ? iy : std::max(iy - 1, 0);
      const int r1 = (oy & 1) ? std::min(iy + 1, height - 1) : iy;
      const float f0 = (oy & 1) ? 0.75f : 0.25f;
      const float f1 = 1.0f - f0;
      const float *TESS_RESTRICT p0 = input.Row(c, r0);
      const float *TESS_RESTRICT p1 = input.Row(c, r1);
      float *TESS_RESTRICT m = mixed.data();
      for (int x = 0; x < width; ++x) {
        m[x] = f0 * p0[x] + f1 * p1[x];
      }
      float *TESS_RESTRICT out = output->Row(c, oy);
      for (int x = 0; x < width; ++x) {
        const float left = m[std::max(x - 1, 0)];
        const float right = m[std::min(x + 1, width - 1)];
        out[2 * x] = 0.25f * left + 0.75f * m[x];
        out[2 * x + 1] = 0.75f * m[x] + 0.25f * right;
      }
    }
  }
}

// Reads count values of 4 bytes and swaps them on big endian machines.
static bool ReadWords(TFile *fp, void *data, size_t count) {
  if (fp->FRead(data, 4, count) != count) {
    return false;
  }
  const uint32_t one = 1;
  if (*reinterpret_cast<const unsigned char *>(&one) == 0) {
    auto *bytes = static_cast<unsigned char *>(data);
    for (size_t i = 0; i < count; ++i, bytes += 4) {
      std::swap(bytes[0], bytes[3]);
      std::swap(bytes[1], bytes[2]);
    }
  }
  return true;
}

bool NeuralLineNet::Load(const std::string &filename) {
  layers_.clear();
  TFile fp;
  if (!fp.Open(filename.c_str(), nullptr)) {
    tprintf("Error: cannot open the line detection model %s\n",
            filename.c_str());
    return false;
  }
  char magic[8];
  uint32_t version = 0;
  uint32_t num_layers = 0;
  float line_height = 0.0f;
  std::vector<NeuralConv> layers;
  bool ok =
      fp.FRead(magic, 1, 8) == 8 && memcmp(magic, "TessNLin", 8) == 0 &&
      ReadWords(&fp, &version, 1) && version == 1 &&
      ReadWords(&fp, &line_height, 1) && ReadWords(&fp, &num_layers, 1) &&
      (num_layers == kNumLayers || num_layers == kNumLayers + kNumImageLayers);
  for (uint32_t i = 0; ok && i < num_layers; ++i) {
    uint32_t head[5];
    ok = ReadWords(&fp, head, 5) && head[0] >= 1 && head[0] <= kMaxChannels &&
         head[1] >= 1 && head[1] <= kMaxChannels &&
         (head[2] == 1 || head[2] == 3) && (head[3] == 1 || head[3] == 2) &&
         head[4] <= 1;
    if (!ok) {
      break;
    }
    NeuralConv conv;
    conv.out_channels = head[0];
    conv.in_channels = head[1];
    conv.kernel = head[2];
    conv.stride = head[3];
    conv.relu = head[4] != 0;
    conv.weights.resize(static_cast<size_t>(head[0]) * head[1] * head[2] *
                        head[2]);
    conv.bias.resize(head[0]);
    ok = ReadWords(&fp, conv.weights.data(), conv.weights.size()) &&
         ReadWords(&fp, conv.bias.data(), conv.bias.size());
    layers.push_back(std::move(conv));
  }
  if (!ok || !SetLayers(std::move(layers), line_height)) {
    tprintf(
        "Error: %s is not a line detection model which this version can use\n",
        filename.c_str());
    return false;
  }
  return true;
}

bool NeuralLineNet::SetLayers(std::vector<NeuralConv> &&layers,
                              float line_height) {
  layers_ = std::move(layers);
  line_height_ = line_height;
  if (!CheckLayers()) {
    layers_.clear();
    return false;
  }
  return true;
}

bool NeuralLineNet::finds_images() const {
  return layers_.size() == kNumLayers + kNumImageLayers;
}

bool NeuralLineNet::CheckLayers() const {
  if ((layers_.size() != kNumLayers &&
       layers_.size() != kNumLayers + kNumImageLayers) ||
      !(line_height_ >= 4.0f && line_height_ <= 256.0f)) {
    return false;
  }
  // Index of the first convolution of each stage, and the last of the stages
  // of the way down, which is also the input of the way up.
  const int down[4] = {0, 2, 4, 7};
  const int skip[4] = {1, 3, 6, 9};
  const int up[3] = {10, 12, 14};
  for (size_t i = 0; i < layers_.size(); ++i) {
    const NeuralConv &conv = layers_[i];
    const bool first_down =
        std::find(down, down + 4, static_cast<int>(i)) != down + 4;
    // The last convolution for the lines and the last one for the images.
    const bool last = i + 1 == kNumLayers || i + 1 == layers_.size();
    if (conv.stride != (first_down ? 2 : 1) || conv.kernel != (last ? 1 : 3) ||
        conv.relu == last ||
        conv.weights.size() != static_cast<size_t>(conv.out_channels) *
                                   conv.in_channels * conv.kernel *
                                   conv.kernel ||
        conv.bias.size() != static_cast<size_t>(conv.out_channels)) {
      return false;
    }
    int in_channels = i == 0 ? 1 : layers_[i - 1].out_channels;
    if (i == kNumLayers) {
      in_channels = layers_[kImageInput].out_channels;
    }
    for (int s = 0; s < 3; ++s) {
      if (static_cast<int>(i) == up[s]) {
        // Input: the stage below, enlarged, and the stage of the same size.
        in_channels += layers_[skip[2 - s]].out_channels;
      }
    }
    if (conv.in_channels != in_channels) {
      return false;
    }
  }
  for (const NeuralConv *conv : {&layers_[kNumLayers - 1], &layers_.back()}) {
    for (float w : conv->weights) {
      if (!std::isfinite(w)) {
        return false;
      }
    }
  }
  return !finds_images() || layers_.back().out_channels == 1;
}

// Number of squares of kNeuralImageCell pixels which cover size pixels.
static int ImageCells(int size) {
  return (size + kNeuralImageCell - 1) / kNeuralImageCell;
}

void NeuralLineNet::Forward(const float *image, int height, int width,
                            float threshold, std::vector<uint8_t> *mask,
                            std::vector<uint8_t> *image_mask) const {
  mask->resize(static_cast<size_t>(height) * width);
  const int cells = ImageCells(width);
  // Where the values for the images go, or nullptr if there are none.
  uint8_t *image_cells = nullptr;
  if (image_mask != nullptr) {
    image_mask->resize(
        finds_images() ? static_cast<size_t>(ImageCells(height)) * cells : 0);
    if (!image_mask->empty()) {
      image_cells = image_mask->data();
    }
  }
  if (height <= kBandRows + 2 * kBandMargin) {
    ForwardBand(image, height, width, threshold, mask->data(), image_cells);
    return;
  }
  // Work on bands of rows, each with some rows of its neighbours as context,
  // so that the memory which is needed does not grow with the height. The
  // bands start at multiples of kNeuralImageCell.
  std::vector<uint8_t> band_mask, band_image_mask;
  for (int y0 = 0; y0 < height; y0 += kBandRows) {
    const int top = std::max(0, y0 - kBandMargin);
    const int bottom = std::min(height, y0 + kBandRows + kBandMargin);
    band_mask.resize(static_cast<size_t>(bottom - top) * width);
    if (image_cells != nullptr) {
      band_image_mask.resize(static_cast<size_t>(ImageCells(bottom - top)) *
                             cells);
    }
    ForwardBand(image + static_cast<size_t>(top) * width, bottom - top, width,
                threshold, band_mask.data(),
                image_cells != nullptr ? band_image_mask.data() : nullptr);
    const int end = std::min(height, y0 + kBandRows);
    std::copy(band_mask.begin() + static_cast<size_t>(y0 - top) * width,
              band_mask.begin() + static_cast<size_t>(end - top) * width,
              mask->begin() + static_cast<size_t>(y0) * width);
    if (image_cells != nullptr) {
      const size_t first = (y0 - top) / kNeuralImageCell;
      const size_t last = ImageCells(end - top);
      std::copy(
          band_image_mask.begin() + first * cells,
          band_image_mask.begin() + last * cells,
          image_cells + static_cast<size_t>(y0 / kNeuralImageCell) * cells);
    }
  }
}

void NeuralLineNet::ForwardBand(const float *image, int height, int width,
                                float threshold, uint8_t *mask,
                                uint8_t *image_mask) const {
  // The size must be a multiple of kSizeUnit: repeat the last row and column.
  const int padded_height = (height + kSizeUnit - 1) / kSizeUnit * kSizeUnit;
  const int padded_width = (width + kSizeUnit - 1) / kSizeUnit * kSizeUnit;
  NeuralPlanes input(1, padded_height, padded_width);
  for (int y = 0; y < padded_height; ++y) {
    const float *src =
        image + static_cast<size_t>(std::min(y, height - 1)) * width;
    float *dest = input.Row(0, y);
    std::copy(src, src + width, dest);
    std::fill(dest + width, dest + padded_width, src[width - 1]);
  }
  NeuralPlanes tmp, tmp2, a, b, c, d, big;
  layers_[0].Forward({&input}, &tmp);
  input.Resize(0, 0, 0);
  layers_[1].Forward({&tmp}, &a);
  layers_[2].Forward({&a}, &tmp);
  layers_[3].Forward({&tmp}, &b);
  layers_[4].Forward({&b}, &tmp);
  layers_[5].Forward({&tmp}, &tmp2);
  layers_[6].Forward({&tmp2}, &c);
  layers_[7].Forward({&c}, &tmp);
  layers_[8].Forward({&tmp}, &tmp2);
  layers_[9].Forward({&tmp2}, &d);
  if (image_mask != nullptr) {
    // The branch for images: sigmoid(v) > kImageThreshold.
    NeuralPlanes image_tmp, image_tmp2;
    layers_[kNumLayers].Forward({&d}, &image_tmp);
    layers_[kNumLayers + 1].Forward({&image_tmp}, &image_tmp2);
    layers_[kNumLayers + 2].Forward({&image_tmp2}, &image_tmp);
    layers_[kNumLayers + 3].Forward({&image_tmp}, &image_tmp2);
    const float image_limit =
        std::log(kImageThreshold / (1.0f - kImageThreshold));
    const int cell_rows = ImageCells(height);
    const int cell_cols = ImageCells(width);
    for (int y = 0; y < cell_rows; ++y) {
      const float *row = image_tmp2.Row(0, y);
      uint8_t *m = image_mask + static_cast<size_t>(y) * cell_cols;
      for (int x = 0; x < cell_cols; ++x) {
        m[x] = row[x] > image_limit;
      }
    }
  }
  NeuralUpsample2(d, &big);
  d.Resize(0, 0, 0);
  layers_[10].Forward({&big, &c}, &tmp);
  layers_[11].Forward({&tmp}, &c);
  NeuralUpsample2(c, &big);
  c.Resize(0, 0, 0);
  layers_[12].Forward({&big, &b}, &tmp);
  layers_[13].Forward({&tmp}, &b);
  NeuralUpsample2(b, &big);
  b.Resize(0, 0, 0);
  layers_[14].Forward({&big, &a}, &tmp);
  big.Resize(0, 0, 0);
  layers_[15].Forward({&tmp}, &a);
  layers_[16].Forward({&a}, &tmp);
  a.Resize(0, 0, 0);
  layers_[17].Forward({&tmp}, &tmp2);
  tmp.Resize(0, 0, 0);
  NeuralUpsample2(tmp2, &big);
  // The first output is the line core. sigmoid(v) > threshold.
  const float t = std::min(std::max(threshold, 1e-6f), 1.0f - 1e-6f);
  const float limit = std::log(t / (1.0f - t));
  for (int y = 0; y < height; ++y) {
    const float *row = big.Row(0, y);
    uint8_t *m = mask + static_cast<size_t>(y) * width;
    for (int x = 0; x < width; ++x) {
      m[x] = row[x] > limit;
    }
  }
}

namespace {

struct Run {
  int y, start, end; // end is outside
  int label;
};

int FindRoot(std::vector<int> &parent, int i) {
  while (parent[i] != i) {
    parent[i] = parent[parent[i]];
    i = parent[i];
  }
  return i;
}

} // namespace

void NeuralFindComponents(const std::vector<uint8_t> &mask, int height,
                          int width, std::vector<NeuralComponent> *components) {
  components->clear();
  std::vector<Run> runs;
  std::vector<int> parent;
  size_t prev_begin = 0, prev_end = 0;
  for (int y = 0; y < height; ++y) {
    const uint8_t *row = &mask[static_cast<size_t>(y) * width];
    const size_t row_begin = runs.size();
    size_t p = prev_begin;
    for (int x = 0; x < width;) {
      if (!row[x]) {
        ++x;
        continue;
      }
      int end = x + 1;
      while (end < width && row[end]) {
        ++end;
      }
      int label = -1;
      // Runs of the row above which share a column with this run.
      while (p < prev_end && runs[p].end <= x) {
        ++p;
      }
      for (size_t q = p; q < prev_end && runs[q].start < end; ++q) {
        const int other = FindRoot(parent, runs[q].label);
        if (label < 0) {
          label = other;
        } else if (other != label) {
          // The older label stays: it has the first pixel in reading order.
          const int low = std::min(label, other);
          parent[std::max(label, other)] = low;
          label = low;
        }
      }
      if (label < 0) {
        label = parent.size();
        parent.push_back(label);
      }
      runs.push_back({y, x, end, label});
      x = end;
    }
    prev_begin = row_begin;
    prev_end = runs.size();
  }
  // Number the components in the order of their first pixel.
  std::vector<int> index(parent.size(), -1);
  for (Run &run : runs) {
    const int root = FindRoot(parent, run.label);
    if (index[root] < 0) {
      index[root] = components->size();
      components->emplace_back();
      NeuralComponent &comp = components->back();
      comp.left = run.start;
      comp.right = run.end;
      comp.top = run.y;
      comp.bottom = run.y + 1;
    }
    run.label = index[root];
    NeuralComponent &comp = (*components)[run.label];
    comp.left = std::min(comp.left, run.start);
    comp.right = std::max(comp.right, run.end);
    comp.bottom = run.y + 1;
    comp.area += run.end - run.start;
  }
  for (NeuralComponent &comp : *components) {
    comp.col_top.assign(comp.right - comp.left,
                        std::numeric_limits<int>::max());
    comp.col_bottom.assign(comp.right - comp.left, -1);
  }
  for (const Run &run : runs) {
    NeuralComponent &comp = (*components)[run.label];
    for (int x = run.start; x < run.end; ++x) {
      int &top = comp.col_top[x - comp.left];
      top = std::min(top, run.y);
      comp.col_bottom[x - comp.left] = run.y + 1;
    }
  }
}

namespace {

template <typename T>
T Median(std::vector<T> values) {
  if (values.empty()) {
    return T();
  }
  std::sort(values.begin(), values.end());
  const size_t n = values.size();
  return n % 2 ? values[n / 2] : (values[n / 2 - 1] + values[n / 2]) / 2;
}

// A square table of flags.
class Flags {
public:
  explicit Flags(size_t n) : n_(n), data_(n * n, 0) {}
  uint8_t &operator()(size_t a, size_t b) {
    return data_[a * n_ + b];
  }
  uint8_t operator()(size_t a, size_t b) const {
    return data_[a * n_ + b];
  }

private:
  size_t n_;
  std::vector<uint8_t> data_;
};

// Puts the blocks, which are lists of lines, into reading order with the two
// rules of Breuel ("High performance document layout analysis", 2003) and a
// topological sort: a block comes before another one if it lies above it and
// overlaps it horizontally, or if it lies to the left of it and no block lies
// between them which is as wide as both.
std::vector<int> OrderBlocks(const std::vector<std::vector<int>> &blocks,
                             const std::vector<NeuralLine> &lines,
                             float line_height) {
  const size_t m = blocks.size();
  std::vector<float> x0(m), x1(m), y0(m), y1(m), width(m);
  for (size_t i = 0; i < m; ++i) {
    x0[i] = y0[i] = std::numeric_limits<float>::max();
    x1[i] = y1[i] = std::numeric_limits<float>::lowest();
    for (int k : blocks[i]) {
      x0[i] = std::min(x0[i], lines[k].left);
      x1[i] = std::max(x1[i], lines[k].right);
      y0[i] = std::min(y0[i], lines[k].top);
      y1[i] = std::max(y1[i], lines[k].bottom);
    }
    width[i] = x1[i] - x0[i];
  }
  Flags overlap(m), above(m), before(m);
  const float tolerance = 0.3f * line_height;
  for (size_t a = 0; a < m; ++a) {
    for (size_t b = 0; b < m; ++b) {
      const float min_width = std::min(width[a], width[b]);
      overlap(a, b) =
          std::min(x1[a], x1[b]) - std::max(x0[a], x0[b]) > 0.1f * min_width;
      // a ends above the start of b, and both overlap.
      above(a, b) = overlap(a, b) && y1[a] <= y0[b] + tolerance;
    }
  }
  std::vector<int> indegree(m, 0);
  for (size_t a = 0; a < m; ++a) {
    for (size_t b = 0; b < m; ++b) {
      if (a == b) {
        continue;
      }
      bool edge = overlap(a, b) && y0[a] < y0[b];
      if (!edge && !overlap(a, b) &&
          x1[a] <= x0[b] + 0.1f * std::min(width[a], width[b])) {
        // a is left of b: unless a block lies below one and above the other.
        bool between = false;
        for (size_t c = 0; c < m && !between; ++c) {
          between =
              (above(a, c) && above(c, b)) || (above(b, c) && above(c, a));
        }
        edge = !between;
      }
      before(a, b) = edge;
      indegree[b] += edge;
    }
  }
  std::vector<uint8_t> done(m, 0);
  std::vector<int> order;
  order.reserve(m);
  auto column = [&](size_t i) {
    return std::nearbyint(x0[i] / (4.0f * line_height));
  };
  for (size_t step = 0; step < m; ++step) {
    bool any_ready = false;
    for (size_t i = 0; i < m && !any_ready; ++i) {
      any_ready = !done[i] && indegree[i] == 0;
    }
    // If the rules contradict each other, all blocks which are left may come.
    auto ready = [&](size_t i) {
      return !done[i] && (indegree[i] == 0 || !any_ready);
    };
    int best = -1;
    if (order.empty()) {
      for (size_t i = 0; i < m; ++i) {
        if (ready(i) &&
            (best < 0 || y0[i] + 1e-3f * x0[i] < y0[best] + 1e-3f * x0[best])) {
          best = i;
        }
      }
    } else {
      // Go on below the last block if possible, else with the leftmost block.
      const size_t last = order.back();
      for (size_t i = 0; i < m; ++i) {
        if (ready(i) && overlap(last, i) && y0[i] >= y0[last] &&
            (best < 0 || y0[i] < y0[best])) {
          best = i;
        }
      }
      if (best < 0) {
        for (size_t i = 0; i < m; ++i) {
          if (ready(i) && (best < 0 || column(i) < column(best) ||
                           (column(i) == column(best) && y0[i] < y0[best]))) {
            best = i;
          }
        }
      }
    }
    done[best] = 1;
    order.push_back(best);
    for (size_t b = 0; b < m; ++b) {
      indegree[b] -= before(best, b);
    }
  }
  return order;
}

} // namespace

// The baseline follows the lower edge of a line, and with this weight its
// upper edge, which evens out some of the steps of the mask.
const float kNeuralUpperEdgeWeight = 0.25f;
// Number of neighbours on each side which smooth a point of the baseline.
const int kNeuralBaselineSmooth = 2;
// Distance in line heights by which the baseline may miss a point which it
// leaves out.
const float kNeuralBaselineTolerance = 0.05f;

std::vector<std::pair<float, float>> NeuralBaseline(const NeuralLine &line,
                                                    float drop) {
  std::vector<std::pair<float, float>> result;
  // The first and the last point were moved outwards along the x axis, which
  // makes a line that is not level look more level than it is: they are left
  // out if enough points remain.
  const int num_points = static_cast<int>(line.x.size());
  const int skip = num_points >= 4 ? 1 : 0;
  const int n = num_points - 2 * skip;
  if (n < 1) {
    return result;
  }
  std::vector<double> xs(n), ys(n);
  double height = 0.0;
  for (int k = 0; k < n; ++k) {
    const double upper = line.upper[k + skip];
    const double lower = line.lower[k + skip];
    xs[k] = line.x[k + skip];
    ys[k] = lower - drop;
    height += lower - upper;
  }
  height /= n;
  for (int k = 0; k < n; ++k) {
    const double part = line.lower[k + skip] - line.upper[k + skip];
    ys[k] -= kNeuralUpperEdgeWeight * (part - height);
  }
  // Each point is moved onto the straight line through it and its
  // neighbours, which takes out the steps of the mask.
  std::vector<double> smooth(n);
  for (int k = 0; k < n; ++k) {
    const int first = std::max(0, k - kNeuralBaselineSmooth);
    const int last = std::min(n - 1, k + kNeuralBaselineSmooth);
    const int count = last - first + 1;
    double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
    for (int i = first; i <= last; ++i) {
      sx += xs[i];
      sy += ys[i];
      sxx += xs[i] * xs[i];
      sxy += xs[i] * ys[i];
    }
    const double denominator = count * sxx - sx * sx;
    const double slope =
        denominator > 0.0 ? (count * sxy - sx * sy) / denominator : 0.0;
    smooth[k] = (sy + slope * (count * xs[k] - sx)) / count;
  }
  // Only those points are kept which the line between their neighbours
  // would miss.
  std::vector<bool> keep(n, false);
  keep[0] = keep[n - 1] = true;
  std::vector<std::pair<int, int>> spans;
  spans.emplace_back(0, n - 1);
  const double tolerance = kNeuralBaselineTolerance * height;
  while (!spans.empty()) {
    const int first = spans.back().first;
    const int last = spans.back().second;
    spans.pop_back();
    int worst = -1;
    double worst_miss = tolerance;
    for (int i = first + 1; i < last; ++i) {
      const double y = smooth[first] + (smooth[last] - smooth[first]) *
                                           (xs[i] - xs[first]) /
                                           (xs[last] - xs[first]);
      const double miss = std::fabs(smooth[i] - y);
      if (miss > worst_miss) {
        worst_miss = miss;
        worst = i;
      }
    }
    if (worst >= 0) {
      keep[worst] = true;
      spans.emplace_back(first, worst);
      spans.emplace_back(worst, last);
    }
  }
  for (int k = 0; k < n; ++k) {
    if (keep[k]) {
      result.emplace_back(static_cast<float>(xs[k]),
                          static_cast<float>(smooth[k]));
    }
  }
  return result;
}

std::vector<int> NeuralOrderLines(std::vector<NeuralLine> *lines_ptr) {
  std::vector<NeuralLine> &lines = *lines_ptr;
  const size_t n = lines.size();
  std::vector<int> by_y(n);
  std::iota(by_y.begin(), by_y.end(), 0);
  std::vector<float> cy(n), heights(n);
  for (size_t i = 0; i < n; ++i) {
    cy[i] = (lines[i].top + lines[i].bottom) / 2;
    heights[i] = lines[i].bottom - lines[i].top;
  }
  std::stable_sort(by_y.begin(), by_y.end(),
                   [&](int a, int b) { return cy[a] < cy[b]; });
  if (n == 0) {
    return by_y;
  }
  if (n > kMaxOrderedLines) {
    for (size_t i = 0; i < n; ++i) {
      lines[by_y[i]].block = i;
    }
    return by_y;
  }
  const float line_height = Median(heights);
  // a and b share a column / a row: they overlap by more than half of the
  // narrower / lower one.
  Flags same_column(n), same_row(n);
  std::vector<std::vector<int>> row_mates(n);
  for (size_t a = 0; a < n; ++a) {
    for (size_t b = 0; b < n; ++b) {
      const NeuralLine &la = lines[a];
      const NeuralLine &lb = lines[b];
      const float ox =
          std::min(la.right, lb.right) - std::max(la.left, lb.left);
      const float oy =
          std::min(la.bottom, lb.bottom) - std::max(la.top, lb.top);
      same_column(a, b) =
          ox > 0.5f * std::min(la.right - la.left, lb.right - lb.left);
      same_row(a, b) = a != b && oy > 0.5f * std::min(heights[a], heights[b]);
      if (same_row(a, b)) {
        row_mates[a].push_back(b);
      }
    }
  }
  // a spans the row of b: a overlaps b and another line of the row of b. Such
  // a line, a heading over two columns for example, ends the blocks above it.
  Flags spans(n);
  for (size_t a = 0; a < n; ++a) {
    for (size_t k = 0; k < n; ++k) {
      if (same_column(a, k)) {
        for (int b : row_mates[k]) {
          spans(a, b) = same_column(a, b);
        }
      }
    }
  }
  // The cost of b as the line after a, if it can be: b is the next line below
  // a in the same column.
  const float kInf = std::numeric_limits<float>::infinity();
  auto cost = [&](int a, int b) {
    const float gap = lines[b].top - lines[a].bottom;
    if (!same_column(a, b) || !(cy[b] > cy[a]) || !(gap < 0.8f * line_height) ||
        same_row(a, b) || spans(a, b) || spans(b, a)) {
      return kInf;
    }
    return std::max(gap, -line_height) * 4 +
           std::fabs(lines[a].left - lines[b].left) * 0.01f + cy[b] - cy[a];
  };
  // Each line gets the nearest line below, and each line keeps the nearest
  // line above.
  std::vector<int> next(n, -1), prev(n, -1);
  for (int a : by_y) {
    int best = -1;
    float best_cost = kInf;
    for (size_t b = 0; b < n; ++b) {
      const float c = cost(a, b);
      if (c < best_cost) {
        best_cost = c;
        best = b;
      }
    }
    if (best < 0 || (prev[best] >= 0 && cost(prev[best], best) <= best_cost)) {
      continue;
    }
    if (prev[best] >= 0) {
      next[prev[best]] = -1;
    }
    prev[best] = a;
    next[a] = best;
  }
  // The chains are the blocks.
  std::vector<std::vector<int>> blocks;
  for (int a : by_y) {
    if (prev[a] >= 0 || lines[a].block >= 0) {
      continue;
    }
    blocks.emplace_back();
    for (int k = a; k >= 0 && lines[k].block < 0; k = next[k]) {
      lines[k].block = blocks.size() - 1;
      blocks.back().push_back(k);
    }
  }
  for (size_t a = 0; a < n; ++a) {
    if (lines[a].block < 0) {
      lines[a].block = blocks.size();
      blocks.push_back({static_cast<int>(a)});
    }
  }
  std::vector<int> result;
  result.reserve(n);
  for (int block : OrderBlocks(blocks, lines, line_height)) {
    result.insert(result.end(), blocks[block].begin(), blocks[block].end());
  }
  return result;
}

bool NeuralLineFinder::Components(
    Pix *grey, float scale, std::vector<NeuralComponent> *components,
    std::vector<NeuralComponent> *image_components) const {
  components->clear();
  if (image_components != nullptr) {
    image_components->clear();
  }
  Pix *scaled = scale == 1.0f ? pixClone(grey)
                              : pixScaleGeneral(grey, scale, scale, 0.0f, 0);
  if (scaled == nullptr) {
    return false;
  }
  const int width = pixGetWidth(scaled);
  const int height = pixGetHeight(scaled);
  if (width < 2 * kSizeUnit || height < 2 * kSizeUnit) {
    pixDestroy(&scaled);
    return true; // Too small for text lines.
  }
  std::vector<float> image(static_cast<size_t>(width) * height);
  const int wpl = pixGetWpl(scaled);
  const l_uint32 *data = pixGetData(scaled);
  for (int y = 0; y < height; ++y) {
    const l_uint32 *line = data + static_cast<size_t>(y) * wpl;
    float *dest = &image[static_cast<size_t>(y) * width];
    for (int x = 0; x < width; ++x) {
      dest[x] = GET_DATA_BYTE(line, x) * (1.0f / 255);
    }
  }
  pixDestroy(&scaled);
  std::vector<uint8_t> mask, image_mask;
  net_.Forward(image.data(), height, width, 0.5f, &mask,
               image_components != nullptr ? &image_mask : nullptr);
  if (!image_mask.empty()) {
    NeuralFindComponents(image_mask, ImageCells(height), ImageCells(width),
                         image_components);
  }
  std::vector<NeuralComponent> all;
  NeuralFindComponents(mask, height, width, &all);
  for (NeuralComponent &comp : all) {
    if (comp.area >= kMinArea && comp.right - comp.left >= kMinWidth) {
      components->push_back(std::move(comp));
    }
  }
  return true;
}

// Returns the grey level up to which a pixel of grey is dark: the level which
// separates the dark pixels from the light ones best (Otsu).
static int DarkLevel(Pix *grey) {
  const int width = pixGetWidth(grey);
  const int height = pixGetHeight(grey);
  const int wpl = pixGetWpl(grey);
  const l_uint32 *data = pixGetData(grey);
  // Every fourth pixel of every fourth row is enough.
  double histogram[256] = {};
  for (int y = 0; y < height; y += 4) {
    const l_uint32 *row = data + static_cast<size_t>(y) * wpl;
    for (int x = 0; x < width; x += 4) {
      ++histogram[GET_DATA_BYTE(row, x)];
    }
  }
  double total = 0.0;
  double sum = 0.0;
  for (int i = 0; i < 256; ++i) {
    total += histogram[i];
    sum += i * histogram[i];
  }
  // If several levels are equally good, the middle one is taken, so that an
  // image with one grey level only is light if it is white.
  double best = -1.0;
  int first = 127;
  int last = 127;
  double count = 0.0;
  double dark_sum = 0.0;
  for (int level = 0; level < 255; ++level) {
    count += histogram[level];
    dark_sum += level * histogram[level];
    const double light = total - count;
    double between = 0.0;
    if (count > 0.0 && light > 0.0) {
      const double diff = dark_sum / count - (sum - dark_sum) / light;
      between = count * light * diff * diff;
    }
    if (between > best) {
      best = between;
      first = last = level;
    } else if (between == best) {
      last = level;
    }
  }
  return (first + last) / 2;
}

void NeuralFitImages(Pix *grey, int max_growth,
                     std::vector<NeuralImage> *images) {
  if (grey == nullptr || pixGetDepth(grey) != 8 || images->empty()) {
    return;
  }
  const int width = pixGetWidth(grey);
  const int height = pixGetHeight(grey);
  const int wpl = pixGetWpl(grey);
  const l_uint32 *data = pixGetData(grey);
  const int dark_level = DarkLevel(grey);
  max_growth = std::max(0, max_growth);
  std::vector<NeuralImage> fitted;
  std::vector<uint8_t> mask;
  std::vector<NeuralComponent> components;
  for (const NeuralImage &image : *images) {
    const int left = std::max(0, static_cast<int>(std::floor(image.left)));
    const int top = std::max(0, static_cast<int>(std::floor(image.top)));
    const int right = std::min(width, static_cast<int>(std::ceil(image.right)));
    const int bottom =
        std::min(height, static_cast<int>(std::ceil(image.bottom)));
    if (right <= left || bottom <= top) {
      continue;
    }
    // The dark pixels of the box and of what is around it.
    const int win_left = std::max(0, left - max_growth);
    const int win_top = std::max(0, top - max_growth);
    const int win_right = std::min(width, right + max_growth);
    const int win_bottom = std::min(height, bottom + max_growth);
    const int win_width = win_right - win_left;
    const int win_height = win_bottom - win_top;
    mask.assign(static_cast<size_t>(win_width) * win_height, 0);
    int64_t dark = 0;
    for (int y = win_top; y < win_bottom; ++y) {
      const l_uint32 *row = data + static_cast<size_t>(y) * wpl;
      uint8_t *m = mask.data() + static_cast<size_t>(y - win_top) * win_width;
      const bool inside = y >= top && y < bottom;
      for (int x = win_left; x < win_right; ++x) {
        if (static_cast<int>(GET_DATA_BYTE(row, x)) <= dark_level) {
          m[x - win_left] = 1;
          dark += inside && x >= left && x < right;
        }
      }
    }
    const int64_t area = static_cast<int64_t>(right - left) * (bottom - top);
    const bool at_edge =
        left == 0 || top == 0 || right == width || bottom == height;
    if (at_edge && dark > kMaxEdgeImageDark * area) {
      continue;
    }
    // A shape which reaches the border of the window is larger than an image
    // may grow, for example the frame of an advertisement.
    components.clear();
    NeuralFindComponents(mask, win_height, win_width, &components);
    int new_left = left;
    int new_top = top;
    int new_right = right;
    int new_bottom = bottom;
    for (const NeuralComponent &comp : components) {
      if ((comp.left == 0 && win_left > 0) || (comp.top == 0 && win_top > 0) ||
          (comp.right == win_width && win_right < width) ||
          (comp.bottom == win_height && win_bottom < height)) {
        continue;
      }
      const int comp_left = comp.left + win_left;
      const int comp_top = comp.top + win_top;
      const int comp_right = comp.right + win_left;
      const int comp_bottom = comp.bottom + win_top;
      const int64_t overlap =
          static_cast<int64_t>(std::max(
              0, std::min(comp_right, right) - std::max(comp_left, left))) *
          std::max(0, std::min(comp_bottom, bottom) - std::max(comp_top, top));
      const int64_t comp_area = static_cast<int64_t>(comp_right - comp_left) *
                                (comp_bottom - comp_top);
      if (2 * overlap > comp_area) {
        new_left = std::min(new_left, comp_left);
        new_top = std::min(new_top, comp_top);
        new_right = std::max(new_right, comp_right);
        new_bottom = std::max(new_bottom, comp_bottom);
      }
    }
    NeuralImage result = image;
    result.left = std::min<float>(image.left, new_left);
    result.top = std::min<float>(image.top, new_top);
    result.right = std::max<float>(image.right, new_right);
    result.bottom = std::max<float>(image.bottom, new_bottom);
    fitted.push_back(result);
  }
  images->swap(fitted);
}

bool NeuralLineFinder::FindLines(Pix *pix, std::vector<NeuralLine> *lines,
                                 float min_mask_fraction,
                                 std::vector<NeuralImage> *images) const {
  lines->clear();
  if (images != nullptr) {
    images->clear();
  }
  last_mask_fraction_ = 0.0f;
  if (pix == nullptr || !net_.loaded()) {
    return false;
  }
  Pix *grey = nullptr;
  if (pixGetColormap(pix) != nullptr) {
    grey = pixRemoveColormap(pix, REMOVE_CMAP_TO_GRAYSCALE);
  } else if (pixGetDepth(pix) == 32) {
    grey = pixConvertRGBToGray(pix, 0.299f, 0.587f, 0.114f);
  } else {
    grey = pixConvertTo8(pix, 0);
  }
  if (grey == nullptr || pixGetDepth(grey) != 8) {
    pixDestroy(&grey);
    return false;
  }
  const int width = pixGetWidth(grey);
  const int height = pixGetHeight(grey);
  const float core = kCoreThickness * net_.line_height();
  // First pass: only the thickness of the line cores is of interest.
  const float scale1 =
      std::min(1.0f, kFirstPassSize / std::max(width, height)) * 0.5f;
  std::vector<NeuralComponent> components;
  bool ok = Components(grey, scale1, &components, nullptr);
  std::vector<float> thickness;
  double mask_area = 0.0;
  for (const NeuralComponent &comp : components) {
    thickness.push_back(static_cast<float>(comp.area) /
                        (comp.right - comp.left));
    mask_area += comp.area;
  }
  last_mask_fraction_ = static_cast<float>(
      mask_area / (static_cast<double>(scale1) * scale1 * width * height));
  if (ok && last_mask_fraction_ < min_mask_fraction) {
    pixDestroy(&grey);
    return true;
  }
  const float found = thickness.empty() ? core : Median(thickness);
  const float scale =
      std::min(std::max(scale1 * core / std::max(found, 1.0f), 0.1f), 1.5f);
  last_scale_ = scale;
  std::vector<NeuralComponent> image_components;
  ok = ok && Components(grey, scale, &components,
                        images != nullptr ? &image_components : nullptr);
  if (!ok) {
    pixDestroy(&grey);
    return false;
  }
  // The components of the images are in squares of kNeuralImageCell pixels.
  const float min_image_size =
      kMinImageSize * net_.line_height() / kNeuralImageCell;
  const float cell = kNeuralImageCell / scale;
  for (const NeuralComponent &comp : image_components) {
    const float comp_width = comp.right - comp.left;
    const float comp_height = comp.bottom - comp.top;
    if (comp_width >= min_image_size && comp_height >= min_image_size &&
        comp.area >= kMinImageFill * comp_width * comp_height) {
      NeuralImage image;
      image.left = comp.left * cell;
      image.top = comp.top * cell;
      image.right = std::min<float>(comp.right * cell, width);
      image.bottom = std::min<float>(comp.bottom * cell, height);
      images->push_back(image);
    }
  }
  if (images != nullptr) {
    NeuralFitImages(grey,
                    static_cast<int>(kImageGrowth * net_.line_height() / scale),
                    images);
  }
  pixDestroy(&grey);
  for (const NeuralComponent &comp : components) {
    const int comp_width = comp.right - comp.left;
    const float thick = static_cast<float>(comp.area) / comp_width;
    // Undo the shrinking of the line in the training data.
    const float grow_v = kGrowVertical * thick;
    const float grow_h = kGrowHorizontal * thick;
    const int num_points = std::max(2, comp_width / kPointStep + 1);
    NeuralLine line;
    int last_col = -1;
    for (int i = 0; i < num_points; ++i) {
      const int col = std::min(
          comp_width - 1,
          static_cast<int>(std::nearbyint(
              static_cast<double>(i) * (comp_width - 1) / (num_points - 1))));
      if (col == last_col || comp.col_bottom[col] < 0) {
        continue;
      }
      last_col = col;
      float x = comp.left + col + 0.5f;
      if (i == 0) {
        x -= grow_h + 0.5f;
      }
      if (i == num_points - 1) {
        x += grow_h + 0.5f;
      }
      line.x.push_back(x / scale);
      line.upper.push_back((comp.col_top[col] - grow_v) / scale);
      line.lower.push_back((comp.col_bottom[col] + grow_v) / scale);
    }
    if (line.x.size() < 2) {
      continue;
    }
    line.left = line.x.front();
    line.right = line.x.back();
    line.top = *std::min_element(line.upper.begin(), line.upper.end());
    line.bottom = *std::max_element(line.lower.begin(), line.lower.end());
    lines->push_back(std::move(line));
  }
  const std::vector<int> order = NeuralOrderLines(lines);
  std::vector<NeuralLine> sorted;
  sorted.reserve(lines->size());
  for (int i : order) {
    sorted.push_back(std::move((*lines)[i]));
  }
  lines->swap(sorted);
  return true;
}

} // namespace tesseract
