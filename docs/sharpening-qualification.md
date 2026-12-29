# Qualification record

Production integration was subsequently approved. See [Sharpening v1](sharpening.md) for the implemented operator and production validation. This document preserves the original qualification evidence.

# Non-destructive Sharpening v1 — algorithm qualification

This phase qualifies an isolated test-only operator in `tests/imaging/sharpening_candidate.hpp`, an independent direct two-dimensional reference in `tests/imaging/sharpening_reference.hpp`, and tests and the existing Qt test executable's opt-in `--sharpen-study` command. The application, saved recipes, source interpretation, caches, catalog, editing UI and distribution version remain unchanged.

## Recommended mathematics for review

The leading candidate is Gaussian unsharp masking of signed linear ROMM RGB luminance, with a smooth composition-local halo envelope and bounded chromaticity reconstruction. Use the pinned D50 luminance row `(0.28807112822929337, 0.7118432178101014, 0.00008565396060525903)`. For a working pixel `p`, `Y = dot(p, coefficients)`. Those coefficients sum to one, so adding a common RGB delta changes luminance by the delta.

| Parameter | Proposed representation | Default and qualified range |
| --- | --- | --- |
| Amount | Integer percent | 0 identity, 0–200; example moderate 100 |
| Radius | Integer tenths of a native composition pixel, Gaussian standard deviation (σ) | 10 = 1.0 px, 5–30 = 0.5–3.0 px |
| Threshold | Integer thousandths of linear ROMM luminance | 3 = 0.003, 0–20 = 0.000–0.020 |

The Gaussian support is `R = ceil(3σ) = (3*sigmaTenths + 9)/10` with integer arithmetic. Discrete symmetric weights are `w[k] = exp(-k²/(2σ²)) / Σ exp(-j²/(2σ²))` for `k,j = -R…R`; horizontal then vertical convolution uses double accumulation and no intermediate float rounding. Reflect sample coordinates without repeating the outermost pixel (`-1 → 1`, `N → N−2`), with dimension one always mapping to index zero. Repeat reflection for tiny dimensions. The domain is the committed composition after crop, straightening and quarter-turn rotation. The kernel never reads excluded source pixels.

Let `B` be the blurred luminance, `d = Y − B`, threshold `T`, and amount fraction `a = amountPercent/100`. Soft thresholding is `D = a sign(d) max(|d|−T,0)`. The threshold is an absolute linear-light difference, with no relative exposure normalization, noise estimation or color masks. A zero amount bypasses all kernel, luminance and reconstruction logic and forwards exact input samples.

The unrestricted baseline uses `Y' = Y + D`. The first bounded candidate clamps `Y'` to `[L−0.05(H−L), H+0.05(H−L)]`, where `L,H` are the min/max of the original reflected 3×3 luminance neighborhood. This hard limit suppresses pronounced halos but creates a plateau in the response at the bound. Strong settings produced coarse, flattened foliage texture in the real Superia study. The smooth candidate keeps the same envelope, with `M = 0.05(H−L)` and the directional available excursion `C = H−Y+M` for positive `D`, `Y−L+M` for negative `D`. For nonzero `D` and positive `C`:

`Dsoft = C D / sqrt(C² + D²)`

For zero `D` or zero available excursion, use zero detail. The resulting luminance `Y' = Y + Dsoft` is continuous, approaches the local envelope asymptotically and has unit slope for infinitesimal detail before that compression. Flat neighborhoods permit no new halo. Signed and over-unity luminance remain valid; the envelope is local, so it imposes no global `[0,1]` bound. All three candidates remain available for qualification.

Additive reconstruction writes `p + (Y'−Y)` to each channel, retaining chromatic deviation about the neutral axis but altering chromatic ratios. The bounded reconstruction uses `g = clamp(Y'/Y,0.5,2.0)` when `Y > 1e-6` and `Y' > 0`, otherwise `g = 1`. Output `p' = g p + (Y'−gY)` in double, then convert once to float. When the gain is unbounded by its limits the ratios are preserved. Otherwise a common residual retains target luminance while limiting chroma gain. Signed, neutral, near-zero and above-unity inputs remain representable. A nonzero adjustment rejects nonfinite input or a result outside finite float representation, and the qualification discards the incomplete stream. No intermediate RGB is globally clipped. These working-space properties do not imply destination gamut safety or perceptual hue invariance.

Recommend fixed smooth halo and bounded chromaticity semantics for production review, with zero amount at default and moderate settings as the first nonzero example. The full adjustment range remains subject to user control; high amounts visibly emphasize grain and can make texture coarse even with the smooth envelope. This is an ordinary sharpening tool, without a noise-reduction model.

