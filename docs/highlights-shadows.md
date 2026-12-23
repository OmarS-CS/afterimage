# Highlights and Shadows v1

Each Variant owns two signed integer adjustments in `[-100, 100]`. Both default to zero. Schema 24 adds `highlights_v1` and `shadows_v1` with range checks. The independently versioned component applies to existing tonal recipe versions without changing their neutral replay. Virtual copies snapshot both settings. Each reset affects only its own parameter.

## Mathematical operator

The operator follows rendered-RGB white balance and exposure, before the master point curve and the crop, straightening and quarter-turn geometry. Signed linear ROMM RGB luminance is `Y = 0.28807112822929337 R + 0.7118432178101014 G + 0.00008565396060525903 B`. These coefficients are pinned from the existing working profile's exact chromaticities and D50 white, with the primary scaling solved for white luminance one. [ROMM profile specification](https://registry.color.org/rgb-registry/files/ROMMRGB.pdf)

For positive finite Y, set `x = log2(Y / 0.18)`. Define `smooth(t) = t*t*(3-2*t)` and clamp each weight's input to `[0,1]`. The shadow weight is `smooth(clamp(-x/4))` and the highlight weight is `smooth(clamp(x/4))`. For nonpositive Y the weights are 1 and 0 respectively. Multiply all channels by `exp2((shadows*shadowWeight + highlights*highlightWeight)/50)`. Arithmetic for luminance, weights and gain uses double precision before converting the scaled working samples back to float. At middle grey the gain is one. At 0.01125 and 2.88, the corresponding adjustment reaches the full gain, ranging from 1/4 to 4. The weights use the same pre-adjustment luminance. Both neutral settings bypass the operator before any arithmetic. Nonfinite input pixels pass through for existing diagnostics. Finite signed channels and over-unity values retain the common gain without clipping.

For positive Y write output log-luminance as `x + (parameter/50)*w(x) + log2(0.18)`. Only one weight is nonzero on each side of middle grey. Within either transition, `|dw/dx| <= 1.5/4`, so the derivative is at least `1 - 2*1.5/4 = 0.25`. Outside each transition the derivative is one. The transition's endpoint derivatives vanish, including at middle grey. This proves monotonicity of the mathematical response across all combinations, apart from finite floating-point representation. The synthetic reference tests also check sampled monotonicity across every integer control value. The shared gain preserves channel ratios, including neutral pixels. Clipped sensor values remain clipped source information.

Historical encoded linear-sRGB recipes evaluate their existing white balance, exposure and curve in their saved color representation. For the new component the luminance is evaluated via the existing linear sRGB-to-ROMM conversion, and the same scalar gain is applied to the historical channels before the saved curve. Recipe 1 retains its exposure lookup as the preceding operation. A common scalar commutes with the linear matrix. Crop and straightening operate on retained source pixels. Native/managed recipes use ROMM throughout. Identity retains the original compatibility render path.

## Interaction and caching

Keyboard spin boxes and slider keyboard entry submit canonical edits through the existing asynchronous recipe-save and preview lifecycle. Pointer drags retain the committed recipe and histogram, disabling export and native inspection during the draft. The loader reuses the admitted decoded raster, and a bounded 320-pixel-edge draft samples the centres of the reduced final composition. It maps each centre back to a native source pixel through existing crop/straightening/rotation geometry, applies the pointwise edits and color transforms and displays monitor-managed pixels. Tagged historical encoded images transform only the sampled source colors through their existing Qt color-space interpretation. Draft point sampling approximates fine spatial detail and the final area/interpolation result. A short timer coalesces updates and obsolete completions are ignored. Release performs one canonical commit, including the full histogram, and restores compatible navigation. Catalog or Variant changes discard the draft. No source verification or RAW development is done for draft updates on an admitted current raster. Historical encoded sources may require a full-resolution decode when moving between a previously scaled preview and a nonneutral edit.

The default Variant fingerprint appends `:highlights-shadows:1:<highlights>:<shadows>` only for nonneutral controls. The canonical edited-thumbnail path and export share the operator. Source Thumbnail v1, existing neutral fingerprints, output ICC semantics and the qualification-only RAW renderers retain their existing definitions. The operator itself requires constant additional storage. Draft storage scales with at most 320 by 320 RGB floats, plus the corresponding encoded and monitor-display rasters and row buffers. Existing canonical memory admission remains in force.

