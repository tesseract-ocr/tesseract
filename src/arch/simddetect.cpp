///////////////////////////////////////////////////////////////////////
// File:        simddetect.cpp
// Description: Architecture detector.
// Author:      Stefan Weil (based on code from Ray Smith)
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
#  include "config_auto.h" // for HAVE_AVX, ...
#endif
#include <cmath>   // for sqrt
#include <cstdlib> // for getenv
#include <numeric> // for std::inner_product
#include <type_traits> // for std::is_same
#include "dotproduct.h"
#include "functions.h"     // for Tanh, Logistic
#include "intsimdmatrix.h" // for IntSimdMatrix
#include "intsimdmatrixi8mm.h" // for HAVE_NEON_I8MM
#include "params.h"        // for STRING_VAR
#include "simddetect.h"
#include "tprintf.h" // for tprintf

#if !defined(__clang__) && defined(__GNUC__)
// The GNU compiler g++ fails to compile the headers of the Accelerate
// framework (tested with versions 10, 11 and 15), so unconditionally
// disable it.
#undef HAVE_FRAMEWORK_ACCELERATE
#endif

#if defined(HAVE_FRAMEWORK_ACCELERATE)

// Use Apple Accelerate framework.
// https://developer.apple.com/documentation/accelerate/simd

#include <Accelerate/Accelerate.h>

#endif

#if defined(__EMSCRIPTEN__)
// WebAssembly has neither CPUID nor any other detection at run time.
#elif defined(HAVE_AVX) || defined(HAVE_AVX2) || defined(HAVE_FMA) || defined(HAVE_SSE4_1)
// See https://en.wikipedia.org/wiki/CPUID.
#  define HAS_CPUID
#endif

#if defined(HAS_CPUID)
#  if defined(__GNUC__)
#    include <cpuid.h>
#  elif defined(_WIN32)
#    include <intrin.h>
#  endif
#endif

#if defined(HAVE_NEON) && !defined(__aarch64__)
#  if defined(HAVE_ANDROID_GETCPUFAMILY)
#    include <cpu-features.h>
#  elif defined(HAVE_GETAUXVAL)
#    include <asm/hwcap.h>
#    include <sys/auxv.h>
#  elif defined(HAVE_ELF_AUX_INFO)
#    include <sys/auxv.h>
#  endif
#endif

#if defined(__aarch64__)
// Needed for the detection of the NEON dot product instructions and of i8mm
// at runtime.
#  if defined(__linux__) || defined(__FreeBSD__)
#    include <sys/auxv.h>
#  elif defined(__APPLE__)
#    include <sys/sysctl.h>
#  elif defined(_WIN32)
#    include "host.h" // windows.h for IsProcessorFeaturePresent
// Older Windows SDKs don't define these values.
#    if !defined(PF_ARM_V82_DP_INSTRUCTIONS_AVAILABLE)
#      define PF_ARM_V82_DP_INSTRUCTIONS_AVAILABLE 43
#    endif
#    if !defined(PF_ARM_V82_I8MM_INSTRUCTIONS_AVAILABLE)
#      define PF_ARM_V82_I8MM_INSTRUCTIONS_AVAILABLE 66
#    endif
#  endif
// Linux and FreeBSD use the same bits.
#  if !defined(HWCAP_ASIMDDP)
#    define HWCAP_ASIMDDP (1 << 20)
#  endif
#  if !defined(HWCAP2_I8MM)
#    define HWCAP2_I8MM (1 << 13)
#  endif
#endif

#if defined(HAVE_RVV)
#  if defined(HAVE_GETAUXVAL) || defined(HAVE_ELF_AUX_INFO)
#    include <sys/auxv.h>
#    define HWCAP_RV(letter) (1ul << ((letter) - 'A'))
#  endif
#endif

