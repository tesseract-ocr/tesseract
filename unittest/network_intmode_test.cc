///////////////////////////////////////////////////////////////////////
// File:        network_intmode_test.cc
// Description: Tests that a network which mixes int8_t and float data
//              is rejected at load. In an int model a softmax still
//              gives float output, so a crafted .traineddata can make
//              the networks of a parallel layer give outputs of
//              different types (NetworkIO::CopyPacking asserts on the
//              first recognition step) or pass float data to a layer
//              with int8_t weights.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
//
///////////////////////////////////////////////////////////////////////

#include "include_gunit.h"

#include "fullyconnected.h"
#include "helpers.h" // for TRand
#include "input.h"
#include "lstm.h"
#include "lstmrecognizer.h"
#include "network.h" // for Network, NetworkType
#include "parallel.h"
#include "reversed.h"
#include "serialis.h" // for TFile
#include "series.h"
#include "static_shape.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace tesseract {
namespace {

// Minimal unicharset, as embedded in the TESSDATA_LSTM component by
// LSTMRecognizer::Serialize.
const char kUnicharset[] =
    "3\n"
    "NULL 0 NULL 0\n"
    "Joined 7 0,69,188,255,486,1218,0,30,486,1188 Latin 26 0 98 Joined\n"
    "|Broken|0|1 f 0,69,186,255,892,2138,0,80,892,2058 Common 84 10 84 |Broken|0|1\n";

const int kNumInputs = 4;
const int kNumOutputs = 3;
// The two types of data and weights.
const bool kInt = true;
const bool kFloat = false;

class NetworkIntModeTest : public testing::Test {
protected:
  // Gives the network int8_t or float weights.
  Network *WithWeights(Network *network, bool int_mode) {
    network->InitWeights(0.1f, &randomizer_);
    if (int_mode) {
      network->ConvertToInt();
    }
    return network;
  }
  Network *Layer(NetworkType type, bool int_mode, int ni = kNumInputs) {
    return WithWeights(new FullyConnected("layer", ni, kNumOutputs, type),
                       int_mode);
  }
  Network *LSTMLayer(NetworkType type, bool int_mode, int ni = kNumInputs) {
    return WithWeights(
        new LSTM("lstm", ni, kNumOutputs, kNumOutputs, false, type),
        int_mode);
  }
  Network *InParallel(Network *first, Network *second) {
    auto *parallel = new Parallel("parallel", NT_PARALLEL);
    parallel->AddToStack(first);
    parallel->AddToStack(second);
    return parallel;
  }
  Network *InSeries(Network *first, Network *second) {
    auto *series = new Series("series");
    series->AddToStack(first);
    series->AddToStack(second);
    return series;
  }
  Network *InReversed(Network *network) {
    auto *reversed = new Reversed("reversed", NT_XREVERSED);
    reversed->SetNetwork(network);
    return reversed;
  }
  // Returns the result of CheckIntMode for input of the given type and sets
  // *output_mode to the type of the output. Deletes the network.
  bool Check(Network *network, bool int_mode, bool *output_mode) {
    *output_mode = int_mode;
    bool result = network->CheckIntMode(output_mode);
    delete network;
    return result;
  }
  // Returns true if LSTMRecognizer::DeSerialize accepts a model made of an
  // Input layer, the given network (which has kNumInputs inputs) and a final
  // Softmax with weights of the type given by int_mode, which also sets
  // TF_INT_MODE. The final layer is a Tanh if final_softmax is false.
  // Deletes the network.
  bool Loads(Network *network, bool int_mode, bool final_softmax = true) {
    auto *series = new Series("series");
    // A 1-d input with kNumInputs features.
    StaticShape shape;
    shape.SetShape(1, 1, 0, kNumInputs);
    series->AddToStack(new Input("input", shape));
    series->AddToStack(network);
    series->AddToStack(Layer(final_softmax ? NT_SOFTMAX : NT_TANH, int_mode,
                             network->NumOutputs()));
    std::vector<char> data;
    TFile writer;
    writer.OpenWrite(&data);
    EXPECT_TRUE(series->Serialize(&writer));
    delete series;
    // The remaining fields of LSTMRecognizer::Serialize.
    EXPECT_TRUE(writer.Serialize(kUnicharset, strlen(kUnicharset)));
    EXPECT_TRUE(writer.Serialize(std::string())); // network_str_
    const int32_t training_flags = int_mode ? TF_INT_MODE : 0;
    EXPECT_TRUE(writer.Serialize(&training_flags));
    const int32_t zero = 0;
    EXPECT_TRUE(writer.Serialize(&zero)); // training_iteration_
    EXPECT_TRUE(writer.Serialize(&zero)); // sample_iteration_
    EXPECT_TRUE(writer.Serialize(&zero)); // null_char_
    const float zero_rate = 0.0f;
    EXPECT_TRUE(writer.Serialize(&zero_rate)); // adam_beta_
    EXPECT_TRUE(writer.Serialize(&zero_rate)); // learning_rate_
    EXPECT_TRUE(writer.Serialize(&zero_rate)); // momentum_
    TFile reader;
    EXPECT_TRUE(reader.Open(data.data(), data.size()));
    LSTMRecognizer recognizer;
    return recognizer.DeSerialize(nullptr, &reader);
  }

