// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "neurallines.h"

#include "include_gunit.h"

#include <allheaders.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <locale>
#include <string>
#include <vector>

namespace tesseract {

// Channels of the four stages of the small test network.
const int kChannels[4] = {2, 3, 4, 5};

// Returns the layers of a network whose weights are all zero, so that its
// output is the bias of the last layer everywhere.
static std::vector<NeuralConv> ConstantLayers(float output) {
  const int *c = kChannels;
  // Output channels, input channels and step of each convolution.
  const int shape[18][3] = {
      {c[0], 1, 2},           {c[0], c[0], 1},        {c[1], c[0], 2},
      {c[1], c[1], 1},        {c[2], c[1], 2},        {c[2], c[2], 1},
      {c[2], c[2], 1},        {c[3], c[2], 2},        {c[3], c[3], 1},
      {c[3], c[3], 1},        {c[2], c[3] + c[2], 1}, {c[2], c[2], 1},
      {c[1], c[2] + c[1], 1}, {c[1], c[1], 1},        {c[0], c[1] + c[0], 1},
      {c[0], c[0], 1},        {c[0], c[0], 1},        {1, c[0], 1}};
  std::vector<NeuralConv> layers(18);
  for (int i = 0; i < 18; ++i) {
    NeuralConv &conv = layers[i];
    conv.out_channels = shape[i][0];
    conv.in_channels = shape[i][1];
    conv.stride = shape[i][2];
    conv.kernel = i == 17 ? 1 : 3;
    conv.relu = i != 17;
    conv.weights.assign(static_cast<size_t>(conv.out_channels) *
                            conv.in_channels * conv.kernel * conv.kernel,
                        0.0f);
    conv.bias.assign(conv.out_channels, 0.0f);
  }
  layers[17].bias[0] = output;
  return layers;
}

// Writes the layers in the format of the model file.
static void WriteModel(const std::string &filename,
                       const std::vector<NeuralConv> &layers,
                       size_t max_bytes = static_cast<size_t>(-1)) {
  std::string data = "TessNLin";
  auto add32 = [&data](uint32_t v) {
    for (int i = 0; i < 4; ++i) {
      data += static_cast<char>((v >> (8 * i)) & 0xff);
    }
  };
  auto add_float = [&add32](float f) {
    uint32_t v;
    memcpy(&v, &f, 4);
    add32(v);
  };
  add32(1);
  add_float(16.0f);
  add32(layers.size());
  for (const NeuralConv &conv : layers) {
    add32(conv.out_channels);
    add32(conv.in_channels);
    add32(conv.kernel);
    add32(conv.stride);
    add32(conv.relu);
    for (float w : conv.weights) {
      add_float(w);
    }
    for (float b : conv.bias) {
      add_float(b);
    }
  }
  FILE *fp = fopen(filename.c_str(), "wb");
  ASSERT_NE(fp, nullptr);
  const size_t size = std::min(data.size(), max_bytes);
  ASSERT_EQ(fwrite(data.data(), 1, size, fp), size);
  fclose(fp);
}

static NeuralLine MakeLine(float left, float top, float right, float bottom) {
  NeuralLine line;
  line.x = {left, right};
  line.upper = {top, top};
  line.lower = {bottom, bottom};
  line.left = left;
  line.top = top;
  line.right = right;
  line.bottom = bottom;
  return line;
}

class NeuralLinesTest : public testing::Test {
protected:
  void SetUp() override {
    std::locale::global(std::locale(""));
    file::MakeTmpdir();
  }
  std::string TmpName(const char *name) {
    return std::string(FLAGS_test_tmpdir) + "/" + name;
  }
};

// A 3x3 convolution uses the neighbours with zero padding, adds the bias and
// cuts negative values.
TEST_F(NeuralLinesTest, Convolution) {
  NeuralPlanes input(1, 3, 4);
  for (int y = 0; y < 3; ++y) {
    for (int x = 0; x < 4; ++x) {
      input.Row(0, y)[x] = y * 4 + x + 1; // 1 .. 12
    }
  }
  NeuralConv conv;
  conv.out_channels = 2;
  conv.in_channels = 1;
  conv.weights = {0, 0, 0, 0, 1, 0, 0, 0, 0,  // the pixel itself
                  1, 1, 1, 1, 1, 1, 1, 1, 1}; // the sum of the 3x3 area
  conv.bias = {-6.0f, 0.5f};
  NeuralPlanes output;
  conv.Forward({&input}, &output);
  ASSERT_EQ(output.channels(), 2);
  ASSERT_EQ(output.height(), 3);
  ASSERT_EQ(output.width(), 4);
  EXPECT_FLOAT_EQ(output.Row(0, 0)[0], 0.0f); // 1 - 6, cut
  EXPECT_FLOAT_EQ(output.Row(0, 1)[2], 1.0f); // 7 - 6
  EXPECT_FLOAT_EQ(output.Row(0, 2)[3], 6.0f); // 12 - 6
  EXPECT_FLOAT_EQ(output.Row(1, 0)[0], 1 + 2 + 5 + 6 + 0.5f);
  EXPECT_FLOAT_EQ(output.Row(1, 1)[1],
                  1 + 2 + 3 + 5 + 6 + 7 + 9 + 10 + 11 + 0.5f);
  EXPECT_FLOAT_EQ(output.Row(1, 2)[3], 7 + 8 + 11 + 12 + 0.5f);
  // The border of the result stays zero: it is the padding of the next layer.
  EXPECT_FLOAT_EQ(output.Row(1, -1)[0], 0.0f);
  EXPECT_FLOAT_EQ(output.Row(1, 3)[3], 0.0f);
  EXPECT_FLOAT_EQ(output.Row(1, 1)[-1], 0.0f);
  EXPECT_FLOAT_EQ(output.Row(1, 1)[4], 0.0f);
}

// With a step of 2 the result has half the size, and the area of an output
// pixel has its centre at the even input pixels.
TEST_F(NeuralLinesTest, ConvolutionStep2) {
  NeuralPlanes input(1, 4, 4);
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 4; ++x) {
      input.Row(0, y)[x] = y * 4 + x + 1; // 1 .. 16
    }
  }
  NeuralConv conv;
  conv.out_channels = 1;
  conv.in_channels = 1;
  conv.stride = 2;
  conv.relu = false;
  conv.weights = {1, 1, 1, 1, 1, 1, 1, 1, 1};
  conv.bias = {0.0f};
  NeuralPlanes output;
  conv.Forward({&input}, &output);
  ASSERT_EQ(output.height(), 2);
  ASSERT_EQ(output.width(), 2);
  EXPECT_FLOAT_EQ(output.Row(0, 0)[0], 1 + 2 + 5 + 6);
  EXPECT_FLOAT_EQ(output.Row(0, 0)[1], 2 + 3 + 4 + 6 + 7 + 8);
  EXPECT_FLOAT_EQ(output.Row(0, 1)[0], 5 + 6 + 9 + 10 + 13 + 14);
  EXPECT_FLOAT_EQ(output.Row(0, 1)[1], 6 + 7 + 8 + 10 + 11 + 12 + 14 + 15 + 16);
}

