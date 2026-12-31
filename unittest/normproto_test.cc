///////////////////////////////////////////////////////////////////////
// File:        normproto_test.cc
// Description: Tests that Classify::ReadNormProtos handles a normproto
//              line whose first (unichar) token exceeds the
//              unichar[2 * UNICHAR_LEN + 1] stack buffer. The
//              istream extraction has no intrinsic length limit, so a
//              crafted NORMPROTO component in a .traineddata file
//              could overflow the stack buffer during legacy engine
//              initialization.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
//
///////////////////////////////////////////////////////////////////////

#include "include_gunit.h"

#include "classify.h"
#include "cluster.h"   // for FreePrototype, PROTOTYPE
#include "clusttool.h" // for ReadParamDesc, ReadPrototype
#include "featdefs.h" // for CharNormDesc
#include "normfeat.h" // for CharNormY, CharNormRx, CharNormRy
#include "ocrfeatures.h" // for FEATURE_DESC_STRUCT, FEATURE_STRUCT
#include "serialis.h" // for TFile
#include "util/tempdir.h" // for CreateTempDir, RemoveTempDir

#include <cfenv> // for std::feclearexcept, std::fetestexcept
#include <cmath> // for std::isfinite, std::log
#include <cstdio>
#include <string>
#include <vector>

