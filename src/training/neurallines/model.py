# SPDX-License-Identifier: Apache-2.0
"""The line detection network of Tesseract (src/textord/neurallines.cpp)."""

import torch
import torch.nn as nn
import torch.nn.functional as F


def cbr(n_in, n_out, stride=1):
    """3x3 convolution, batch normalization and ReLU."""
    return nn.Sequential(
        nn.Conv2d(n_in, n_out, 3, stride, 1, bias=False),
        nn.BatchNorm2d(n_out),
        nn.ReLU(inplace=True),
    )


class Net(nn.Module):
    """Small U-Net: grey page in, logits of the shrunk text lines out."""

    # The output has the size of the input. The names and the order of the
    # layers are those which export.py expects. With images there is a
    # second output, the logits of the images at 1/16 of the size. It comes
    # from a branch of its own, which starts at the smallest stage.

    def __init__(self, c=(24, 48, 96, 192), n_out=1, images=False):
        """Makes the layers, with c channels in the four stages."""
        super().__init__()
        self.e1 = nn.Sequential(cbr(1, c[0], 2), cbr(c[0], c[0]))  # 1/2
        self.e2 = nn.Sequential(cbr(c[0], c[1], 2), cbr(c[1], c[1]))  # 1/4
        self.e3 = nn.Sequential(
            cbr(c[1], c[2], 2), cbr(c[2], c[2]), cbr(c[2], c[2])
        )  # 1/8
        self.e4 = nn.Sequential(
            cbr(c[2], c[3], 2), cbr(c[3], c[3]), cbr(c[3], c[3])
        )  # 1/16
        self.d3 = nn.Sequential(cbr(c[3] + c[2], c[2]), cbr(c[2], c[2]))
        self.d2 = nn.Sequential(cbr(c[2] + c[1], c[1]), cbr(c[1], c[1]))
        self.d1 = nn.Sequential(cbr(c[1] + c[0], c[0]), cbr(c[0], c[0]))
        self.head = nn.Sequential(cbr(c[0], c[0]), nn.Conv2d(c[0], n_out, 1))
        self.images = (
            nn.Sequential(
                cbr(c[3], c[2]), cbr(c[2], c[2]), cbr(c[2], c[2]), nn.Conv2d(c[2], 1, 1)
            )
            if images
            else None
        )

    def forward(self, x):
        def up(a, b):
            return F.interpolate(
                a, size=b.shape[-2:], mode="bilinear", align_corners=False
            )

        a = self.e1(x)
        b = self.e2(a)
        c = self.e3(b)
        d = self.e4(c)
        c = self.d3(torch.cat([up(d, c), c], 1))
        b = self.d2(torch.cat([up(c, b), b], 1))
        a = self.d1(torch.cat([up(b, a), a], 1))
        lines = F.interpolate(
            self.head(a), size=x.shape[-2:], mode="bilinear", align_corners=False
        )
        if self.images is None:
            return lines
        return lines, self.images(d)
