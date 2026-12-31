/******************************************************************************
 ** Filename: clusttool.cpp
 ** Purpose:  Misc. tools for use with the clustering routines
 ** Author:   Dan Johnson
 **
 ** (c) Copyright Hewlett-Packard Company, 1988.
 ** Licensed under the Apache License, Version 2.0 (the "License");
 ** you may not use this file except in compliance with the License.
 ** You may obtain a copy of the License at
 ** http://www.apache.org/licenses/LICENSE-2.0
 ** Unless required by applicable law or agreed to in writing, software
 ** distributed under the License is distributed on an "AS IS" BASIS,
 ** WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 ** See the License for the specific language governing permissions and
 ** limitations under the License.
 *****************************************************************************/

#define _USE_MATH_DEFINES // for M_PI

#include "clusttool.h"

#include <algorithm> // for std::clamp
#include <cfloat>    // for FLT_MAX, FLT_MIN
#include <cmath>     // for M_PI, std::exp, std::isnan, std::log
#include <locale>  // for std::locale::classic
#include <sstream> // for std::stringstream
#include <string>  // for std::string
#include <vector>  // for std::vector

namespace tesseract {

//---------------Global Data Definitions and Declarations--------------------
#define TOKENSIZE 80 ///< max size of tokens read from an input file
#define QUOTED_TOKENSIZE "79"
#define MAXSAMPLESIZE 65535 ///< max num of dimensions in feature space

/**
 * This routine reads N floats from the specified text file
 * and places them into Buffer.  If Buffer is nullptr, a buffer
 * is created and passed back to the caller.  If EOF is
 * encountered before any floats can be read, nullptr is
 * returned.
 * @param fp open text file to read floats from
 * @param N number of floats to read
 * @param Buffer pointer to buffer to place floats into
 * @return Pointer to buffer holding floats or nullptr if EOF
 * @note Globals: None
 */
static bool ReadNFloats(TFile *fp, uint16_t N, float Buffer[]) {
  const int kMaxLineSize = 1024;
  char line[kMaxLineSize];
  if (fp->FGets(line, kMaxLineSize) == nullptr) {
    tprintf("Hit EOF in ReadNFloats!\n");
    return false;
  }

  std::stringstream stream(line);
  // Use "C" locale (needed for float values Buffer[i]).
  stream.imbue(std::locale::classic());
  for (uint16_t i = 0; i < N; i++) {
    float f = NAN;
    stream >> f;
    if (std::isnan(f)) {
      tprintf("Read of %u floats failed!\n", N);
      return false;
    }
    Buffer[i] = f;
  }
  return true;
}

/**
 * This routine checks the variances of a prototype which were read from a
 * file. The reciprocal of a variance is the weight of its dimension, so a
 * variance must be a positive number which is not denormal. Zero would be a
 * division by zero, and the reciprocal of a denormal number does not fit in
 * a float (the tesseract program traps both with SIGFPE).
 * @param N number of variances
 * @param Variance array of variances to check
 * @return true if all variances are valid
 */
static bool ValidVariances(uint16_t N, const float Variance[]) {
  for (uint16_t i = 0; i < N; i++) {
    if (!(Variance[i] >= FLT_MIN && Variance[i] <= FLT_MAX)) {
      tprintf("Invalid variance %g in prototype\n",
              static_cast<double>(Variance[i]));
      return false;
    }
  }
  return true;
}

/**
 * This routine sets the total magnitude of a prototype and its logarithm.
 * The total magnitude is the product of the magnitudes of all dimensions.
 * It is calculated from the sum of their logarithms and limited to the
 * range of the normal float values, as the product can be larger than any
 * float, or zero, which has no logarithm, for variances from a file (the
 * tesseract program traps both with SIGFPE).
 * @param Proto prototype to set the total magnitude of
 * @param LogMagnitude sum of the logarithms of the magnitudes
 */
static void SetTotalMagnitude(PROTOTYPE *Proto, double LogMagnitude) {
  static const double kMinLog = std::log(static_cast<double>(FLT_MIN));
  static const double kMaxLog = std::log(static_cast<double>(FLT_MAX));
  const double magnitude = std::exp(std::clamp(LogMagnitude, kMinLog, kMaxLog));
  // The rounding of exp can give a value just outside of the range.
  Proto->TotalMagnitude = static_cast<float>(std::clamp(
      magnitude, static_cast<double>(FLT_MIN), static_cast<double>(FLT_MAX)));
  Proto->LogMagnitude = std::log(static_cast<double>(Proto->TotalMagnitude));
}

/**
 * This routine reads the names of N distributions (normal, uniform,
 * random) from one line of the specified text file, as WritePrototype
 * writes them for a prototype of the style mixed.
 * @param fp open text file to read the names from
 * @param N number of names to read
 * @param Distrib vector to place the distributions into
 * @return true if N valid names were read
 */
static bool ReadNDistributions(TFile *fp, uint16_t N, std::vector<DISTRIBUTION> &Distrib) {
  const int kMaxLineSize = 1024;
  char line[kMaxLineSize];
  if (fp->FGets(line, kMaxLineSize) == nullptr) {
    tprintf("Hit EOF in ReadNDistributions!\n");
    return false;
  }

  std::stringstream stream(line);
  Distrib.clear();
  for (uint16_t i = 0; i < N; i++) {
    std::string token;
    stream >> token;
    if (token == "normal") {
      Distrib.push_back(DISTRIBUTION::normal);
    } else if (token == "uniform") {
      Distrib.push_back(DISTRIBUTION::uniform);
    } else if (token == "random") {
      Distrib.push_back(DISTRIBUTION::D_random);
    } else {
      tprintf("Read of %u distributions failed!\n", N);
      return false;
    }
  }
  return true;
}

/**
 * This routine writes a text representation of N floats from
 * an array to a file.  All of the floats are placed on one line.
 * @param File open text file to write N floats to
 * @param N number of floats to write
 * @param Array array of floats to write
 */
static void WriteNFloats(FILE *File, uint16_t N, float Array[]) {
  for (int i = 0; i < N; i++) {
    fprintf(File, " %9.6f", Array[i]);
  }
  fprintf(File, "\n");
}

/**
 * This routine writes to the specified text file a word
 * which represents the ProtoStyle.  It does not append
 * a carriage return to the end.
 * @param File open text file to write prototype style to
 * @param ProtoStyle prototype style to write
 */
static void WriteProtoStyle(FILE *File, PROTOSTYLE ProtoStyle) {
  switch (ProtoStyle) {
    case PROTOSTYLE::spherical:
      fprintf(File, "spherical");
      break;
    case PROTOSTYLE::elliptical:
      fprintf(File, "elliptical");
      break;
    case PROTOSTYLE::mixed:
      fprintf(File, "mixed");
      break;
    case PROTOSTYLE::automatic:
      fprintf(File, "automatic");
      break;
  }
}

/**
 * This routine reads a single integer from the specified
 * file and checks to ensure that it is between 0 and
 * MAXSAMPLESIZE.
 * @param fp open text file to read sample size from
 * @return Sample size, or -1 if it is missing or out of range
 * @note Globals: None
 */
int ReadSampleSize(TFile *fp) {
  int SampleSize = 0;

  const int kMaxLineSize = 100;
  char line[kMaxLineSize];
  if (fp->FGets(line, kMaxLineSize) == nullptr || sscanf(line, "%d", &SampleSize) != 1 ||
      SampleSize < 0 || SampleSize > MAXSAMPLESIZE) {
    tprintf("Invalid sample size\n");
    return -1;
  }
  return SampleSize;
}

/**
 * This routine reads textual descriptions of sets of parameters
 * which describe the characteristics of feature dimensions.
 *
 * @param fp open text file to read N parameter descriptions from
 * @param N number of parameter descriptions to read
 * @return Pointer to an array of parameter descriptors, or nullptr
 * if a description is missing or malformed.
 * @note Globals: None
 */
PARAM_DESC *ReadParamDesc(TFile *fp, uint16_t N) {
  auto ParamDesc = new PARAM_DESC[N];
  for (int i = 0; i < N; i++) {
    const int kMaxLineSize = TOKENSIZE * 4;
    char line[kMaxLineSize];
    if (fp->FGets(line, kMaxLineSize) == nullptr) {
      tprintf("Hit EOF in ReadParamDesc!\n");
      delete[] ParamDesc;
      return nullptr;
    }
    std::istringstream stream(line);
    // Use "C" locale (needed for float values Min, Max).
    stream.imbue(std::locale::classic());
    std::string linear_token;
    stream >> linear_token;
    std::string essential_token;
    stream >> essential_token;
    stream >> ParamDesc[i].Min;
    stream >> ParamDesc[i].Max;
    if (stream.fail()) {
      tprintf("Invalid parameter description: %s\n", line);
      delete[] ParamDesc;
      return nullptr;
    }
    ParamDesc[i].Circular = (linear_token[0] == 'c');
    ParamDesc[i].NonEssential = (essential_token[0] != 'e');
    // Min and Max come from the file and can be any float value. Limit them
    // to half of the float range, so neither their difference nor their sum
    // can overflow (the tesseract program traps a floating point overflow
    // with SIGFPE). Clipping the calculated range is not sufficient, as a
    // compiler may convert the unclipped value to float before it selects
    // the limit (clang for arm64), which sets the overflow flag.
    const float kMaxLimit = FLT_MAX / 2;
    ParamDesc[i].Min = std::clamp(ParamDesc[i].Min, -kMaxLimit, kMaxLimit);
    ParamDesc[i].Max = std::clamp(ParamDesc[i].Max, -kMaxLimit, kMaxLimit);
    ParamDesc[i].Range = ParamDesc[i].Max - ParamDesc[i].Min;
    ParamDesc[i].HalfRange = ParamDesc[i].Range / 2;
    ParamDesc[i].MidRange = (ParamDesc[i].Max + ParamDesc[i].Min) / 2;
  }
  return (ParamDesc);
}

/**
 * This routine reads a textual description of a prototype from
 * the specified file.
 *
 * @param fp open text file to read prototype from
 * @param N number of dimensions used in prototype
 * @return List of prototypes
 * @note Globals: None
 */
PROTOTYPE *ReadPrototype(TFile *fp, uint16_t N) {
  char sig_token[TOKENSIZE], shape_token[TOKENSIZE];
  int SampleCount;
  int i;

  const int kMaxLineSize = TOKENSIZE * 4;
  char line[kMaxLineSize];
  if (fp->FGets(line, kMaxLineSize) == nullptr ||
      sscanf(line, "%" QUOTED_TOKENSIZE "s %" QUOTED_TOKENSIZE "s %d", sig_token, shape_token,
             &SampleCount) != 3 ||
      SampleCount < 0) {
    tprintf("Invalid prototype: %s\n", line);
    return nullptr;
  }
  auto Proto = new PROTOTYPE;
  Proto->Cluster = nullptr;
  Proto->Significant = (sig_token[0] == 's');

  switch (shape_token[0]) {
    case 's':
      Proto->Style = PROTOSTYLE::spherical;
      break;
    case 'e':
      Proto->Style = PROTOSTYLE::elliptical;
      break;
    case 'a':
      Proto->Style = PROTOSTYLE::automatic;
      break;
    case 'm':
      Proto->Style = PROTOSTYLE::mixed;
      break;
    default:
      tprintf("Invalid prototype style specification:%s\n", shape_token);
      Proto->Style = PROTOSTYLE::elliptical;
  }

  Proto->NumSamples = SampleCount;

  Proto->Mean.resize(N);
  if (!ReadNFloats(fp, N, &Proto->Mean[0])) {
    delete Proto;
    return nullptr;
  }

  switch (Proto->Style) {
    case PROTOSTYLE::spherical:
      if (!ReadNFloats(fp, 1, &(Proto->Variance.Spherical)) ||
          !ValidVariances(1, &(Proto->Variance.Spherical))) {
        delete Proto;
        return nullptr;
      }
      Proto->Magnitude.Spherical = 1.0 / sqrt(2.0 * M_PI * Proto->Variance.Spherical);
      SetTotalMagnitude(
          Proto, N * std::log(static_cast<double>(Proto->Magnitude.Spherical)));
      Proto->Weight.Spherical = 1.0 / Proto->Variance.Spherical;
      Proto->Distrib.clear();
      break;
    case PROTOSTYLE::elliptical:
    case PROTOSTYLE::mixed: {
      // A mixed prototype is an elliptical one with a distribution for each
      // dimension. For a dimension which is not normal, the variance is half
      // of the range (see MakeDimUniform and MakeDimRandom in cluster.cpp).
      Proto->Distrib.clear();
      if (Proto->Style == PROTOSTYLE::mixed &&
          !ReadNDistributions(fp, N, Proto->Distrib)) {
        delete Proto;
        return nullptr;
      }
      Proto->Variance.Elliptical = new float[N];
      if (!ReadNFloats(fp, N, Proto->Variance.Elliptical) ||
          !ValidVariances(N, Proto->Variance.Elliptical)) {
        delete[] Proto->Variance.Elliptical;
        delete Proto;
        return nullptr;
      }
      Proto->Magnitude.Elliptical = new float[N];
      Proto->Weight.Elliptical = new float[N];
      double log_magnitude = 0.0;
      for (i = 0; i < N; i++) {
        // Calculate with double values: twice the largest variance does not
        // fit in a float.
        const double variance = Proto->Variance.Elliptical[i];
        if (Proto->Distrib.empty() ||
            Proto->Distrib[i] == DISTRIBUTION::normal) {
          Proto->Magnitude.Elliptical[i] = 1.0 / sqrt(2.0 * M_PI * variance);
        } else {
          Proto->Magnitude.Elliptical[i] = 1.0 / (2.0 * variance);
        }
        Proto->Weight.Elliptical[i] = 1.0 / variance;
        log_magnitude +=
            std::log(static_cast<double>(Proto->Magnitude.Elliptical[i]));
      }
      SetTotalMagnitude(Proto, log_magnitude);
      break;
    }
    default:
      delete Proto;
      tprintf("Invalid prototype style\n");
      return nullptr;
  }
  return Proto;
}

/**
 * This routine writes an array of dimension descriptors to
 * the specified text file.
 * @param File open text file to write param descriptors to
 * @param N number of param descriptors to write
 * @param ParamDesc array of param descriptors to write
 */
void WriteParamDesc(FILE *File, uint16_t N, const PARAM_DESC ParamDesc[]) {
  int i;

  for (i = 0; i < N; i++) {
    if (ParamDesc[i].Circular) {
      fprintf(File, "circular ");
    } else {
      fprintf(File, "linear   ");
    }

    if (ParamDesc[i].NonEssential) {
      fprintf(File, "non-essential ");
    } else {
      fprintf(File, "essential     ");
    }

    fprintf(File, "%10.6f %10.6f\n", ParamDesc[i].Min, ParamDesc[i].Max);
  }
}

/**
 * This routine writes a textual description of a prototype
 * to the specified text file.
 * @param File open text file to write prototype to
 * @param N number of dimensions in feature space
 * @param Proto prototype to write out
 */
void WritePrototype(FILE *File, uint16_t N, PROTOTYPE *Proto) {
  int i;

  if (Proto->Significant) {
    fprintf(File, "significant   ");
  } else {
    fprintf(File, "insignificant ");
  }
  WriteProtoStyle(File, Proto->Style);
  fprintf(File, "%6u\n\t", Proto->NumSamples);
  WriteNFloats(File, N, &Proto->Mean[0]);
  fprintf(File, "\t");

  switch (Proto->Style) {
    case PROTOSTYLE::spherical:
      WriteNFloats(File, 1, &(Proto->Variance.Spherical));
      break;
      case PROTOSTYLE::elliptical:
      WriteNFloats(File, N, Proto->Variance.Elliptical);
      break;
    case PROTOSTYLE::automatic:
      break;
    case PROTOSTYLE::mixed:
      for (i = 0; i < N; i++) {
        switch (Proto->Distrib[i]) {
          case DISTRIBUTION::normal:
            fprintf(File, " %9s", "normal");
            break;
          case DISTRIBUTION::uniform:
            fprintf(File, " %9s", "uniform");
            break;
          case DISTRIBUTION::D_random:
            fprintf(File, " %9s", "random");
            break;
        }
      }
      fprintf(File, "\n\t");
      WriteNFloats(File, N, Proto->Variance.Elliptical);
  }
}

} // namespace tesseract
