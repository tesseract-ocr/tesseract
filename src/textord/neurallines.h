///////////////////////////////////////////////////////////////////////
// File:        neurallines.h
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

#ifndef TESSERACT_TEXTORD_NEURALLINES_H_
#define TESSERACT_TEXTORD_NEURALLINES_H_

#include <tesseract/export.h>

#include <cstdint>
#include <string>
#include <utility> // for std::pair
#include <vector>

struct Pix;

namespace tesseract {

// A grid of float values with several channels and a border of one zero
// pixel on all sides, which is the padding of the 3x3 convolutions.
class TESS_API NeuralPlanes {
public:
  NeuralPlanes() = default;
  NeuralPlanes(int channels, int height, int width) {
    Resize(channels, height, width);
  }
  // Sets the size and fills everything with zero.
  void Resize(int channels, int height, int width);
  int channels() const {
    return channels_;
  }
  int height() const {
    return height_;
  }
  int width() const {
    return width_;
  }
  // Pointer to the pixel (y, 0) of a channel. y may be -1 to height.
  float *Row(int channel, int y) {
    return &data_[(static_cast<size_t>(channel) * (height_ + 2) + y + 1) *
                      stride_ +
                  1];
  }
  const float *Row(int channel, int y) const {
    return &data_[(static_cast<size_t>(channel) * (height_ + 2) + y + 1) *
                      stride_ +
                  1];
  }

private:
  int channels_ = 0;
  int height_ = 0;
  int width_ = 0;
  size_t stride_ = 0;
  std::vector<float> data_;
};

// A convolution with a kernel of 3x3 or 1x1, a bias, an optional step of 2
// and an optional ReLU. Batch normalization is folded into weights and bias.
struct TESS_API NeuralConv {
  int out_channels = 0;
  int in_channels = 0;
  int kernel = 3;
  int stride = 1;
  bool relu = true;
  // [out][in][ky][kx]
  std::vector<float> weights;
  std::vector<float> bias;

