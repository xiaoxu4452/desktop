# desktop-vision

Optional screen and board recognition module for Meter Gomoku, plus test and training utilities.

The module compiles into a standalone command-line executable (`GomokuVision.exe`) and a DLL (`GomokuVision.dll`) that expose board detection, screen scanning, sync-board recognition, and embedded CNN digit/stone classification. It links OpenCV 5.0.0 static libraries and embeds int8 CNN weights in `src/gbcnn_weights.h`, so no runtime OpenCV DLLs or Python dependencies are required.

## Directory layout

| Path | Description |
| --- | --- |
| `src/` | C++ sources for the executable and DLL: screen capture/scanning, board detector, adaptive recognition, sync-mode recognizer, CNN inference, HTTP/pipe bridges, exports, and embedded weights. |
| `test/` | Recognition benchmarks (`bench2.py`, `bench_ab.py`, `bench_ocr.py`, `bench_scan.py`, `bench_theirs.py`), data augmentation, debugging helpers, and a C++ sync-cache unit test. |
| `train/` | Pure-NumPy CNN training pipeline that generates synthetic digit/stone samples and exports `src/gbcnn_weights.h`. |
| `_build_vision.ps1` | MSVC + OpenCV static build script producing `build/GomokuVision.exe` and `build/GomokuVision.dll`. |

## Build

Set the toolchain and OpenCV static paths, then run the build script:

```powershell
$env:OPENCV_STATIC_ROOT = "C:\opencv-static"
$env:MSVC_ROOT = "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\14.40.33807"
$env:WIN_SDK_ROOT = "C:\Program Files (x86)\Windows Kits\10"
$env:WIN_SDK_VER = "10.0.26100.0"
powershell -NoProfile -ExecutionPolicy Bypass -File desktop-vision\_build_vision.ps1
```

Outputs:

- `desktop-vision/build/GomokuVision.exe`
- `desktop-vision/build/GomokuVision.dll` with exports `GbvScan`, `GbvScanImage`, `GbvRecognizeJson`, and `GbvVersion`.

Copy both files to `Meter gomoku\Vision\` for runtime use or installer packaging. The build script accepts optional parameters `-Root`, `-OpenCvInstall`, `-MsvcRoot`, `-WinSdkRoot`, and `-WinSdkVer`.

## Recognition tests

The Python test scripts are standard-library scripts that invoke a built `GomokuVision.exe`. By default they look for the executable under `desktop-vision/build/`; set `GOMOKU_VISION_EXE` to override the path. Benchmark image folders default to `desktop-vision/test/samples` and can be passed as the first argument.

Examples:

```powershell
$env:GOMOKU_VISION_EXE = "C:\path\to\GomokuVision.exe"
python desktop-vision\test\bench2.py desktop-vision\test\samples
python desktop-vision\test\bench_scan.py
```

`bench_ocr.py` and `bench_theirs.py` compare against an external OCR reference directory supplied through `REF_OCR_DIR`.

The sync-cache C++ unit test can be built and run with:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File desktop-vision\test\_build_test_sync_cache.ps1
```

## CNN weight training

The training pipeline is pure NumPy and writes the C++ header consumed by `src/gbcnn.cpp`:

```powershell
cd desktop-vision\train
python nn.py
python train_digit.py --n 40000 --val 4000 --epochs 16
python train_stone.py --n 60000 --val 6000 --epochs 12
python export_weights.py
```

See [`train/README.md`](train/README.md) for details on synthetic data generation, training parameters, and weight export.
