# Saturation and Vibrance v1

Saturation and Vibrance are independent Variant controls with integer values from −100 to +100. Schema 25 adds the range-checked columns `saturation_v1` and `vibrance_v1`, both defaulting to zero. The independently versioned component preserves prior tonal recipe versions. Virtual copies inherit the settings and each reset affects one control.

## Working-space model

The component runs after white balance, exposure, Highlights and Shadows, and the master curve. Crop, straightening and rotation use the resulting working pixels. Preview, histogram, native export and edited thumbnails share the evaluator.

For a signed linear ROMM RGB pixel, compute the existing pinned `Y = 0.28807112822929337 R + 0.7118432178101014 G + 0.00008565396060525903 B`. Let `C = RGB − (Y,Y,Y)`, `d = max(abs(C))` and `q = d/(abs(Y)+d)`. The output is `Y + C × (1 + S/100) × exp2(V/100 × (1 − q²(3−2q)))` per channel. Both gains use the same input. If Y is zero and there is chroma, q is one and the vibrance gain is one. Exactly neutral pixels, including black, are returned exactly. Both zero controls bypass the entire component. Saturation −100 maps every finite nonneutral pixel to three copies of Y, independently of vibrance.

Working luminance and chromatic direction are preserved up to floating-point rounding because the luminance coefficients sum to one and the chromatic vector has zero weighted luminance. This is a linear working-space invariant. Perceptual hue and destination gamut are outside this model. Arithmetic uses double precision. Signed and above-white samples retain their excursions, and nonfinite input pixels pass through for existing diagnostics. Output beyond the finite float range becomes signed infinity for the same diagnostics.

At fixed nonzero Y and chromatic direction, the logarithmic output-chroma slope for S greater than −100 is `1 − (V/100) ln(2) × 6q²(1−q)²`. It is at least `1 − (3/8) ln(2) ≈ 0.7401` over the supported range. At Y zero the gain is constant with respect to chroma. Saturation −100 intentionally collapses chroma. Samples in the independent tests cover every integer vibrance setting, with luminance and channel comparison tolerances of `2e-7` and `4e-7` times the input magnitude, respectively. The reference independently derives Y from the primary chromaticities and evaluates the vibrance weight from the complementary neutral fraction.

Historical encoded recipes still evaluate their saved tonal operators in their established space. The new nonneutral operation evaluates the post-curve pixel in ROMM and returns it to the historical linear sRGB pipeline when required. The neutral component bypasses those conversions, preserving exact existing replay.

## Interaction and cache identity

Saturation and Vibrance share the bounded 320-pixel fitted draft worker, coalescing, numerical input and asynchronous save path used by Highlights and Shadows. The draft uses the available decoded raster and existing composition mapping. During a drag the histogram represents the committed render and export and native inspection are suspended. Release queues the authoritative render and restores compatible navigation. Stale drafts are discarded on a catalog or Variant change. Historical encoded previews retain the existing transition between scaled and full-geometry decode paths, which can reload the source at the neutral/nonneutral boundary to preserve legacy replay. The operator uses constant additional memory. Existing RAW admission and source-verification checks apply.

Only nonneutral values append `:saturation-vibrance:1:<saturation>:<vibrance>` to the default Variant's edited-thumbnail fingerprint. Source Thumbnail v1 and both qualification-only RAW thumbnail paths retain their existing roles. Destination ICC transforms and cache monitor independence remain as specified in [Color management](color-management.md).

## Photographic qualification

The comparison set contains the Nikon D40 RAW and its 3039 × 2014 photographic JPEG from earlier qualification, the high-ISO Canon SX100 CHDK DNG from the [RAW corpus](raw-support.md), and the medium JPEG of NASA's Eileen Collins portrait, image S99-00858. The portrait JPEG SHA-256 is `2b22a5f5ccd32722d736aa6826ecbfa99bd16b1c71bca543bbE5051b93314bb8`. Each comparison holds the source, exposure, rendered white balance, Highlights and Shadows, and master curve fixed. Straightened cases use +7.50°. The synthetic bands include neutral and colored ramps, negative channels, and values above one. [NASA portrait source](https://images.nasa.gov/details/S99-00858)

The D40 comparison shows a gradual increase in color in the muted brick, wood and crane at Vibrance +70. In the portrait, the same setting increases the warmth of the face and brings parts of the orange suit closer to output red. Saturation +100 produces conspicuous red clipping and less visible detail in the suit. On the SX100, high vibrance makes pre-existing colored shadow speckle more visible and intensifies magenta in the bright board. Relative-chroma weighting attenuates gains in strongly colored ROMM pixels, with substantial gain still possible in destination-sensitive colors and in chroma from noise. The grayscale synthetic result remains neutral, and colored ramps show smooth transitions.

