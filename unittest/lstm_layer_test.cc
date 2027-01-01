///////////////////////////////////////////////////////////////////////
// File:        lstm_layer_test.cc
// Description: Tests that an NT_LSTM network layer with mutually
//              inconsistent deserialized dimensions is rejected at
//              load. The forward pass sizes its buffers from na_, no_
//              and ns_ while the gate weight matrices drive their own
//              dimensions, so a crafted .traineddata performs heap
//              out-of-bounds writes/reads during the first
//              recognition step (e.g. WriteTimeStepPart writing ns_
//              floats into a source_ buffer sized from na_).
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
//
///////////////////////////////////////////////////////////////////////

#include "include_gunit.h"

#include "helpers.h" // for TRand
#include "input.h"
#include "intsimdmatrix.h"
#include "lstm.h"
#include "network.h" // for Network, NetworkType
#include "networkio.h"
#include "networkscratch.h"
#include "parallel.h"
#include "plumbing.h" // for kMaxNetworkNestingDepth
#include "serialis.h" // for TFile
#include "series.h"
#include "stridemap.h"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace tesseract {
namespace {

// Appends raw little-endian values to a byte buffer.
class ByteWriter {
public:
  void PutU8(uint32_t v) { data_.push_back(static_cast<char>(v & 0xFF)); }
  void PutU32(uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      data_.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
    }
  }
  void PutS32(int32_t v) { PutU32(static_cast<uint32_t>(v)); }
  const std::vector<char> &data() const { return data_; }

private:
  std::vector<char> data_;
};

void PutDoubleLE(ByteWriter *w, double d) {
  union {
    double d;
    uint64_t u;
  } conv;
  conv.d = d;
  w->PutU32(static_cast<uint32_t>(conv.u & 0xFFFFFFFF));
  w->PutU32(static_cast<uint32_t>(conv.u >> 32));
}

// A serialized float-mode WeightMatrix with the given dimensions,
// all weight data zeroed.
void PutGateMatrix(ByteWriter *w, int32_t dim1, int32_t dim2) {
  w->PutU8(128); // mode: kDoubleFlag, float mode
  w->PutS32(dim1);
  w->PutS32(dim2);
  PutDoubleLE(w, 0.0); // empty_ cell
  for (int32_t i = 0; i < dim1 * dim2; ++i) {
    PutDoubleLE(w, 0.0);
  }
}

// A serialized 1-D NT_LSTM network: header with the given ni/no, na_,
// then the four gates CI, GI, GF1, GO (GFS is not serialized for 1-D).
std::vector<char> MakeLstmNetwork(int ni, int no, int32_t na,
                                  const int32_t gate_dim1[4], const int32_t gate_dim2[4]) {
  ByteWriter w;
  w.PutU8(static_cast<uint32_t>(NT_LSTM));
  w.PutU8(0); // training: TS_DISABLED
  w.PutU8(0); // needs_to_backprop
  w.PutU32(0); // network_flags
  w.PutU32(static_cast<uint32_t>(ni));
  w.PutU32(static_cast<uint32_t>(no));
  w.PutU32(0); // num_weights
  w.PutU32(0); // name (empty string)
  w.PutS32(na);
  for (int g = 0; g < 4; ++g) {
    PutGateMatrix(&w, gate_dim1[g], gate_dim2[g]);
  }
  return w.data();
}

// Builds the input a standalone LSTM layer would receive: one row of
// the given width with ni features.
NetworkIO MakeInput(int ni, int width) {
  StrideMap stride_map;
  stride_map.SetStride({{1, width}});
  NetworkIO input;
  input.ResizeToMap(false, stride_map, ni);
  return input;
}

// Runs Forward on the loaded network; on unpatched code the out-of-
// bounds access this regression test guards against fires here.
void RunForward(Network *net, int ni, int width) {
  NetworkIO input = MakeInput(ni, width);
  NetworkScratch scratch;
  NetworkIO output;
  net->Forward(false, input, nullptr, &scratch, &output);
  delete net;
}

