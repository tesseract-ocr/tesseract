#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Writes the weights of the line detection network for Tesseract."""

import struct
import sys

import torch

USAGE = """\
usage: export.py WEIGHTS.pt OUT.bin [LINE_HEIGHT]

WEIGHTS.pt holds the weights of model.Net, which train.py wrote. OUT.bin gets
them in the format which src/textord/neurallines.cpp reads, with the batch
normalization folded into the convolutions. LINE_HEIGHT is the median height
of a text line in the training data in pixels (default 16).

Format of OUT.bin, all values little endian:
  8 bytes   "TessNLin"
  uint32    version (1)
  float32   line height
  uint32    number of convolutions
  for each convolution:
    uint32  output channels, input channels, kernel size, stride, 1 if a
            ReLU follows else 0
    float32 weights [output channel][input channel][row][column]
    float32 bias [output channel]

There are 18 convolutions for the lines. If WEIGHTS.pt has the branch for
images, its 4 convolutions follow; their input is the output of the tenth
convolution.
"""

EPSILON = 1e-5  # of torch.nn.BatchNorm2d


def folded(sd, prefix):
    """Returns weights and bias of a convolution with its normalization."""
    w = sd[prefix + ".0.weight"].double()
    gamma = sd[prefix + ".1.weight"].double()
    beta = sd[prefix + ".1.bias"].double()
    mean = sd[prefix + ".1.running_mean"].double()
    var = sd[prefix + ".1.running_var"].double()
    s = gamma / torch.sqrt(var + EPSILON)
    return w * s[:, None, None, None], beta - mean * s


def main():
    if len(sys.argv) < 3:
        sys.exit(USAGE)
    sd = torch.load(sys.argv[1], map_location="cpu")
    line_height = float(sys.argv[3]) if len(sys.argv) > 3 else 16.0
    stages = [("e1", 2), ("e2", 2), ("e3", 3), ("e4", 3), ("d3", 2), ("d2", 2),
              ("d1", 2)]
    layers = []  # weights, bias, stride, relu
    for name, n in stages:
        for i in range(n):
            # The first convolution of each stage of the encoder halves the
            # size.
            stride = 2 if name.startswith("e") and i == 0 else 1
            layers.append((*folded(sd, f"{name}.{i}"), stride, 1))
    layers.append((*folded(sd, "head.0"), 1, 1))
    layers.append((sd["head.1.weight"].double(), sd["head.1.bias"].double(), 1, 0))
    if "images.0.0.weight" in sd:
        # The branch for images follows the convolutions for the lines.
        for i in range(3):
            layers.append((*folded(sd, f"images.{i}"), 1, 1))
        layers.append(
            (sd["images.3.weight"].double(), sd["images.3.bias"].double(), 1, 0)
        )
    with open(sys.argv[2], "wb") as f:
        f.write(b"TessNLin" + struct.pack("<IfI", 1, line_height, len(layers)))
        for w, b, stride, relu in layers:
            f.write(struct.pack("<5I", w.shape[0], w.shape[1], w.shape[2], stride,
                                relu))
            f.write(w.float().numpy().astype("<f4").tobytes())
            f.write(b.float().numpy().astype("<f4").tobytes())
    print(len(layers), "convolutions,",
          sum(w.numel() + b.numel() for w, b, _, _ in layers), "values")


if __name__ == "__main__":
    main()