// Two inputs count as one input with the channels of both, and more than
// four output channels give the same values as the first four.
TEST_F(NeuralLinesTest, ConvolutionTwoInputs) {
  NeuralPlanes first(1, 2, 2), second(2, 2, 2);
  first.Row(0, 0)[0] = 1.0f;
  second.Row(0, 0)[0] = 10.0f;
  second.Row(1, 0)[0] = 100.0f;
  NeuralConv conv;
  conv.out_channels = 6;
  conv.in_channels = 3;
  conv.kernel = 1;
  conv.relu = false;
  for (int oc = 0; oc < 6; ++oc) {
    conv.weights.push_back(1.0f);
    conv.weights.push_back(2.0f);
    conv.weights.push_back(oc);
  }
  conv.bias.assign(6, 0.0f);
  NeuralPlanes output;
  conv.Forward({&first, &second}, &output);
  for (int oc = 0; oc < 6; ++oc) {
    EXPECT_FLOAT_EQ(output.Row(oc, 0)[0], 1 + 2 * 10 + oc * 100) << oc;
    EXPECT_FLOAT_EQ(output.Row(oc, 1)[1], 0.0f) << oc;
  }
}

TEST_F(NeuralLinesTest, Upsample) {
  NeuralPlanes input(1, 1, 3);
  input.Row(0, 0)[0] = 0.0f;
  input.Row(0, 0)[1] = 4.0f;
  input.Row(0, 0)[2] = 8.0f;
  NeuralPlanes output;
  NeuralUpsample2(input, &output);
  ASSERT_EQ(output.height(), 2);
  ASSERT_EQ(output.width(), 6);
  const float expected[6] = {0.0f, 1.0f, 3.0f, 5.0f, 7.0f, 8.0f};
  for (int y = 0; y < 2; ++y) {
    for (int x = 0; x < 6; ++x) {
      EXPECT_FLOAT_EQ(output.Row(0, y)[x], expected[x]) << y << "," << x;
    }
  }
}