// na_ must equal ni_ + nf_ + ns_ for a 1-D LSTM; here na_=2 but the
// CI matrix makes ns_=64, so the layer must be rejected. On unpatched
// code Forward writes 64 floats at offset ni_=1 into a source_ buffer
// sized for na_=2 (heap out-of-bounds write).
TEST(LstmLayerTest, RejectsInconsistentNa) {
  const int32_t dim1[4] = {64, 64, 64, 64};
  const int32_t dim2[4] = {3, 3, 3, 3};
  std::vector<char> bytes = MakeLstmNetwork(1, 1, 2, dim1, dim2);
  TFile fp;
  ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
  Network *net = Network::CreateFromFile(&fp);
  if (net == nullptr) {
    return; // Fixed: the inconsistent layer is rejected at load.
  }
  RunForward(net, 1, 2);
  FAIL() << "crafted LSTM layer with inconsistent na_ was accepted";
}

// All gate matrices must have dim1 == ns_; here the GI matrix has
// dim1=9 while ns_=5. On unpatched code the GI gate dot product writes
// 9 results into a temp line sized for 5 (heap out-of-bounds write).
TEST(LstmLayerTest, RejectsGateDim1Mismatch) {
  const int32_t dim1[4] = {5, 9, 5, 5};
  const int32_t dim2[4] = {7, 7, 7, 7};
  std::vector<char> bytes = MakeLstmNetwork(1, 5, 6, dim1, dim2);
  TFile fp;
  ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
  Network *net = Network::CreateFromFile(&fp);
  if (net == nullptr) {
    return; // Fixed: the inconsistent layer is rejected at load.
  }
  RunForward(net, 1, 2);
  FAIL() << "crafted LSTM layer with inconsistent gate dim1 was accepted";
}

// All gate matrices must have dim2 == na_ + 1; here the GI matrix has
// dim2=9 while na_=6. On unpatched code the GI gate dot product reads
// 8 inputs from a buffer sized for 6 (heap out-of-bounds read).
TEST(LstmLayerTest, RejectsGateDim2Mismatch) {
  const int32_t dim1[4] = {5, 5, 5, 5};
  const int32_t dim2[4] = {7, 9, 7, 7};
  std::vector<char> bytes = MakeLstmNetwork(1, 5, 6, dim1, dim2);
  TFile fp;
  ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
  Network *net = Network::CreateFromFile(&fp);
  if (net == nullptr) {
    return; // Fixed: the inconsistent layer is rejected at load.
  }
  RunForward(net, 1, 2);
  FAIL() << "crafted LSTM layer with inconsistent gate dim2 was accepted";
}

// An LSTM layer needs at least one state; here every gate matrix has
// dim1=0, so ns_=0 and the gates hold no weights. All the consistency
// checks hold for such a layer (with ns_=0 it even passes for a 2-D
// layer, hence the fifth gate GFS), so a few bytes could declare an
// arbitrarily wide na_, and Forward would fill a source_ buffer of that
// width for every time step.
TEST(LstmLayerTest, RejectsZeroStates) {
  const int32_t dim1[4] = {0, 0, 0, 0};
  const int32_t dim2[4] = {5, 5, 5, 5};
  std::vector<char> bytes = MakeLstmNetwork(4, 0, 4, dim1, dim2);
  ByteWriter gfs;
  PutGateMatrix(&gfs, 0, 5);
  bytes.insert(bytes.end(), gfs.data().begin(), gfs.data().end());
  TFile fp;
  ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
  Network *net = Network::CreateFromFile(&fp);
  EXPECT_EQ(net, nullptr);
  delete net;
}

// A fully consistent 1-D LSTM layer must still be accepted and usable.
TEST(LstmLayerTest, AcceptsConsistentLayer) {
  const int32_t dim1[4] = {5, 5, 5, 5};
  const int32_t dim2[4] = {7, 7, 7, 7};
  std::vector<char> bytes = MakeLstmNetwork(1, 5, 6, dim1, dim2);
  TFile fp;
  ASSERT_TRUE(fp.Open(bytes.data(), bytes.size()));
  Network *net = Network::CreateFromFile(&fp);
  ASSERT_NE(net, nullptr);
  RunForward(net, 1, 2);
}

// Writes a small LSTM payload using the normal serializers. The child has
// two inputs and four outputs, independently of its runtime C++ type.
bool WriteSoftmaxLstmPayload(NetworkType type, const Network &child,
                             TFile *fp) {
  const int32_t feedback = type == NT_LSTM_SOFTMAX ? 4 : 2;
  const int32_t na = 1 + 2 + feedback;
  if (!fp->Serialize(&na)) {
    return false;
  }
  WeightMatrix gate;
  gate.InitWeightsFloat(2, na + 1, false, 0.0f, nullptr);
  for (int g = 0; g < 4; ++g) {
    if (!gate.Serialize(false, fp)) {
      return false;
    }
  }
  return child.Serialize(fp);
}

