# Rotation v1

Rotate Left, Rotate Right and Reset Rotation act on the selected Variant. A quarter-turn is clockwise, represented by `0`, `1`, `2` or `3`. The actions compose modulo four and zero is identity. Rotation applies after camera orientation, pointwise rendered-RGB edits, crop and any straightening. It permutes pixels exactly and swaps dimensions for 90° and 270°. It uses the existing source interpretation, color conversion, histogram and output transform. The histogram samples the same retained working pixels regardless of their ordering. [Straightening v1](straightening.md)

## Crop and navigation

The committed crop remains bound to the same Asset, digest, interpretation, reference width and height, and upright integer edges. Rotating an existing crop changes where the retained pixels appear. Reset Crop preserves rotation, and Reset Rotation preserves crop. Either rotation action returns the preview to Fit. Crop editing displays the full user-rotated source, and rotation commands are unavailable until Apply or Cancel.

For upright dimensions `W × H` and edges `(L,T,R,B)`, the clockwise display mappings are:

| Turns | Display dimensions | Display edges |
| --- | --- | --- |
| 0 | W × H | L,T,R,B |
| 1 | H × W | H−B,L,H−T,R |
| 2 | W × H | W−R,H−B,W−L,H−T |
| 3 | H × W | T,W−R,B,W−L |

The inverse turn maps the displayed draft back to the upright source at Apply. Both mouse and numerical controls use the same displayed integer edges. A source replacement that invalidates a crop retains the existing mismatch policy. Native-pixel viewport regions use the same inverse mapping, including crops, orientation, panning and high-DPI pixel alignment.

## Persistence and cache

Schema 22 adds a checked `rotation_v1` integer column to the Variant recipe. This versioned geometric component leaves the historical tonal `recipe_version` and source/encoded-color interpretation unchanged. Existing rows receive identity and keep exact legacy rendering. Virtual copies inherit all recipe components. Invalid rotation values are rejected during persistence and deserialization.

Nonzero rotation qualifies a default Variant for edited thumbnails. The recipe fingerprint adds `:rotation:1:<quarter-turn>` only for nonzero rotation, retaining the fingerprint and cache identity of all existing unrotated edits. The normal edited thumbnail renderer consumes the rotated crop before area downsampling. The source thumbnail and experimental RAW qualification paths retain their established policy.

## Rendering and resource behavior

The managed renderer gathers each output scanline from the existing encoded or developed upright raster, using the inverse pixel permutation. This avoids allocating a second full-resolution rotated float raster. Rotation-only edits reuse the existing verified raster when it is available. Legacy paths retain their exact pointwise math, including the legacy output boundary, and write rotated output scanlines. Native display regions only gather the requested rotated region. Export writes the baked pixel dimensions with the pinned ICC profile and established orientation policy.

The reference study in `afterimage-qt-shell-test -platform offscreen --crop-study` exercises exact float and RGB comparisons for asymmetric mirrored, rotated JPEG and oriented Bayer RAW fixtures. `--rotation-study <source> [existing-screenshot-directory]` measures the actual Library action from click to export-ready preview, records source-loader requests and process working-set high water, and optionally saves the rotated crop and crop editor. Compatibility and measured results are recorded in [Testing](testing.md).

### Windows Release resource measurements

The final isolated real-file runs used the 3840 × 2400 Windows `img0.jpg` and the 3039 × 2014 Nikon D40 sample, verified against the SHA-256 in [RAW support](raw-support.md). The saved recipe combined exposure, rendered-RGB white balance and a non-identity master curve. Times include catalog save and the return to an export-ready preview. The JPEG and RAW source hashes were verified before and after each study.

| Build/source | Initial preview | Rotation ready | Source loads during rotation | Process peak before/after rotation |
| --- | ---: | ---: | ---: | ---: |
| x64 JPEG | 2,648 ms | 2,672 ms | 0 | 102.8 / 102.8 MiB |
| x64 D40 RAW | 2,094 ms | 668 ms | 0 | 169.7 / 169.7 MiB |
| x86 JPEG | 4,447 ms | 4,685 ms | 0 | 99.9 / 99.9 MiB |
| x86 D40 RAW | 2,432 ms | 922 ms | 0 | 167.1 / 167.1 MiB |

These single-run process high-water measurements include initial source development and catalog activity. The renderer performs the full pointwise edits and downsampling again after a rotation, so a large JPEG can take several seconds to become export-ready even with source reuse. The D40 rotation performs no RAW identification, unpack or demosaic. The established x86 admission limits still apply, and the native inspection coverage limitation remains as documented in [Preview navigation](preview-navigation.md).