// Pixels which touch at an edge are one component, pixels which touch only
// at a corner are not.
TEST_F(NeuralLinesTest, Components) {
  const int width = 7, height = 4;
  const char *rows[height] = {
      "X.X...X",
      "X.X..X.",
      "XXX....",
      "......X",
  };
  std::vector<uint8_t> mask;
  for (const char *row : rows) {
    for (int x = 0; x < width; ++x) {
      mask.push_back(row[x] == 'X');
    }
  }
  std::vector<NeuralComponent> components;
  NeuralFindComponents(mask, height, width, &components);
  ASSERT_EQ(components.size(), 4u);
  // The U: both arms were separate until the last row joined them.
  EXPECT_EQ(components[0].left, 0);
  EXPECT_EQ(components[0].right, 3);
  EXPECT_EQ(components[0].top, 0);
  EXPECT_EQ(components[0].bottom, 3);
  EXPECT_EQ(components[0].area, 7);
  EXPECT_EQ(components[0].col_top, std::vector<int>({0, 2, 0}));
  EXPECT_EQ(components[0].col_bottom, std::vector<int>({3, 3, 3}));
  EXPECT_EQ(components[1].left, 6);
  EXPECT_EQ(components[1].area, 1);
  EXPECT_EQ(components[2].left, 5);
  EXPECT_EQ(components[2].top, 1);
  EXPECT_EQ(components[3].top, 3);
}

// Two columns under a heading which spans both: the heading first, then the
// left column from top to bottom, then the right column.
TEST_F(NeuralLinesTest, ReadingOrder) {
  std::vector<NeuralLine> lines;
  lines.push_back(MakeLine(600, 100, 1000, 130)); // 0: right column, line 1
  lines.push_back(MakeLine(100, 140, 500, 170));  // 1: left column, line 2
  lines.push_back(MakeLine(100, 20, 1000, 60));   // 2: heading
  lines.push_back(MakeLine(600, 140, 1000, 170)); // 3: right column, line 2
  lines.push_back(MakeLine(100, 100, 500, 130));  // 4: left column, line 1
  lines.push_back(MakeLine(100, 180, 500, 210));  // 5: left column, line 3
  const std::vector<int> order = NeuralOrderLines(&lines);
  EXPECT_EQ(order, std::vector<int>({2, 4, 1, 5, 0, 3}));
  // Three blocks: the heading and the two columns.
  EXPECT_EQ(lines[4].block, lines[1].block);
  EXPECT_EQ(lines[1].block, lines[5].block);
  EXPECT_EQ(lines[0].block, lines[3].block);
  EXPECT_NE(lines[2].block, lines[4].block);
  EXPECT_NE(lines[2].block, lines[0].block);
  EXPECT_NE(lines[4].block, lines[0].block);
}

