# Training of the line detection network

`tessdata/neural_lines.bin` holds the weights of the network which finds the
text lines of a page when `textord_neural_lines` is set (see
`src/textord/neurallines.h` and `doc/tesseract.1.asc`). This directory has
the scripts which made that file.

## The network

A small U-Net with 18 convolutions and 1.5 million weights (`model.py`). Its
input is the grey image of a page, scaled so that a text line is about 16
pixels high. Its output marks the cores of the text lines: each line without
0.3 line heights at its top and bottom and without 0.5 line heights at both
ends, so that neighbouring lines do not touch. Tesseract makes the lines from
the connected components of that output.

## Training data

The weights in `tessdata/neural_lines.bin` were trained with 222 newspaper
pages of two ground truth data sets with PAGE XML:

| Data set | Pages | Licence |
|---|---|---|
| [Austrian Newspapers](https://github.com/UB-Mannheim/AustrianNewspapers), revision of Mannheim University Library of the NewsEye / READ OCR training dataset from Austrian Newspapers by Günter Mühlberger and Günter Hackl, <https://doi.org/10.5281/zenodo.3387369> | 141 | CC BY 4.0 |
| [Deutscher Reichsanzeiger und Preußischer Staatsanzeiger](https://github.com/UB-Mannheim/reichsanzeiger-gt), Mannheim University Library | 81 | CC0 1.0 |

213 of the pages were used for training and 9 (every 25th) for validation.
40 more pages of the two data sets, which `test-pages.txt` lists, were left
out and used for tests. That file also lists 20 pages of the
[NZZ black letter ground truth](https://github.com/impresso/NZZ-black-letter-ground-truth)
which were used for tests only: that data set is CC BY-NC 4.0 and was not
used for training.

## Steps

The scripts need Python 3 with PyTorch, NumPy, Pillow and Shapely (used with
Python 3.12, PyTorch 2.14, NumPy 2.4, Pillow 13.0 and Shapely 2.1). Training
needs a GPU with CUDA to finish in reasonable time.

1. Get the ground truth and the page images. The images of the
   Reichsanzeiger are not part of its repository; its `download_images.sh`
   fetches them.

2. Render the training data. Each page gives one file with the scaled grey
   image and the mask of the line cores:

       ./prepare.py --exclude test-pages.txt data \
         AustrianNewspapers/data/TrainingSet_ONB_Newseye_GT_M1+/GT-PAGE \
         AustrianNewspapers/data/ValidationSet_ONB_Newseye_GT_M1+/GT-PAGE \
         reichsanzeiger-gt/data/reichsanzeiger-1820-1939/GT-PAGE:IMAGEDIR

   `IMAGEDIR` is the directory with the images of the Reichsanzeiger.

3. Train. 16000 iterations took 39 minutes on one GPU and ended with a Dice
   coefficient of 0.911 for the validation pages:

       ./train.py data neural_lines.pt 16000

   A training image is a random part of a page with random scale (0.6 to
   1.6), rotation (up to 1.5 degrees), contrast, brightness, gamma, noise
   and blur. The loss is binary cross entropy plus Dice loss.

4. Write the file for Tesseract, with the batch normalization folded into
   the convolutions. `export.py` describes the format:

       ./export.py neural_lines.pt neural_lines.bin

Training on a GPU does not give the same weights bit for bit each time.
`export.py` gives the same file for the same weights.

## Results

With the weights in `tessdata/neural_lines.bin`, 96.5 % of the lines of the
60 test pages were found as one line which matches one line of the ground
truth. Recognition with a Fraktur model gave a word F-score of 97.2 % for
these pages.