TEST(LstmLayerTest, RejectsNonFullyConnectedSoftmaxChild) {
  for (NetworkType type : {NT_LSTM_SOFTMAX, NT_LSTM_SOFTMAX_ENCODED}) {
    SCOPED_TRACE(type);
    Input child("Input", 2, 4);
    child.SetEnableTraining(TS_DISABLED);
    std::vector<char> bytes;
    TFile writer;
    writer.OpenWrite(&bytes);
    ASSERT_TRUE(WriteSoftmaxLstmPayload(type, child, &writer));
    TFile reader;
    ASSERT_TRUE(reader.Open(bytes.data(), bytes.size()));
    LSTM layer("LSTM", 1, 2, 4, false, type);
    layer.SetEnableTraining(TS_DISABLED);
    EXPECT_FALSE(layer.DeSerialize(&reader));
  }
}

// A valid child must support deserialization and normal forward initialization.
TEST(LstmLayerTest, AcceptsValidFullyConnectedSoftmaxChild) {
  for (NetworkType type : {NT_LSTM_SOFTMAX, NT_LSTM_SOFTMAX_ENCODED}) {
    SCOPED_TRACE(type);
    FullyConnected child("Softmax", 2, 4, NT_SOFTMAX);
    child.InitWeights(0.0f, nullptr);
    child.SetEnableTraining(TS_DISABLED);
    std::vector<char> bytes;
    TFile writer;
    writer.OpenWrite(&bytes);
    ASSERT_TRUE(WriteSoftmaxLstmPayload(type, child, &writer));
    TFile reader;
    ASSERT_TRUE(reader.Open(bytes.data(), bytes.size()));
    LSTM layer("LSTM", 1, 2, 4, false, type);
    layer.SetEnableTraining(TS_DISABLED);
    ASSERT_TRUE(layer.DeSerialize(&reader));
    NetworkIO input = MakeInput(1, 2);
    input.Zero();
    NetworkScratch scratch;
    NetworkIO output;
    layer.Forward(false, input, nullptr, &scratch, &output);
    EXPECT_EQ(output.NumFeatures(), 4);
    EXPECT_EQ(output.Width(), input.Width());
  }
}

// Runs an int8 1-D LSTM layer on the first `images` images of `values`
// (each of height x width timesteps with ni features). The weights only depend
// on the arguments. `simd` selects the matrix product code for the whole run,
// nullptr for the generic C++ code.
NetworkIO RunIntLstm(NetworkType type, int ni, int ns, int height, int width,
                     int images, const std::vector<int8_t> &values,
                     const IntSimdMatrix *simd) {
  const IntSimdMatrix *saved = IntSimdMatrix::intSimdMatrix;
  IntSimdMatrix::intSimdMatrix = simd;
  TRand random;
  LSTM layer("LSTM", ni, ns, ns, false, type);
  layer.InitWeights(0.5f, &random);
  layer.SetEnableTraining(TS_DISABLED);
  layer.ConvertToInt();
  StrideMap stride_map;
  stride_map.SetStride(
      std::vector<std::pair<int, int>>(images, {height, width}));
  NetworkIO input;
  input.ResizeToMap(true, stride_map, ni);
  for (int t = 0; t < images * height * width; ++t) {
    for (int i = 0; i < ni; ++i) {
      input.mutable_i(t)[i] = values[t * ni + i];
    }
  }
  NetworkScratch scratch;
  NetworkIO output;
  layer.Forward(false, input, nullptr, &scratch, &output);
  IntSimdMatrix::intSimdMatrix = saved;
  return output;
}

