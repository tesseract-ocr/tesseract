#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Trains the line detection network."""

# usage: train.py [--exclude PREFIX] DATADIR OUT.pt ITERATIONS
#
# DATADIR holds the files which prepare.py wrote. Pages whose names start with
# PREFIX are left out. Every 25th page is used for validation only. The weights
# are written to OUT.pt every 1000 iterations and at the end.

import argparse
import glob
import math
import os
import time

import numpy as np
import torch
import torch.nn.functional as F

from model import Net

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exclude", help="leave out pages with this prefix")
parser.add_argument("datadir")
parser.add_argument("out")
parser.add_argument("iterations", type=int)
args = parser.parse_args()

torch.manual_seed(1)
rng = np.random.default_rng(1)
dev = "cuda" if torch.cuda.is_available() else "cpu"

files = [
    f
    for f in sorted(glob.glob(os.path.join(args.datadir, "*.npz")))
    if not (args.exclude and os.path.basename(f).startswith(args.exclude))
]
validation_files = files[::25]
training_files = [f for f in files if f not in validation_files]


def load(names):
    data = []
    for f in names:
        z = np.load(f)
        data.append((z["img"], z["mask"]))
    return data


T = load(training_files)
V = load(validation_files)
print(len(T), "training pages,", len(V), "validation pages", flush=True)

# Size of a training image, size of the part of a page from which it is
# made, and number of images in a batch.
S = 640
SRC = 1024
B = 12
area = np.array([a.shape[0] * a.shape[1] for a, _ in T], dtype=float)
prob = area / area.sum()


def autocast():
    return torch.autocast(dev, dtype=torch.bfloat16, enabled=dev == "cuda")


def batch():
    """Returns a batch of images and masks with random changes."""
    X = np.full((B, 2, SRC, SRC), 0, np.uint8)
    for i in range(B):
        a, m = T[rng.choice(len(T), p=prob)]
        h, w = a.shape
        y = rng.integers(-SRC // 4, max(1, h - 3 * SRC // 4))
        x = rng.integers(-SRC // 4, max(1, w - 3 * SRC // 4))
        y0, x0 = max(0, y), max(0, x)
        y1, x1 = min(h, y + SRC), min(w, x + SRC)
        # Outside of the page is paper.
        X[i, 0] = int(np.median(a[::37, ::37]))
        X[i, 0, y0 - y : y1 - y, x0 - x : x1 - x] = a[y0:y1, x0:x1]
        X[i, 1, y0 - y : y1 - y, x0 - x : x1 - x] = m[y0:y1, x0:x1]
    X = torch.from_numpy(X).to(dev).float() / 255
    # Scale 0.6 to 1.6 of the nominal line height, rotation up to 1.5
    # degrees.
    scale = torch.exp(
        torch.empty(B, device=dev).uniform_(math.log(0.6), math.log(1.6))
    )
    angle = torch.empty(B, device=dev).uniform_(-1.5, 1.5) * math.pi / 180
    f = (S / SRC) / scale  # part of the source which is seen
    theta = torch.zeros(B, 2, 3, device=dev)
    theta[:, 0, 0] = f * torch.cos(angle)
    theta[:, 0, 1] = -f * torch.sin(angle)
    theta[:, 1, 0] = f * torch.sin(angle)
    theta[:, 1, 1] = f * torch.cos(angle)
    theta[:, :, 2] = torch.empty(B, 2, device=dev).uniform_(-1, 1) * (
        1 - f
    ).clamp(min=0).unsqueeze(1)
    grid = F.affine_grid(theta, (B, 2, S, S), align_corners=False)
    X = F.grid_sample(
        X, grid, mode="bilinear", padding_mode="border", align_corners=False
    )
    x, y = X[:, :1], (X[:, 1:] > 0.5).float()
    # Contrast, brightness, gamma, noise and sometimes blur.
    contrast = torch.empty(B, 1, 1, 1, device=dev).uniform_(0.6, 1.3)
    brightness = torch.empty(B, 1, 1, 1, device=dev).uniform_(-0.15, 0.15)
    gamma = torch.empty(B, 1, 1, 1, device=dev).uniform_(0.6, 1.6)
    x = ((x - 0.5) * contrast + 0.5 + brightness).clamp(0, 1) ** gamma
    noise = torch.empty(B, 1, 1, 1, device=dev).uniform_(0, 0.06)
    x = x + torch.randn_like(x) * noise
    if rng.random() < 0.3:
        x = F.avg_pool2d(x, 3, 1, 1)
    return x.clamp(0, 1), y


def loss_fn(o, y):
    """Binary cross entropy plus Dice loss."""
    bce = F.binary_cross_entropy_with_logits(o, y)
    p = torch.sigmoid(o)
    dice = 1 - (2 * (p * y).sum((1, 2, 3)) + 1) / (
        p.sum((1, 2, 3)) + y.sum((1, 2, 3)) + 1
    )
    return bce + dice.mean()


@torch.no_grad()
def validate(net):
    """Returns the Dice coefficient for the validation pages."""
    net.eval()
    inter = total = 0
    for a, m in V:
        h, w = a.shape
        h -= h % 16
        w -= w % 16
        x = torch.from_numpy(a[:h, :w].copy()).to(dev).float()[None, None] / 255
        with autocast():
            p = net(x) > 0
        y = torch.from_numpy(m[:h, :w].copy()).to(dev)[None, None] > 0
        inter += (p & y).sum().item()
        total += p.sum().item() + y.sum().item()
    net.train()
    return 2 * inter / max(1, total)


net = Net().to(dev)
print(sum(p.numel() for p in net.parameters()), "parameters", flush=True)
optimizer = torch.optim.AdamW(net.parameters(), 2e-3, weight_decay=1e-4)
scheduler = torch.optim.lr_scheduler.OneCycleLR(
    optimizer, 2e-3, total_steps=args.iterations, pct_start=0.05
)
start = time.time()
running = 0
for it in range(1, args.iterations + 1):
    x, y = batch()
    with autocast():
        o = net(x)
    loss = loss_fn(o.float(), y)
    optimizer.zero_grad(set_to_none=True)
    loss.backward()
    optimizer.step()
    scheduler.step()
    running = 0.98 * running + 0.02 * loss.item() if it > 1 else loss.item()
    if it % 200 == 0 or it == args.iterations:
        msg = f"{it} loss {running:.4f} {time.time() - start:.0f}s"
        if it % 1000 == 0 or it == args.iterations:
            msg += f" val dice {validate(net):.4f}"
            torch.save(net.state_dict(), args.out)
        print(msg, flush=True)