TEST_F(NeuralLinesTest, ReadingOrderOfNothing) {
  std::vector<NeuralLine> lines;
  EXPECT_TRUE(NeuralOrderLines(&lines).empty());
}

// The layers must fit to each other.
// The baseline of a straight line has two points, that of a bent line more.
TEST_F(NeuralLinesTest, Baseline) {
  NeuralLine line;
  // A level line with steps of the mask, 40 high.
  for (int k = 0; k < 20; ++k) {
    line.x.push_back(100.0f + 50.0f * k);
    line.upper.push_back(200.0f + (k % 3 == 0 ? 2.0f : 0.0f));
    line.lower.push_back(240.0f + (k % 3 == 0 ? 2.0f : 0.0f));
  }
  std::vector<std::pair<float, float>> points = NeuralBaseline(line, 10.0f);
  ASSERT_EQ(points.size(), 2u);
  // The outermost points are not used.
  EXPECT_FLOAT_EQ(points[0].first, 150.0f);
  EXPECT_FLOAT_EQ(points[1].first, 1000.0f);
  EXPECT_NEAR(points[0].second, 230.7f, 1.5f);
  EXPECT_NEAR(points[1].second, 230.7f, 1.5f);
  // A sloped line stays straight.
  for (int k = 0; k < 20; ++k) {
    line.upper[k] = 200.0f + 2.0f * k;
    line.lower[k] = 240.0f + 2.0f * k;
  }
  points = NeuralBaseline(line, 10.0f);
  ASSERT_EQ(points.size(), 2u);
  EXPECT_NEAR(points[0].second, 232.0f, 0.01f);
  EXPECT_NEAR(points[1].second, 266.0f, 0.01f);
  // A line with a bend in the middle.
  for (int k = 0; k < 20; ++k) {
    const float drop = k < 10 ? 0.0f : 4.0f * (k - 10);
    line.upper[k] = 200.0f + drop;
    line.lower[k] = 240.0f + drop;
  }
  points = NeuralBaseline(line, 10.0f);
  ASSERT_GE(points.size(), 3u);
  EXPECT_NEAR(points.front().second, 230.0f, 0.5f);
  EXPECT_NEAR(points.back().second, 262.0f, 0.5f);
  for (size_t i = 1; i < points.size(); ++i) {
    EXPECT_GT(points[i].first, points[i - 1].first);
  }
  // Short lines.
  NeuralLine short_line;
  EXPECT_TRUE(NeuralBaseline(short_line, 10.0f).empty());
  short_line.x = {10.0f, 60.0f, 110.0f};
  short_line.upper = {0.0f, 0.0f, 0.0f};
  short_line.lower = {40.0f, 40.0f, 40.0f};
  points = NeuralBaseline(short_line, 10.0f);
  ASSERT_EQ(points.size(), 2u);
  EXPECT_FLOAT_EQ(points[0].first, 10.0f);
  EXPECT_FLOAT_EQ(points[1].second, 30.0f);
}

// Adds a branch for images whose output is the same everywhere.
static void AddImageLayers(float output, std::vector<NeuralConv> *layers) {
  const int *c = kChannels;
  const int shape[4][2] = {{c[2], c[3]}, {c[2], c[2]}, {c[2], c[2]}, {1, c[2]}};
  for (int i = 0; i < 4; ++i) {
    NeuralConv conv;
    conv.out_channels = shape[i][0];
    conv.in_channels = shape[i][1];
    conv.stride = 1;
    conv.kernel = i == 3 ? 1 : 3;
    conv.relu = i != 3;
    conv.weights.assign(static_cast<size_t>(conv.out_channels) *
                            conv.in_channels * conv.kernel * conv.kernel,
                        0.0f);
    conv.bias.assign(conv.out_channels, 0.0f);
    layers->push_back(std::move(conv));
  }
  layers->back().bias[0] = output;
}

