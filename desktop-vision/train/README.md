# Recognition Model Training (Digits and Stones)

This directory contains the pure-NumPy training pipeline for the embedded CNN used by the vision module. It does not depend on PyTorch or TensorFlow; the output is a C++ header with int8 weights that `src/gbcnn.cpp` evaluates directly. Runtime inference adds no external dependencies, and the compiled vision DLL stays small (about 90 KB of recognition logic plus the embedded OpenCV/vision components).

## Files

```text
synth.py            Synthetic data: multi-theme boards, 204 font glyphs, perspective/lighting/blur/noise/JPEG degradation
nn.py               Conv / pool / dense layers + Adam optimizer, with numerical gradient self-check
train_digit.py      Digit classifier: 11 classes (0-9 + none), 24x24 grayscale, ink normalized to bright
train_stone.py      Stone classifier: 3 classes (empty / black / white), 24x24 BGR intersection patch
export_weights.py   Export int8 weights to ../src/gbcnn_weights.h
```

## Training workflow

```bat
cd desktop-vision\train
python nn.py                                  # Numerical gradient self-check (relative error < 2%)
python train_digit.py --n 40000 --val 4000 --epochs 16   # Generate data + train (~10 minutes)
python train_stone.py --n 60000 --val 6000 --epochs 12   # Train stone classifier (~6 minutes)
python export_weights.py                      # Write ../src/gbcnn_weights.h
cd .. && powershell -File _build_vision.ps1   # Rebuild GomokuVision.exe + GomokuVision.dll
```

`data/*.npz` files are generated datasets and may be deleted and regenerated; `digit.npz` and `stone.npz` store trained floating-point weights. After changing the degradation settings or theme tables in `synth.py`, regenerate the dataset and retrain before exporting weights.

## Inference-side alignment

`gbsync.cpp::digitocr::cnnInput()` must match `synth.py::extract_glyph()` exactly:

1. Bounding-box crop.
2. Min-max normalization.
3. Resize the longer side to 18 pixels and center into a 24x24 canvas.
4. Blend 0.85 × original image with 0.15 × Gaussian blur (sigma = 1.2).

If any preprocessing step changes, update both sides together; otherwise recognition accuracy drops sharply.

## Reference measurements (60 samples, `test/bench_ab.py`)

| Metric | Previous (12-08) | Current (12-09) |
| --- | --- | --- |
| Complete 1..N move-number sequence | 35/60 | 35/60 |
| At least one digit read | 56/60 | 56/60 |
| Black / white stone counts | 1322 / 1295 | 1327 / 1292 |
| Average per-image time | 3302 ms | 3169 ms |

Model validation: digit accuracy is 89.5% on the full validation set and 99.63% on samples with confidence >= 0.90; stone three-class validation accuracy is 99.95% in the synthetic domain.

## Known bottleneck

Among the remaining 25 failed images, 23 have a black/white count imbalance greater than 1, which is impossible in a legal Gomoku game. Those failures come from misclassifying stone colors rather than misreading move numbers: a wrong stone color breaks the parity constraint, so the sequence cannot reconstruct 1..N. The next improvement should prioritize correcting stone color from parity and digit color, or improving white-stone recall on light-colored disks, instead of only enlarging the digit model.