// Compares the int8 LSTM with the selected SIMD code and the generic code,
// for one image (on aarch64 with i8mm and with AVX512-VNNI, LSTM::ForwardRows
// advances all rows together) and for a batch of two images (there the
// products with the inputs are computed for all timesteps first). The outputs
// must be identical.
void ExpectSameAsGeneric(NetworkType type, int ni, int ns, int height,
                         int width) {
  TRand random;
  std::vector<int8_t> values(2 * height * width * ni);
  for (auto &value : values) {
    value = static_cast<int8_t>(random.IntRand() % 255 - 127);
  }
  for (int images : {1, 2}) {
    NetworkIO expected =
        RunIntLstm(type, ni, ns, height, width, images, values, nullptr);
    NetworkIO output = RunIntLstm(type, ni, ns, height, width, images, values,
                                  IntSimdMatrix::intSimdMatrix);
    ASSERT_EQ(ns, expected.NumFeatures());
    ASSERT_EQ(ns, output.NumFeatures());
    ASSERT_EQ(images * (type == NT_LSTM_SUMMARY ? height : height * width),
              output.Width());
    ASSERT_EQ(expected.Width(), output.Width());
    for (int t = 0; t < output.Width(); ++t) {
      for (int f = 0; f < ns; ++f) {
        ASSERT_EQ(expected.i(t)[f], output.i(t)[f])
            << "type=" << type << " ni=" << ni << " ns=" << ns
            << " height=" << height << " width=" << width
            << " images=" << images << " t=" << t << " f=" << f;
      }
    }
  }
}

TEST(LstmLayerTest, SameResultsAsGenericCode) {
  for (NetworkType type : {NT_LSTM, NT_LSTM_SUMMARY}) {
    // ni below, at and above blocks of 16 inputs (4 for x86); ns with and
    // without padding to a multiple of 8 outputs, and with more than one set
    // of output registers of the AVX2 weight layout.
    for (int ni : {5, 16, 20, 48}) {
      for (int ns : {8, 12, 16, 100}) {
        for (int height : {1, 2, 3, 9}) {
          for (int width : {1, 2, 7}) {
            ExpectSameAsGeneric(type, ni, ns, height, width);
          }
        }
      }
    }
  }
}

// Writes the network and reads it again as a model file is read.
// Returns nullptr if the reader rejects it.
std::unique_ptr<Network> WriteAndRead(const Network &network) {
  std::vector<char> bytes;
  TFile writer;
  writer.OpenWrite(&bytes);
  if (!network.Serialize(&writer)) {
    return nullptr;
  }
  TFile reader;
  if (!reader.Open(bytes.data(), bytes.size())) {
    return nullptr;
  }
  return std::unique_ptr<Network>(Network::CreateFromFile(&reader));
}

// An Input layer passes its input on, so it has as many outputs as the shape
// has depth.
TEST(InputLayerTest, AcceptsOutputsEqualToDepth) {
  StaticShape shape;
  shape.SetShape(1, 36, 0, 1);
  Input input("Input", shape);
  auto network = WriteAndRead(input);
  ASSERT_NE(network, nullptr);
  EXPECT_EQ(network->NumOutputs(), 1);
  EXPECT_EQ(network->InputShape().depth(), 1);
}

// The number of outputs in the header of the layer is independent of the
// shape in the file. Other layers and the recognizer rely on it.
TEST(InputLayerTest, RejectsOutputsWhichDifferFromDepth) {
  // This constructor leaves the shape empty (depth 0).
  Input input("Input", 36, 5);
  EXPECT_EQ(WriteAndRead(input), nullptr);
}

// Returns an Input layer which is wrapped in the given number of nested
// Parallel networks.
std::unique_ptr<Network> MakeNestedNetwork(int depth) {
  StaticShape shape;
  shape.SetShape(1, 36, 0, 1);
  std::unique_ptr<Network> network(new Input("Input", shape));
  for (int i = 0; i < depth; ++i) {
    auto *parallel = new Parallel("Parallel", NT_PARALLEL);
    parallel->AddToStack(network.release());
    network.reset(parallel);
  }
  return network;
}

// Nested networks are read recursively, so the depth has a limit.
TEST(NestedNetworkTest, AcceptsMaxNestingDepth) {
  auto nested = MakeNestedNetwork(kMaxNetworkNestingDepth);
  auto network = WriteAndRead(*nested);
  ASSERT_NE(network, nullptr);
  EXPECT_EQ(network->NumOutputs(), 1);
  // The count of the levels starts again for the next network.
  EXPECT_NE(WriteAndRead(*nested), nullptr);
}

TEST(NestedNetworkTest, RejectsTooDeepNesting) {
  auto nested = MakeNestedNetwork(kMaxNetworkNestingDepth + 1);
  EXPECT_EQ(WriteAndRead(*nested), nullptr);
  // The count of the levels starts again after a rejected network.
  EXPECT_NE(WriteAndRead(*MakeNestedNetwork(kMaxNetworkNestingDepth)), nullptr);
}