// A network with the branch for images finds images. One which says "image"
// everywhere gives one image which is the whole page.
TEST_F(NeuralLinesTest, FindsImages) {
  std::vector<NeuralConv> layers = ConstantLayers(-1.0f);
  AddImageLayers(5.0f, &layers);
  NeuralLineFinder finder;
  ASSERT_TRUE(finder.net().SetLayers(std::move(layers), 16.0f));
  EXPECT_TRUE(finder.net().finds_images());
  // A tall page is worked on in bands, which must fit together.
  for (int height : {617, 9000}) {
    Pix *pix = pixCreate(803, height, 8);
    ASSERT_NE(pix, nullptr);
    std::vector<NeuralLine> lines;
    std::vector<NeuralImage> images(1);
    // A black page is no image, but the cover of a bound volume.
    EXPECT_TRUE(finder.FindLines(pix, &lines, 0.0f, &images));
    EXPECT_TRUE(images.empty());
    pixSetAll(pix);
    EXPECT_TRUE(finder.FindLines(pix, &lines, 0.0f, &images));
    EXPECT_TRUE(lines.empty());
    ASSERT_EQ(images.size(), 1u) << height;
    EXPECT_EQ(images[0].left, 0.0f);
    EXPECT_EQ(images[0].top, 0.0f);
    EXPECT_EQ(images[0].right, 803.0f);
    EXPECT_EQ(images[0].bottom, height);
    // Nobody asks for the images.
    EXPECT_TRUE(finder.FindLines(pix, &lines));
    pixDestroy(&pix);
  }
  // The same network with a branch which never says "image".
  layers = ConstantLayers(1.0f);
  AddImageLayers(-5.0f, &layers);
  ASSERT_TRUE(finder.net().SetLayers(std::move(layers), 16.0f));
  Pix *pix = pixCreate(803, 617, 8);
  std::vector<NeuralLine> lines;
  std::vector<NeuralImage> images(1);
  EXPECT_TRUE(finder.FindLines(pix, &lines, 0.0f, &images));
  EXPECT_EQ(lines.size(), 1u);
  EXPECT_TRUE(images.empty());
  // A network without the branch finds no images.
  ASSERT_TRUE(finder.net().SetLayers(ConstantLayers(1.0f), 16.0f));
  EXPECT_FALSE(finder.net().finds_images());
  images.resize(1);
  EXPECT_TRUE(finder.FindLines(pix, &lines, 0.0f, &images));
  EXPECT_EQ(lines.size(), 1u);
  EXPECT_TRUE(images.empty());
  pixDestroy(&pix);
  // A branch which does not fit the network is not accepted.
  layers = ConstantLayers(1.0f);
  AddImageLayers(5.0f, &layers);
  layers.pop_back();
  EXPECT_FALSE(finder.net().SetLayers(std::move(layers), 16.0f));
  layers = ConstantLayers(1.0f);
  AddImageLayers(5.0f, &layers);
  layers[18].in_channels = kChannels[2];
  layers[18].weights.resize(static_cast<size_t>(layers[18].out_channels) *
                            kChannels[2] * 9);
  EXPECT_FALSE(finder.net().SetLayers(std::move(layers), 16.0f));
}

// Makes the pixels of a rectangle black; right and bottom are outside.
static void DarkRect(Pix *pix, int left, int top, int right, int bottom) {
  for (int y = top; y < bottom; ++y) {
    for (int x = left; x < right; ++x) {
      pixSetPixel(pix, x, y, 0);
    }
  }
}

static void ExpectImage(const NeuralImage &image, float left, float top,
                        float right, float bottom) {
  EXPECT_EQ(image.left, left);
  EXPECT_EQ(image.top, top);
  EXPECT_EQ(image.right, right);
  EXPECT_EQ(image.bottom, bottom);
}

