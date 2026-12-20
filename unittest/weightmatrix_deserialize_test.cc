///////////////////////////////////////////////////////////////////////
// File:        weightmatrix_deserialize_test.cc
// Description: Tests that a WeightMatrix in the old (float) serialization
//              format, i.e. one whose mode byte lacks kDoubleFlag, is
//              rejected by WeightMatrix::DeSerialize with a false return
//              instead of aborting the process via ASSERT_HOST when built
//              with FAST_FLOAT (the default), and that a checkpoint whose
//              training arrays don't have the size of the weights is
//              rejected.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
//
///////////////////////////////////////////////////////////////////////

#include "include_gunit.h"

#include "matrix.h"                  // for GENERIC_2D_ARRAY
#include "serialis.h"                // for TFile
#include "weightmatrix.h"             // for WeightMatrix
#include "weightmatrix_test_helper.h" // for DeserializeWeightMatrix

#include <cstdint>
#include <vector>

namespace tesseract {
namespace {

using namespace unittest;

// Serializes a valid float-mode WeightMatrix with WeightMatrix::Serialize,
// then patches the mode byte (the first byte of the blob) to the given
// value, emulating a model file whose weight matrix declares the old
// (float) format. The rest of the blob is a valid serialization, so the
// only thing that differs between the test cases is the mode byte.
std::vector<char> MakeWeightMatrixBlob(uint8_t mode) {
  WeightMatrix m;
  m.InitWeightsFloat(3, 4, false, 1.0f, nullptr);
  std::vector<char> blob;
  TFile fp;
  fp.OpenWrite(&blob);
  EXPECT_TRUE(m.Serialize(false, &fp));
  EXPECT_FALSE(blob.empty());
  blob[0] = static_cast<char>(mode);
  return blob;
}

// Feeds a blob with the given mode byte to WeightMatrix::DeSerialize,
// which reads the mode byte first, exactly like the layer DeSerialize
// functions do.
bool DeSerializeWithMode(uint8_t mode, WeightMatrix *m) {
  return DeserializeWeightMatrix(MakeWeightMatrixBlob(mode), m);
}

// A current-format (kDoubleFlag) weight matrix must still deserialize
// successfully.
TEST(WeightMatrixDeSerializeTest, AcceptsDoubleFlagMode) {
  WeightMatrix m;
  EXPECT_TRUE(DeSerializeWithMode(128, &m)); // kDoubleFlag
  EXPECT_EQ(3, m.Dim1());
  EXPECT_EQ(4, m.Dim2());
}

// A mode byte without kDoubleFlag selects the old (float) format, which is
// not supported with FAST_FLOAT. It must be rejected with a false return
// instead of aborting the process.
TEST(WeightMatrixDeSerializeTest, RejectsOldFormatMode) {
#ifdef FAST_FLOAT
  WeightMatrix m;
  EXPECT_FALSE(DeSerializeWithMode(0, &m));
#else
  // Without FAST_FLOAT the old format is supported, so this test only
  // guards the FAST_FLOAT code path.
  GTEST_SKIP() << "FAST_FLOAT not enabled; the old format is supported";
#endif
}

// Same, with the other mode flag bits set, as in a crafted file.
TEST(WeightMatrixDeSerializeTest, RejectsOldFormatModeWithFlags) {
#ifdef FAST_FLOAT
  WeightMatrix m;
  EXPECT_FALSE(DeSerializeWithMode(1, &m)); // kInt8Flag only
  EXPECT_FALSE(DeSerializeWithMode(4, &m)); // kAdamFlag only
  EXPECT_FALSE(DeSerializeWithMode(5, &m)); // kInt8Flag | kAdamFlag
#else
  GTEST_SKIP() << "FAST_FLOAT not enabled; the old format is supported";
#endif
}

// Reads a float weight matrix with 3 x 4 weights from a training checkpoint
// in which the momentum (updates) and the sums of squares for Adam have the
// given sizes, and updates the weights if it was accepted.
bool ReadsCheckpoint(int updates_dim1, int updates_dim2, int sq_sum_dim1, int sq_sum_dim2,
                     bool use_adam = true) {
  std::vector<char> blob;
  TFile writer;
  writer.OpenWrite(&blob);
  const uint8_t mode = 128 | (use_adam ? 4 : 0); // kDoubleFlag, kAdamFlag
  EXPECT_TRUE(writer.Serialize(&mode));
  GENERIC_2D_ARRAY<double> weights(3, 4, 0.0);
  EXPECT_TRUE(weights.Serialize(&writer));
  GENERIC_2D_ARRAY<double> updates(updates_dim1, updates_dim2, 0.0);
  EXPECT_TRUE(updates.Serialize(&writer));
  if (use_adam) {
    GENERIC_2D_ARRAY<double> sq_sum(sq_sum_dim1, sq_sum_dim2, 0.0);
    EXPECT_TRUE(sq_sum.Serialize(&writer));
  }
  TFile reader;
  EXPECT_TRUE(reader.Open(blob.data(), blob.size()));
  WeightMatrix m;
  if (!m.DeSerialize(true, &reader)) {
    return false;
  }
  EXPECT_EQ(0u, reader.RemainingBytes());
  // This read beyond the end of dw_ if one of the arrays was too large.
  m.Update(0.001f, 0.5f, 0.999f, 1);
  return true;
}

TEST(WeightMatrixDeSerializeTest, AcceptsCheckpoint) {
  EXPECT_TRUE(ReadsCheckpoint(3, 4, 3, 4));
  EXPECT_TRUE(ReadsCheckpoint(3, 4, 0, 0, /*use_adam=*/false));
}

TEST(WeightMatrixDeSerializeTest, RejectsWrongSizeOfUpdates) {
  EXPECT_FALSE(ReadsCheckpoint(1, 1, 3, 4));
  EXPECT_FALSE(ReadsCheckpoint(2, 4, 3, 4));
  EXPECT_FALSE(ReadsCheckpoint(3, 5, 3, 4));
  // The same number of elements, but transposed.
  EXPECT_FALSE(ReadsCheckpoint(4, 3, 3, 4));
  EXPECT_FALSE(ReadsCheckpoint(1, 1, 0, 0, /*use_adam=*/false));
}

TEST(WeightMatrixDeSerializeTest, RejectsWrongSizeOfSquareSums) {
  EXPECT_FALSE(ReadsCheckpoint(3, 4, 1, 1));
  EXPECT_FALSE(ReadsCheckpoint(3, 4, 4, 3));
  EXPECT_FALSE(ReadsCheckpoint(3, 4, 300, 400));
}

} // namespace
} // namespace tesseract
