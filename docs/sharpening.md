# Production Non-destructive Sharpening v1

Sharpening belongs to each committed Variant and operates on the native-resolution composition after negative conversion, tonal and color edits, crop, straightening, quarter-turn rotation and [Noise Reduction v1](noise-reduction.md). It precedes histogram measurement, area downsampling, monitor or destination conversion and JPEG encoding. Source interpretation, camera processing, original files and Source Thumbnail v1 retain their existing semantics.

## Controls and persistence

Amount uses integer percent from 0 to 200, radius uses integer tenths of a native pixel from 5 to 30, and threshold uses integer thousandths of linear luminance from 0 to 20. The defaults are 0%, σ=1.0 and T=0.003. Darkroom provides three accessible sliders and numerical controls, with Reset Sharpening restoring all three defaults independently of other edits.

Schema 28 transactionally adds `sharpen_amount_v1`, `sharpen_radius_v1` and `sharpen_threshold_v1` to `photo_variants` with checked integer domains and neutral defaults. The component and its semantic version 1 are independent of historic recipe versions 1–4. An amount of zero bypasses the operator, preserving historic replay, even when its saved radius and threshold differ from defaults. Exact recipe equality, history entries and reviewed batch targets include all three parameters. Edited-thumbnail fingerprints append the operator version and all three values only for nonzero amount; dormant differences reuse the existing rendered-output key. Virtual copies inherit exact settings. Nonzero sharpening requires managed ROMM source interpretation. Historical encoded-color interpretations retain their existing replay and the sharpening controls are disabled for them.

## Mathematical and storage contract

