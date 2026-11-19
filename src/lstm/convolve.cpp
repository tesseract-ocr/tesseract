///////////////////////////////////////////////////////////////////////
// File:        convolve.cpp
// Description: Convolutional layer that stacks the inputs over its rectangle
//              and pulls in random data to fill out-of-input inputs.
//              Output is therefore same size as its input, but deeper.
// Author:      Ray Smith
//
// (C) Copyright 2014, Google Inc.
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

#ifdef HAVE_CONFIG_H
#  include "config_auto.h"
#endif

#include "convolve.h"

#include <cstdint>
#include <cstring> // for std::memcpy
#include <vector>

#if defined(__aarch64__)
#  include <arm_neon.h>
#endif

#include "networkscratch.h"
#include "serialis.h"
#include "tprintf.h"

namespace tesseract {

Convolve::Convolve(const std::string &name, int ni, int half_x, int half_y)
    : Network(NT_CONVOLVE, name, ni, ni * (2 * half_x + 1) * (2 * half_y + 1))
    , half_x_(half_x)
    , half_y_(half_y) {}

// Writes to the given file. Returns false in case of error.
bool Convolve::Serialize(TFile *fp) const {
  return Network::Serialize(fp) && fp->Serialize(&half_x_) && fp->Serialize(&half_y_);
}

// Reads from the given file. Returns false in case of error.
bool Convolve::DeSerialize(TFile *fp) {
  if (!fp->DeSerialize(&half_x_)) {
    return false;
  }
  if (!fp->DeSerialize(&half_y_)) {
    return false;
  }
  if (half_x_ < 0 || half_y_ < 0 || ni_ <= 0) {
    tprintf("Error: invalid Convolve parameters: ni=%d half_x=%d half_y=%d\n", ni_, half_x_,
            half_y_);
    return false;
  }
  int64_t kx = 2LL * half_x_ + 1;
  int64_t ky = 2LL * half_y_ + 1;
  // Stepwise overflow check: ni_ * kx * ky must fit in int.
  if (kx > INT_MAX / ky) {
    tprintf("Error: Convolve output-channel count overflows: ni=%d half_x=%d half_y=%d\n", ni_,
            half_x_, half_y_);
    return false;
  }
  int64_t kxky = kx * ky;
  if (static_cast<int64_t>(ni_) > INT_MAX / kxky) {
    tprintf("Error: Convolve output-channel count overflows: ni=%d half_x=%d half_y=%d\n", ni_,
            half_x_, half_y_);
    return false;
  }
  no_ = static_cast<int>(static_cast<int64_t>(ni_) * kxky);
  return true;
}

// Copies n features. Most networks use a convolution for a single feature
// (the gray value of the image), which does not need a call of memcpy.
template <typename T>
static inline void CopyFeatures(T *dest, const T *src, int n) {
  if (n == 1) {
    *dest = *src;
  } else {
    std::memcpy(dest, src, n * sizeof(T));
  }
}

// Runs forward propagation of activations on the input line.
// See NetworkCpp for a detailed discussion of the arguments.
void Convolve::Forward(bool debug, const NetworkIO &input,
                       const TransposedArray * /*input_transpose*/,
                       NetworkScratch * /*scratch*/, NetworkIO *output) {
  output->Resize(input, no_);
#if defined(__aarch64__)
  if (!ForwardPatches3x3(input, output))
#endif
  {
    StrideMap::Index dest_index(output->stride_map());
    do {
      CopyPatch(input, dest_index, output);
    } while (dest_index.Increment());
  }
#ifndef GRAPHICS_DISABLED
  if (debug) {
    DisplayForward(*output);
  }
#endif
}

// Writes the inputs of the rectangle around the timestep dest_index to the
// output, with random values for the parts outside the image.
void Convolve::CopyPatch(const NetworkIO &input,
                         const StrideMap::Index &dest_index,
                         NetworkIO *output) {
  int y_scale = 2 * half_y_ + 1;
  // The timestep of a neighbor in the same image differs by 1 for each step
  // in x and by the width of the map for each step in y, so the neighbors
  // are found without a new index for each of them.
  const int t_step_y = output->stride_map().Size(FD_WIDTH);
  // The size of the image can be different for each batch.
  const int max_x = dest_index.MaxIndexOfDim(FD_WIDTH);
  const int max_y = dest_index.MaxIndexOfDim(FD_HEIGHT);
  // The output has the same mode as the input.
  const bool int_mode = input.int_mode();
  // Stack x_scale groups of y_scale * ni_ inputs together.
  int t = dest_index.t();
  int8_t *out_i = int_mode ? output->mutable_i(t) : nullptr;
  float *out_f = int_mode ? nullptr : output->f(t);
  int dest_x = dest_index.index(FD_WIDTH);
  int dest_y = dest_index.index(FD_HEIGHT);
  int out_ix = 0;
  for (int x = -half_x_; x <= half_x_; ++x, out_ix += y_scale * ni_) {
    int src_x = dest_x + x;
    if (src_x < 0 || src_x > max_x) {
      // This x is outside the image.
      output->Randomize(t, out_ix, y_scale * ni_, randomizer_);
    } else {
      int out_iy = out_ix;
      for (int y = -half_y_; y <= half_y_; ++y, out_iy += ni_) {
        int src_y = dest_y + y;
        if (src_y < 0 || src_y > max_y) {
          // This y is outside the image.
          output->Randomize(t, out_iy, ni_, randomizer_);
        } else if (int_mode) {
          CopyFeatures(out_i + out_iy, input.i(t + x + y * t_step_y), ni_);
        } else {
          CopyFeatures(out_f + out_iy, input.f(t + x + y * t_step_y), ni_);
        }
      }
    }
  }
}

#if defined(__aarch64__)

// Interleaves the three rows r0, r1, r2 of length w to the column triples
// cols[3 * x + k] = rk[x].
static void InterleaveRows(const float *r0, const float *r1, const float *r2,
                           int w, float *cols) {
  int x = 0;
  for (; x + 4 <= w; x += 4) {
    float32x4x3_t v;
    v.val[0] = vld1q_f32(r0 + x);
    v.val[1] = vld1q_f32(r1 + x);
    v.val[2] = vld1q_f32(r2 + x);
    vst3q_f32(cols + 3 * x, v);
  }
  for (; x < w; ++x) {
    cols[3 * x] = r0[x];
    cols[3 * x + 1] = r1[x];
    cols[3 * x + 2] = r2[x];
  }
}

static void InterleaveRows(const int8_t *r0, const int8_t *r1, const int8_t *r2,
                           int w, int8_t *cols) {
  int x = 0;
  for (; x + 16 <= w; x += 16) {
    int8x16x3_t v;
    v.val[0] = vld1q_s8(r0 + x);
    v.val[1] = vld1q_s8(r1 + x);
    v.val[2] = vld1q_s8(r2 + x);
    vst3q_s8(cols + 3 * x, v);
  }
  for (; x < w; ++x) {
    cols[3 * x] = r0[x];
    cols[3 * x + 1] = r1[x];
    cols[3 * x + 2] = r2[x];
  }
}

static inline void ReadInput(const NetworkIO &input, int t, float *value) {
  *value = input.f(t)[0];
}
static inline void ReadInput(const NetworkIO &input, int t, int8_t *value) {
  *value = input.i(t)[0];
}
static inline void WritePatch(NetworkIO *output, int t, const float *patch) {
  std::memcpy(output->f(t), patch, 9 * sizeof(*patch));
}
static inline void WritePatch(NetworkIO *output, int t, const int8_t *patch) {
  std::memcpy(output->mutable_i(t), patch, 9 * sizeof(*patch));
}

// Forward for a 3x3 window of an image with one channel (the usual first
// layer [1,h,w,1 Ct3,3,n ...]). The output of a timestep is the 3x3 patch in
// the order (x-1: y-1, y, y+1), (x: y-1, y, y+1), (x+1: y-1, y, y+1).
// For the column triples of the rows y-1, y, y+1, the patch of a pixel which
// is not at the border is a copy of the 9 values from its left column on,
// so these pixels need no StrideMap::Index::AddOffset. The border pixels use
// CopyPatch in the same order of the timesteps as the generic code, so the
// random values for the parts outside of the image are the same, and so is
// the whole output.
template <typename T>
void Convolve::ForwardPatches3x3T(const NetworkIO &input, int h, int w,
                                  NetworkIO *output) {
  std::vector<T> image(static_cast<size_t>(h) * w);
  for (int t = 0; t < h * w; ++t) {
    ReadInput(input, t, &image[t]);
  }
  std::vector<T> cols(static_cast<size_t>(3) * w);
  const StrideMap &out_map = output->stride_map();
  for (int y = 0; y < h; ++y) {
    const bool inner_row = y > 0 && y < h - 1;
    if (inner_row) {
      const T *r0 = &image[static_cast<size_t>(y - 1) * w];
      InterleaveRows(r0, r0 + w, r0 + 2 * w, w, cols.data());
    }
    for (int x = 0; x < w; ++x) {
      if (!inner_row || x == 0 || x == w - 1) {
        CopyPatch(input, StrideMap::Index(out_map, 0, y, x), output);
      } else {
        WritePatch(output, y * w + x, &cols[static_cast<size_t>(3) * (x - 1)]);
      }
    }
  }
}

bool Convolve::ForwardPatches3x3(const NetworkIO &input, NetworkIO *output) {
  if (ni_ != 1 || half_x_ != 1 || half_y_ != 1) {
    return false;
  }
  const StrideMap &map = input.stride_map();
  const int h = map.Size(FD_HEIGHT);
  const int w = map.Size(FD_WIDTH);
  if (map.Size(FD_BATCH) != 1 || h < 3 || w < 3 || input.Width() != h * w) {
    return false;
  }
  // The timesteps must be y * w + x.
  if (StrideMap::Index(map, 0, 0, 1).t() != 1 ||
      StrideMap::Index(map, 0, 1, 0).t() != w ||
      StrideMap::Index(map, 0, h - 1, w - 1).t() != h * w - 1) {
    return false;
  }
  if (input.int_mode()) {
    ForwardPatches3x3T<int8_t>(input, h, w, output);
  } else {
    ForwardPatches3x3T<float>(input, h, w, output);
  }
  return true;
}

#endif // __aarch64__

// Runs backward propagation of errors on the deltas line.
// See NetworkCpp for a detailed discussion of the arguments.
bool Convolve::Backward(bool /*debug*/, const NetworkIO &fwd_deltas, NetworkScratch *scratch,
                        NetworkIO *back_deltas) {
  back_deltas->Resize(fwd_deltas, ni_);
  NetworkScratch::IO delta_sum;
  delta_sum.ResizeFloat(fwd_deltas, ni_, scratch);
  delta_sum->Zero();
  int y_scale = 2 * half_y_ + 1;
  const StrideMap &stride_map = fwd_deltas.stride_map();
  // See Forward for the timesteps of the neighbors.
  const int t_step_y = stride_map.Size(FD_WIDTH);
  StrideMap::Index src_index(stride_map);
  int batch = -1;
  int max_x = 0;
  int max_y = 0;
  do {
    if (src_index.index(FD_BATCH) != batch) {
      batch = src_index.index(FD_BATCH);
      max_x = src_index.MaxIndexOfDim(FD_WIDTH);
      max_y = src_index.MaxIndexOfDim(FD_HEIGHT);
    }
    // Stack x_scale groups of y_scale * ni_ inputs together.
    int t = src_index.t();
    int src_x = src_index.index(FD_WIDTH);
    int src_y = src_index.index(FD_HEIGHT);
    int out_ix = 0;
    for (int x = -half_x_; x <= half_x_; ++x, out_ix += y_scale * ni_) {
      int dest_x = src_x + x;
      if (dest_x >= 0 && dest_x <= max_x) {
        int out_iy = out_ix;
        for (int y = -half_y_; y <= half_y_; ++y, out_iy += ni_) {
          int dest_y = src_y + y;
          if (dest_y >= 0 && dest_y <= max_y) {
            fwd_deltas.AddTimeStepPart(t, out_iy, ni_, delta_sum->f(t + x + y * t_step_y));
          }
        }
      }
    }
  } while (src_index.Increment());
  back_deltas->CopyAll(*delta_sum);
  return true;
}

} // namespace tesseract.