## Numerical qualification

The independent long-double reference computes the full discrete two-dimensional Gaussian on complete small image domains using its own reflection and output equations. The test tolerance was set before qualification to `3e-6 * max(1,abs(reference))` per working float channel. The real-file harness also extracts a complete, separately defined 97×83 native composition crop for independent direct convolution. This local reference does not treat the display ROI as the full-image domain. Full photographic filtering traverses all composition rows and extracts only the requested native display pixels afterward.

The deterministic cases include 1-pixel axes, 2×3, 7×5 and 31×23 images, four radii spanning 0.5–3.0 pixels, all halo/reconstruction combinations, signed and HDR patches, strong saturated and mixed-sign values, bit-identical repeated output, zero-amount bypass including NaN and signed zero, flat fields, invalid parameters and samples, step edges, impulses, fine lines, periodic detail, seeded noise, cancellation and exact region extraction from full-composition results. A separately cropped domain produces different legitimate boundary pixels. Cancel after three delivered rows returns incomplete status, and a restarted stream reproduces the reference without carrying cancelled state.

The Windows x64 focused run passed all five tests. Maximum direct-reference absolute working-channel error was `2.22e-16`. Real photographic reference comparisons are qualified against the same tolerance; MSVC long double is double precision. The tests distinguish numerical equivalence to the declared operator from photographic quality.

| Synthetic measure | Unrestricted / original | Hard local | Smooth local |
| --- | ---: | ---: | ---: |
| Step overshoot and undershoot (0.2 ↔ 0.8, 200%, σ=2, T=0) | 0.480195 each | 0.030000 each | 0.0299416 each |
| Impulse peak (base 0.2, input peak 1.2, 200%, σ=1, T=0) | 2.88152 | 1.25000 | Within the same local envelope |
| Periodic luminance RMS gain (100%, σ=1, T=0) | 1.0 original | 1.14467 | 1.12730 |
| Small deterministic noise RMS (200%, σ=1) | 0.00463117 original | 0.00644028 at T=0; 0.00476199 at T=0.006 | 0.00474997 at T=0.006 |

The noise example shows a roughly 39% increase with zero threshold under the hard envelope, versus 2.6% above original RMS with a 0.006 threshold and smooth envelope. Large film grain remains above the threshold and is sharpened with real detail.

## Composition and bounded memory

The candidate takes a sequential row reader and sink. Only `min(H,2R+1)` rows of original RGB (12 bytes/pixel) and horizontal luminance plus blur (two doubles, 16 bytes/pixel) are retained, plus one output row, coefficients, and a pointer table. The ring reads each real composition row once, preserves enough neighboring rows for both convolution and halo envelope, and emits rows in order. It checks cancellation before loading rows, before output evaluation and before delivering a row. The zero-amount path needs a single unmodified row. No full-frame float intermediate or image pyramid is introduced by the candidate. A future consumer must discard incomplete output.

For 6000×4000 at σ=3, the 19-row ring plus output required 3,265,672 accounted bytes on Windows x64. The synthetic study generates source rows without a full-frame input, records actual process memory before and after execution, and times the operator separately from procedural source and metrics sink. The hard candidate initially took 4257.54 ms operator-only and raised peak working set from 14.40 to 17.68 MiB, peak commit from 3.27 to 6.41 MiB. The smooth candidate took 5119.07 ms on a separate run, raised peak working set from 14.46 to 17.69 MiB and peak commit from 3.30 to 6.43 MiB. These single runs use two logical CPUs and are subject to host scheduling variation. Scratch bytes exclude input/output ownership and allocator metadata; actual process counters include the runtime.

For ordinary image geometry, the photographic adapter requests complete composition rows using the verified decoded source, production input ICC conversion and `ScanlineEdits`, so no full-frame edited RGB allocation is added. The nonzero straightening case deliberately uses a small native `renderManagedPhoto` canonical composition as the harness input. Its 939×1315 working raster accounts for 14,817,420 bytes, separate from sharpening scratch, and exercises the existing geometry pipeline. This is a study input materialization, not a proposed full-frame sharpening intermediate. The study retains only the native 512×384 output ROI for each PNG and reads every full-composition row for metrics.

## Photographic fixtures and visual evidence

