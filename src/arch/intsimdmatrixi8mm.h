///////////////////////////////////////////////////////////////////////
// File:        intsimdmatrixi8mm.h
// Description: aarch64 helpers which split an int8 matrix.vector product of
//              the NEON kernel (intsimdmatrixneon.cpp) into the int32 sums
//              of the first inputs, computed for many vectors at once with
//              the Armv8.6 int8 matrix multiply instruction SMMLA, and the
//              rest, computed per vector.
//
// Both helpers use the weight layout of intSimdMatrixNEON(DotProd): groups of
// 8 outputs, for each block of 16 inputs 8 x 16 int8 weights (one output
// after the other), then 8 bias weights. All sums are exact int32 values, so
// the results are identical to those of the matrix.vector product.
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

#ifndef TESSERACT_ARCH_INTSIMDMATRIXI8MM_H_
#define TESSERACT_ARCH_INTSIMDMATRIXI8MM_H_

#include <tesseract/export.h>

#include "tesstypes.h"

#include <cstdint>

#if defined(__aarch64__)

// The int8 matrix multiply instruction SMMLA is an optional feature of
// Armv8.2 (mandatory from Armv8.6). Like the dot product code in
// intsimdmatrixneon.cpp, the code uses a target attribute, so the rest of the
// library is still built for CPUs without it, independent of the compiler
// options. It must only be called if SIMDDetect::IsI8MMAvailable().
#  if defined(__ARM_FEATURE_MATMUL_INT8)
#    define HAVE_NEON_I8MM
#    define TARGET_I8MM
#  elif defined(__clang__)
#    if __clang_major__ >= 17
#      define HAVE_NEON_I8MM
#      define TARGET_I8MM __attribute__((target("+i8mm")))
#    endif
#  elif defined(__GNUC__)
#    if __GNUC__ >= 13
#      define HAVE_NEON_I8MM
#      define TARGET_I8MM __attribute__((target("+i8mm")))
#    elif __GNUC__ >= 10
// See the comment for TARGET_DOTPROD in intsimdmatrixneon.cpp.
#      define HAVE_NEON_I8MM
#      define TARGET_I8MM __attribute__((target("arch=armv8.2-a+i8mm")))
#    endif
#  endif

namespace tesseract {

// Number of inputs in a block of the NEON weight layout.
constexpr int kI8MMInputsPerBlock = 16;

// For num_t input vectors u + t * u_stride (t < num_t), computes the int32
// sums of the products of the inputs of the first in_blocks blocks with the
// weights of every output of the shaped weights wi (dim1 x dim2, including
// the bias column):
//   out[t * out_stride + o] = sum_{j < 16 * in_blocks} w[o][j] * u_t[j]
// out_stride must be at least dim1 rounded up to a multiple of 8.
// Uses SMMLA: only call it if SIMDDetect::IsI8MMAvailable().
#  if defined(HAVE_NEON_I8MM)
TESS_API
void InputSumsI8MM(int dim1, int dim2, const int8_t *wi, int in_blocks,
                   const int8_t *u, int u_stride, int num_t, int32_t *out,
                   int out_stride);
#  endif

// Completes the product for one vector u: adds the products of the inputs
// of the blocks from in_blocks on, the bias and the sums pre (from
// InputSumsI8MM) and scales the results:
//   v[o] = (pre[o] + sum_{j >= 16 * in_blocks} w[o][j] * u[j] + 127 * bias[o])
//          * scales[o]
// Uses SDOT if the compiler supports it: only call it if the NEON dot product
// kernel is selected.
TESS_API
void MatrixDotVectorWithSumsNEON(int dim1, int dim2, const int8_t *wi,
                                 const TFloat *scales, int in_blocks,
                                 const int32_t *pre, const int8_t *u,
                                 TFloat *v);

} // namespace tesseract

#endif // __aarch64__

#endif // TESSERACT_ARCH_INTSIMDMATRIXI8MM_H_