## Qualification

The independent long-double reference derives Y from primary chromaticities and uses Hermite interpolation and powers of two. The tolerance is a relative channel error of `2e-7` (absolute floor `1e-37` for the very small synthetic signals), and `2e-7` absolute in the combined scanline evaluation. Tests verify exact neutral identity, repeatability, endpoint gains, all combinations' monotonicity by independent weight regions, signed and mixed-sign values, nonfinite diagnostics and ordering. Lifecycle checks exercise geometry, persisted values, rendering, histogram, export, thumbnail identity, resets, failed saves, source replacement and draft isolation.

## Windows Release measurements

The `--highlights-shadows-study <source> <existing-output-directory> [--no-straightening]` harness uses combined exposure, rendered white balance and a nonidentity curve. Straightened cases use +7.50°. The operator-only timing measures a row-sized buffer repeated over the source's pixel count, with an HDR luminance ramp, excluding source decoding, input conversion, histogram, interpolation and ICC output. The commit timing includes recipe persistence and the canonical preview, histogram and output conversion. Each draft run has twelve distinct slider updates and includes the timer, worker delivery and repaint. With twelve samples p95 is the worst observation. The measurements were isolated from concurrent test runs.

| Source | Architecture | Initial preview | Draft median / p95 | Commit ready | Operator only | Peak initial / draft / commit |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| D40-derived photo JPEG | x64 | 1916 ms | 55.9 / 56.5 ms | 1950 ms | 302 ms | 91.1 / 91.1 / 95.3 MiB |
| D40-derived photo JPEG | x86 | 3013 ms | 80.9 / 96.0 ms | 3818 ms | 745 ms | 89.4 / 89.4 / 93.6 MiB |
| D40 RAW, straightened | x64 | 2458 ms | 41.9 / 46.2 ms | 1368 ms | 311 ms | 170.8 / 170.8 / 170.8 MiB |
| D40 RAW, straightened | x86 | 2802 ms | 56.7 / 66.6 ms | 1997 ms | 750 ms | 168.9 / 168.9 / 168.9 MiB |
| D40-derived photo JPEG, straightened | x64 | 3823 ms | 56.1 / 56.8 ms | 2742 ms | 356 ms | 90.9 / 90.9 / 90.9 MiB |
| D40-derived photo JPEG, straightened | x86 | 3797 ms | 81.2 / 95.9 ms | 9691 ms | 745 ms | 89.1 / 89.1 / 89.1 MiB |

Both source files have 3039 × 2014 native pixels. The JPEG was previously exported from the verified Nikon D40 photograph. All six runs reached the provisional 100 ms p95 draft target, with one initial source-loader request and zero additional requests during interaction. The RAW development count was zero after the initial decode. The source byte hashes were unchanged. The table reports measured process peak working set through the first committed preview, before separate export and operator-only measurements. Straightening retains its existing bounded strips and tile-local source areas, which can evaluate source neighbours more than once. Full commit remains particularly costly on x86 straightened JPEGs. The reduced draft can show point-sampling aliasing on fine detail, and its responsiveness depends on the admitted raster and platform.

The synthetic ramp, colored bands and signed/above-unity patch comparisons showed smooth transitions. At −75 highlights the bright sky became darker and its contrast decreased. At +70 shadows the dark foreground opened, while −80 shadows darkened it. +100 highlights pushed more of the sky into white at destination encoding. The common gain preserves linear working-channel ratios, but the master curve and destination gamut can change displayed saturation and clipping. Extreme compression can noticeably flatten local tonal contrast. These are documented limitations of the fixed four-stop response and output range. The tested moderate settings produced no objectionable discontinuities, unintended color artifacts or geometry seams. The approved anchors and weights remain unchanged. Across the three D40 source/geometry cases, all 36 qualification PNG pairs (including the draft, four tonal settings, combined edit and synthetic bands) were byte-identical on Windows Release x64 and x86.

## Final requalification

