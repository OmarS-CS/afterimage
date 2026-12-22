# Reduced-resolution RAW thumbnail qualification

LibRaw 0.22.3 half-size processing missed the agreed thumbnail quality gates in both CFA families. The candidate is available through the qualification runner. Library thumbnails, authoritative previews, and export continue through their existing paths. The candidate publishes no Library cache entries, so there is no edited-thumbnail render version or source interpretation version change.

## Candidate

The adapter sets `half_size` before opening and unpacking. It admits unsigned 16-bit, square-pixel three-color Bayer and X-Trans mosaics with valid active-area bounds, color calibration, and white balance. Afterimage applies its existing black/white normalization, camera gains and headroom-preserving quantization to the unpacked mosaic. LibRaw then packs the half-size image and runs its half-size preparation. Bayer averages both green phases and mirrors the nearest matching phase at an odd active edge. X-Trans uses the pinned LibRaw phase-based interpolation for red and blue in the all-green cells. Half-size packing retains a single value per channel slot within a 2 × 2 cell. It can lose information where multiple samples compete for the same slot. Afterimage applies the camera matrix, Bradford adaptation, ROMM conversion and orientation. The existing edit evaluator and area downsampler run in that order, followed by the pinned sRGB2014 transform.

LibRaw retains a full-resolution one-channel sensor mosaic for these decoders and may allocate codec scratch, including CRX planes. Only the packed image and working ROMM raster are reduced to roughly one-quarter of the full pixel count. The candidate estimate includes encoded bytes, a full mosaic plus pitch allowance, the larger of decoder scratch or packed image plus reduced ROMM, and 96 MiB of process reserve. It uses a 384 MiB admission ceiling on both architectures and a 192 MiB LibRaw unpacking limit. It checks geometry again after unpacking. Full-color, monochrome, unsupported packed storage, rotated Fuji layouts, and compressed Phase One data are outside this prototype. Older cameras are evaluated through the same RAW-native interpretation when they meet its prerequisites, with no change to the separate legacy rendition path. [LibRaw image-size API](https://www.libraw.org/docs/API-datastruct-eng.html) · [LibRaw 0.22.3 X-Trans fixes](https://www.libraw.org/news/libraw-0-22-3-release)

## Agreement

The reference is generated directly from the full native raster and the same saved-recipe settings for each sample. The four recipes use +1 EV, −1.5 EV, +1.5 EV with RGB gains and a nonlinear curve, and legacy version 2 exposure. Metrics use final sRGB code values. MAE and p99 pool RGB channel samples. Bias is the largest absolute per-channel signed mean. SSIM averages per-channel 11 × 11 Gaussian local windows over their valid centers, using sigma 1.5. The gates are MAE ≤ 1, p99 ≤ 4, SSIM ≥ 0.995, and bias ≤ 0.5.

The table gives the worst value of each metric across the four recipes. All 36 output pairs had the same dimensions. The rotated synthetic Bayer target also exercised asymmetric geometry, repeated and diagonal details, saturated patches, shadows, and above-white levels.

| Fixture | CFA | Recipes passing | MAE | p99 | SSIM | Bias |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Canon 350D | Bayer | 4/4 | 0.531 | 4 | 0.998430 | 0.141 |
| Canon M50 | Bayer | 4/4 | 0.284 | 1 | 0.998697 | 0.170 |
| Canon SX100 IS | Bayer | 1/4 | 2.055 | 8 | 0.993129 | 3.379 |
| Fujifilm X-T1 | X-Trans | 3/4 | 0.717 | 5 | 0.998878 | 0.146 |
| Leica M9 | Bayer | 4/4 | 0.290 | 2 | 0.997547 | 0.233 |
| Minolta DiMAGE A2 | Bayer | 4/4 | 0.534 | 4 | 0.998638 | 0.082 |
| Nikon D40 | Bayer | 3/4 | 0.653 | 6 | 0.997924 | 0.109 |
| Sony A6000 | Bayer | 4/4 | 0.536 | 3 | 0.999211 | 0.068 |
| Rotated artificial target | Bayer | 0/4 | 2.618 | 65 | 0.932290 | 2.787 |

In side-by-side review at 128 pixels, the artificial target showed altered fine lines and colored edges in the half-size image. The strongly edited SX100 image also showed a tint difference in dark surfaces. Differences on the edited D40 and X-T1 were mainly in fine branches and high-contrast detail. The X-T1 missed p99 under the combined WB, exposure and curve edit even though its overall SSIM remained high. The positive M50 results apply to this sample and do not qualify a Bayer-wide renderer.

All 36 half-size PNGs had identical SHA-256 digests on Windows x64 and x86 Release. The four synthetic PNGs also matched byte for byte on Ubuntu x64 GCC Release. The automated synthetic case separately checks repeat output, orientation, source digest, camera balance, cancellation, and memory admission.

## Measurement method

Run `afterimage-qt-shell-test -platform offscreen --qualify-half-size <source-or-synthetic> <existing-output-directory> full` and repeat with `half`. Run each mode in a fresh process to capture a separate working-set high-water mark. The runner checks source hashes and writes the four rendered PNGs. Use `--compare-half-size <full.png> <half.png>` to reproduce the metrics. The source stage covers the read, development and source hashing. The rendered thumbnail stage covers edits, area sampling, ICC output and quantization. PNG byte counts include the pinned ICC profile.

The following Windows Release timings cover source plus thumbnail rendering for +1 EV, before the diagnostic PNG write. Peak is process working set including Qt setup. The synthetic JPEG retains the established JPEG pipeline and has no half-size RAW comparison.

| Sample | x64 reference time / peak | x64 half-size time / peak | x86 half-size time / peak | Reference / half-size PNG |
| --- | ---: | ---: | ---: | ---: |
| Nikon D40 | 1,606 ms / 150 MiB | 528 ms / 62 MiB | 855 ms / 61 MiB | 19,366 / 19,394 B |
| Canon M50 | 7,056 ms / 546 MiB | 1,955 ms / 200 MiB | 2,764 ms / 199 MiB | 15,932 / 15,942 B |
| Fujifilm X-T1 | 14,579 ms / 390 MiB | 1,174 ms / 157 MiB | 1,709 ms / 156 MiB | 22,918 / 22,970 B |

On x86, the M50 candidate used a 20.0 MiB encoded buffer and a 280.7 MiB admission estimate. The release process peaked at 199 MiB, below both the 256 MiB target and 384 MiB ceiling. Its source stage spent 586 ms unpacking, 1,521 ms normalizing and packing, and 364 ms on the reduced ROMM conversion and orientation. The reference orients a 6,024 × 4,020 float raster. The candidate orients a 3,012 × 2,010 raster, avoids full-size AHD scratch, and retains LibRaw's full-resolution mosaic. On x86 the X-T1 unpack, pack, and ROMM stages were approximately 58, 1,198, and 102 ms. The D40 stages were 240, 439, and 88 ms.

The x86 full reference rejected the M50 and X-T1 before unpacking with its existing size guard. It rendered the D40 at a 149 MiB peak in 6.60 s during concurrent test activity. The timing is not used to estimate x86 speedup. The same concurrent pass rendered the pilot's representative 12 MP edited JPEG in 14.06 s with a 99 MiB peak and a 3,991-byte PNG. The earlier isolated Release pilot measured 3.04 s on x64 and 4.54 s on x86 for that JPEG. [JPEG pilot measurements](edited-thumbnail-pilot.md#measurements)

## Fallback latency

The offscreen rapid-scroll fixture uses 39 Photos and five viewport positions. Run `afterimage-qt-shell-test -platform offscreen --measure-fallback-latency` to measure from a visible paint requesting the source tile through the first paint with usable pixels. The cold pass generates source PNGs with empty memory and disk caches. The warm pass preloads verified PNGs on disk and starts with an empty memory cache. Only cells that became ready while visible were sampled.

| Windows Release run | Fallback | Samples | Median | p95 | Target |
| --- | --- | ---: | ---: | ---: | ---: |
| x86 standalone | Warm disk | 15 | 11 ms | 20 ms | 250 ms |
| x86 standalone | Cold generation | 14 | 139 ms | 266 ms | 500 ms |
| x64 standalone | Warm disk | 14 | 14 ms | 33 ms | 250 ms |
| x64 standalone | Cold generation | 14 | 161 ms | 299 ms | 500 ms |
| x64 during regression suite | Warm disk | 14 | 201 ms | 391 ms | 250 ms |
| x64 during regression suite | Cold generation | 14 | 359 ms | 3,828 ms | 500 ms |

The previously reported multi-second result measured from the first scroll command through the last fallback, including several viewport moves and layout. The x64 regression-load result demonstrates that the tail can also exceed the target on the narrower visible-paint interval. The source worker has its own queue and runs independently of the edited worker. Inspection found that a source miss waits for PNG validation and publication before handing pixels back to the Grid. The measurement does not isolate that work from queue delay, decode, paint, or competing test I/O. A scheduling follow-up should separate those intervals and evaluate publishing decoded pixels before disposable cache writes. This phase leaves production scheduling as it was.

See the [build and runtime validation](testing.md#reduced-raw-thumbnail-qualification) for the supported platform coverage.

## Follow-up

The Bayer feasibility study retained full-frame AHD and consumed its oriented working-space output a scanline at a time. It also measured the source fallback independently. [Bounded-memory RAW feasibility](bounded-raw-thumbnail-feasibility.md)