  TRand randomizer_;
};

// A softmax gives float output whatever its input is. All the other layers
// pass the type of their input on.
TEST_F(NetworkIntModeTest, SoftmaxOutputIsFloat) {
  bool output_mode;
  EXPECT_TRUE(Check(Layer(NT_SOFTMAX, kInt), kInt, &output_mode));
  EXPECT_EQ(output_mode, kFloat);
  EXPECT_TRUE(Check(Layer(NT_TANH, kInt), kInt, &output_mode));
  EXPECT_EQ(output_mode, kInt);
  EXPECT_TRUE(Check(LSTMLayer(NT_LSTM_SOFTMAX, kInt), kInt, &output_mode));
  EXPECT_EQ(output_mode, kFloat);
  EXPECT_TRUE(Check(LSTMLayer(NT_LSTM, kInt), kInt, &output_mode));
  EXPECT_EQ(output_mode, kInt);
  EXPECT_TRUE(Check(Layer(NT_SOFTMAX, kFloat), kFloat, &output_mode));
  EXPECT_EQ(output_mode, kFloat);
  EXPECT_TRUE(Check(LSTMLayer(NT_LSTM, kFloat), kFloat, &output_mode));
  EXPECT_EQ(output_mode, kFloat);
}

// An LSTM can only use its weights with input data of their own type. A
// fully connected layer with int weights can also read float data, unless it
// is a softmax, and gives int8_t output then.
TEST_F(NetworkIntModeTest, RejectsWeightsOfOtherType) {
  bool output_mode;
  EXPECT_TRUE(Check(Layer(NT_TANH, kInt), kFloat, &output_mode));
  EXPECT_EQ(output_mode, kInt);
  EXPECT_FALSE(Check(Layer(NT_SOFTMAX, kInt), kFloat, &output_mode));
  EXPECT_FALSE(Check(Layer(NT_TANH, kFloat), kInt, &output_mode));
  EXPECT_FALSE(Check(Layer(NT_SOFTMAX, kFloat), kInt, &output_mode));
  EXPECT_FALSE(Check(LSTMLayer(NT_LSTM, kInt), kFloat, &output_mode));
  EXPECT_FALSE(Check(LSTMLayer(NT_LSTM, kFloat), kInt, &output_mode));
  EXPECT_FALSE(Check(LSTMLayer(NT_LSTM_SOFTMAX, kFloat), kInt, &output_mode));
  EXPECT_FALSE(Check(LSTMLayer(NT_LSTM_SOFTMAX, kInt), kFloat, &output_mode));
  // The float output of a softmax is the input of the next layer.
  Network *softmax_first = InSeries(Layer(NT_SOFTMAX, kInt),
                                    Layer(NT_TANH, kInt, kNumOutputs));
  EXPECT_TRUE(Check(softmax_first, kInt, &output_mode));
  EXPECT_EQ(output_mode, kInt);
  softmax_first = InSeries(Layer(NT_SOFTMAX, kInt),
                           LSTMLayer(NT_LSTM, kInt, kNumOutputs));
  EXPECT_FALSE(Check(softmax_first, kInt, &output_mode));
  softmax_first = InSeries(Layer(NT_SOFTMAX, kInt),
                           Layer(NT_SOFTMAX, kInt, kNumOutputs));
  EXPECT_FALSE(Check(softmax_first, kInt, &output_mode));
  Network *softmax_last = InSeries(Layer(NT_TANH, kInt),
                                   Layer(NT_SOFTMAX, kInt, kNumOutputs));
  EXPECT_TRUE(Check(softmax_last, kInt, &output_mode));
  EXPECT_EQ(output_mode, kFloat);
}

// The networks of a parallel network must give outputs of the same type.
TEST_F(NetworkIntModeTest, RejectsParallelOutputsOfDifferentTypes) {
  bool output_mode;
  Network *mixed = InParallel(Layer(NT_SOFTMAX, kInt), Layer(NT_TANH, kInt));
  EXPECT_FALSE(Check(mixed, kInt, &output_mode));
  mixed = InParallel(Layer(NT_TANH, kInt), Layer(NT_SOFTMAX, kInt));
  EXPECT_FALSE(Check(mixed, kInt, &output_mode));
  mixed = InParallel(LSTMLayer(NT_LSTM_SOFTMAX, kInt), LSTMLayer(NT_LSTM, kInt));
  EXPECT_FALSE(Check(mixed, kInt, &output_mode));
  mixed = InParallel(InReversed(Layer(NT_SOFTMAX, kInt)), Layer(NT_TANH, kInt));
  EXPECT_FALSE(Check(mixed, kInt, &output_mode));
  Network *same = InParallel(Layer(NT_TANH, kInt), Layer(NT_TANH, kInt));
  EXPECT_TRUE(Check(same, kInt, &output_mode));
  EXPECT_EQ(output_mode, kInt);
  same = InParallel(Layer(NT_SOFTMAX, kInt), Layer(NT_SOFTMAX, kInt));
  EXPECT_TRUE(Check(same, kInt, &output_mode));
  EXPECT_EQ(output_mode, kFloat);
  // All the data of a float network is float.
  same = InParallel(Layer(NT_SOFTMAX, kFloat), Layer(NT_TANH, kFloat));
  EXPECT_TRUE(Check(same, kFloat, &output_mode));
  EXPECT_EQ(output_mode, kFloat);
}

// LSTMRecognizer::DeSerialize checks the network. An int model reads the
// image as float if its first layer with weights is a fully connected layer.
TEST_F(NetworkIntModeTest, RecognizerRejectsMixedModel) {
  EXPECT_TRUE(Loads(Layer(NT_TANH, kInt), kInt));
  EXPECT_TRUE(Loads(LSTMLayer(NT_LSTM, kInt), kInt));
  EXPECT_FALSE(Loads(LSTMLayer(NT_LSTM, kFloat), kInt));
  EXPECT_FALSE(Loads(LSTMLayer(NT_LSTM, kInt), kFloat));
  EXPECT_TRUE(
      Loads(InParallel(Layer(NT_TANH, kInt), Layer(NT_TANH, kInt)), kInt));
  EXPECT_FALSE(
      Loads(InParallel(Layer(NT_SOFTMAX, kInt), Layer(NT_TANH, kInt)), kInt));
  EXPECT_FALSE(Loads(Layer(NT_SOFTMAX, kInt), kInt));
  // TF_INT_MODE does not match the weights.
  EXPECT_FALSE(Loads(Layer(NT_TANH, kFloat), kInt));
  EXPECT_TRUE(Loads(
      InParallel(Layer(NT_SOFTMAX, kFloat), Layer(NT_TANH, kFloat)), kFloat));
}

// The decoder reads float output, so an int network needs a final softmax.
TEST_F(NetworkIntModeTest, RecognizerRejectsIntOutput) {
  EXPECT_FALSE(Loads(Layer(NT_TANH, kInt), kInt, false));
  EXPECT_TRUE(Loads(Layer(NT_TANH, kInt), kInt, true));
  EXPECT_TRUE(Loads(Layer(NT_TANH, kFloat), kFloat, false));
}

} // namespace
} // namespace tesseract
