///////////////////////////////////////////////////////////////////////
// File:        plumbing_test.cc
// Description: Tests that a corrupt TESSDATA_LSTM component in a
//              .traineddata file is rejected without crashing. A
//              plumbing layer (Series/Parallel/Reversed) with an
//              empty or undersized network stack would make
//              XScaleFactor/CacheXScaleFactor dereference stack_[0]
//              during engine initialization.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
//
///////////////////////////////////////////////////////////////////////

#include "include_gunit.h"

#include <tesseract/baseapi.h>

#include "network.h"        // for Network, NetworkType
#include "serialis.h"       // for TFile
#include "tessdatamanager.h" // for TessdataManager, TESSDATA_LSTM
#include "util/tempdir.h"    // for CreateTempDir, RemoveTempDir

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace tesseract {
namespace {

// Minimal unicharset with the special codes (space, Joined, Broken) that
// UNICHARSET::load_from_file expects, as embedded in the TESSDATA_LSTM
// component by LSTMRecognizer::Serialize.
const char kMinUnicharset[] =
    "3\n"
    "NULL 0 NULL 0\n"
    "Joined 7 0,69,188,255,486,1218,0,30,486,1188 Latin 26 0 98 Joined\n"
    "|Broken|0|1 f 0,69,186,255,892,2138,0,80,892,2058 Common 84 10 84 |Broken|0|1\n";

// A unicharset without the special codes (Broken in particular), as in
// older models.
const char kSmallUnicharset[] =
    "2\n"
    "NULL 0 NULL 0\n"
    "a 1 0,255,0,255,0,0,0,0,0,0 Latin 2 0 2\n";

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
  void PutString(const char *s) {
    PutU32(static_cast<uint32_t>(std::strlen(s)));
    data_.insert(data_.end(), s, s + std::strlen(s));
  }
  void PutRaw(const char *s) { data_.insert(data_.end(), s, s + std::strlen(s)); }
  void PutBytes(const std::vector<char> &b) { data_.insert(data_.end(), b.begin(), b.end()); }
  const std::vector<char> &data() const { return data_; }

private:
  std::vector<char> data_;
};

// Serialized network header as written by Network::Serialize:
//   int8 type, int8 training, int8 needs_to_backprop, int32 network_flags,
//   int32 ni, int32 no, int32 num_weights, string name.
void AppendNetworkHeader(ByteWriter *w, NetworkType type, int ni = 0, int no = 0) {
  w->PutU8(static_cast<uint32_t>(type));
  w->PutU8(0); // training: TS_DISABLED
  w->PutU8(0); // needs_to_backprop
  w->PutU32(0); // network_flags
  w->PutU32(static_cast<uint32_t>(ni)); // ni
  w->PutU32(static_cast<uint32_t>(no)); // no (0 for corrupt fixtures, wide enough where the null-char and recoder-range checks must pass)
  w->PutU32(0); // num_weights
  w->PutString(""); // name
}

// A minimal valid NT_INPUT network (header plus a 1x1x1x3 shape).
// An Input layer has as many outputs as its shape has depth, and as many
// inputs as its height, or as its depth if the height is 1.
// It has three outputs, matching what a real pass-through model with the
// two-unichar, no-special-codes fixture unicharset would have (the
// pass-through recoder codes unichars 0..1 plus one extra, so
// code_range = 3 and the softmax is sized to it). With no=3 both the
// null_char range check in LSTMRecognizer::DeSerialize (null_char_ must be
// < NumOutputs()) and the recoder code-range check in
// LSTMRecognizer::Load (code_range must be <= NumOutputs()) pass for the
// Tolerates* test; the Rejects* fixtures are dropped on the empty-stack
// check before either field is read.
void AppendInputNetwork(ByteWriter *w) {
  AppendNetworkHeader(w, NT_INPUT, /*ni=*/3, /*no=*/3);
  w->PutS32(1); // batch
  w->PutS32(1); // height
  w->PutS32(1); // width
  w->PutS32(3); // depth
  w->PutS32(0); // loss type
}

// A valid NT_MAXPOOL network with three inputs and outputs and the given
// scale factors, as written by Reconfig::Serialize.
void AppendMaxpoolNetwork(ByteWriter *w, int x_scale = 1, int y_scale = 1) {
  w->PutU8(static_cast<uint32_t>(NT_MAXPOOL));
  w->PutU8(0); // training: TS_DISABLED
  w->PutU8(0); // needs_to_backprop
  w->PutU32(0); // network_flags
  w->PutU32(3); // ni
  w->PutU32(3); // no
  w->PutU32(0); // num_weights
  w->PutString(""); // name
  w->PutS32(x_scale);
  w->PutS32(y_scale);
}

// Builds a serialized parallel network of the given type holding two
// NT_MAXPOOL networks with the given scale factors.
std::vector<char> MakeParallelMaxpools(NetworkType type, int x_scale1, int y_scale1,
                                       int x_scale2, int y_scale2) {
  ByteWriter w;
  AppendNetworkHeader(&w, type);
  w.PutU32(2); // stack size
  AppendMaxpoolNetwork(&w, x_scale1, y_scale1);
  AppendMaxpoolNetwork(&w, x_scale2, y_scale2);
  return w.data();
}

// Builds a serialized top-level network: a plumbing layer of the given
// type with the given (corrupt) stack size of children of the type
// child_type, which is NT_INPUT or NT_MAXPOOL.
std::vector<char> MakePlumbingNetwork(NetworkType type, uint32_t stack_size,
                                      NetworkType child_type = NT_INPUT) {
  ByteWriter w;
  AppendNetworkHeader(&w, type);
  w.PutU32(stack_size); // Plumbing::DeSerialize reads this as uint32
  for (uint32_t i = 0; i < stack_size; ++i) {
    if (child_type == NT_INPUT) {
      AppendInputNetwork(&w);
    } else {
      AppendMaxpoolNetwork(&w);
    }
  }
  return w.data();
}

// Returns true if Network::CreateFromFile accepts the serialized network.
bool LoadsNetwork(const std::vector<char> &network) {
  TFile fp;
  if (!fp.Open(network.data(), network.size())) {
    return false;
  }
  Network *net = Network::CreateFromFile(&fp);
  bool loaded = net != nullptr;
  delete net;
  return loaded;
}

// Builds a serialized top-level NT_INPUT network.
std::vector<char> MakeInputNetwork() {
  ByteWriter w;
  AppendInputNetwork(&w);
  return w.data();
}

// Builds a TESSDATA_LSTM component with the given serialized network and
// the given (corrupt) unicharset, followed by the remaining fields of
// LSTMRecognizer::DeSerialize.
std::vector<char> MakeLstmComponent(const std::vector<char> &network,
                                    const char *unicharset) {
  ByteWriter w;
  w.PutBytes(network);
  w.PutRaw(unicharset); // unicharset (raw text, no recoder/unicharset components)
  w.PutString("");      // network_str_
  w.PutS32(0);          // training_flags_
  w.PutS32(0);          // training_iteration_
  w.PutS32(0);          // sample_iteration_
  w.PutS32(0);          // null_char_
  w.PutU32(0);          // adam_beta_ (float 0.0)
  w.PutU32(0);          // learning_rate_ (float 0.0)
  w.PutU32(0);          // momentum_ (float 0.0)
  return w.data();
}

// Writes a traineddata file with the given (corrupt) LSTM component to
// dir/eng.traineddata.
bool WriteCorruptTraineddata(const std::string &dir, const std::vector<char> &lstm) {
  TessdataManager mgr;
  mgr.OverwriteEntry(TESSDATA_LSTM, lstm.data(), static_cast<int>(lstm.size()));
  return mgr.SaveFile((dir + "/eng.traineddata").c_str(), nullptr);
}

class PlumbingTest : public testing::Test {
protected:
  void SetUp() override {
    dir_ = CreateTempDir("tess_plumbing_test_");
    ASSERT_FALSE(dir_.empty());
  }
  void TearDown() override {
    RemoveTempDir(dir_);
  }
  // Expects the LSTM engine to reject the corrupted traineddata
  // gracefully (init failure) instead of crashing.
  void ExpectInitFails(const std::vector<char> &lstm) {
    ASSERT_TRUE(WriteCorruptTraineddata(dir_, lstm));
    tesseract::TessBaseAPI api;
    EXPECT_EQ(api.Init(dir_.c_str(), "eng", tesseract::OEM_LSTM_ONLY), -1);
  }
  std::string dir_;
};

// Empty NT_SERIES stack: Series::CacheXScaleFactor would dereference
// stack_[0] on the empty vector during initialization.
TEST_F(PlumbingTest, RejectsEmptySeriesStack) {
  ExpectInitFails(MakeLstmComponent(MakePlumbingNetwork(NT_SERIES, 0), kMinUnicharset));
}

// Empty NT_PARALLEL stack: Plumbing::XScaleFactor would dereference
// stack_[0] on the empty vector during initialization.
TEST_F(PlumbingTest, RejectsEmptyParallelStack) {
  ExpectInitFails(MakeLstmComponent(MakePlumbingNetwork(NT_PARALLEL, 0), kMinUnicharset));
}

// Empty NT_XREVERSED stack: same crash as the parallel case.
TEST_F(PlumbingTest, RejectsEmptyReversedStack) {
  ExpectInitFails(MakeLstmComponent(MakePlumbingNetwork(NT_XREVERSED, 0), kMinUnicharset));
}

// A Series with a single network: Series::Forward requires at least two
// networks, so such a model can never work.
TEST_F(PlumbingTest, RejectsSingleNetworkSeries) {
  ExpectInitFails(MakeLstmComponent(MakePlumbingNetwork(NT_SERIES, 1), kMinUnicharset));
}

// A Reversed with more than one network: Reversed::Forward only runs
// stack_[0], so the output would have fewer features than NumOutputs()
// promises to the next layer, which then reads past the end of it.
TEST_F(PlumbingTest, RejectsReversedWithTwoNetworks) {
  for (auto type : {NT_XREVERSED, NT_YREVERSED, NT_XYTRANSPOSE}) {
    EXPECT_TRUE(LoadsNetwork(MakePlumbingNetwork(type, 1, NT_MAXPOOL)));
    EXPECT_FALSE(LoadsNetwork(MakePlumbingNetwork(type, 2, NT_MAXPOOL)));
  }
  // A Parallel runs all of its networks, so two are fine there.
  EXPECT_TRUE(LoadsNetwork(MakePlumbingNetwork(NT_PARALLEL, 2, NT_MAXPOOL)));
}

// Parallel networks whose outputs differ in size: Parallel::Forward would
// abort when packing them into a single output.
TEST_F(PlumbingTest, RejectsParallelWithDifferentOutputSizes) {
  for (NetworkType type : {NT_PARALLEL, NT_REPLICATED, NT_PAR_RL_LSTM, NT_PAR_2D_LSTM}) {
    EXPECT_FALSE(LoadsNetwork(MakeParallelMaxpools(type, 1, 1, 2, 1)));
    EXPECT_FALSE(LoadsNetwork(MakeParallelMaxpools(type, 1, 1, 1, 2)));
    // Scale factors that differ only on a large enough input.
    EXPECT_FALSE(LoadsNetwork(MakeParallelMaxpools(type, 20000, 1, 30000, 1)));
    // The same networks are fine when their outputs have the same size.
    EXPECT_TRUE(LoadsNetwork(MakeParallelMaxpools(type, 1, 1, 1, 1)));
    EXPECT_TRUE(LoadsNetwork(MakeParallelMaxpools(type, 2, 3, 2, 3)));
  }
}

// An Input network passes its data on unchanged, but its ni and no describe
// the image, so the layers next to it would read or write out of bounds if
// it is not the first network of a Series.
TEST_F(PlumbingTest, RejectsInputWhichIsNotFirst) {
  EXPECT_FALSE(LoadsNetwork(MakePlumbingNetwork(NT_SERIES, 2)));
  EXPECT_FALSE(LoadsNetwork(MakePlumbingNetwork(NT_PARALLEL, 1)));
  EXPECT_FALSE(LoadsNetwork(MakePlumbingNetwork(NT_PARALLEL, 2)));
  EXPECT_FALSE(LoadsNetwork(MakePlumbingNetwork(NT_XREVERSED, 1)));
  // Series(Input, Maxpool) loads at the top level and as the first network
  // of a Series, but not as the second one, even if its number of inputs
  // matches the outputs of the network before it.
  ByteWriter inner;
  AppendNetworkHeader(&inner, NT_SERIES);
  inner.PutU32(2);
  AppendInputNetwork(&inner);
  AppendMaxpoolNetwork(&inner);
  EXPECT_TRUE(LoadsNetwork(inner.data()));
  ByteWriter first;
  AppendNetworkHeader(&first, NT_SERIES);
  first.PutU32(2);
  first.PutBytes(inner.data());
  AppendMaxpoolNetwork(&first);
  EXPECT_TRUE(LoadsNetwork(first.data()));
  ByteWriter second;
  AppendNetworkHeader(&second, NT_SERIES);
  second.PutU32(2);
  AppendMaxpoolNetwork(&second);
  second.PutBytes(inner.data());
  EXPECT_FALSE(LoadsNetwork(second.data()));
  // The same Series with a Maxpool in the place of the Input loads.
  ByteWriter control;
  AppendNetworkHeader(&control, NT_SERIES);
  control.PutU32(2);
  AppendMaxpoolNetwork(&control);
  control.PutBytes(MakePlumbingNetwork(NT_SERIES, 2, NT_MAXPOOL));
  EXPECT_TRUE(LoadsNetwork(control.data()));
}

// A valid network but a unicharset without the special codes, as in
// older models: has_special_codes used to abort on the missing Broken
// special code; the model must now load cleanly.
TEST_F(PlumbingTest, ToleratesUnicharsetWithoutSpecialCodes) {
  ASSERT_TRUE(WriteCorruptTraineddata(
      dir_, MakeLstmComponent(MakeInputNetwork(), kSmallUnicharset)));
  tesseract::TessBaseAPI api;
  EXPECT_EQ(api.Init(dir_.c_str(), "eng", tesseract::OEM_LSTM_ONLY), 0);
}

} // namespace
} // namespace tesseract
