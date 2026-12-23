# Straightening v1

Straightening belongs to the selected Variant and uses signed integer centidegrees in `[-4500,4500]`. Positive values rotate clockwise in image coordinates. Zero is identity and bypasses the entire straightening path, including the interior margin. Schema 23 adds the versioned `straightening_v1` column with a zero default and range constraint. The historical tonal recipe versions and source interpretation stay in use. Virtual copies snapshot the angle with the other recipe components. Reset Straightening preserves the crop, quarter-turn rotation and tonal edits.

## Coordinates and geometry

The actual source rectangle is the original upright, source-bound Crop v1 rectangle, or the full upright raster. Pointwise rendered RGB edits precede sampling. Let its width and height be `W,H`. Edges run from zero through `W,H`, pixel centres have half-integer edge coordinates and rotation is about `(W/2,H/2)`. In the index coordinate convention used by the sampler the centre is `((W-1)/2,(H-1)/2)`.

For nonzero angle, the fully covered interior is inset by two source pixels. For absolute sine `s` and cosine `c`, the common scale is `min((W-4)/(cW+sH),(H-4)/(sW+cH))`. The output width and height are independently floored from this ratio, with the same native pixel spacing. Integer containment is verified after rounding. Empty outputs and sources with insufficient interior support are rejected. No output sample is drawn from outside the retained source.

Sine and cosine for geometry v1 are pinned Q30 integers. The implementation rounds the centidegree-to-radian conversion using Q30 π = 3373259426, then evaluates seven terms of the sine and cosine Taylor recurrence with signed integer truncation. The trim calculation uses integer products and rational division. The inverse output-pixel-centre map uses these same coefficients in double precision. Orthogonal user rotation is applied after straightening as an exact permutation of the integer trimmed composition.

The canonical sampler evaluates separable radius-two Catmull–Rom cubic weights (Mitchell–Netravali family with B=0, C=1/2). It gathers the full four-by-four neighbourhood and accumulates channel contributions in double precision before conversion to working float. Negative and above-unity working values are retained, including interpolation overshoot. The existing destination transform controls final encoding. The final working histogram measures the trimmed, resampled pixels. The qualification-only comparison also supports bilinear and Mitchell–Netravali (B=C=1/3) with the identical geometry.

The managed renderer processes short 16-row output strips and 32-pixel-wide tiles. Each tile converts and edits only the required source neighbourhood, sharing the existing verified encoded or RAW raster. A bounded strip and tile block replace a second full working raster. At the checked 16,384-pixel axis limit, the extra working strip is at most 3 MiB, with a tile-local neighbourhood bounded conservatively below 32 KiB. These buffers live during output traversal and are released with the render. The existing conservative RAW admission estimates include runtime overhead and concurrent output storage. The trimmed output fits within the input pixel budget. Compatibility encoded interpretations keep their historical pointwise edit evaluation in linear sRGB before conversion to linear ROMM for the new nonzero-angle operation. Zero-angle replay retains the original paths. Neither source interpretation nor output transform version changes.

## Interaction

Straighten opens an isolated draft. A reduced, unstraightened working preview of the retained crop is prepared once, reusing the decoded raster. The slider and numerical input share centidegree values. A short coalescing timer updates a reduced linear working display with final-geometry framing, alignment guides and a draft label. The approximation uses bilinear samples of the reduced working raster. Export and native inspection remain unavailable until Apply commits the recipe and the canonical preview finishes. The committed histogram stays visible during the draft. Cancel discards it.

A reused fit working preview has a maximum 1024-pixel edge (at most 12 MiB of RGB floats). Dedicated preparation has a 768-pixel edge (at most 6.75 MiB). The draft output is limited to a 448-pixel edge (at most 2.30 MiB of RGB floats), plus its encoded display raster and scanline conversion buffers. The draft base remains shared for the editing session, and the output is replaced on each coalesced update. Apply, Cancel and selection changes release the draft state. The full upright decode remains shared with the existing preview result through this lifetime.

Crop mode presents the full quarter-turned, unstraightened source and the existing source-relative crop mapped into displayed coordinates. The dashed quadrilateral identifies the inverse-rotated retained output footprint. An invalid crop/angle combination is rejected. Crop changes recalculate the trim using the saved angle. Orthogonal rotation is unavailable during either geometry draft. Committed 100% inspection measures actual straightened output pixels and maps the requested output region back into the source. Source replacement retains the established crop mismatch behavior.

The edited-thumbnail recipe fingerprint appends `:straightening:1:<signed-centidegrees>` for nonzero angles. The default Variant produces the same canonical geometry before area downsampling. Identity keys, Source Thumbnail v1 and the qualification-only RAW thumbnail algorithms retain their established behavior.

## Qualification commands