// The box of an image grows until it holds the shapes which are mostly inside
// it, and a dark box at the edge of the page is removed.
TEST_F(NeuralLinesTest, FitsImages) {
  Pix *pix = pixCreate(400, 300, 8);
  ASSERT_NE(pix, nullptr);
  pixSetAll(pix);
  // A drawing with an arm to the right, a letter next to it and a rule below.
  DarkRect(pix, 100, 100, 200, 180);
  DarkRect(pix, 200, 130, 210, 134);
  DarkRect(pix, 212, 120, 214, 140);
  DarkRect(pix, 0, 186, 400, 188);
  // A dark panel, which is much larger than the box on it.
  DarkRect(pix, 260, 10, 390, 70);
  // The cover of the volume in the lower left corner.
  DarkRect(pix, 0, 195, 70, 300);
  // A small drawing at the right edge.
  DarkRect(pix, 350, 230, 380, 260);
  const NeuralImage drawing = {110.0f, 105.0f, 195.0f, 175.0f};
  const NeuralImage panel = {300.0f, 20.0f, 340.0f, 60.0f};
  const NeuralImage cover = {0.0f, 200.0f, 60.0f, 300.0f};
  const NeuralImage at_edge = {340.0f, 220.0f, 400.0f, 280.0f};
  std::vector<NeuralImage> images = {drawing, panel, cover, at_edge};
  NeuralFitImages(pix, 20, &images);
  ASSERT_EQ(images.size(), 3u);
  ExpectImage(images[0], 100.0f, 100.0f, 210.0f, 180.0f);
  ExpectImage(images[1], 300.0f, 20.0f, 340.0f, 60.0f);
  ExpectImage(images[2], 340.0f, 220.0f, 400.0f, 280.0f);
  // A box which may not grow stays as it is.
  images = {drawing};
  NeuralFitImages(pix, 0, &images);
  ASSERT_EQ(images.size(), 1u);
  ExpectImage(images[0], 110.0f, 105.0f, 195.0f, 175.0f);
  // Nothing happens without a grey image.
  images = {cover};
  NeuralFitImages(nullptr, 20, &images);
  EXPECT_EQ(images.size(), 1u);
  Pix *binary = pixCreate(400, 300, 1);
  NeuralFitImages(binary, 20, &images);
  EXPECT_EQ(images.size(), 1u);
  pixDestroy(&binary);
  pixDestroy(&pix);
}

TEST_F(NeuralLinesTest, RejectsWrongLayers) {
  NeuralLineNet net;
  EXPECT_TRUE(net.SetLayers(ConstantLayers(1.0f), 16.0f));
  EXPECT_TRUE(net.loaded());
  std::vector<NeuralConv> layers = ConstantLayers(1.0f);
  layers.pop_back();
  EXPECT_FALSE(net.SetLayers(std::move(layers), 16.0f));
  EXPECT_FALSE(net.loaded());
  layers = ConstantLayers(1.0f);
  layers[10].in_channels = kChannels[3]; // without the channels of the way down
  layers[10].weights.resize(static_cast<size_t>(layers[10].out_channels) *
                            kChannels[3] * 9);
  EXPECT_FALSE(net.SetLayers(std::move(layers), 16.0f));
  layers = ConstantLayers(1.0f);
  layers[3].weights.pop_back();
  EXPECT_FALSE(net.SetLayers(std::move(layers), 16.0f));
  EXPECT_FALSE(net.SetLayers(ConstantLayers(1.0f), 0.0f));
}