Pin the [qualified Gaussian, threshold, smooth 3×3 halo envelope and bounded chromaticity equations](sharpening-qualification.md#recommended-mathematics-for-review). The production wrapper in `src/imaging/sharpening.hpp` fixes the smooth five-percent envelope and bounded chromaticity reconstruction. The coefficients are discrete normalized double Gaussian weights with support `ceil(3σ)`, or integer `(3*radiusTenths+9)/10`. Reflection excludes repeated outer samples and correctly handles a one-pixel dimension. Luminance uses the pinned ROMM RGB D50 row. The threshold subtracts an absolute linear difference before amount scaling. Signed and above-unity values remain valid. Finite output is converted to float once; invalid input/output is rejected. No global clipping or unqualified alternative operator is introduced.

The existing `renderWorkingPhoto` traversal supplies a complete edited, geometrically transformed composition row to a rolling ring of at most 19 RGB, luminance and horizontally blurred rows (each RGB sample is 12 bytes, two doubles add 16 bytes). Vertical evaluation emits one row, enforcing the original 3×3 luminance envelope. The existing downsampler, histogram and ICC sinks consume only complete filtered rows; the ring never retains a second full-frame raster. Dimension checks cap width and height at 16,384 and total samples at 48 million, bounding the ring plus output to under 9 MiB. Existing canonical RAW/JPEG admission and output allowances remain in place. Actual cancellation checks occur before row reads and emission and existing geometry strips retain cancellation. A partial or superseded result is discarded.

Native inspection expands the requested integer composition rectangle by support R on each side, clips the expanded region to the actual committed composition and renders the exact same operator. The requested pixels are then selected from the display result. The 3×3 envelope lies within R, so no artificial viewport or tile boundary affects any returned pixel. Straightened regions use the existing geometry source mapping; crop and quarter-turn region mapping preserves the same source selections as complete composition traversal. No source reloading or development solely for inspection or parameter adjustment is necessary.

## Interactive and workflow behavior

At eligible 100% inspection, [native-region preview](native-preview.md) provides exact centre-first draft delivery. The committed render remains independent and owns the histogram and export authority.

Fit sliders use the existing 15 ms coalesced tonal-draft mechanism. A nonzero sharpening draft evaluates native composition neighborhoods in the same worker, then downsamples to the existing 320-pixel draft display. This avoids an unqualified scaled-radius approximation but can take significantly more than the provisional 100 ms target. Older pending results are rejected, and on release the worker is interrupted and the committed recipe is rendered. Fit drafts do not authorize native inspection or export and preserve the committed histogram. Straightening preparation uses an unsharpened base, and applies sharpening only after the committed geometry is evaluated. Existing reduced non-sharpened tonal drafts remain unchanged.

The same row traversal supplies authoritative preview, histogram, native/resized individual and batch JPEG export and default-Variant edited thumbnails. Comparison Before disables the Amount while keeping geometry, the film-negative conversion and dormant sharpening parameters. Clipboard semantic version 2 adds all three controls as a single explicitly selectable component; compatibility and atomic batch review are unchanged. Undo/Redo includes exact sharpening snapshots through the established Variant history transactions. Source and stale-result checks, fallback thumbnails, output ICC and authorization retain their existing rules. Both RAW thumbnail experiments remain qualification-only.

## Qualification

The independent reference and photographic candidate harness remain available. The production check runs `afterimage-qt-shell-test --sharpen-production-check -platform offscreen`; production real-file study uses `--sharpen-study <source> <existing-output-directory> <photo|geometry|ektar|double-x|superia|bw> production`. The latter records native region output, complete user-visible draft and commit paint, native inspection coverage, source loader counts and process memory.

### Numerical and workflow results

All admitted production native-region PNGs generated at 200%, σ=2.0 and T=0.003 matched the corresponding independently generated full-composition qualification PNGs byte for byte. This covers seven Windows x64 sources and five x86 sources, including ordinary digital JPEG, Nikon D40 RAW, D40 cropped/straightened/rotated RAW, Ektar color-negative JPEG and Double-X B&W-negative JPEG. Superia color-negative RAW and B&W RAW were admitted on x64 only; x86 returned the existing `RawStatus::TooLarge` before sharpening. All original source digests remained unchanged. Fixture provenance, independent photographic assessment and qualification settings remain in the [algorithm report](sharpening-qualification.md).

The production regression uses a synthetic asymmetric 61×47 JPEG and checks the committed native working pixels against independent direct 2D convolution, histogram bins, exact region equality at interior and both corners, a one-pixel-wide crop under rotation, area-downsampled edited thumbnails, comparison baseline, exact small draft, and individual/batch JPEG file equality at equal quality. The Qt interaction exercises numerical control synchronization, draft isolation and export/inspection restrictions, commit, native inspection, reset and no extra source loading. The existing negative and comparison lifecycle tests now exercise an active sharpening recipe. Backend tests cover the production wrapper's reference accuracy, output cancellation, exact dormant bypass, migration from schema 27, invalid persisted ranges, virtual-copy inheritance, reopening, grouped clipboard and stale dormant-parameter batch rejection, and undo/redo. Maximum independent synthetic error measured on Windows was approximately 2.22e-16. The existing tests retain signed/HDR, local halo, noise and chromaticity qualification.

### Windows production user-visible study

All measurements below used the existing real fixtures and full native operator, ten completed slider updates per admitted case, Qt offscreen paint forced after delivery, serial execution on the host with two logical CPUs, no concurrent regressions. The p95 is the nearest-rank sample (the maximum for N=10). This measures completed application widget repaint, independent of physical display/compositor latency. Initial measurements include source verification/development and preview preparation. Commit starts after an actual in-flight draft is superseded. Native inspection time includes the display worker and complete visible coverage, not merely queue submission. Peak memory is process peak working set and peak commit, including source preparation, GUI and Qt.

| Windows x64 Release | Initial paint ms | Draft median / p95 ms | Commit ms | Native inspection ms | Peak working set / commit MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| Digital JPEG | 1151 | 821 / 915 | 977 | 157 | 72.77 / 53.95 |
| Nikon D40 RAW | 4185 | 1998 / 3784 | 2295 | 143 | 175.17 / 157.06 |
| D40 crop/straighten/rotate | 3094 | 643 / 702 | 824 | 132 | 178.07 / 159.64 |
| Ektar JPEG negative | 1869 | 1175 / 1257 | 1406 | 205 | 154.83 / 143.18 |
| Double-X JPEG negative | 1052 | 293 / 403 | 499 | 15 | 131.93 / 120.45 |
| Superia RAW negative | 18165 | 5463 / 8215 | 4903 | 203 | 575.21 / 556.97 |
| B&W RAW negative | 6224 | 1830 / 3033 | 2453 | 150 | 308.97 / 290.08 |

| Windows x86 Release | Initial paint ms | Draft median / p95 ms | Commit ms | Native inspection ms | Peak working set / commit MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| Digital JPEG | 3475 | 2267 / 5036 | 2083 | 386 | 70.13 / 59.75 |
| Nikon D40 RAW | 14318 | 4463 / 6669 | 5914 | 331 | 172.16 / 155.17 |
| D40 crop/straighten/rotate | 4683 | 1191 / 1867 | 2486 | 216 | 175.10 / 158.01 |
| Ektar JPEG negative | 3147 | 4394 / 10857 | 7075 | 560 | 151.98 / 142.17 |
| Double-X JPEG negative | 2255 | 619 / 734 | 818 | 17 | 129.11 / 120.24 |
| Superia RAW negative | Admission rejected | — | — | — | 42.25 / 30.39 |
| B&W RAW negative | Admission rejected | — | — | — | 29.25 / 17.29 |

The ten-sample provisional 100 ms p95 target was missed on all real workloads. The small synthetic GUI fixture measured a single draft paint in 25.68 ms, a committed paint in 30.61 ms and native inspection in 5.26 ms during the initial x64 focused run. All admitted real tests reached 100% requested native inspection coverage after pixel delivery, and recorded zero additional source-loader requests during the changes, cancellation and native inspection. The in-flight draft was superseded without publishing an incorrect recipe; the subsequent committed output was authorized. Each production study retains its PNG and an actual offscreen native-inspection window capture under ignored `out/sharpening-production-v1/`. Source digests match their originals. Host scheduling load varied particularly on the x86 runs, so these are observed response distributions, not direct architecture speed ratios.

The separate procedural 6000×4000 maximum-radius smooth workload repeated the qualified operator in isolation. Windows x64 operator-only time was 3666.94 ms (4064.57 ms total); x86 was 7876.53 ms (9015.23 ms total). Accounted scratch was 3265672 bytes x64 and 3264912 bytes x86. Peak working set increased from 14.44 to 17.69 MiB and 13.73 to 16.97 MiB respectively; process peak commit ended at 6.43 and 6.26 MiB. These process peaks include runtime overhead and confirm that sharpening storage scales with width and kernel support, independent of the composition's height once the row ring fills. Earlier per-real-source operator-only numbers are preserved in the qualification report, whereas the tables above measure the complete application. The principal limitation is complete native traversal latency, especially for large negatives; no lower-quality sharpening approximation is substituted. Further preview work requires separate review.

### Compatibility

Ubuntu 24.04 GCC Release built successfully and passed all 40 focused tests plus the production sharpening, Before-and-After and negative-conversion Qt checks. Its independent synthetic maximum error was 2.22153e-16. The real D40 native-region PNG matched both Windows outputs and the qualified full-composition PNG, SHA-256 `8d34757473b9e548b97b2210036eab3a220388426c63660348cbbbb9eb7e2e19`. The Ubuntu D40 study observed 5506 ms initial paint, 2120/3448 ms median/p95 draft paint over ten samples, 2921 ms committed paint following supersession and 213 ms complete native inspection with 100% coverage. Peak working set was 211.42 MiB and no additional source loads were requested. The Ubuntu VM uses one virtual CPU, so its timings are reported separately.

Windows 11 x64 Release passed 254/254 tests in 581.40 s and x86 Release passed 254/254 in 504.60 s. Windows Debug, Ubuntu Debug, the entire Ubuntu Release suite and Windows 7 SP1 were deferred under standard validation. The only initial compiler failure was a Qt macro name collision in the moved qualification header, corrected before the passing focused and complete builds. No test timeout settings, dependency pins or canonical source memory limits changed. No packages or release version were changed.

The offscreen Windows study captured the native image and histogram successfully, but platform font rendering was absent in the full-window captures. The native ROI PNGs preserve actual photograph pixels for visual comparison; the automated Qt checks exercise the accessible controls and their numerical values independently of screenshot font availability.