The Qt-free test suite compares the integer geometry to an independent high precision trigonometric reference and Catmull–Rom weights to an independent scalar Hermite reference. Use `afterimage-qt-shell-test -platform offscreen --straightening-check` to run synthetic, rendering and interaction checks. Use `--straightening-study <source> <existing-output-directory>` for isolated real-file latency, memory high water, source-loader counters, candidate images, numerical signal metrics and screenshots.

## Interpolation qualification results

The independent Hermite reference and trigonometric mapping matched the renderer's signed working values within a maximum absolute channel error of `1.18523e-7` on both Windows Release architectures, across positive and negative angles including the centidegree increments and extrema, combined edits, a crop and all quarter turns. The geometry tests exercise every supported centidegree for odd/even and highly rectangular dimensions, including rejected tiny outputs, and check the extreme interpolation neighbourhoods.

The common-geometry candidate comparison sampled a continuous sinusoidal ramp and an ideal unit step. The metrics below are in linear working units, before any destination conversion.

| Kernel | Analytic signal RMSE | Maximum step undershoot / overshoot |
| --- | ---: | ---: |
| Bilinear | 0.00635717 | 0 / 0 |
| Catmull–Rom | 0.000341881 | 0.0740732 / 0.0740732 |
| Mitchell–Netravali | 0.00402316 | 0.0362811 / 0.0362811 |

The synthetic diagonal, colored edges, fine-period lines and signed ramp target shows the expected thin cubic edge halo. Catmull–Rom preserves finer line contrast and gives the smallest analytic reconstruction error. The Nikon D40 scene comparison includes branches, roof tiles and sky at 1024-pixel fit and in a native-size detail crop. The Windows gradient/edge JPEG and a native-size JPEG made from the verified D40 photographic source exercise the encoded input path. Visual review found the Catmull–Rom edge ringing acceptable for these samples, with no synthetic borders, visible tile seams or objectionable color artifacts. Its overshoot remains present in the working samples. The selected canonical kernel is Catmull–Rom v1. The two alternatives remain qualification-only.

All three sources' Catmull–Rom fit, native detail and synthetic comparison PNGs were byte-identical on Windows x64 and x86 Release. The source hashes were checked before and after each run.

## Windows Release resource measurements

The isolated study applied +12.34° with exposure, rendered-RGB white balance and a nonidentity curve. Each draft sample includes the coalescing delay, reduced render, display transfer and repaint, with 12 angle changes per run. Commit time includes saving the recipe and returning to an export-ready preview. Initial and commit high water include the same process and catalog activity. The interpolation column measures the Catmull–Rom sampling loop in a separate qualification render, excluding source block preparation and final area downsampling and color conversion.

| Source / architecture | Initial preview | Draft preparation | Draft median / p95 | Commit ready | Interpolation | Process peak initial / draft / commit |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| D40 RAW x64 | 2,357 ms | 63 ms | 109 / 125 ms | 1,313 ms | 466 ms | 172.1 / 172.1 / 172.1 MiB |
| D40 RAW x86 | 3,105 ms | 66 ms | 140 / 164 ms | 1,685 ms | 562 ms | 169.1 / 169.1 / 169.1 MiB |
| 3840×2400 Windows JPEG x64 | 3,235 ms | 41 ms | 88 / 97 ms | 3,740 ms | 707 ms | 104.8 / 104.8 / 104.8 MiB |
| 3840×2400 Windows JPEG x86 | 4,650 ms | 61 ms | 113 / 124 ms | 6,522 ms | 769 ms | 102.0 / 102.0 / 102.0 MiB |
| D40-derived photo JPEG x64 | 1,961 ms | 37 ms | 117 / 134 ms | 2,732 ms | 570 ms | 92.1 / 92.1 / 92.1 MiB |
| D40-derived photo JPEG x86 | 3,182 ms | 65 ms | 111 / 136 ms | 4,989 ms | 482 ms | 89.2 / 89.2 / 89.2 MiB |

All runs recorded one initial source-loader request and zero additional requests during draft preparation, angle changes and Apply. The RAW development count during those operations was zero. Each process remained at its previous memory high water. The D40 inputs are 3039 × 2014, and the verified RAW digest is documented in [RAW support](raw-support.md). The output at +12.34° is 2334 × 1546 for both the D40 RAW and its photographic JPEG. The larger Windows JPEG produces 2906 × 1816. Source hashes are unchanged.

Draft updates are coalesced, with measured latency below 165 ms in these isolated samples. This is a reduced draft display, and the updates can visibly lag continuous dragging. The committed full resampling, pointwise source-block edits and color conversion take substantially longer on large JPEGs. The existing x86 native RAW admission policy still rejects larger sources such as the previously tested M50-class fixture. Straightening does not broaden that admission or create a full working-frame intermediate.