namespace tesseract {
namespace {

// Minimal unicharset (space and 'a').
const char kMinUnicharset[] =
    "2\n"
    "NULL 1 0,255,0,255,0,0,0,0,0,0 Latin 2 0 2\n"
    "a 1 0,255,0,255,0,0,0,0,0,0 Latin 2 0 2\n";

// Builds a normproto component: a sample-size line (5 by default), as many
// parameter description lines, then the given raw proto lines.
std::vector<char> MakeNormproto(const std::string &lines, int num_params = 5) {
  std::string data = std::to_string(num_params) + "\n";
  for (int i = 0; i < num_params; ++i) {
    data += "e e 0 1\n";
  }
  data += lines;
  return std::vector<char>(data.begin(), data.end());
}

class NormprotoTest : public testing::Test {
protected:
  void SetUp() override {
    dir_ = CreateTempDir("tess_normproto_test_");
    ASSERT_FALSE(dir_.empty());
    std::string uc_path = dir_ + "/eng.unicharset";
    FILE *f = fopen(uc_path.c_str(), "w");
    ASSERT_NE(f, nullptr);
    ASSERT_EQ(fwrite(kMinUnicharset, 1, sizeof(kMinUnicharset) - 1, f),
              sizeof(kMinUnicharset) - 1);
    fclose(f);
    // Load the minimal unicharset into the classifier's inherited
    // unicharset member.
    ASSERT_TRUE(classifier_.unicharset.load_from_file(uc_path.c_str()));
  }
  void TearDown() override {
    RemoveTempDir(dir_);
  }
  // Loads the given normproto component and returns the norm match of
  // class 'a' against a feature at the origin: 0 if some proto of 'a'
  // has mean 0, larger otherwise.
  float LoadAndMatch(const std::vector<char> &bytes) {
    TFile fp;
    EXPECT_TRUE(fp.Open(bytes.data(), bytes.size()));
    classifier_.NormProtos = classifier_.ReadNormProtos(&fp);
    EXPECT_NE(classifier_.NormProtos, nullptr);
    FEATURE_STRUCT feature(&CharNormDesc);
    feature.Params[CharNormY] = 0.0f;
    feature.Params[CharNormRx] = 0.0f;
    feature.Params[CharNormRy] = 0.0f;
    float match = classifier_.ComputeNormMatch(classifier_.unicharset.unichar_to_id("a"), feature, false);
    classifier_.FreeNormProtos();
    EXPECT_EQ(classifier_.NormProtos, nullptr);
    return match;
  }
  std::string dir_;
  Classify classifier_;
};

// A 99-character first token (the maximum FGets can return) overflows
// unichar[2 * UNICHAR_LEN + 1] on unpatched code; the width-limited
// extraction must reject the line instead.
TEST_F(NormprotoTest, ToleratesOverlongUnicharToken) {
  std::vector<char> bytes = MakeNormproto(std::string(99, 'A') + "\n");
  TFile fp;
  ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
  classifier_.NormProtos = classifier_.ReadNormProtos(&fp);
  ASSERT_NE(classifier_.NormProtos, nullptr);
  classifier_.FreeNormProtos();
  EXPECT_EQ(classifier_.NormProtos, nullptr);
}

// A token of exactly 2 * UNICHAR_LEN characters is the maximum legitimate
// size; it must not be truncated or rejected by the width limit.
TEST_F(NormprotoTest, ToleratesMaxLenUnicharToken) {
  std::vector<char> bytes = MakeNormproto(std::string(2 * UNICHAR_LEN, 'A') + " 0\n");
  TFile fp;
  ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
  classifier_.NormProtos = classifier_.ReadNormProtos(&fp);
  ASSERT_NE(classifier_.NormProtos, nullptr);
  classifier_.FreeNormProtos();
  EXPECT_EQ(classifier_.NormProtos, nullptr);
}

// A well-formed normproto component must still parse.
TEST_F(NormprotoTest, ReadsValidNormprotos) {
  std::vector<char> bytes = MakeNormproto("a 0\n");
  TFile fp;
  ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
  classifier_.NormProtos = classifier_.ReadNormProtos(&fp);
  ASSERT_NE(classifier_.NormProtos, nullptr);
  classifier_.FreeNormProtos();
  EXPECT_EQ(classifier_.NormProtos, nullptr);
}

// A prototype which cannot be read must not be added to the list of its
// class as a null pointer, because ComputeNormMatch uses each entry.
TEST_F(NormprotoTest, ToleratesInvalidPrototype) {
  const std::string kPrototype =
      "significant elliptical 1\n"
      "\t0.5 0.5 0.5 0.5 0.5\n"
      "\t0.1 0.1 0.1 0.1 0.1\n";
  const FEATURE_DESC_STRUCT kFeatureDesc = {CharNormRy + 1, "cn", nullptr};
  const FEATURE_STRUCT feature(&kFeatureDesc);
  const UNICHAR_ID id = classifier_.unicharset.unichar_to_id("a");
  // The file ends after the number of prototypes, or the first line of the
  // prototype is not valid.
  for (const char *lines : {"a 1\n", "a 1\ngarbage\n"}) {
    std::vector<char> bytes = MakeNormproto(lines);
    TFile fp;
    ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
    classifier_.NormProtos = classifier_.ReadNormProtos(&fp);
    ASSERT_NE(classifier_.NormProtos, nullptr);
    // No prototype: the worst match.
    EXPECT_EQ(classifier_.ComputeNormMatch(id, feature, false), 1.0f) << lines;
    classifier_.FreeNormProtos();
  }
  // A prototype which was read before the missing one is kept.
  std::vector<char> bytes = MakeNormproto("a 2\n" + kPrototype);
  TFile fp;
  ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
  classifier_.NormProtos = classifier_.ReadNormProtos(&fp);
  ASSERT_NE(classifier_.NormProtos, nullptr);
  EXPECT_LT(classifier_.ComputeNormMatch(id, feature, false), 1.0f);
  classifier_.FreeNormProtos();
}

// The same for a unichar which is not in the unicharset. Its prototypes are
// read and freed at once.
TEST_F(NormprotoTest, ToleratesInvalidPrototypeOfUnknownUnichar) {
  for (const char *lines : {"zz 1\n", "zz 1\ngarbage\n"}) {
    std::vector<char> bytes = MakeNormproto(lines);
    TFile fp;
    ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
    classifier_.NormProtos = classifier_.ReadNormProtos(&fp);
    ASSERT_NE(classifier_.NormProtos, nullptr);
    classifier_.FreeNormProtos();
  }
}

// Means and variances of a prototype can be any float value. Matching a
// feature against such a prototype must not raise a floating point overflow
// (the tesseract program traps it), and gives the worst match.
TEST_F(NormprotoTest, ToleratesHugeProtoValues) {
  const FEATURE_DESC_STRUCT desc = {4, "cn", nullptr};
  const FEATURE_STRUCT feature(&desc);
  for (const char *mean : {"1e9", "1e20", "3e38", "-3e38"}) {
    for (const char *variance : {"0.0001", "2e-38"}) {
      std::vector<char> bytes = MakeNormproto(std::string("a 1\nsignificant elliptical 1\n\t") +
                                              mean + " 0 0 0 0\n\t" + variance + " 1 1 1 1\n");
      TFile fp;
      ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
      classifier_.NormProtos = classifier_.ReadNormProtos(&fp);
      ASSERT_NE(classifier_.NormProtos, nullptr);
      std::feclearexcept(FE_OVERFLOW);
      const float match = classifier_.ComputeNormMatch(1, feature, false);
      EXPECT_FALSE(std::fetestexcept(FE_OVERFLOW)) << mean << ' ' << variance;
      EXPECT_EQ(match, 1.0f) << mean << ' ' << variance;
      classifier_.FreeNormProtos();
    }
  }
}

// The match of a feature against an ordinary prototype is still graded.
TEST_F(NormprotoTest, ComputesNormMatch) {
  const FEATURE_DESC_STRUCT desc = {4, "cn", nullptr};
  FEATURE_STRUCT feature(&desc);
  std::vector<char> bytes = MakeNormproto("a 1\nsignificant elliptical 1\n"
                                          "\t0.25 0 0.25 0.25 0\n\t0.5 1 0.5 0.5 1\n");
  TFile fp;
  ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
  classifier_.NormProtos = classifier_.ReadNormProtos(&fp);
  ASSERT_NE(classifier_.NormProtos, nullptr);
  // The feature is the prototype: best match.
  feature.Params[CharNormY] = 0.25f;
  feature.Params[CharNormRx] = 0.25f;
  feature.Params[CharNormRy] = 0.25f;
  EXPECT_FLOAT_EQ(classifier_.ComputeNormMatch(1, feature, false), 0.0f);
  // A weighted distance of 32 (classify_norm_adj_midpoint) gives half of
  // the evidence.
  feature.Params[CharNormY] = 4.25f;
  EXPECT_FLOAT_EQ(classifier_.ComputeNormMatch(1, feature, false), 0.5f);
  classifier_.FreeNormProtos();
}

// Parameter limits whose difference or sum does not fit in a float must not
// raise a floating point overflow (the tesseract program traps it).
TEST(ParamDescTest, ToleratesHugeLimits) {
  for (const char *limits : {"-3e38 3e38", "3e38 3e38", "3e38 -3e38", "-3e38 -3e38"}) {
    std::string line = std::string("linear essential ") + limits + "\n";
    TFile fp;
    ASSERT_TRUE(fp.Open(line.data(), line.size()));
    std::feclearexcept(FE_OVERFLOW);
    PARAM_DESC *desc = ReadParamDesc(&fp, 1);
    EXPECT_FALSE(std::fetestexcept(FE_OVERFLOW)) << limits;
    EXPECT_TRUE(std::isfinite(desc->Range)) << limits;
    EXPECT_TRUE(std::isfinite(desc->HalfRange)) << limits;
    EXPECT_TRUE(std::isfinite(desc->MidRange)) << limits;
    delete[] desc;
  }
}

// A prototype of the style mixed must be read by ReadPrototype. It used to be
// read as an elliptical prototype, with the names of the distributions as
// its variances. The text is what WritePrototype writes for such a prototype.
TEST(PrototypeTest, ReadsMixedPrototype) {
  const uint16_t kNumParams = 3;
  const float kMean[kNumParams] = {0.25f, 0.5f, 0.75f};
  const float kVariance[kNumParams] = {0.04f, 0.1f, 0.5f};
  const std::vector<DISTRIBUTION> kDistrib = {DISTRIBUTION::normal, DISTRIBUTION::uniform,
                                              DISTRIBUTION::D_random};
  const std::string text =
      "significant   mixed    12\n"
      "\t  0.250000  0.500000  0.750000\n"
      "\t    normal   uniform    random\n"
      "\t  0.040000  0.100000  0.500000\n";

  TFile fp;
  ASSERT_TRUE(fp.Open(text.data(), text.size()));
  PROTOTYPE *result = ReadPrototype(&fp, kNumParams);
  ASSERT_NE(result, nullptr);
  EXPECT_TRUE(result->Significant);
  EXPECT_TRUE(result->Style == PROTOSTYLE::mixed);
  EXPECT_EQ(result->NumSamples, 12u);
  EXPECT_EQ(result->Distrib, kDistrib);
  ASSERT_EQ(result->Mean.size(), kNumParams);
  for (unsigned i = 0; i < kNumParams; ++i) {
    EXPECT_FLOAT_EQ(result->Mean[i], kMean[i]);
    EXPECT_FLOAT_EQ(result->Variance.Elliptical[i], kVariance[i]);
  }
  // Normal: 1 / sqrt(2 * pi * variance). Uniform and random: 1 / range.
  EXPECT_NEAR(result->Magnitude.Elliptical[0], 1.9947114f, 1e-5);
  EXPECT_FLOAT_EQ(result->Magnitude.Elliptical[1], 5.0f);
  EXPECT_FLOAT_EQ(result->Magnitude.Elliptical[2], 1.0f);
  delete[] result->Variance.Elliptical;
  delete[] result->Magnitude.Elliptical;
  delete[] result->Weight.Elliptical;
  delete result;
}

// A prototype of the style mixed which ends before its distributions or
// before its variances must be rejected.
TEST(PrototypeTest, RejectsTruncatedMixedPrototype) {
  const uint16_t kNumParams = 3;
  const std::string head =
      "significant   mixed    12\n"
      "\t  0.250000  0.500000  0.750000\n";
  for (const char *tail : {"", "\t    normal   uniform\n", "\t    normal   uniform    random\n"}) {
    const std::string text = head + tail;
    TFile fp;
    ASSERT_TRUE(fp.Open(text.data(), text.size()));
    EXPECT_EQ(ReadPrototype(&fp, kNumParams), nullptr) << tail;
  }
}

// Returns the text of a prototype with the given style and one line of
// variances. A prototype of the style mixed gets the given distribution for
// each of its dimensions. A line can have 1023 characters, which is enough
// for the means of 500 dimensions.
std::string MakePrototypeText(const std::string &style, int num_params,
                              const std::string &variances,
                              const char *distribution = "normal") {
  std::string text = "significant " + style + " 1\n";
  for (int i = 0; i < num_params; ++i) {
    text += " 1";
  }
  text += "\n";
  if (style == "mixed") {
    for (int i = 0; i < num_params; ++i) {
      text += std::string(" ") + distribution;
    }
    text += "\n";
  }
  return text + variances + "\n";
}

// Returns the given variance for each of the dimensions.
std::string Repeat(const char *variance, int num_params) {
  std::string text;
  for (int i = 0; i < num_params; ++i) {
    text += std::string(" ") + variance;
  }
  return text;
}

// The weight of a dimension is the reciprocal of its variance, so a variance
// which is zero, negative or denormal must be rejected. It used to raise a
// floating point exception (the tesseract program traps it).
TEST(PrototypeTest, RejectsInvalidVariance) {
  const uint16_t kNumParams = 3;
  for (const char *variance : {"0", "-0.01", "1e-39", "-3e38"}) {
    for (int bad = 0; bad < kNumParams; ++bad) {
      std::string variances;
      for (int i = 0; i < kNumParams; ++i) {
        variances += std::string(" ") + (i == bad ? variance : "0.01");
      }
      for (const char *style : {"elliptical", "mixed"}) {
        const std::string text =
            MakePrototypeText(style, kNumParams, variances);
        TFile fp;
        ASSERT_TRUE(fp.Open(text.data(), text.size()));
        std::feclearexcept(FE_ALL_EXCEPT);
        EXPECT_EQ(ReadPrototype(&fp, kNumParams), nullptr)
            << style << variances;
        EXPECT_FALSE(std::fetestexcept(FE_DIVBYZERO | FE_OVERFLOW | FE_INVALID))
            << style << variances;
      }
    }
    const std::string text =
        MakePrototypeText("spherical", kNumParams, variance);
    TFile fp;
    ASSERT_TRUE(fp.Open(text.data(), text.size()));
    std::feclearexcept(FE_ALL_EXCEPT);
    EXPECT_EQ(ReadPrototype(&fp, kNumParams), nullptr)
        << "spherical " << variance;
    EXPECT_FALSE(std::fetestexcept(FE_DIVBYZERO | FE_OVERFLOW | FE_INVALID))
        << "spherical " << variance;
  }
}

// The product of the magnitudes of all dimensions can be larger than any
// float for small variances or for many dimensions, and zero for large
// variances. Reading such a prototype must not raise a floating point
// exception, and all of its values must be finite.
TEST(PrototypeTest, ToleratesExtremeVariances) {
  struct Case {
    const char *style;
    const char *distribution;
    const char *variance;
    uint16_t num_params;
  };
  const Case kCases[] = {
      {"elliptical", "normal", "1.2e-38", 4},
      {"elliptical", "normal", "3e38", 4},
      {"elliptical", "normal", "0.0001", 60},
      {"elliptical", "normal", "1e30", 60},
      {"elliptical", "normal", "1.2e-38", 60},
      {"mixed", "normal", "1.2e-38", 4},
      {"mixed", "normal", "3e38", 4},
      {"mixed", "uniform", "1.2e-38", 4},
      {"mixed", "uniform", "3e38", 4},
      {"mixed", "uniform", "1.2e-38", 60},
      {"mixed", "random", "1e-30", 60},
      {"mixed", "random", "1e30", 60},
      {"spherical", "normal", "1.2e-38", 4},
      {"spherical", "normal", "3e38", 4},
      {"spherical", "normal", "0.0001", 500},
      {"spherical", "normal", "1e30", 500},
      {"spherical", "normal", "1.2e-38", 500},
  };
  for (const auto &c : kCases) {
    const bool spherical = std::string(c.style) == "spherical";
    const std::string variances =
        spherical ? c.variance : Repeat(c.variance, c.num_params);
    const std::string text =
        MakePrototypeText(c.style, c.num_params, variances, c.distribution);
    const std::string name = std::string(c.style) + " " + c.distribution + " " +
                             c.variance + " " + std::to_string(c.num_params);
    TFile fp;
    ASSERT_TRUE(fp.Open(text.data(), text.size()));
    std::feclearexcept(FE_ALL_EXCEPT);
    PROTOTYPE *proto = ReadPrototype(&fp, c.num_params);
    EXPECT_FALSE(std::fetestexcept(FE_DIVBYZERO | FE_OVERFLOW | FE_INVALID))
        << name;
    ASSERT_NE(proto, nullptr) << name;
    EXPECT_TRUE(std::isfinite(proto->TotalMagnitude)) << name;
    EXPECT_GT(proto->TotalMagnitude, 0.0f) << name;
    EXPECT_TRUE(std::isfinite(proto->LogMagnitude)) << name;
    if (spherical) {
      EXPECT_TRUE(std::isfinite(proto->Magnitude.Spherical)) << name;
      EXPECT_TRUE(std::isfinite(proto->Weight.Spherical)) << name;
      EXPECT_GT(proto->Weight.Spherical, 0.0f) << name;
    } else {
      for (unsigned i = 0; i < c.num_params; ++i) {
        EXPECT_TRUE(std::isfinite(proto->Magnitude.Elliptical[i])) << name;
        EXPECT_GT(proto->Magnitude.Elliptical[i], 0.0f) << name;
        EXPECT_TRUE(std::isfinite(proto->Weight.Elliptical[i])) << name;
        EXPECT_GT(proto->Weight.Elliptical[i], 0.0f) << name;
      }
    }
    FreePrototype(proto);
  }
}

// The values of an ordinary prototype are those of the formulas.
TEST(PrototypeTest, ComputesMagnitudes) {
  const uint16_t kNumParams = 2;
  const std::string text =
      MakePrototypeText("elliptical", kNumParams, " 0.0001 0.04");
  TFile fp;
  ASSERT_TRUE(fp.Open(text.data(), text.size()));
  PROTOTYPE *proto = ReadPrototype(&fp, kNumParams);
  ASSERT_NE(proto, nullptr);
  EXPECT_FLOAT_EQ(proto->Weight.Elliptical[0], 10000.0f);
  EXPECT_FLOAT_EQ(proto->Weight.Elliptical[1], 25.0f);
  // 1 / sqrt(2 * pi * variance).
  EXPECT_FLOAT_EQ(proto->Magnitude.Elliptical[0], 39.894228f);
  EXPECT_FLOAT_EQ(proto->Magnitude.Elliptical[1], 1.9947114f);
  EXPECT_FLOAT_EQ(proto->TotalMagnitude, 39.894228f * 1.9947114f);
  EXPECT_FLOAT_EQ(proto->LogMagnitude, std::log(39.894228f * 1.9947114f));
  FreePrototype(proto);
}

// The best of all prototypes of a class counts, wherever it is in the file,
// and a class with many prototypes must load in linear time (a quadratic
// load of 100000 prototypes takes minutes).
TEST_F(NormprotoTest, UsesBestOfManyPrototypes) {
  const std::string good = "significant elliptical 1\n0 0 0 0 0\n1 1 1 1 1\n";
  const std::string bad = "significant elliptical 1\n1 1 1 1 1\n1 1 1 1 1\n";
  EXPECT_GT(LoadAndMatch(MakeNormproto("a 2\n" + bad + bad)), 0.0f);
  EXPECT_EQ(LoadAndMatch(MakeNormproto("a 3\n" + good + bad + bad)), 0.0f);
  EXPECT_EQ(LoadAndMatch(MakeNormproto("a 3\n" + bad + bad + good)), 0.0f);
  EXPECT_EQ(LoadAndMatch(MakeNormproto("a 1\n" + good + "a 1\n" + bad)), 0.0f);
  EXPECT_EQ(LoadAndMatch(MakeNormproto("a 1\n" + bad + "a 1\n" + good)), 0.0f);
  const int kManyProtos = 100000;
  std::string many = "a " + std::to_string(kManyProtos + 1) + "\n" + good;
  for (int i = 0; i < kManyProtos; ++i) {
    many += bad;
  }
  EXPECT_EQ(LoadAndMatch(MakeNormproto(many)), 0.0f);
}

// ComputeNormMatch uses the means and the weights up to the index CharNormRy.
TEST_F(NormprotoTest, RejectsTooFewParams) {
  std::vector<char> bytes =
      MakeNormproto("a 1\nsignificant elliptical 1\n0.1 0.2 0.3\n0.1 0.1 0.1\n", 3);
  TFile fp;
  ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
  EXPECT_EQ(classifier_.ReadNormProtos(&fp), nullptr);
  // Four parameters are enough.
  bytes = MakeNormproto("a 1\nsignificant elliptical 1\n0.1 0.2 0.3 0.4\n0.1 0.1 0.1 0.1\n", 4);
  TFile fp2;
  ASSERT_TRUE(fp2.Open(bytes.data(), bytes.size()));
  classifier_.NormProtos = classifier_.ReadNormProtos(&fp2);
  EXPECT_NE(classifier_.NormProtos, nullptr);
  classifier_.FreeNormProtos();
}

// A spherical prototype has one variance and no weight for each dimension,
// which ComputeNormMatch uses, and a prototype which ends early has neither.
// Both are skipped.
TEST_F(NormprotoTest, SkipsPrototypeWithoutWeights) {
  const FEATURE_DESC_STRUCT kFeatureDesc = {CharNormRy + 1, "cn", nullptr};
  const FEATURE_STRUCT feature(&kFeatureDesc);
  const UNICHAR_ID id = classifier_.unicharset.unichar_to_id("a");
  for (const char *lines : {"a 1\nsignificant spherical 1\n0.1 0.2 0.3 0.4 0.5\n0.0001\n",
                            "a 1\nsignificant elliptical 1\n0.1 0.2\n0.1 0.1 0.1 0.1 0.1\n",
                            "a 1\nsignificant elliptical 1\n0.1 0.2 0.3 0.4 0.5\n0.1 0.1\n"}) {
    std::vector<char> bytes = MakeNormproto(lines);
    TFile fp;
    ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
    classifier_.NormProtos = classifier_.ReadNormProtos(&fp);
    ASSERT_NE(classifier_.NormProtos, nullptr);
    // No prototype: the worst match.
    EXPECT_EQ(classifier_.ComputeNormMatch(id, feature, false), 1.0f) << lines;
    classifier_.FreeNormProtos();
  }
}

// A header which is missing or not valid must give an error, not end the
// program with an assertion.
TEST_F(NormprotoTest, RejectsInvalidHeader) {
  for (const char *data : {"\n", "abc\n", "-1\n", "70000\n", "5\ne e 0 1\n",
                           "4\ne e 0 1\ne e 0 1\n", "4\ne e 0 1\ne e 0 1\ne e 0 x\ne e 0 1\n"}) {
    const std::string text(data);
    TFile fp;
    ASSERT_TRUE(fp.Open(text.data(), text.size()));
    EXPECT_EQ(classifier_.ReadNormProtos(&fp), nullptr) << data;
  }
}

// A cutoff for a unichar which the unicharset does not have is skipped.
TEST_F(NormprotoTest, SkipsCutoffOfUnknownUnichar) {
  const std::string text = "a 7\nunknown 9\nNULL 3\n";
  std::vector<uint16_t> cutoffs(MAX_NUM_CLASSES);
  TFile fp;
  ASSERT_TRUE(fp.Open(text.data(), text.size()));
  ASSERT_TRUE(classifier_.ReadNewCutoffs(&fp, cutoffs.data()));
  EXPECT_EQ(cutoffs[classifier_.unicharset.unichar_to_id("a")], 7);
}

} // namespace
} // namespace tesseract