The fixtures are the existing NASA Eileen Collins portrait JPEG (`digital.jpg`, SHA-256 `2b22a5f5ccd32722d736aa6826ecbfa99bd16b1c71bca543bbe5051b93314bb8`) and the established Nikon D40 RAW (`camera.nef`, SHA-256 `44e88bc77b7a531b22647bcd07b9393c4568062e8f0906d3bbdecb42fbe29e03`). The four converted color and monochrome negatives use the exact documented [film-negative fixtures, licenses and endpoints](film-negative-qualification.md#photographic-fixtures). [NASA portrait and source context](saturation-vibrance.md) · [RAW corpus](raw-support.md).

The digital workload uses 0.3 EV exposure, rendered gains (1.040,1.000,0.970), Highlights −12, Shadows +15, Saturation +8 and Vibrance +6. The geometry case uses a centered 1400×1000 crop, +2.50° straightening and 90° clockwise user rotation. Negative samples use persisted-model mathematics in a temporary local recipe and the previously qualified explicit patches, crops and density endpoints. The source is verified by SHA-256 before and after every study, using the admitted canonical source rather than a substitute proxy. No photographic files are committed.

Representative native-pixel outputs are under `out/sharpening-v1/`. The `x64` directories record the hard/unrestricted/additive investigation, `x64-soft` the smooth comparison and threshold range, and `x86` the common corpus. The study emits pinned-sRGB PNG crops of exactly the same coordinates. The PNGs are visually assessed locally at native-pixel scale. The real fixtures lack independent known sharp reference photographs; the visual judgments are qualitative and separate from numerical reference checks.

The D40 roof tiles, branches and window edges gain visible definition at moderate settings. Unrestricted strong edges show obvious light/dark halos, while the smooth limiter reduces those halos and avoids the hard limiter's abrupt texture plateaus. Strong settings can still make fine foliage and roof edges look coarse. The NASA suit fabric and collar remain recognizably orange with bounded chromaticity; additive strong reconstruction makes some saturated fine texture more chalky. Ektar architectural detail becomes clearer, with noticeable grain increase at strong settings. Double-X's dominant grain increases even with threshold 0.020. Superia's shadow chroma noise persists and strong positive sharpening produces a coarse foliage texture; a 0.020 threshold reduces the low-detail activation substantially, while existing chroma noise remains. B&W RAW retains neutral output. Moderate amount or identity is preferable for severely noisy negatives. These judgments support a conservative default of zero and explicit controls rather than applying sharpening automatically.

## Proposed integration boundary

Production approval should fix a versioned optional Variant-owned operator after all committed geometry, before histogram evaluation, destination conversion and any output resize. Identity must preserve every historical recipe, including encoded compatibility paths, exact working pixels and compatible cache fingerprints. Nonzero sharpening should be admitted only for the qualified linear ROMM paths until a separate historical-encoded interpretation policy is approved.

Refactor only the required canonical composition row traversal to feed the bounded processor and then the existing histogram/area sampler/destination path. Native preview and native export must share this operator and native composition geometry. Native inspection of a partial viewport needs the full composition neighborhood, including a radius-R halo of source-composition pixels on each side (halo envelope radius one is already covered); reflect only at true composition boundaries. Do not expand a viewport in display space. Reuse deterministic geometry mapping and retain existing memory admission plus explicit checked ring/row estimates. This phase does not qualify a production incremental straightened-region reader. A reduced interactive preview would require separate approximation qualification and its existing explicit non-authoritative status. Committed preview/export must wait for completed native work and reject cancellation/stale results.

Edited default-Variant thumbnails must apply the same native operator before area downsampling, incorporate its nonzero parameters and semantic version into cache identity, and preserve Source Thumbnail v1 and established unsupported-source fallback. Both comparison sides retain negative conversion and geometry; a proposed Before baseline also disables the user sharpening operator. Add sharpening as an explicitly selectable committed clipboard component after approval, using existing compatibility and atomic batch rules. Undo/Redo history should store the exact versioned recipe snapshot and continue using its established transaction and budget behavior. No persistent history or output-specific sharpening is required. Production integration requires separate architectural review, including region parity, historical identity, memory safety, responsiveness and original-file preservation.

## Windows x64 photographic measurements

Single-run measurements for the smooth candidate, with moderate 100%, σ=1.0, threshold 0.003 and strong 200%, σ=2.0, threshold 0.003. Operator time excludes row generation, metric collection and source development. Process peak memory includes source decoding, Qt and the study harness, so it is distinct from sharpening scratch.

| Fixture | Native composition | Decode ms | Moderate / strong operator ms | Strong complete traversal ms | Strong scratch bytes | Peak working set / commit MiB |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Digital JPEG | 1023×1280 | 42 | 159 / 141 | 618 | 385792 | 55.44 / 42.56 |
| Nikon D40 RAW | 3039×2014 | 1947 | 1331 / 1034 | 2066 | 1143808 | 153.56 / 141.16 |
| D40 crop/straighten/rotate | 939×1315 | 1757 | 121 / 140 | 197 | 354208 | 153.53 / 141.13 |
| Ektar JPEG negative | 1760×1150 | 418 | 255 / 280 | 1361 | 662904 | 135.22 / 122.56 |
| Double-X JPEG negative | 740×520 | 597 | 42 / 65 | 343 | 279384 | 113.32 / 100.54 |
| Superia RAW negative | 4550×3000 | 6742 | 1326 / 1484 | 3202 | 1711944 | 552.45 / 540.79 |
| B&W RAW negative | 3300×2180 | 4233 | 738 / 828 | 1336 | 1241944 | 286.41 / 274.27 |

The D40 geometry preparation separately took 679 ms. All seven independent 97×83 comparisons had zero measured working-channel error in the smooth x64 studies. The independent reference took 10.2–17.2 ms and rolling convolution 1.19–1.98 ms for those small complete domains. The D40 unrestricted strong local overshoot/undershoot were 0.699642/0.966999; hard limiting reduced these to 0.0365724/0.0380335 and smooth limiting to 0.0332748/0.0340203. Adjusting the Superia threshold from 0.003 to 0.020 suppressed 11,110,482 pixels instead of 2,637,577 and reduced RMS luminance change from 0.0142124 to 0.00968534. These figures characterize the operator under the chosen settings rather than determine an automatic photographic prescription.

## Windows x86 photographic and memory qualification

| Fixture | Decode ms | Moderate / strong operator ms | Strong complete traversal ms | Strong scratch bytes | Peak working set / commit MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| Digital JPEG | 52 | 140 / 197 | 1210 | 385272 | 54.30 / 42.38 |
| Nikon D40 RAW | 1867 | 653 / 864 | 2707 | 1143288 | 152.49 / 140.62 |
| D40 crop/straighten/rotate | 1968 | 138 / 176 | 298 | 353688 | 152.42 / 140.74 |
| Ektar JPEG negative | 523 | 243 / 313 | 2060 | 662384 | 134.03 / 122.18 |
| Double-X JPEG negative | 689 | 53 / 67 | 465 | 278864 | 112.17 / 100.32 |
| Superia RAW negative | 53 | Admission rejected | — | — | 42.00 / 30.08 |
| B&W RAW negative | 29 | Admission rejected | — | — | 28.99 / 17.32 |

The D40 geometry preparation took 1559 ms. All five admitted x86 workloads had zero measured working-channel error against the direct independent reference for the smooth candidate (12.2–24.7 ms reference, 1.40–2.80 ms rolling). All fifty common native ROI PNGs (five images × ten modes) matched Windows x64 SHA-256 byte for byte. Both larger RAW negatives returned the existing `RawStatus::TooLarge`; the source digests still match the qualification corpus. Neither used a proxy or a reduced RAW experiment, and their real-negative RAW qualification is limited to x64. The admitted B&W and color JPEG negatives demonstrate both negative conversion modes on x86.

The x86 synthetic 24 MP maximum-radius smooth study used 3,264,912 bytes of accounted scratch and 4192.67 ms operator-only (4866.78 ms total), with peak working set increasing from 13.70 to 16.96 MiB and peak commit from 3.11 to 6.23 MiB. This demonstrates bounded sharpening storage but an expensive full native traversal. The host was limited to two logical CPUs; these are individual elapsed-time observations with differing ambient load, not an architecture speed comparison. Production interactive editing will require separate responsiveness and region-render qualification.

## GCC portability and validation results

Ubuntu GCC Release built the test harness and passed all five focused numerical tests. Maximum synthetic reference difference was `2.22153e-16` across the independent extended-precision reference and rolling double implementation. The genuine D40 RAW was admitted with the same original digest, and all four smooth study PNGs had byte-identical SHA-256 digests to both Windows architectures. The real 97×83 direct reference had zero measured working-channel error. Moderate and strong convolution took 407 and 493 ms respectively on the single-vCPU test VM, with 1143808 bytes strong scratch, decode 1513 ms and process peak working set 155.41 MiB. These VM timings are separate from the Windows host measurements.

Both complete Windows Release suites passed 251/251 tests including the five new qualification tests. The x64 lifecycle took 80.69 s and the x86 lifecycle 82.80 s. The x86 suite took 403.89 s; the x64 logged test durations sum to 426.45 s. No regression retries or changed deadlines were required. Windows Debug, Ubuntu Debug and Windows 7 SP1 runtime checks remain deferred under standard validation; no production dependency, source, recipe, cache, or runtime configuration changes were made. The qualification remains isolated and the proposed production integration requires approval.