namespace tesseract {

// Computes and returns the dot product of the two n-vectors u and v.
// Note: because the order of addition is different among the different dot
// product functions, the results can (and do) vary slightly (although they
// agree to within about 4e-15). This produces different results when running
// training, despite all random inputs being precisely equal.
// To get consistent results, use just one of these dot product functions.
// On a test multi-layer network, serial is 57% slower than SSE, and AVX
// is about 8% faster than SSE. This suggests that the time is memory
// bandwidth constrained and could benefit from holding the reused vector
// in AVX registers.
DotProductFunction DotProduct;

// The functions for several dot products at once always match DotProduct.
// The generic implementations use DotProduct for each of the results, so they
// give exactly the same results as separate calls of DotProduct. Optimized
// implementations can give slightly different results for the same reason
// as different dot product functions do.
RowDotProductsFunction RowDotProducts;
CrossDotProductsFunction CrossDotProducts;

// The functions for whole vectors give the same results with all
// implementations, so the fastest one for the CPU is used unless the generic
// dot product is selected.
VectorFunction TanhVector;
VectorFunction LogisticVector;
FloatToInt8Function FloatToInt8Vector;
AdamUpdateFunction AdamUpdate;

static STRING_VAR(dotproduct, "auto", "Function used for calculation of dot product");

const SIMDDetect &SIMDDetect::GetDetector() {
  // A function local static variable is initialized when the function is
  // first called, so there is no problem with the order of initialization.
  static const SIMDDetect detector;
  return detector;
}

// Force the construction of the detector at program startup, so that the dot
// product function is set even when the library is used without calling
// SIMDDetect::Update() or any of the Is*Available() functions.
static const SIMDDetect &detector_init = SIMDDetect::GetDetector();

// Apply DOTPRODUCT environment variable override after detector construction.
// Placed here (after detector_init) so the detector is fully constructed
// before Update() is called, avoiding recursive re-entry of GetDetector().
[[maybe_unused]] static bool env_override_applied = []() -> bool {
  const char *dotproduct_env = getenv("DOTPRODUCT");
  if (dotproduct_env != nullptr) {
    dotproduct = dotproduct_env;
    SIMDDetect::Update();
  }
  return true;
}();

#if defined(__aarch64__)
// ARMv8 always has NEON.
bool SIMDDetect::neon_available_ = true;
// If true, then the NEON dot product instructions have been detected.
bool SIMDDetect::neon_dotprod_available_;
// If true, then i8mm has been detected.
bool SIMDDetect::i8mm_available_;
#elif defined(HAVE_NEON)
// i8mm is only used for ARM64.
bool SIMDDetect::i8mm_available_;
// If true, then Neon has been detected.
bool SIMDDetect::neon_available_;
// The NEON dot product instructions are only used for ARMv8.
bool SIMDDetect::neon_dotprod_available_;
#elif defined(HAVE_RVV)
bool SIMDDetect::rvv_available_;
#elif defined(HAVE_VSX)
// The code was built for a CPU with VSX (all 64 bit little endian POWER CPUs
// have it), so there is nothing to detect.
bool SIMDDetect::vsx_available_ = true;
#else
// If true, then AVX has been detected.
bool SIMDDetect::avx_available_;
bool SIMDDetect::avx2_available_;
bool SIMDDetect::avx512F_available_;
bool SIMDDetect::avx512BW_available_;
bool SIMDDetect::avx512VL_available_;
bool SIMDDetect::avx512VNNI_available_;
// If true, then FMA has been detected.
bool SIMDDetect::fma_available_;
// If true, then SSe4.1 has been detected.
bool SIMDDetect::sse_available_;
// If true, then the program was built for WebAssembly with relaxed SIMD.
// A module which was built with it only runs where it is supported.
#if defined(__EMSCRIPTEN__) && defined(HAVE_WASM_RELAXED_SIMD)
bool SIMDDetect::wasm_relaxed_simd_available_ = true;
#else
bool SIMDDetect::wasm_relaxed_simd_available_;
#endif
#endif

#if defined(HAVE_FRAMEWORK_ACCELERATE)
static TFloat DotProductAccelerate(const TFloat* u, const TFloat* v, int n) {
  TFloat total = 0;
  const int stride = 1;
#if defined(FAST_FLOAT)
  vDSP_dotpr(u, stride, v, stride, &total, n);
#else
  vDSP_dotprD(u, stride, v, stride, &total, n);
#endif
  return total;
}
#endif

// Computes and returns the dot product of the two n-vectors u and v.
static TFloat DotProductGeneric(const TFloat *u, const TFloat *v, int n) {
  TFloat total = 0;
  for (int k = 0; k < n; ++k) {
    total += u[k] * v[k];
  }
  return total;
}

// Compute dot product using std::inner_product.
static TFloat DotProductStdInnerProduct(const TFloat *u, const TFloat *v, int n) {
  return std::inner_product(u, u + n, v, static_cast<TFloat>(0));
}

// Computes v[i] = w[i] . u for num_rows rows of w using DotProduct.
static void RowDotProductsGeneric(const TFloat *w, int w_stride, int num_rows,
                                  const TFloat *u, int n, TFloat *v) {
  for (int i = 0; i < num_rows; ++i) {
    v[i] = DotProduct(w + static_cast<size_t>(i) * w_stride, u, n);
  }
}

// Computes out[i * out_stride + j] = u[i] . v[j] using DotProduct.
static void CrossDotProductsGeneric(const TFloat *u, int num_u, const TFloat *v,
                                    int num_v, int n, TFloat *out,
                                    int out_stride) {
  for (int i = 0; i < num_u; ++i) {
    const TFloat *ui = u + static_cast<size_t>(i) * n;
    TFloat *out_i = out + static_cast<size_t>(i) * out_stride;
    for (int j = 0; j < num_v; ++j) {
      out_i[j] = DotProduct(ui, v + static_cast<size_t>(j) * n, n);
    }
  }
}

// Computes out[i] = Tanh(in[i]) for n values.
static void TanhVectorGeneric(int n, const TFloat *in, TFloat *out) {
  for (int i = 0; i < n; ++i) {
    out[i] = Tanh(in[i]);
  }
}

// Computes out[i] = Logistic(in[i]) for n values.
static void LogisticVectorGeneric(int n, const TFloat *in, TFloat *out) {
  for (int i = 0; i < n; ++i) {
    out[i] = Logistic(in[i]);
  }
}

// Converts n floats in the range [-1, 1] to int8_t.
static void FloatToInt8VectorGeneric(int n, const TFloat *in, int8_t *out) {
  for (int i = 0; i < n; ++i) {
    out[i] = IntCastRounded(
        ClipToRange<TFloat>(in[i] * INT8_MAX, -INT8_MAX, INT8_MAX));
  }
}

// Computes w[i] += sum[i] / (sqrt(sqsum[i]) + epsilon) for n values.
// Note that sqrt is not std::sqrt: with most C++ libraries it is the function
// for double, so the whole expression is calculated with double precision
// also for float values. Compilers don't use SIMD instructions for this loop
// unless they are allowed to ignore errno.
static void AdamUpdateGeneric(int n, const TFloat *sum, const TFloat *sqsum,
                              TFloat epsilon, TFloat *w) {
  for (int i = 0; i < n; ++i) {
    w[i] += sum[i] / (sqrt(sqsum[i]) + epsilon);
  }
}

#if defined(FAST_FLOAT)
// The optimized functions for the update with Adam calculate with double
// precision. They only give the same results as the generic function (and
// are only used) if that does so, too.
[[maybe_unused]] static constexpr bool kAdamUpdateUsesDouble =
    std::is_same<decltype(sqrt(TFloat())), double>::value;
#endif

static void SetDotProduct(DotProductFunction f, const IntSimdMatrix *m = nullptr) {
  TanhVector = TanhVectorGeneric;
  LogisticVector = LogisticVectorGeneric;
  FloatToInt8Vector = FloatToInt8VectorGeneric;
  AdamUpdate = AdamUpdateGeneric;
#if defined(FAST_FLOAT) && defined(HAVE_AVX2)
  // The integer matrix for AVX2 is only selected for a CPU with AVX2.
  if (m == &IntSimdMatrix::intSimdMatrixAVX2) {
    TanhVector = TanhVectorAVX2;
    LogisticVector = LogisticVectorAVX2;
    FloatToInt8Vector = FloatToInt8VectorAVX2;
    if (kAdamUpdateUsesDouble) {
      AdamUpdate = AdamUpdateAVX2;
    }
  }
#endif
#if defined(FAST_FLOAT) && defined(__ARM_ARCH_ISA_A64) && \
    (defined(HAVE_NEON) || defined(__aarch64__))
  // The integer matrices for NEON are only selected for a CPU with NEON.
  if (m == &IntSimdMatrix::intSimdMatrixNEON ||
      m == &IntSimdMatrix::intSimdMatrixNEONDotProd) {
    TanhVector = TanhVectorNEON;
    LogisticVector = LogisticVectorNEON;
    FloatToInt8Vector = FloatToInt8VectorNEON;
    if (kAdamUpdateUsesDouble) {
      AdamUpdate = AdamUpdateNEON;
    }
  }
#endif
#if defined(FAST_FLOAT) && defined(HAVE_VSX)
  if (m == &IntSimdMatrix::intSimdMatrixVSX) {
    TanhVector = TanhVectorVSX;
    LogisticVector = LogisticVectorVSX;
    FloatToInt8Vector = FloatToInt8VectorVSX;
  }
#endif
  RowDotProductsFunction rows = RowDotProductsGeneric;
  CrossDotProductsFunction cross = CrossDotProductsGeneric;
#if defined(FAST_FLOAT) && defined(__ARM_ARCH_ISA_A64) && \
    (defined(HAVE_NEON) || defined(__aarch64__))
  if (f == DotProductNEON) {
    rows = RowDotProductsNEON;
    cross = CrossDotProductsNEON;
  }
#endif
#if defined(FAST_FLOAT) && defined(HAVE_FMA)
  if (f == DotProductFMA) {
    rows = RowDotProductsFMA;
    cross = CrossDotProductsFMA;
  }
#endif
#if defined(FAST_FLOAT) && defined(HAVE_AVX512F)
  if (f == DotProductAVX512F) {
    rows = RowDotProductsAVX512F;
    cross = CrossDotProductsAVX512F;
  }
#endif
#if defined(FAST_FLOAT) && defined(HAVE_VSX)
  if (f == DotProductVSX) {
    rows = RowDotProductsVSX;
  }
#endif
  DotProduct = f;
  RowDotProducts = rows;
  CrossDotProducts = cross;
  IntSimdMatrix::intSimdMatrix = m;
}

// Constructor.
// Tests the architecture in a system-dependent way to detect AVX, SSE and
// any other available SIMD equipment.
// __GNUC__ is also defined by compilers that include GNU extensions such as
// clang.
SIMDDetect::SIMDDetect() {
  // The fallback is a generic dot product calculation.
  SetDotProduct(DotProductGeneric);

#if defined(HAS_CPUID)
#  if defined(__GNUC__)
  unsigned int eax, ebx, ecx, edx;
  if (__get_cpuid(1, &eax, &ebx, &ecx, &edx) != 0) {
    // Note that these tests all use hex because the older compilers don't have
    // the newer flags.
#    if defined(HAVE_SSE4_1)
    sse_available_ = (ecx & 0x00080000) != 0;
#    endif
#    if defined(HAVE_AVX) || defined(HAVE_AVX2) || defined(HAVE_FMA)
    auto xgetbv = []() {
      uint32_t xcr0;
      __asm__("xgetbv" : "=a"(xcr0) : "c"(0) : "%edx");
      return xcr0;
    };
    if ((ecx & 0x08000000) && ((xgetbv() & 6) == 6)) {
      // OSXSAVE bit is set, XMM state and YMM state are fine.
#      if defined(HAVE_FMA)
      fma_available_ = (ecx & 0x00001000) != 0;
#      endif
#      if defined(HAVE_AVX)
      avx_available_ = (ecx & 0x10000000) != 0;
      if (avx_available_) {
        // There is supposed to be a __get_cpuid_count function, but this is all
        // there is in my cpuid.h. It is a macro for an asm statement and cannot
        // be used inside an if.
        __cpuid_count(7, 0, eax, ebx, ecx, edx);
        avx2_available_ = (ebx & 0x00000020) != 0;
        // AVX512 also needs the opmask and ZMM state.
#        if defined(__APPLE__)
        // macOS enables that state for a thread when it executes its first
        // AVX512 instruction, so it is normally not enabled here.
        const bool avx512_state = true;
#        else
        const bool avx512_state = (xgetbv() & 0xe6) == 0xe6;
#        endif
        if (avx512_state) {
          avx512F_available_ = (ebx & 0x00010000) != 0;
          avx512BW_available_ = (ebx & 0x40000000) != 0;
          avx512VL_available_ = (ebx & 0x80000000) != 0;
          avx512VNNI_available_ = (ecx & 0x00000800) != 0;
        }
      }
#      endif
    }
#    endif
  }
#  elif defined(_WIN32)
  int cpuInfo[4];
  int max_function_id;
  __cpuid(cpuInfo, 0);
  max_function_id = cpuInfo[0];
  if (max_function_id >= 1) {
    __cpuid(cpuInfo, 1);
#    if defined(HAVE_SSE4_1)
    sse_available_ = (cpuInfo[2] & 0x00080000) != 0;
#    endif
#    if defined(HAVE_AVX) || defined(HAVE_AVX2) || defined(HAVE_FMA)
    if ((cpuInfo[2] & 0x08000000) && ((_xgetbv(0) & 6) == 6)) {
      // OSXSAVE bit is set, XMM state and YMM state are fine.
#      if defined(HAVE_FMA)
      fma_available_ = (cpuInfo[2] & 0x00001000) != 0;
#      endif
#      if defined(HAVE_AVX)
      avx_available_ = (cpuInfo[2] & 0x10000000) != 0;
#      endif
#      if defined(HAVE_AVX2)
      if (max_function_id >= 7) {
        __cpuid(cpuInfo, 7);
        avx2_available_ = (cpuInfo[1] & 0x00000020) != 0;
        // AVX512 also needs the opmask and ZMM state.
        if ((_xgetbv(0) & 0xe6) == 0xe6) {
          avx512F_available_ = (cpuInfo[1] & 0x00010000) != 0;
          avx512BW_available_ = (cpuInfo[1] & 0x40000000) != 0;
          avx512VL_available_ = (cpuInfo[1] & 0x80000000) != 0;
          avx512VNNI_available_ = (cpuInfo[2] & 0x00000800) != 0;
        }
      }
#      endif
    }
#    endif
  }
#  else
#    error "I don't know how to test for SIMD with this compiler"
#  endif
#endif

#if defined(__EMSCRIPTEN__) && defined(HAVE_SSE4_1)
  // Emscripten maps the SSE intrinsics to WebAssembly SIMD. A module which
  // was built with SIMD only runs where SIMD is supported.
  sse_available_ = true;
#endif

#if defined(HAVE_NEON) && !defined(__aarch64__)
#  if defined(HAVE_ANDROID_GETCPUFAMILY)
  {
    AndroidCpuFamily family = android_getCpuFamily();
    if (family == ANDROID_CPU_FAMILY_ARM)
      neon_available_ = (android_getCpuFeatures() & ANDROID_CPU_ARM_FEATURE_NEON);
  }
#  elif defined(HAVE_GETAUXVAL)
  neon_available_ = getauxval(AT_HWCAP) & HWCAP_NEON;
#  elif defined(HAVE_ELF_AUX_INFO)
  unsigned long hwcap;
  if (elf_aux_info(AT_HWCAP, &hwcap, sizeof hwcap) != 0) {
    hwcap = 0;
  }
  neon_available_ = hwcap & HWCAP_NEON;
#  endif
#endif

#if defined(__aarch64__)
#  if defined(__ARM_FEATURE_DOTPROD)
  // The code was built for a CPU with the NEON dot product instructions.
  neon_dotprod_available_ = true;
#  elif defined(__linux__)
  neon_dotprod_available_ = (getauxval(AT_HWCAP) & HWCAP_ASIMDDP) != 0;
#  elif defined(__FreeBSD__)
  unsigned long dotprod_hwcap;
  if (elf_aux_info(AT_HWCAP, &dotprod_hwcap, sizeof dotprod_hwcap) != 0) {
    dotprod_hwcap = 0;
  }
  neon_dotprod_available_ = (dotprod_hwcap & HWCAP_ASIMDDP) != 0;
#  elif defined(_WIN32)
  neon_dotprod_available_ =
      IsProcessorFeaturePresent(PF_ARM_V82_DP_INSTRUCTIONS_AVAILABLE) != 0;
#  endif
#endif

#if defined(HAVE_NEON_I8MM)
#  if defined(__ARM_FEATURE_MATMUL_INT8)
  // The code was built for a CPU with i8mm.
  i8mm_available_ = true;
#  elif defined(__linux__)
  i8mm_available_ = (getauxval(AT_HWCAP2) & HWCAP2_I8MM) != 0;
#  elif defined(__FreeBSD__) && defined(AT_HWCAP2)
  unsigned long i8mm_hwcap2;
  if (elf_aux_info(AT_HWCAP2, &i8mm_hwcap2, sizeof i8mm_hwcap2) != 0) {
    i8mm_hwcap2 = 0;
  }
  i8mm_available_ = (i8mm_hwcap2 & HWCAP2_I8MM) != 0;
#  elif defined(__APPLE__)
  int i8mm = 0;
  size_t i8mm_size = sizeof i8mm;
  i8mm_available_ = sysctlbyname("hw.optional.arm.FEAT_I8MM", &i8mm, &i8mm_size,
                                 nullptr, 0) == 0 &&
                    i8mm != 0;
#  elif defined(_WIN32)
  // Windows before Windows 11 24H2 does not know this feature and returns 0.
  i8mm_available_ =
      IsProcessorFeaturePresent(PF_ARM_V82_I8MM_INSTRUCTIONS_AVAILABLE) != 0;
#  endif
  // The i8mm code is used together with the NEON dot product kernel.
  i8mm_available_ = i8mm_available_ && neon_dotprod_available_;
#endif

#if defined(HAVE_RVV)
#  if defined(HAVE_GETAUXVAL)
  const unsigned long hwcap = getauxval(AT_HWCAP);
  rvv_available_ = hwcap & HWCAP_RV('V');
#  elif defined(HAVE_ELF_AUX_INFO)
  unsigned long hwcap;
  if (elf_aux_info(AT_HWCAP, &hwcap, sizeof hwcap) != 0) {
    hwcap = 0;
  }
  rvv_available_ = hwcap & HWCAP_RV('V');
#  endif
#endif

  // Select code for calculation of dot product based on autodetection.
  if (false) {
    // This is a dummy to support conditional compilation.
#if defined(HAVE_AVX512F)
  } else if (avx512F_available_) {
    // AVX512F detected.
    SetDotProduct(DotProductAVX512F, &IntSimdMatrix::intSimdMatrixAVX2);
#endif
#if defined(HAVE_AVX2)
#  if defined(HAVE_FMA)
  } else if (avx2_available_ && fma_available_) {
    // AVX2 and FMA detected (all known CPUs with AVX2 also support FMA).
    SetDotProduct(DotProductFMA, &IntSimdMatrix::intSimdMatrixAVX2);
#  endif
  } else if (avx2_available_) {
    // AVX2 detected.
    SetDotProduct(DotProductAVX, &IntSimdMatrix::intSimdMatrixAVX2);
#endif
#if defined(HAVE_AVX)
  } else if (avx_available_) {
    // AVX detected.
    SetDotProduct(DotProductAVX, &IntSimdMatrix::intSimdMatrixSSE);
#endif
#if defined(HAVE_WASM_RELAXED_SIMD)
  } else if (wasm_relaxed_simd_available_) {
    // WebAssembly with relaxed SIMD. The other functions use the SSE code.
    SetDotProduct(DotProductSSE, &IntSimdMatrix::intSimdMatrixWASMRelaxed);
#endif
#if defined(HAVE_SSE4_1)
  } else if (sse_available_) {
    // SSE detected.
    SetDotProduct(DotProductSSE, &IntSimdMatrix::intSimdMatrixSSE);
#endif
#if defined(HAVE_NEON) || defined(__aarch64__)
  } else if (neon_available_) {
    // NEON detected.
    SetDotProduct(DotProductNEON, neon_dotprod_available_
                                      ? &IntSimdMatrix::intSimdMatrixNEONDotProd
                                      : &IntSimdMatrix::intSimdMatrixNEON);
#endif
#if defined(HAVE_RVV)
  } else if (rvv_available_) {
    SetDotProduct(DotProductGeneric, &IntSimdMatrix::intSimdMatrixRVV);
#endif
#if defined(HAVE_VSX)
  } else if (vsx_available_) {
    SetDotProduct(DotProductVSX, &IntSimdMatrix::intSimdMatrixVSX);
#endif
  }

}

void SIMDDetect::Update() {
  // Ensure that the detector is initialized before using it.
  (void)GetDetector();
  // Select code for calculation of dot product based on the
  // value of the config variable if that value is not empty.
  // This function is called for each model which is loaded, so the variable
  // must keep a value which selects the same code again. An unsupported value
  // is ignored like "auto", and so is code which the CPU cannot run.
  const char *dotproduct_method = "auto";
  if (dotproduct == "auto") {
    // Automatic detection. Nothing to be done.
  } else if (dotproduct == "generic") {
    // Generic code selected by config variable.
    SetDotProduct(DotProductGeneric);
    dotproduct_method = "generic";
  } else if (dotproduct == "native") {
    // Native optimized code selected by config variable.
    SetDotProduct(DotProductNative, IntSimdMatrix::intSimdMatrix);
    dotproduct_method = "native";
#if defined(HAVE_AVX2)
  } else if (dotproduct == "avx2" && avx2_available_) {
    // AVX2 selected by config variable.
    SetDotProduct(DotProductAVX, &IntSimdMatrix::intSimdMatrixAVX2);
    dotproduct_method = "avx2";
#endif
#if defined(HAVE_AVX)
  } else if (dotproduct == "avx" && avx_available_) {
    // AVX selected by config variable.
    SetDotProduct(DotProductAVX, &IntSimdMatrix::intSimdMatrixSSE);
    dotproduct_method = "avx";
#endif
#if defined(HAVE_FMA)
  } else if (dotproduct == "fma" && fma_available_) {
    // FMA selected by config variable.
    SetDotProduct(DotProductFMA, IntSimdMatrix::intSimdMatrix);
    dotproduct_method = "fma";
#endif
#if defined(HAVE_SSE4_1)
  } else if (dotproduct == "sse" && sse_available_) {
    // SSE selected by config variable.
    SetDotProduct(DotProductSSE, &IntSimdMatrix::intSimdMatrixSSE);
    dotproduct_method = "sse";
#endif
#if defined(HAVE_WASM_RELAXED_SIMD)
  } else if (dotproduct == "relaxed-simd" && wasm_relaxed_simd_available_) {
    // WebAssembly with relaxed SIMD selected by config variable.
    SetDotProduct(DotProductSSE, &IntSimdMatrix::intSimdMatrixWASMRelaxed);
    dotproduct_method = "relaxed-simd";
#endif
#if defined(HAVE_FRAMEWORK_ACCELERATE)
  } else if (dotproduct == "accelerate") {
    SetDotProduct(DotProductAccelerate, IntSimdMatrix::intSimdMatrix);
    dotproduct_method = "accelerate";
#endif
#if defined(HAVE_NEON) || defined(__aarch64__)
  } else if (dotproduct == "neon" && neon_available_) {
    // NEON selected by config variable.
    SetDotProduct(DotProductNEON, neon_dotprod_available_
                                      ? &IntSimdMatrix::intSimdMatrixNEONDotProd
                                      : &IntSimdMatrix::intSimdMatrixNEON);
    dotproduct_method = "neon";
#endif
#if defined(HAVE_VSX)
  } else if (dotproduct == "vsx" && vsx_available_) {
    // VSX selected by config variable.
    SetDotProduct(DotProductVSX, &IntSimdMatrix::intSimdMatrixVSX);
    dotproduct_method = "vsx";
#endif
  } else if (dotproduct == "std::inner_product") {
    // std::inner_product selected by config variable.
    SetDotProduct(DotProductStdInnerProduct, IntSimdMatrix::intSimdMatrix);
    dotproduct_method = "std::inner_product";
  } else {
    // Unsupported value of config variable.
    tprintf("Warning, ignoring unsupported config variable value: dotproduct=%s\n",
            dotproduct.c_str());
    tprintf(
        "Supported values for dotproduct: auto generic native"
#if defined(HAVE_AVX2)
        " avx2"
#endif
#if defined(HAVE_AVX)
        " avx"
#endif
#if defined(HAVE_FMA)
        " fma"
#endif
#if defined(HAVE_SSE4_1)
        " sse"
#endif
#if defined(HAVE_WASM_RELAXED_SIMD)
        " relaxed-simd"
#endif
#if defined(HAVE_FRAMEWORK_ACCELERATE)
        " accelerate"
#endif
#if defined(HAVE_NEON) || defined(__aarch64__)
        " neon"
#endif
#if defined(HAVE_VSX)
        " vsx"
#endif
        " std::inner_product.\n");
  }

  dotproduct.set_value(dotproduct_method);
}

} // namespace tesseract
