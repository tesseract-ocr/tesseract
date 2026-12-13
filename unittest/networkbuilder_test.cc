///////////////////////////////////////////////////////////////////////
// File:        networkbuilder_test.cc
// Description: Unit tests for the parser of network specifications:
//              a series or a parallel with a layer which cannot be
//              built is rejected.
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

#include <string> // for std::string

#include "include_gunit.h"

#include "network.h"
#include "networkbuilder.h"
#include "static_shape.h"

namespace tesseract {
namespace {

// Size of the character set which the networks are built for.
const int kNumOutputs = 10;

// Builds a network from the spec. Returns nullptr if the spec is rejected.
Network *BuildNetwork(const char *spec) {
  StaticShape shape;
  return NetworkBuilder(kNumOutputs).BuildFromString(shape, &spec);
}

// Valid specs are built completely. Whitespace is allowed between the layers
// and before the closing brackets.
TEST(NetworkBuilderTest, BuildsSeriesAndParallel) {
  for (const char *spec :
       {"[1,36,0,1 Lfys16 O1c10]", "[1,36,0,1 Lfys16 O1c10 ]", "[1,36,0,1 [Lfys16 Lfx8 ] O1c10]",
        "[ 1,36,0,1 Lfys16 (Lfx8 Lrx8) O1c10\n]", "[1,36,0,1\tLfys16 ( Lfx8 Lrx8 )\tO1c10\t]"}) {
    Network *net = BuildNetwork(spec);
    ASSERT_NE(nullptr, net) << spec;
    EXPECT_EQ(kNumOutputs, net->NumOutputs()) << spec;
    delete net;
  }
}

// A layer which cannot be built makes the whole spec fail. These layers
// consume their spec before they fail, so the parser is at the closing
// bracket and must not take the rest of the series or parallel for the
// complete network.
TEST(NetworkBuilderTest, RejectsFailedLayer) {
  for (const char *spec : {
           // The 1-d and 0-d outputs need a fixed height.
           "[1,0,0,1 Lfx16 O1c10]",
           "[1,0,0,1 Lfx16 O0c10]",
           "[1,0,0,1 [Lfx16 O1c10]]",
           "[1,0,0,1 Lfx16 (Lfx16 O1c10)]",
           // Fully connected needs a fixed height and width.
           "[1,36,0,1 Lfys16 Fm10]",
           "[1,36,0,1 Lfys16 (Lfx16 Fm8) O1c10]",
           // Invalid numbers.
           "[1,36,0,1 Lfys16 S0,0]",
           "[1,36,0,1 Lfys16 R0]",
       }) {
    Network *net = BuildNetwork(spec);
    EXPECT_EQ(nullptr, net) << spec;
    delete net;
  }
}

// A missing closing bracket is an error, also that of a parallel in a series.
TEST(NetworkBuilderTest, RejectsMissingBracket) {
  for (const char *spec : {"[1,36,0,1 Lfys16 O1c10", "[1,36,0,1 Lfys16 (Lfx8 Lrx8 O1c10]",
                           "[1,36,0,1 Lfys16 (Lfx8 [Lrx8 Lfx8) O1c10]"}) {
    Network *net = BuildNetwork(spec);
    EXPECT_EQ(nullptr, net) << spec;
    delete net;
  }
}

// A series or parallel which ends with the wrong closing bracket reports
// which bracket is missing.
TEST(NetworkBuilderTest, ReportsMissingBracket) {
  testing::internal::CaptureStderr();
  Network *net = BuildNetwork("[1,36,0,1 Lfys16 (Lfx8 Lrx8 O1c10]");
  std::string output = testing::internal::GetCapturedStderr();
  EXPECT_EQ(nullptr, net);
  delete net;
  EXPECT_NE(std::string::npos, output.find("Missing ) at end of (Parallel)!")) << output;

  testing::internal::CaptureStderr();
  net = BuildNetwork("[1,36,0,1 Lfys16 (Lfx8 [Lrx8 Lfx8) O1c10]");
  output = testing::internal::GetCapturedStderr();
  EXPECT_EQ(nullptr, net);
  delete net;
  EXPECT_NE(std::string::npos, output.find("Missing ] at end of [Series]!")) << output;
}

} // namespace
} // namespace tesseract