Working-space excursions and destination endpoints were assessed separately. For example, the reference maps linear ROMM `(1.1, 0.2, −0.05)` to about `(2.124, −0.214, −0.864)` at both controls +100, retaining Y ≈ 0.45924. The output fit PNG has a finite sRGB encoding. The following percentages count pixels where **any** encoded channel is exactly 255 or 0. They include quantization and pixels already at an endpoint, and are observations of destination saturation rather than direct counts of out-of-gamut working pixels.

| Scene | Neutral high / low | Vibrance +70 high / low | Saturation +100 high / low |
| --- | ---: | ---: | ---: |
| D40-derived JPEG | 0.000 / 0.000% | 0.000 / 0.315% | 0.000 / 3.614% |
| SX100 RAW | 4.248 / 3.541% | 4.628 / 6.204% | 5.011 / 17.545% |
| NASA portrait JPEG | 0.691 / 11.749% | 8.729 / 39.756% | 17.486 / 47.811% |

The portrait endpoint increase and high-ISO noise are material limitations at strong positive settings. A separate review could compare a smaller positive exponent range and a smoothly attenuated deep-shadow response with the pinned v1 operator, including repeat qualification of skin tones, shadow noise and monotonicity. The approved v1 formula, recipe identity, and destination conversion remain as specified.

## Windows Release performance

Each isolated study used twelve sustained draft updates and measured repaint, then the complete save and commit to an export-ready preview. For twelve samples the nearest-rank p95 is the largest observation. The operator-only column measures repeated row-sized HDR color ramps over the source pixel count, excluding source conversion, histogram, interpolation, and output transform. The process peak covers interaction through the first commit and excludes subsequent test export and the isolated operator timing.

| Source | Architecture | Initial preview | Draft median / p95 | Commit ready | Operator only | Peak initial / draft / commit |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| D40-derived JPEG | x64 | 2631 ms | 62.1 / 72.2 ms | 2850 ms | 292 ms | 92.4 / 92.4 / 97.0 MiB |
| D40-derived JPEG | x86 | 4442 ms | 92.6 / 97.6 ms | 4370 ms | 633 ms | 89.6 / 89.6 / 94.2 MiB |
| D40 RAW, straightened | x64 | 3425 ms | 51.4 / 57.4 ms | 1878 ms | 405 ms | 172.6 / 172.6 / 172.6 MiB |
| D40 RAW, straightened | x86 | 4405 ms | 71.8 / 76.4 ms | 2855 ms | 647 ms | 169.4 / 169.4 / 169.4 MiB |
| D40-derived JPEG, straightened | x64 | 4438 ms | 70.0 / 167.8 ms | 3770 ms | 312 ms | 92.6 / 92.6 / 92.6 MiB |
| D40-derived JPEG, straightened | x86 | 5603 ms | 98.0 / 106.7 ms | 5609 ms | 637 ms | 89.5 / 89.5 / 89.5 MiB |
| SX100 RAW | x64 | 3486 ms | 53.0 / 81.2 ms | 1528 ms | 388 ms | 215.7 / 215.7 / 215.7 MiB |
| SX100 RAW | x86 | 4586 ms | 71.9 / 76.8 ms | 2594 ms | 959 ms | 212.7 / 212.7 / 212.7 MiB |
| NASA portrait JPEG | x64 | 885 ms | 79.0 / 96.9 ms | 712 ms | 61 ms | 71.0 / 71.0 / 71.0 MiB |
| NASA portrait JPEG | x86 | 1255 ms | 106.8 / 112.6 ms | 1221 ms | 138 ms | 68.4 / 68.4 / 68.4 MiB |

Seven of ten cases met the provisional 100 ms draft p95 target. Both straightened JPEG runs and the x86 portrait missed it. The x86 straightened JPEG also took 5.61 seconds for its committed preview. Each case used one initial source load and zero additional source loads or RAW developments during interaction. The original bytes were verified before and after every run. All sixty corresponding draft, photographic and synthetic PNG pairs were byte-identical across Windows Release architectures. The focused lifecycle checks passed at 1×, 1.25×, 1.5× and 2× display scaling on both architectures.

The local comparisons and editing screenshots are in `out/saturation-vibrance-v1/<architecture>-<case>`. See [Testing](testing.md#non-destructive-saturation-and-vibrance-v1) for the build and runtime matrix.
