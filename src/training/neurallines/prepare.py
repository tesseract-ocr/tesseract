#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Renders training data for the line detection network."""

# usage: prepare.py [--exclude FILE] [--jobs N] OUTDIR XMLDIR[:IMAGEDIR]...
#
# Each XMLDIR holds PAGE XML files with the outlines of the text lines
# (TextLine/Coords). The image of a page has the name of its XML file with the
# extension .jpg, .tif or .png and is looked for in IMAGEDIR, or in XMLDIR if
# no IMAGEDIR is given. FILE lists pages which are left out, one name per line
# (directories and extensions are ignored).
#
# For each page OUTDIR gets a file NAME.npz with the grey image, scaled to a
# median line height of 16 pixels, and a mask of the shrunk lines.

import argparse
import glob
import os
from concurrent.futures import ProcessPoolExecutor

import numpy as np
from defusedxml import ElementTree
from PIL import Image, ImageDraw
from shapely.geometry import Polygon, box

Image.MAX_IMAGE_PIXELS = None
# Median height of a text line in the scaled image, in pixels.
LINE_HEIGHT = 16.0
# The regions of PAGE XML which are images.
IMAGE_REGIONS = ("ImageRegion", "GraphicRegion", "LineDrawingRegion", "ChartRegion")


def pairs(dirs):
    """Returns (image, xml) for each page of the directories."""
    result = []
    for d in dirs:
        xml_dir, _, image_dir = d.partition(":")
        for xml in sorted(glob.glob(os.path.join(xml_dir, "*.xml"))):
            name = os.path.basename(xml)[:-4]
            for ext in (".jpg", ".tif", ".png"):
                image = os.path.join(image_dir or xml_dir, name + ext)
                if os.path.exists(image):
                    result.append((image, xml))
                    break
    return result


def outlines_of(xml, names):
    """Returns the outlines of the elements of a PAGE XML file with names."""
    result = []
    for line in ElementTree.parse(xml).getroot().iter():
        if line.tag.rpartition("}")[2] in names:
            coords = line.find("{*}Coords")
            if coords is None or not coords.get("points"):
                continue
            try:
                points = [
                    tuple(map(float, p.split(",")))
                    for p in coords.get("points").split()
                ]
            except ValueError:
                continue
            if len(points) >= 3:
                result.append(points)
    return result


def polygon(points, scale=1.0):
    p = Polygon([(x * scale, y * scale) for x, y in points])
    return p if p.is_valid else p.buffer(0)


def height(p):
    """Returns the mean height of the outline of a line."""
    x0, y0, x1, y1 = p.bounds
    return min(p.area / (x1 - x0), y1 - y0)


def kernel(points, scale):
    """Returns the shrunk outline(s) of a line in scaled coordinates."""
    # 0.3 line heights are taken off the top and the bottom and 0.5 line
    # heights off both ends.
    p = polygon(points, scale)
    if p.is_empty:
        return []
    x0, y0, x1, y1 = p.bounds
    if x1 - x0 < 1:
        return []
    h = height(p)
    if x1 - x0 < 2.0 * h:
        # Very short line: keep a small core.
        quarter = 0.25 * (x1 - x0)
        k = p.buffer(-0.3 * h).intersection(box(x0 + quarter, y0, x1 - quarter, y1))
    else:
        k = p.buffer(-0.3 * h).intersection(box(x0 + 0.5 * h, y0, x1 - 0.5 * h, y1))
    if k.is_empty:
        k = p.buffer(-0.15 * h)
    parts = list(k.geoms) if hasattr(k, "geoms") else [k]
    return [g for g in parts if g.geom_type == "Polygon" and not g.is_empty]


def render(args):
    """Writes the training data of one page, returns its number of lines."""
    image, xml, out_dir = args
    name = os.path.basename(xml)[:-4]
    out = os.path.join(out_dir, name + ".npz")
    if os.path.exists(out):
        return name, 0
    outlines = outlines_of(xml, ("TextLine",))
    if len(outlines) < 5:
        return name, -1
    heights = []
    for points in outlines:
        p = polygon(points)
        if p.is_empty:
            continue
        x0, _, x1, _ = p.bounds
        if x1 - x0 > 1:
            heights.append(height(p))
    median = float(np.median(heights))
    scale = LINE_HEIGHT / median
    img = Image.open(image).convert("L")
    w, h = img.size
    img = img.resize(
        (max(16, round(w * scale)), max(16, round(h * scale))), Image.LANCZOS
    )
    mask = Image.new("L", img.size, 0)
    draw = ImageDraw.Draw(mask)
    for points in outlines:
        for g in kernel(points, scale):
            draw.polygon(list(g.exterior.coords), fill=255)
    images = Image.new("L", img.size, 0)
    draw = ImageDraw.Draw(images)
    for points in outlines_of(xml, IMAGE_REGIONS):
        p = polygon(points, scale)
        for g in list(p.geoms) if hasattr(p, "geoms") else [p]:
            if g.geom_type == "Polygon" and not g.is_empty:
                draw.polygon(list(g.exterior.coords), fill=255)
    np.savez_compressed(
        out,
        img=np.asarray(img),
        mask=np.asarray(mask),
        images=np.asarray(images),
        scale=scale,
        med=median,
    )
    return name, len(outlines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exclude", help="file with the pages to leave out")
    parser.add_argument("--jobs", type=int, default=os.cpu_count())
    parser.add_argument("outdir")
    parser.add_argument("xmldir", nargs="+", metavar="XMLDIR[:IMAGEDIR]")
    args = parser.parse_args()
    excluded = set()
    if args.exclude:
        with open(args.exclude) as f:
            excluded = {
                os.path.splitext(os.path.basename(line.strip()))[0]
                for line in f
                if line.strip()
            }
    os.makedirs(args.outdir, exist_ok=True)
    pages = [
        (image, xml, args.outdir)
        for image, xml in pairs(args.xmldir)
        if os.path.basename(xml)[:-4] not in excluded
    ]
    print(len(pages), "pages,", len(excluded), "names left out", flush=True)
    with ProcessPoolExecutor(args.jobs) as executor:
        results = list(executor.map(render, pages))
    few = [name for name, n in results if n < 0]
    if few:
        print("left out, fewer than 5 lines:", " ".join(few))


if __name__ == "__main__":
    main()