// Serializes the network to a byte vector.
std::vector<char> SerializeNetwork(const Network &network) {
  std::vector<char> bytes;
  TFile writer;
  writer.OpenWrite(&bytes);
  EXPECT_TRUE(network.Serialize(&writer));
  return bytes;
}

// Reads the serialized training state byte from the network header.
bool ReadSerializedTrainingState(const std::vector<char> &bytes,
                                 std::string *type_name,
                                 int8_t *training_state) {
  TFile reader;
  if (!reader.Open(bytes.data(), bytes.size())) {
    return false;
  }
  int8_t marker = -1;
  if (!reader.DeSerialize(&marker) || marker != NT_NONE) {
    return false;
  }
  if (!reader.DeSerialize(*type_name)) {
    return false;
  }
  return reader.DeSerialize(training_state);
}

// Serializing a network while training is temporarily disabled
// (TS_TEMP_DISABLE, as used by LSTMTrainer::SaveRecognitionDump) must write
// TS_DISABLED in every layer header so the output matches a recognizer
// serialized with TS_DISABLED, while still allowing TS_RE_ENABLE afterwards.
TEST(NetworkSerializeTest, TempDisableWritesDisabledHeader) {
  StaticShape shape;
  shape.SetShape(1, 1, 0, 4);
  std::unique_ptr<Plumbing> series(new Series("Series"));
  series->AddToStack(new Input("Input", shape));
  series->AddToStack(new LSTM("LSTM", 4, 8, 8, false, NT_LSTM));
  series->AddToStack(new FullyConnected("Softmax", 8, 5, NT_SOFTMAX));

  Network *net = series.get();
  net->SetNetworkFlags(NF_LAYER_SPECIFIC_LR | NF_ADAM);
  TRand random;
  net->InitWeights(0.1f, &random);

  // When training is enabled, Serialize must still write TS_ENABLED.
  {
    std::vector<char> enabled_bytes = SerializeNetwork(*net);
    std::string type_name;
    int8_t state = -1;
    ASSERT_TRUE(ReadSerializedTrainingState(enabled_bytes, &type_name, &state));
    EXPECT_EQ(type_name, "Series");
    EXPECT_EQ(state, TS_ENABLED);
    auto restored = WriteAndRead(*net);
    ASSERT_NE(restored, nullptr);
    EXPECT_TRUE(restored->IsTraining());
  }

  // Convert to int and freeze one child layer to verify TS_RE_ENABLE does not
  // re-enable permanently disabled layers.
  net->ConvertToInt();
  series->stack()[0]->SetEnableTraining(TS_DISABLED);

  net->SetEnableTraining(TS_TEMP_DISABLE);
  std::vector<char> temp_disabled_bytes = SerializeNetwork(*net);
  {
    std::string type_name;
    int8_t state = -1;
    ASSERT_TRUE(ReadSerializedTrainingState(temp_disabled_bytes, &type_name, &state));
    EXPECT_EQ(type_name, "Series");
    EXPECT_EQ(state, TS_DISABLED);
  }

  // Serializing must not disturb the in-memory TS_TEMP_DISABLE state so
  // TS_RE_ENABLE still restores trainable layers and keeps frozen ones off.
  net->SetEnableTraining(TS_RE_ENABLE);
  EXPECT_TRUE(net->IsTraining());
  EXPECT_FALSE(series->stack()[0]->IsTraining());
  EXPECT_TRUE(series->stack()[1]->IsTraining());
  EXPECT_TRUE(series->stack()[2]->IsTraining());

  // The bytes written under TS_TEMP_DISABLE must match TS_DISABLED across
  // the Series header and every nested child layer.
  net->SetEnableTraining(TS_DISABLED);
  std::vector<char> disabled_bytes = SerializeNetwork(*net);
  EXPECT_EQ(temp_disabled_bytes, disabled_bytes);

  TFile reader;
  ASSERT_TRUE(reader.Open(temp_disabled_bytes.data(), temp_disabled_bytes.size()));
  std::unique_ptr<Network> restored(Network::CreateFromFile(&reader));
  ASSERT_NE(restored, nullptr);
  EXPECT_FALSE(restored->IsTraining());
}

} // namespace
} // namespace tesseract
