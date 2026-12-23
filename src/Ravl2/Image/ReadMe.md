# Image

Notes on the image module's design and measurements. The code's own documentation is in the headers.

## Measured against OpenCV

`examples/benchmarkOpenCV.cc` (built where OpenCV is found) times Ravl2's undistortion (`Remap.hh`) and signed
distance transform (`DistanceTransform.hh`) against OpenCV's, on one core (`cv::setNumThreads(1)`), and checks
they agree. Run it with `taskset -c N` on Linux to keep it on one core.

- Undistortion: a D455-like colour camera (k1 k2 p1 p2 k3). Ravl2 makes the map with `undistortMap()` and samples
  through a `RemapTable` made once; OpenCV makes it with `initUndistortRectifyMap` (no rotation, same K,
  `CV_32FC1`) and samples with `cv::remap` through fixed-point maps (`convertMaps` to `CV_16SC2`), as a live
  undistorter does. Colour and grey are bilinear with 0 outside; 16-bit depth is nearest.
- Signed distance: the distance to an outline (an ellipse with a notch), negative inside and zero on the edge
  between pixels; Ravl2's `signedDistance()` against two exact `cv::distanceTransform` calls (`DIST_L2`,
  `DIST_MASK_PRECISE`), one for each side.

Agreement, on both machines below: the map equals OpenCV's (worst 0 at 1280 x 720, 6e-5 px at 1920 x 1080);
nearest depth equals OpenCV's at every pixel; bilinear grey differs by one level on about 2.5% of pixels, because
OpenCV samples at 1/32 pixel and Ravl2 at 1/2048; signed distances are identical.

### x86-64: dragon

2026-12-23 at `74dc0e4`: AMD Ryzen 9 7950X, GCC 13.3, Release (`-O3`, LTO), no `-march` (AVX2 is chosen at run
time), OpenCV 4.6 from Ubuntu; machine otherwise idle, two runs. Time per call, best of five runs:

| Image | Ravl2 | OpenCV | Ratio |
|---|---|---|---|
| Undistort 1280 x 720, RGB8 | 2.53 ms | 2.41 ms | 1.05 |
| Undistort 1280 x 720, grey | 1.66 ms | 1.59 ms | 1.05 |
| Undistort 1280 x 720, 16-bit depth (nearest) | 0.64 ms | 0.58 ms | 1.10 |
| Undistort 1920 x 1080, RGB8 | 6.0 ms | 5.7 to 6.3 ms | 0.96 to 1.05 |
| Undistort 1920 x 1080, grey | 3.8 ms | 3.6 to 3.9 ms | 0.97 to 1.06 |
| Undistort 1920 x 1080, 16-bit depth (nearest) | 1.6 ms | 1.33 ms | 1.2 |
| Signed distance 400 x 400 | 1.67 ms | 1.40 ms | 1.2 |
| Signed distance 1280 x 720 | 9.9 ms | 8.5 ms | 1.16 |

Making the undistortion map and its table takes 11 ms at 1280 x 720 and 23 ms at 1920 x 1080, once.

Without AVX2 (SSE2 only), undistorting colour took 1.3 to 1.8 times OpenCV's time (measured under load).

### ARM: EnkiVision Mac

2026-12-23 at `e8652b7`: M1 Max (MacBookPro18,2), Apple clang 21, `-O3`, OpenCV 5.1 from Homebrew, with KleidiCV
and carotene as its HAL (not checked which calls use them). An earlier form of this benchmark (a radial map of its
own in place of `undistortMap()`, no distance transform; the same sampling), four runs alike:

| Image | Ravl2 | OpenCV | Ratio |
|---|---|---|---|
| Undistort 1280 x 720, RGB8 | 2.55 ms | 4.46 ms | 0.57 |
| Undistort 1280 x 720, grey | 1.82 ms | 1.41 ms | 1.28 |
| Undistort 1280 x 720, 16-bit depth (nearest) | 0.97 ms | 0.32 ms | 3.0 |
| Undistort 1920 x 1080, RGB8 | 5.68 ms | 10.1 ms | 0.56 |
| Undistort 1920 x 1080, grey | 4.02 ms | 3.20 ms | 1.26 |
| Undistort 1920 x 1080, 16-bit depth (nearest) | 2.18 ms | 0.75 ms | 2.9 |

The byte-for-byte test of Remap's fast paths against the plain per-pixel code passes there too, in Release and
under ASan and UBSan. Colour and depth together (EnkiVision's use) take less time than OpenCV's; one-channel images
are slower, probably as OpenCV's HAL has hand-written NEON for them. Not yet measured: an Orin, phones.

### How remap is fast and the same everywhere

The 8-bit bilinear path and the nearest path work a block of pixels at a time: the source pixels are gathered
(3-byte pixels as whole words), then blended in a loop the compiler vectorises, in integers only (fractions of
1/2048 pixel, exact in 32 bits). So every build and instruction set gives the same bytes; `test/test_remap.cc`
checks each path against the plain code. Precision rather than byte identity costs the speed that remains:
OpenCV's 1/32 pixel fits 16-bit lanes, twice as many to a vector, and its maps take 4 bytes a pixel against our
table's 12, which matters most for nearest sampling.
