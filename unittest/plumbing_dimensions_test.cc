///////////////////////////////////////////////////////////////////////
// File:        plumbing_dimensions_test.cc
// Description: Serialized child-layer dimension consistency tests.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
///////////////////////////////////////////////////////////////////////

#include "include_gunit.h"

#include "convolve.h"
#include "fullyconnected.h"
#include "input.h"
#include "maxpool.h"
#include "parallel.h"
#include "reconfig.h"
#include "reversed.h"
#include "series.h"
#include "static_shape.h"

#include <limits>
#include <memory>
#include <vector>

namespace tesseract {
namespace {

// Serializes the two children into *data.
bool SerializeChildren(std::vector<char> *data, const Network &first,
                       const Network &second) {
  TFile writer;
  writer.OpenWrite(data);
  const uint32_t count = 2;
  return writer.Serialize(&count) && first.Serialize(&writer) &&
         second.Serialize(&writer);
}

TEST(PlumbingDimensionsTest, RejectsSeriesDimensionMismatch) {
  Reconfig first("first", 2, 3, 1);
  Reconfig second("second", 3, 1, 1);
  Series parent("series");
  std::vector<char> data;
  ASSERT_TRUE(SerializeChildren(&data, first, second));
  TFile reader;
  ASSERT_TRUE(reader.Open(data.data(), data.size()));
  EXPECT_FALSE(parent.DeSerialize(&reader));
}

TEST(PlumbingDimensionsTest, RejectsParallelDimensionMismatch) {
  Reconfig first("first", 2, 1, 1);
  Reconfig second("second", 3, 1, 1);
  Parallel parent("parallel", NT_PARALLEL);
  std::vector<char> data;
  ASSERT_TRUE(SerializeChildren(&data, first, second));
  TFile reader;
  ASSERT_TRUE(reader.Open(data.data(), data.size()));
  EXPECT_FALSE(parent.DeSerialize(&reader));
}

TEST(PlumbingDimensionsTest, RejectsParallelOutputSumOverflow) {
  Reconfig first("first", 1, std::numeric_limits<int>::max(), 1);
  Reconfig second("second", 1, 1, 1);
  Parallel parent("parallel", NT_PARALLEL);
  std::vector<char> data;
  ASSERT_TRUE(SerializeChildren(&data, first, second));
  TFile reader;
  ASSERT_TRUE(reader.Open(data.data(), data.size()));
  EXPECT_FALSE(parent.DeSerialize(&reader));
}

TEST(PlumbingDimensionsTest, AcceptsParallelOutputSumAtIntLimit) {
  // The networks of a Parallel must scale their input in the same way. A
  // Reconfig has an output for each input which it stacks, a Maxpool has as
  // many outputs as inputs. 65534 * 32769 is the largest int minus 1.
  Reconfig first("first", 1, 65534, 32769);
  Maxpool second("second", 1, 65534, 32769);
  Parallel parent("parallel", NT_PARALLEL);
  std::vector<char> data;
  ASSERT_TRUE(SerializeChildren(&data, first, second));
  TFile reader;
  ASSERT_TRUE(reader.Open(data.data(), data.size()));
  ASSERT_TRUE(parent.DeSerialize(&reader));
  EXPECT_EQ(1, parent.NumInputs());
  EXPECT_EQ(std::numeric_limits<int>::max(), parent.NumOutputs());
  EXPECT_EQ(2U, parent.stack().size());
}

TEST(PlumbingDimensionsTest, AcceptsMatchingSeriesDimensions) {
  Reconfig first("first", 2, 3, 1);
  Reconfig second("second", 6, 2, 1);
  Series parent("series");
  std::vector<char> data;
  ASSERT_TRUE(SerializeChildren(&data, first, second));
  TFile reader;
  ASSERT_TRUE(reader.Open(data.data(), data.size()));
  ASSERT_TRUE(parent.DeSerialize(&reader));
  EXPECT_EQ(2, parent.NumInputs());
  EXPECT_EQ(12, parent.NumOutputs());
  EXPECT_EQ(2U, parent.stack().size());
}

TEST(PlumbingDimensionsTest, RoundTripsValidParallelLayers) {
  Parallel original("parallel", NT_PARALLEL);
  original.AddToStack(new Reconfig("first", 2, 3, 1));
  original.AddToStack(new Maxpool("second", 2, 3, 1));
  std::vector<char> data;
  TFile writer;
  writer.OpenWrite(&data);
  ASSERT_TRUE(original.Serialize(&writer));
  TFile reader;
  ASSERT_TRUE(reader.Open(data.data(), data.size()));
  std::unique_ptr<Network> restored(Network::CreateFromFile(&reader));
  ASSERT_NE(nullptr, restored);
  EXPECT_EQ(original.NumInputs(), restored->NumInputs());
  EXPECT_EQ(original.NumOutputs(), restored->NumOutputs());
  EXPECT_EQ(0U, reader.RemainingBytes());
}

// Returns the shape of an input with the given real sizes.
StaticShape MakeShape(int height, int width, int depth) {
  StaticShape shape;
  shape.SetShape(1, height, width, depth);
  return shape;
}

// The estimate for the memory which Forward needs is the sum of the sizes of
// the outputs of all layers for the real size of the input.
TEST(PlumbingDimensionsTest, ForwardSizeOfSeries) {
  Series series("series");
  // The Input layer is made for a variable width.
  series.AddToStack(new Input("input", MakeShape(36, 0, 1)));
  series.AddToStack(new Convolve("convolve", 1, 1, 1));
  series.AddToStack(new Maxpool("maxpool", 9, 3, 3));
  series.AddToStack(new FullyConnected("fc", 9, 20, NT_TANH));
  StaticShape output_shape;
  // 36 * 300 * 1 + 36 * 300 * 9 + 12 * 100 * 9 + 12 * 100 * 20.
  EXPECT_EQ(series.ForwardSize(MakeShape(36, 300, 1), &output_shape), 142800.0);
  EXPECT_EQ(output_shape.height(), 12);
  EXPECT_EQ(output_shape.width(), 100);
  EXPECT_EQ(output_shape.depth(), 20);
}

// An Input layer in a nested Series must not hide the width of the input.
TEST(PlumbingDimensionsTest, ForwardSizeOfNestedSeries) {
  auto *inner = new Series("inner");
  inner->AddToStack(new Input("input", MakeShape(1, 0, 1)));
  Series outer("outer");
  outer.AddToStack(inner);
  outer.AddToStack(new FullyConnected("fc", 1, 1000, NT_TANH));
  StaticShape output_shape;
  // 1 * 5000 * 1 + 1 * 5000 * 1000.
  EXPECT_EQ(outer.ForwardSize(MakeShape(1, 5000, 1), &output_shape), 5005000.0);
  EXPECT_EQ(output_shape.width(), 5000);
  EXPECT_EQ(output_shape.depth(), 1000);
}

TEST(PlumbingDimensionsTest, ForwardSizeOfParallel) {
  Parallel parallel("parallel", NT_PARALLEL);
  parallel.AddToStack(new Maxpool("first", 4, 2, 2));
  parallel.AddToStack(new Maxpool("second", 4, 2, 2));
  StaticShape output_shape;
  // 2 * (4 * 5 * 4) for the two networks and 4 * 5 * 8 for the output.
  EXPECT_EQ(parallel.ForwardSize(MakeShape(8, 10, 4), &output_shape), 320.0);
  EXPECT_EQ(output_shape.height(), 4);
  EXPECT_EQ(output_shape.width(), 5);
  EXPECT_EQ(output_shape.depth(), 8);
}

TEST(PlumbingDimensionsTest, ForwardSizeOfTransposed) {
  Reversed reversed("transposed", NT_XYTRANSPOSE);
  // Scales the height of the input by 4, as it runs on the transposed input.
  reversed.SetNetwork(new Reconfig("reconfig", 2, 4, 1));
  StaticShape output_shape;
  // 3 * 8 * 2 for the transposed input, 3 * 2 * 8 for the output of the
  // network and 2 * 3 * 8 for the output.
  EXPECT_EQ(reversed.ForwardSize(MakeShape(8, 3, 2), &output_shape), 144.0);
  EXPECT_EQ(output_shape.height(), 2);
  EXPECT_EQ(output_shape.width(), 3);
  EXPECT_EQ(output_shape.depth(), 8);
}

// A network which scales the input to nothing still has one output position.
TEST(PlumbingDimensionsTest, ForwardSizeIsNeverZero) {
  Maxpool maxpool("maxpool", 5, 100, 100);
  StaticShape output_shape;
  EXPECT_EQ(maxpool.ForwardSize(MakeShape(36, 50, 5), &output_shape), 5.0);
}

// The sizes of many layers for a large input are more than an int can hold.
TEST(PlumbingDimensionsTest, ForwardSizeOfLargeInput) {
  Series series("series");
  series.AddToStack(new Input("input", MakeShape(36, 0, 1)));
  series.AddToStack(new Reconfig("reconfig", 1, 1, 1));
  for (int i = 0; i < 100; ++i) {
    series.AddToStack(new Maxpool("maxpool", 1, 1, 1));
  }
  StaticShape output_shape;
  // 102 layers with an output for each of the 36 * 100000 pixels.
  EXPECT_EQ(series.ForwardSize(MakeShape(36, 100000, 1), &output_shape), 102.0 * 3600000.0);
}

} // namespace
} // namespace tesseract