After the initial studies, the legacy tagged-image draft path was narrowed to transform sampled pixels only, and the viewport retained the nominal fitted composition during drafts. The final isolated reruns add the verified CC0 Canon PowerShot SX100 IS high-ISO CHDK DNG from the [RAW corpus](raw-support.md), with 8,118,072 native pixels. The same twelve-update protocol applies. The JPEG and RAW images use the same combined tonal recipe as the initial runs.

| Source | Architecture | Initial preview | Draft median / p95 | Commit ready | Operator only | Peak initial / draft / commit |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| D40-derived photo JPEG | x64 | 1922 ms | 56.3 / 71.2 ms | 2370 ms | 315 ms | 90.8 / 90.8 / 95.4 MiB |
| D40-derived photo JPEG | x86 | 3071 ms | 86.1 / 91.0 ms | 3597 ms | 775 ms | 89.1 / 89.1 / 93.7 MiB |
| D40 RAW, straightened | x64 | 2587 ms | 46.2 / 46.9 ms | 1534 ms | 441 ms | 170.9 / 170.9 / 170.9 MiB |
| D40 RAW, straightened | x86 | 3200 ms | 61.2 / 61.5 ms | 2196 ms | 985 ms | 168.9 / 168.9 / 168.9 MiB |
| D40-derived photo JPEG, straightened | x64 | 2630 ms | 56.7 / 76.7 ms | 2948 ms | 316 ms | 90.8 / 90.8 / 90.8 MiB |
| D40-derived photo JPEG, straightened | x86 | 4305 ms | 93.9 / 111.6 ms | 5459 ms | 825 ms | 89.2 / 89.2 / 89.2 MiB |
| SX100 IS RAW | x64 | 2538 ms | 46.2 / 55.7 ms | 1077 ms | 509 ms | 214.0 / 214.0 / 214.0 MiB |
| SX100 IS RAW | x86 | 3012 ms | 70.7 / 76.1 ms | 1739 ms | 1066 ms | 212.0 / 212.0 / 212.0 MiB |

Seven of eight final cases met the provisional 100 ms p95 draft target. The x86 straightened JPEG missed it at 111.6 ms after measuring 95.9 ms initially. Its committed preview took 5.46 seconds in the final run and 9.69 seconds initially. Full-resolution commits continue to include geometry, histogram and color transformation costs. Each run again recorded one initial source-loader invocation and zero additional invocations during tonal interaction. All source hashes remained unchanged. The 48 corresponding final PNG pairs were byte-identical across Windows x64 and x86 Release. Focused lifecycle checks also passed at 1×, 1.25×, 1.5× and 2× display scaling on both architectures. Qualification artifacts are in the local `out/highlights-shadows-v1/final-<architecture>-<case>` directories.

The SX100 scene contains noisy dark surfaces, a saturated red object and strongly colored bright components. Shadow lifting reveals existing chroma noise as well as shadow detail. Highlight reduction retains detail and reveals the strong magenta color already visible in the neutral render. Highlight brightening increases output saturation at the bright components. Destination-encoded all-white pixels were counted in the final fit PNGs with the exposure, white balance and curve held fixed. These counts describe output codes and therefore include output transform and quantization effects.

| Scene | Neutral highlights/shadows | Highlights −75 | Highlights +100 |
| --- | ---: | ---: | ---: |
| D40-derived JPEG, 694,272 pixels | 3,720 (0.536%) | 0 (0.000%) | 211,544 (30.470%) |
| SX100 RAW, 785,408 pixels | 3,792 (0.483%) | 0 (0.000%) | 42,322 (5.389%) |

The extreme brightening setting can push substantial bright areas beyond the destination white point. This is a photographic limitation of the approved gain response and existing destination conversion, even though high-precision values retain headroom. Strong negative highlights can also reduce highlight contrast considerably. Moderate adjustments and the synthetic transitions remained satisfactory. A gentler positive highlight response or an explicitly designed output shoulder could be assessed in a separately versioned architectural review if more restrained rendering is required. The current operator retains the approved anchors and range exactly.

All six final build/test configurations and Windows 7 runtime checks passed. See [Testing](testing.md#non-destructive-highlights-and-shadows-v1) for the complete matrix.