  // Runs the convolution on the channels of all inputs, one after the other
  // (a concatenation without a copy). All inputs must have the same size.
  void Forward(const std::vector<const NeuralPlanes *> &inputs,
               NeuralPlanes *output) const;
};

// Doubles the size with bilinear interpolation, as align_corners=False of
// PyTorch does it.
TESS_API void NeuralUpsample2(const NeuralPlanes &input, NeuralPlanes *output);

// The network: a small U-Net. A grey image goes in, and for each pixel a
// value comes out, which is positive on the shrunk core of a text line. A
// network may have a branch for images, which starts at the smallest stage
// and gives a value for each square of kNeuralImageCell pixels.
const int kNeuralImageCell = 16;

class TESS_API NeuralLineNet {
public:
  // Loads the weights. Returns false and reports the reason on failure.
  bool Load(const std::string &filename);
  // Uses the given layers (for tests). Returns false if they do not fit.
  bool SetLayers(std::vector<NeuralConv> &&layers, float line_height);
  bool loaded() const {
    return !layers_.empty();
  }
  // Height in pixels that a text line must have in the input.
  float line_height() const {
    return line_height_;
  }
  // True if the network has the branch for images.
  bool finds_images() const;
  // Runs the network on an image of height x width values in 0..1. The
  // result has the same size: 1 where a line core is, else 0. image_mask may
  // be nullptr. Otherwise it gets 1 where an image is, with one value for
  // each square of kNeuralImageCell pixels (sizes rounded up), or it is
  // empty if the network has no branch for images.
  void Forward(const float *image, int height, int width, float threshold,
               std::vector<uint8_t> *mask,
               std::vector<uint8_t> *image_mask = nullptr) const;

private:
  bool CheckLayers() const;
  // Runs the network on a band of rows and writes height x width mask values,
  // and those for the images unless image_mask is nullptr.
  void ForwardBand(const float *image, int height, int width, float threshold,
                   uint8_t *mask, uint8_t *image_mask) const;
  // Order: e1 (2), e2 (2), e3 (3), e4 (3), d3 (2), d2 (2), d1 (2), head (2),
  // and for images (4), which follow e4.
  std::vector<NeuralConv> layers_;
  float line_height_ = 16.0f;
};

// A detected text line in image coordinates (y grows downwards).
struct NeuralLine {
  // Points of the upper and of the lower edge, both from left to right and
  // at the same x positions.
  std::vector<float> x;
  std::vector<float> upper;
  std::vector<float> lower;
  // Bounding box.
  float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;
  // Number of the block of the line.
  int block = -1;
};

// An image which the network found: its bounding box.
struct NeuralImage {
  float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f;
};

// A part of the mask which is connected by edges of pixels.
struct NeuralComponent {
  int left = 0, top = 0, right = 0, bottom = 0; // right and bottom are outside
  int area = 0;
  // First and last row (outside) of the component in each of its columns.
  std::vector<int> col_top;
  std::vector<int> col_bottom;
};

// Finds the connected components of a mask of height x width.
TESS_API void NeuralFindComponents(const std::vector<uint8_t> &mask, int height,
                                   int width,
                                   std::vector<NeuralComponent> *components);

// Puts lines into blocks and into reading order: sets the block of each line
// and returns the indices of the lines in reading order.
TESS_API std::vector<int> NeuralOrderLines(std::vector<NeuralLine> *lines);

// Returns the baseline of a line as points from left to right. The baseline
// lies drop pixels above the lower edge. It is smoothed, and points which are
// not needed to follow it are left out, so that a straight line gets two
// points.
TESS_API std::vector<std::pair<float, float>> NeuralBaseline(
    const NeuralLine &line, float drop);

// Finds the text lines of a page with the network.
// Fits the boxes of images to the grey image of a page. A box grows by at most
// max_growth pixels on each side, until it holds the whole of the dark shapes
// which lie mostly inside it. A box at the edge of the page which is mostly
// dark is no image, but the cover of a bound volume or the frame of a film,
// and is removed.
TESS_API void NeuralFitImages(Pix *grey, int max_growth,
                              std::vector<NeuralImage> *images);

class TESS_API NeuralLineFinder {
public:
  // Loads the network. Returns false on failure.
  bool Init(const std::string &filename) {
    return net_.Load(filename);
  }
  NeuralLineNet &net() {
    return net_;
  }
  // Finds the lines of the image, which may have any depth, and returns them
  // in reading order with their blocks. Returns false if the image cannot be
  // used. If the lines of the first pass cover less than min_mask_fraction
  // of the image, which is so for a page that lies on its side, no lines are
  // returned. images may be nullptr. Otherwise it gets the images of the
  // page, if the network has a branch for them, with boxes which
  // NeuralFitImages has fitted.
  bool FindLines(Pix *pix, std::vector<NeuralLine> *lines,
                 float min_mask_fraction = 0.0f,
                 std::vector<NeuralImage> *images = nullptr) const;
  // Part of the image which the cores of the lines covered in the first pass
  // of the last call of FindLines.
  float last_mask_fraction() const {
    return last_mask_fraction_;
  }
  // Scale of the second pass of the last call of FindLines.
  float last_scale() const {
    return last_scale_;
  }

private:
  // Runs the network on the image scaled by scale and returns the components
  // of the lines, and those of the images, in squares of kNeuralImageCell
  // pixels, unless image_components is nullptr.
  bool Components(Pix *grey, float scale,
                  std::vector<NeuralComponent> *components,
                  std::vector<NeuralComponent> *image_components) const;
  NeuralLineNet net_;
  mutable float last_scale_ = 0.0f;
  mutable float last_mask_fraction_ = 0.0f;
};

} // namespace tesseract

#endif // TESSERACT_TEXTORD_NEURALLINES_H_
