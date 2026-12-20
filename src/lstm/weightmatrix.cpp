///////////////////////////////////////////////////////////////////////
// File:        weightmatrix.cpp
// Description: Hides distinction between float/int implementations.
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
#  include "config_auto.h" // for HAVE_AVX2, HAVE_AVX512VNNI
#endif

#include "weightmatrix.h"

#include <algorithm> // for std::min
#include <cassert>   // for assert
#include <cfloat>    // for FLT_MAX
#include <cstring>   // for std::memcpy
#include "intsimdmatrix.h"
#include "intsimdmatrixi8mm.h"
#include "simddetect.h" // for RowDotProducts, CrossDotProducts
#include "statistc.h"
#include "tprintf.h"    // forTFloat

namespace tesseract {

#if defined(ANDROID)
static inline TFloat log2(TFloat n) {
  return log(n) / log(2.0);
}
#endif // ANDROID

// Number of iterations after which the correction effectively becomes unity.
const int kAdamCorrectionIterations = 200000;
// Epsilon in Adam to prevent division by zero.
const TFloat kAdamEpsilon = 1e-8;

// Utility functions convert between double and float arrays.
#ifdef FAST_FLOAT
// Returns true if a double read from a model file can be narrowed to float,
// i.e. it is finite and its magnitude does not exceed FLT_MAX. Narrowing any
// other value raises FE_OVERFLOW or FE_INVALID, which the tesseract program
// traps (SIGFPE), so a corrupt model must be rejected before the conversion.
// The test works on the bit pattern, because even a floating-point comparison
// with a signaling NaN raises FE_INVALID. With the sign bit cleared, the bit
// patterns of doubles order like their magnitudes, and infinities and NaNs
// sort above every finite value.
static bool FitsFloat(double value) {
  uint64_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  const double max_float = FLT_MAX;
  uint64_t max_bits;
  std::memcpy(&max_bits, &max_float, sizeof(max_bits));
  return (bits & ~(UINT64_C(1) << 63)) <= max_bits;
}

// Returns false if src has an element that does not fit a float.
static bool DoubleToFloat(const GENERIC_2D_ARRAY<double> &src, GENERIC_2D_ARRAY<float> &dst) {
  const auto dim1 = src.dim1();
  const auto dim2 = src.dim2();
  dst.ResizeNoInit(dim1, dim2);
  for (int i = 0; i < dim1; ++i) {
    const auto *src_i = src[i];
    auto *dst_i = dst[i];
    for (int j = 0; j < dim2; ++j) {
      if (!FitsFloat(src_i[j])) {
        return false;
      }
      dst_i[j] = static_cast<float>(src_i[j]);
    }
  }
  return true;
}
#endif

static void FloatToDouble(const GENERIC_2D_ARRAY<float> &src, GENERIC_2D_ARRAY<double> &dst) {
  const auto dim1 = src.dim1();
  const auto dim2 = src.dim2();
  dst.ResizeNoInit(dim1, dim2);
  for (int i = 0; i < dim1; ++i) {
    const auto *src_i = src[i];
    auto *dst_i = dst[i];
    for (int j = 0; j < dim2; ++j) {
      dst_i[j] = static_cast<double>(src_i[j]);
    }
  }
}

static bool DeSerialize(TFile *fp, GENERIC_2D_ARRAY<TFloat> &tfloat_array) {
#ifdef FAST_FLOAT
  GENERIC_2D_ARRAY<double> double_array;
  if (!double_array.DeSerialize(fp)) {
    return false;
  }
  return DoubleToFloat(double_array, tfloat_array);
#else
  return tfloat_array.DeSerialize(fp);
#endif
}

static bool Serialize(TFile *fp, const GENERIC_2D_ARRAY<TFloat> &tfloat_array) {
#ifdef FAST_FLOAT
  GENERIC_2D_ARRAY<double> double_array;
  FloatToDouble(tfloat_array, double_array);
  return double_array.Serialize(fp);
#else
  return tfloat_array.Serialize(fp);
#endif
}

// Returns true if both arrays have the same dimensions.
static bool SameSize(const GENERIC_2D_ARRAY<TFloat> &a, const GENERIC_2D_ARRAY<TFloat> &b) {
  return a.dim1() == b.dim1() && a.dim2() == b.dim2();
}

// Computes matrix.vector v = Wu.
// u is of size W.dim2() - add_bias_fwd and the output v is of size
// W.dim1() - skip_bias_back.
// If add_bias_fwd, u is imagined to have an extra element at the end with value
// 1, to implement the bias, weight.
// If skip_bias_back, we are actually performing the backwards product on a
// transposed matrix, so we need to drop the v output corresponding to the last
// element in dim1.
static inline void MatrixDotVectorInternal(const GENERIC_2D_ARRAY<TFloat> &w, bool add_bias_fwd,
                                           bool skip_bias_back, const TFloat *u, TFloat *v) {
  int num_results = w.dim1() - skip_bias_back;
  int extent = w.dim2() - add_bias_fwd;
  if (num_results <= 0) {
    return;
  }
  RowDotProducts(w[0], w.dim2(), num_results, u, extent, v);
  if (add_bias_fwd) {
    for (int i = 0; i < num_results; ++i) {
      v[i] += w[i][extent]; // The bias value.
    }
  }
}

// Copies the whole input transposed, converted to TFloat, into *this.
void TransposedArray::Transpose(const GENERIC_2D_ARRAY<TFloat> &input) {
  int width = input.dim1();
  int num_features = input.dim2();
  ResizeNoInit(num_features, width);
  for (int t = 0; t < width; ++t) {
    WriteStrided(t, input[t]);
  }
}

// Destructor.
// It is defined here, so the compiler can create a single vtable
// instead of weak vtables in every compilation unit.
TransposedArray::~TransposedArray() = default;

// Sets up the network for training. Initializes weights using weights of
// scale `range` picked according to the random number generator `randomizer`.
int WeightMatrix::InitWeightsFloat(int no, int ni, bool use_adam, float weight_range,
                                   TRand *randomizer) {
  int_mode_ = false;
  float_from_int_ = false;
  wf_.Resize(no, ni, 0.0);
  if (randomizer != nullptr) {
    for (int i = 0; i < no; ++i) {
      for (int j = 0; j < ni; ++j) {
        wf_[i][j] = randomizer->SignedRand(weight_range);
      }
    }
  }
  use_adam_ = use_adam;
  InitBackward();
  return ni * no;
}

// Changes the number of outputs to the size of the given code_map, copying
// the old weight matrix entries for each output from code_map[output] where
// non-negative, and uses the mean (over all outputs) of the existing weights
// for all outputs with negative code_map entries. Returns the new number of
// weights.
int WeightMatrix::RemapOutputs(const std::vector<int> &code_map) {
  GENERIC_2D_ARRAY<TFloat> old_wf(wf_);
  int old_no = wf_.dim1();
  int new_no = code_map.size();
  int ni = wf_.dim2();
  std::vector<TFloat> means(ni, 0.0);
  for (int c = 0; c < old_no; ++c) {
    const TFloat *weights = wf_[c];
    for (int i = 0; i < ni; ++i) {
      means[i] += weights[i];
    }
  }
  for (auto &mean : means) {
    mean /= old_no;
  }
  wf_.Resize(new_no, ni, 0.0);
  InitBackward();
  for (int dest = 0; dest < new_no; ++dest) {
    int src = code_map[dest];
    const TFloat *src_data = src >= 0 ? old_wf[src] : means.data();
    memcpy(wf_[dest], src_data, ni * sizeof(*src_data));
  }
  return ni * new_no;
}

// Converts a float network to an int network. Each set of input weights that
// corresponds to a single output weight is converted independently:
// Compute the max absolute value of the weight set.
// Scale so the max absolute value becomes INT8_MAX.
// Round to integer.
// Store a multiplicative scale factor (as a TFloat) that will reproduce
// the original value, subject to rounding errors.
void WeightMatrix::ConvertToInt() {
  float_from_int_ = false;
  wi_.ResizeNoInit(wf_.dim1(), wf_.dim2());
  scales_.reserve(wi_.dim1());
  int dim2 = wi_.dim2();
  for (int t = 0; t < wi_.dim1(); ++t) {
    TFloat *f_line = wf_[t];
    int8_t *i_line = wi_[t];
    TFloat max_abs = 0;
    for (int f = 0; f < dim2; ++f) {
      TFloat abs_val = fabs(f_line[f]);
      if (abs_val > max_abs) {
        max_abs = abs_val;
      }
    }
    TFloat scale = max_abs / INT8_MAX;
    scales_.push_back(scale / INT8_MAX);
    if (scale == 0.0) {
      scale = 1.0;
    }
    for (int f = 0; f < dim2; ++f) {
      i_line[f] = IntCastRounded(f_line[f] / scale);
    }
  }
  wf_.Resize(1, 1, 0.0);
  int_mode_ = true;
  shaped_simd_ = IntSimdMatrix::intSimdMatrix;
  if (shaped_simd_) {
    int32_t rounded_num_out;
    shaped_simd_->Init(wi_, shaped_w_, rounded_num_out);
    scales_.resize(rounded_num_out);
  }
}

// Allocates any needed memory for running Backward, and zeroes the deltas,
// thus eliminating any existing momentum.
void WeightMatrix::InitBackward() {
  int no = int_mode_ ? wi_.dim1() : wf_.dim1();
  int ni = int_mode_ ? wi_.dim2() : wf_.dim2();
  dw_.Resize(no, ni, 0.0);
  updates_.Resize(no, ni, 0.0);
  wf_t_.Transpose(wf_);
  if (use_adam_) {
    dw_sq_sum_.Resize(no, ni, 0.0);
  }
}

// Flag on mode to indicate that this weightmatrix uses int8_t.
const int kInt8Flag = 1;
// Flag on mode to indicate that this weightmatrix uses adam.
const int kAdamFlag = 4;
// Flag on mode to indicate that this weightmatrix uses double. Set
// independently of kInt8Flag as even in int mode the scales can
// be float or double.
const int kDoubleFlag = 128;

// Writes to the given file. Returns false in case of error.
bool WeightMatrix::Serialize(bool training, TFile *fp) const {
  // For backward compatibility, add kDoubleFlag to mode to indicate the doubles
  // format, without errs, so we can detect and read old format weight matrices.
  uint8_t mode = (int_mode_ ? kInt8Flag : 0) | (use_adam_ ? kAdamFlag : 0) | kDoubleFlag;
  if (!fp->Serialize(&mode)) {
    return false;
  }
  if (int_mode_) {
    if (!wi_.Serialize(fp)) {
      return false;
    }
    uint32_t size = scales_.size();
    if (!fp->Serialize(&size)) {
      return false;
    }
    for (auto scale : scales_) {
      // The scales stored in memory have an extra factor applied to them
      // to allow faster operation. We have to remove that factor here
      // before writing to disc.
      double value = scale * INT8_MAX;
      if (!fp->Serialize(&value)) {
        return false;
      }
    }
  } else {
    if (!tesseract::Serialize(fp, wf_)) {
      return false;
    }
    if (training) {
      if (!tesseract::Serialize(fp, updates_)) {
        return false;
      }
      if (use_adam_ && !tesseract::Serialize(fp, dw_sq_sum_)) {
        return false;
      }
    }
  }
  return true;
}

// Reads from the given file. Returns false in case of error.

bool WeightMatrix::DeSerialize(bool training, TFile *fp) {
  float_from_int_ = false;
  uint8_t mode;
  if (!fp->DeSerialize(&mode)) {
    return false;
  }
  int_mode_ = (mode & kInt8Flag) != 0;
  use_adam_ = (mode & kAdamFlag) != 0;
  if ((mode & kDoubleFlag) == 0) {
    return DeSerializeOld(training, fp);
  }
  if (int_mode_) {
    if (!wi_.DeSerialize(fp)) {
      return false;
    }
    // The first dimension is the number of output rows, so it must be at
    // least 1. A zero dimension would leave the reshaped weight matrix and
    // the scale vector empty, so reject the corrupt model.
    if (wi_.dim1() < 1) {
      return false;
    }
    // The second dimension is the number of inputs plus the bias column, so
    // it must be at least 1. A zero dimension would make IntSimdMatrix::Init
    // compute num_in = dim2 - 1 = -1 and read the bias from array_[-1] on an
    // unallocated (null) array, so reject the corrupt model instead of
    // crashing.
    if (wi_.dim2() < 1) {
      return false;
    }
    uint32_t size;
    if (!fp->DeSerialize(&size)) {
      return false;
    }
    // Reject unreasonably large scale vectors.
    if (size > 100000000) {
      return false;
    }
    // The scales are stored as doubles, so the file must contain that many
    // bytes. Checking this before the allocation below stops a tiny crafted
    // file from forcing a huge allocation.
    if (static_cast<uint64_t>(size) * sizeof(double) > fp->RemainingBytes()) {
      return false;
    }
    // A valid model carries one scale per output row: the generic
    // (non-SIMD) MatrixDotVector reads scales_[i] for i < wi_.dim1(), and the
    // SIMD path resizes to a rounded size no smaller than that. So the
    // serialized scale vector must have at least wi_.dim1() entries. Check
    // this here, before resizing below, where a zero size would otherwise
    // make the &scales_[0] read index an empty vector (undefined behaviour).
    if (static_cast<size_t>(size) < static_cast<size_t>(wi_.dim1())) {
      return false;
    }
#ifdef FAST_FLOAT
    scales_.reserve(size);
    for (auto n = size; n > 0; n--) {
      double val;
      // The scales are narrowed to float like the weights of a float matrix.
      if (!fp->DeSerialize(&val) || !FitsFloat(val)) {
        return false;
      }
      scales_.push_back(val / INT8_MAX);
    }
#else
    scales_.resize(size);
    if (size > 0 && !fp->DeSerialize(&scales_[0], size)) {
      return false;
    }
    for (auto &scale : scales_) {
      scale /= INT8_MAX;
    }
#endif
    shaped_simd_ = IntSimdMatrix::intSimdMatrix;
    if (shaped_simd_) {
      int32_t rounded_num_out;
      shaped_simd_->Init(wi_, shaped_w_, rounded_num_out);
      scales_.resize(rounded_num_out);
    }
  } else {
    if (!tesseract::DeSerialize(fp, wf_)) {
      return false;
    }
    if (training) {
      InitBackward();
      // Update() combines the arrays with dw_, which has the size of the
      // weights, and reads beyond its end if one of them is larger. So reject
      // a corrupt checkpoint with arrays of a different size.
      if (!tesseract::DeSerialize(fp, updates_) || !SameSize(updates_, wf_)) {
        return false;
      }
      if (use_adam_) {
        if (!tesseract::DeSerialize(fp, dw_sq_sum_) || !SameSize(dw_sq_sum_, wf_)) {
          return false;
        }
      }
    }
  }
  return true;
}

// As DeSerialize, but reads an old (float) format WeightMatrix for
// backward compatibility.
bool WeightMatrix::DeSerializeOld([[maybe_unused]] bool training,
                                  [[maybe_unused]] TFile *fp) {
#ifdef FAST_FLOAT
  // Not implemented.
  // Return false, like the other error paths of DeSerialize, instead of
  // aborting the process: a corrupt or malicious model file with a weight
  // matrix in the old (float) format must simply fail to load. Aborting
  // (via ASSERT_HOST) would take down the whole host application, e.g. a
  // long-running service embedding Tesseract, on a single bad input.
  tprintf("Error: old format weight matrix not supported, "
          "cannot load model\n");
  return false;
#else
  if (int_mode_) {
    if (!wi_.DeSerialize(fp)) {
      return false;
    }
    uint32_t num_scales;
    if (!fp->DeSerialize(&num_scales)) {
      return false;
    }
    // Reject unreasonably large scale vectors.
    if (num_scales > 100000000) {
      return false;
    }
    // The scales are stored as floats, so the file must contain that many
    // bytes. Checking this before the allocation below stops a tiny crafted
    // file from forcing a huge allocation.
    if (static_cast<uint64_t>(num_scales) * sizeof(float) > fp->RemainingBytes()) {
      return false;
    }
    std::vector<float> old_scales(num_scales);
    if (num_scales > 0 && !fp->DeSerialize(&old_scales[0], num_scales)) {
      return false;
    }
    // The generic (non-SIMD) IntSimdMatrix::MatrixDotVector reads
    // scales_[i] for i < wi_.dim1(), so the old format carries at least
    // one scale per output row as well.
    if (old_scales.size() < static_cast<size_t>(wi_.dim1())) {
      return false;
    }
    scales_.reserve(old_scales.size());
    for (float old_scale : old_scales) {
      scales_.push_back(old_scale);
    }
  } else {
    GENERIC_2D_ARRAY<float> float_array;
    if (!float_array.DeSerialize(fp)) {
      return false;
    }
    FloatToDouble(float_array, wf_);
  }
  if (training) {
    InitBackward();
    GENERIC_2D_ARRAY<float> float_array;
    if (!float_array.DeSerialize(fp)) {
      return false;
    }
    FloatToDouble(float_array, updates_);
    // See DeSerialize.
    if (!int_mode_ && !SameSize(updates_, wf_)) {
      return false;
    }
    // Errs was only used in int training, which is now dead.
    if (!float_array.DeSerialize(fp)) {
      return false;
    }
  }
  return true;
#endif
}

// Computes matrix.vector v = Wu.
// u is of size W.dim2() - 1 and the output v is of size W.dim1().
// u is imagined to have an extra element at the end with value 1, to
// implement the bias, but it doesn't actually have it.
// Asserts that the call matches what we have.
void WeightMatrix::MatrixDotVector(const TFloat *u, TFloat *v) const {
  // In int mode this needs the float copy of the weights, see
  // InitFloatFromInt.
  assert(!int_mode_ || float_from_int_);
  MatrixDotVectorInternal(wf_, true, false, u, v);
}

// Makes a float copy of the int weights, so that MatrixDotVector can also be
// used with a float input. The result is the same as for an int8 input of
// INT8_MAX * u. Does nothing if the copy exists or if not in int mode.
void WeightMatrix::InitFloatFromInt() {
  if (!int_mode_ || float_from_int_) {
    return;
  }
  float_from_int_ = true;
  int dim1 = wi_.dim1();
  int dim2 = wi_.dim2();
  wf_.ResizeNoInit(dim1, dim2);
  for (int i = 0; i < dim1; ++i) {
    const int8_t *i_line = wi_[i];
    TFloat *f_line = wf_[i];
    // scales_ includes a factor 1 / INT8_MAX for the int8 input.
    TFloat scale = scales_[i] * INT8_MAX;
    for (int j = 0; j < dim2; ++j) {
      f_line[j] = i_line[j] * scale;
    }
  }
}

void WeightMatrix::MatrixDotVector(const int8_t *u, TFloat *v) const {
  assert(int_mode_);
  // shaped_w_ and the size of scales_ only fit the implementation which
  // reshaped the weights. SIMDDetect::Update() can select a different one
  // after the weights were loaded, and then the generic code is used.
  const IntSimdMatrix *simd = IntSimdMatrix::intSimdMatrix;
  if (simd != nullptr && simd == shaped_simd_) {
    simd->matrixDotVectorFunction(wi_.dim1(), wi_.dim2(), &shaped_w_[0], &scales_[0], u, v);
  } else {
    IntSimdMatrix::MatrixDotVector(wi_, scales_, u, v);
  }
}

int WeightMatrix::SplitInputsPerBlock() {
#if defined(__aarch64__)
  // The sums need the int8 matrix multiply instructions, the rest of the
  // product the weight layout of the NEON dot product kernel.
  if (SIMDDetect::IsI8MMAvailable() &&
      IntSimdMatrix::intSimdMatrix == &IntSimdMatrix::intSimdMatrixNEONDotProd) {
    return kI8MMInputsPerBlock;
  }
#elif defined(HAVE_AVX2) && defined(HAVE_AVX512VNNI)
  // The split uses VPDPBUSD with the weight layout of the AVX2 kernel.
  if (SIMDDetect::IsAVX512VNNIAvailable() &&
      SIMDDetect::IsAVX512VLAvailable() &&
      IntSimdMatrix::intSimdMatrix == &IntSimdMatrix::intSimdMatrixAVX2) {
    return IntSimdMatrix::intSimdMatrixAVX2.num_inputs_per_group_;
  }
#endif
  return 0;
}

void WeightMatrix::InputSums(int in_blocks, const int8_t *u, int u_stride,
                             int num_t, int32_t *out, int out_stride) const {
  assert(int_mode_);
#if defined(HAVE_NEON_I8MM)
  InputSumsI8MM(wi_.dim1(), wi_.dim2(), &shaped_w_[0], in_blocks, u, u_stride,
                num_t, out, out_stride);
#elif defined(HAVE_AVX2) && defined(HAVE_AVX512VNNI) && !defined(__aarch64__)
  InputSumsAVX512VNNI(wi_.dim1(), wi_.dim2(), &shaped_w_[0], in_blocks, u,
                      u_stride, num_t, out, out_stride);
#else
  // Never called: SplitInputsPerBlock() is 0.
  assert(false);
#endif
}

void WeightMatrix::MatrixDotVectorWithSums(int in_blocks, const int32_t *pre,
                                           const int8_t *u, TFloat *v) const {
  assert(int_mode_);
#if defined(__aarch64__)
  MatrixDotVectorWithSumsNEON(wi_.dim1(), wi_.dim2(), &shaped_w_[0],
                              &scales_[0], in_blocks, pre, u, v);
#elif defined(HAVE_AVX2) && defined(HAVE_AVX512VNNI)
  MatrixDotVectorWithSumsAVX512VNNI(wi_.dim1(), wi_.dim2(), &shaped_w_[0],
                                    &scales_[0], in_blocks, pre, u, v);
#else
  // Never called: SplitInputsPerBlock() is 0.
  assert(false);
#endif
}

// MatrixDotVector for peep weights, MultiplyAccumulate adds the
// component-wise products of *this[0] and v to inout.
void WeightMatrix::MultiplyAccumulate(const TFloat *v, TFloat *inout) {
  assert(!int_mode_);
  assert(wf_.dim1() == 1);
  int n = wf_.dim2();
  const TFloat *u = wf_[0];
  for (int i = 0; i < n; ++i) {
    inout[i] += u[i] * v[i];
  }
}

// Computes vector.matrix v = uW.
// u is of size W.dim1() and the output v is of size W.dim2() - 1.
// The last result is discarded, as v is assumed to have an imaginary
// last value of 1, as with MatrixDotVector.
void WeightMatrix::VectorDotMatrix(const TFloat *u, TFloat *v) const {
  assert(!int_mode_);
  MatrixDotVectorInternal(wf_t_, false, true, u, v);
}

// Fills dw_[i][j] with the dot product u[i][] . v[j][], using elements from
// u and v. In terms of the neural network, u is the gradients and v is the
// inputs.
// Note that (matching MatrixDotVector) v[last][] is missing, presumed 1.0.
// Runs parallel if requested. Note that u and v must be transposed.
void WeightMatrix::SumOuterTransposed(const TransposedArray &u, const TransposedArray &v,
                                      [[maybe_unused]] bool in_parallel) {
  assert(!int_mode_);
  int num_outputs = dw_.dim1();
  assert(u.dim1() == num_outputs);
  assert(u.dim2() == v.dim2());
  int num_inputs = dw_.dim2() - 1;
  int num_samples = u.dim2();
  // v is missing the last element in dim1.
  assert(v.dim1() == num_inputs);
  // The rows of u are handled in blocks, so that an optimized function can
  // calculate the dot products for several rows of u at the same time.
  const int kBlockSize = 4;
  const TFloat *v0 = num_inputs > 0 ? v[0] : nullptr;
#ifdef _OPENMP
#  pragma omp parallel for num_threads(4) if (in_parallel)
#endif
  for (int block = 0; block < num_outputs; block += kBlockSize) {
    int block_end = std::min(block + kBlockSize, num_outputs);
    CrossDotProducts(u[block], block_end - block, v0, num_inputs, num_samples,
                     dw_[block], dw_.dim2());
    for (int i = block; i < block_end; ++i) {
      // The last element of v is missing, presumed 1.0f.
      const TFloat *ui = u[i];
      TFloat total = 0;
      for (int k = 0; k < num_samples; ++k) {
        total += ui[k];
      }
      dw_[i][num_inputs] = total;
    }
  }
}

// Updates the weights using the given learning rate and momentum.
// num_samples is the quotient to be used in the adam computation iff
// use_adam_ is true.
void WeightMatrix::Update(float learning_rate, float momentum, float adam_beta, int num_samples) {
  assert(!int_mode_);
  if (use_adam_ && momentum > 0.0f && num_samples > 0 && num_samples < kAdamCorrectionIterations) {
    learning_rate *= sqrt(1.0f - pow(adam_beta, num_samples));
    learning_rate /= 1.0f - pow(momentum, num_samples);
  }
  if (use_adam_ && num_samples > 0 && momentum > 0.0f) {
    dw_sq_sum_.SumSquares(dw_, adam_beta);
    dw_ *= learning_rate * (1.0f - momentum);
    updates_ *= momentum;
    updates_ += dw_;
    AdamUpdate(wf_.num_elements(), updates_[0], dw_sq_sum_[0],
               learning_rate * kAdamEpsilon, wf_[0]);
  } else {
    dw_ *= learning_rate;
    updates_ += dw_;
    if (momentum > 0.0f) {
      wf_ += updates_;
    }
    if (momentum >= 0.0f) {
      updates_ *= momentum;
    }
  }
  wf_t_.Transpose(wf_);
}

// Adds the dw_ in other to the dw_ is *this.
void WeightMatrix::AddDeltas(const WeightMatrix &other) {
  assert(dw_.dim1() == other.dw_.dim1());
  assert(dw_.dim2() == other.dw_.dim2());
  dw_ += other.dw_;
}

// Sums the products of weight updates in *this and other, splitting into
// positive (same direction) in *same and negative (different direction) in
// *changed.
void WeightMatrix::CountAlternators(const WeightMatrix &other, TFloat *same,
                                    TFloat *changed) const {
  int num_outputs = updates_.dim1();
  int num_inputs = updates_.dim2();
  assert(num_outputs == other.updates_.dim1());
  assert(num_inputs == other.updates_.dim2());
  for (int i = 0; i < num_outputs; ++i) {
    const TFloat *this_i = updates_[i];
    const TFloat *other_i = other.updates_[i];
    for (int j = 0; j < num_inputs; ++j) {
      TFloat product = this_i[j] * other_i[j];
      if (product < 0.0) {
        *changed -= product;
      } else {
        *same += product;
      }
    }
  }
}

// Helper computes an integer histogram bucket for a weight and adds it
// to the histogram.
const int kHistogramBuckets = 16;
static void HistogramWeight(TFloat weight, STATS *histogram) {
  int bucket = kHistogramBuckets - 1;
  if (weight != 0.0) {
    TFloat logval = -log2(fabs(weight));
    bucket = ClipToRange(IntCastRounded(logval), 0, kHistogramBuckets - 1);
  }
  histogram->add(bucket, 1);
}

void WeightMatrix::Debug2D(const char *msg) {
  STATS histogram(0, kHistogramBuckets - 1);
  if (int_mode_) {
    for (int i = 0; i < wi_.dim1(); ++i) {
      for (int j = 0; j < wi_.dim2(); ++j) {
        HistogramWeight(wi_[i][j] * scales_[i], &histogram);
      }
    }
  } else {
    for (int i = 0; i < wf_.dim1(); ++i) {
      for (int j = 0; j < wf_.dim2(); ++j) {
        HistogramWeight(wf_[i][j], &histogram);
      }
    }
  }
  tprintf("%s\n", msg);
  histogram.print();
}

} // namespace tesseract.