TEST_F(NeuralLinesTest, LoadsModelFile) {
  const std::string good = TmpName("good.bin");
  WriteModel(good, ConstantLayers(1.0f));
  NeuralLineNet net;
  EXPECT_TRUE(net.Load(good));
  EXPECT_FLOAT_EQ(net.line_height(), 16.0f);
  // A file which ends too early, a file with other content and no file.
  const std::string cut = TmpName("cut.bin");
  WriteModel(cut, ConstantLayers(1.0f), 500);
  EXPECT_FALSE(net.Load(cut));
  EXPECT_FALSE(net.loaded());
  const std::string other = TmpName("other.bin");
  FILE *fp = fopen(other.c_str(), "wb");
  ASSERT_NE(fp, nullptr);
  fputs("This is not a model of the line detection network.", fp);
  fclose(fp);
  EXPECT_FALSE(net.Load(other));
  EXPECT_FALSE(net.Load(TmpName("missing.bin")));
}

// The network runs on images of any size and depth. A network which says
// "line" everywhere gives one line which is the whole page, and a network
// which never says so gives none.
TEST_F(NeuralLinesTest, FindsLines) {
  NeuralLineFinder finder;
  ASSERT_TRUE(finder.net().SetLayers(ConstantLayers(1.0f), 16.0f));
  for (int depth : {1, 8, 32}) {
    Pix *pix = pixCreate(803, 617, depth);
    ASSERT_NE(pix, nullptr);
    std::vector<NeuralLine> lines;
    EXPECT_TRUE(finder.FindLines(pix, &lines));
    ASSERT_EQ(lines.size(), 1u) << depth;
    EXPECT_LE(lines[0].left, 0.0f);
    EXPECT_GE(lines[0].right, 803.0f);
    EXPECT_LE(lines[0].top, 0.0f);
    EXPECT_GE(lines[0].bottom, 617.0f);
    EXPECT_EQ(lines[0].block, 0);
    EXPECT_EQ(lines[0].x.size(), lines[0].upper.size());
    EXPECT_EQ(lines[0].x.size(), lines[0].lower.size());
    pixDestroy(&pix);
  }
  // A tall page is worked on in bands, which must fit together.
  Pix *tall = pixCreate(400, 9000, 8);
  ASSERT_NE(tall, nullptr);
  std::vector<NeuralLine> tall_lines;
  EXPECT_TRUE(finder.FindLines(tall, &tall_lines));
  ASSERT_EQ(tall_lines.size(), 1u);
  EXPECT_LE(tall_lines[0].top, 0.0f);
  EXPECT_GE(tall_lines[0].bottom, 9000.0f);
  EXPECT_NEAR(finder.last_mask_fraction(), 1.0f, 0.01f);
  // No lines are returned if the lines of the first pass cover too little.
  EXPECT_TRUE(finder.FindLines(tall, &tall_lines, 0.5f));
  EXPECT_EQ(tall_lines.size(), 1u);
  EXPECT_TRUE(finder.FindLines(tall, &tall_lines, 1.5f));
  EXPECT_TRUE(tall_lines.empty());
  EXPECT_NEAR(finder.last_mask_fraction(), 1.0f, 0.01f);
  pixDestroy(&tall);
  ASSERT_TRUE(finder.net().SetLayers(ConstantLayers(-1.0f), 16.0f));
  Pix *pix = pixCreate(803, 617, 8);
  std::vector<NeuralLine> lines;
  EXPECT_TRUE(finder.FindLines(pix, &lines));
  EXPECT_TRUE(lines.empty());
  EXPECT_EQ(finder.last_mask_fraction(), 0.0f);
  pixDestroy(&pix);
  // An image which is too small for a line, and no image.
  pix = pixCreate(5, 5, 8);
  EXPECT_TRUE(finder.FindLines(pix, &lines));
  EXPECT_TRUE(lines.empty());
  pixDestroy(&pix);
  EXPECT_FALSE(finder.FindLines(nullptr, &lines));
  NeuralLineFinder no_net;
  pix = pixCreate(803, 617, 8);
  EXPECT_FALSE(no_net.FindLines(pix, &lines));
  pixDestroy(&pix);
}

} // namespace tesseract
