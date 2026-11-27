# Imaging

The implemented boundary includes file-type classification, catalog ingestion, and selected-photo JPEG and RAW previews. The file-type classifier controls catalog grouping independently of decoder support. See [RAW support](raw-support.md) for the qualified samples.

A JPEG primary previews directly. For a RAW primary, the desktop tries its cataloged JPEG companions in order until one decodes, including when the RAW file is missing. It can show the JPEG while it reads the RAW camera make, model, and visible image dimensions. If no companion decodes, the worker renders a supported RAW file. The selection shows distinct fallbacks for unavailable, unsupported, oversized, and unreadable RAW inputs. Some damaged headers share LibRaw's unsupported-identification status. Embedded RAW previews and THM decoding remain future work.

The Qt 5 JPEG plugin honors image orientation metadata and requests scaled decoding. Each input is limited to 32 MiB of encoded data, 16,384 pixels on either axis, and 32 million source pixels. The decoded preview fits within 1,024 pixels on either axis. The desktop gives separate fallbacks for missing or unavailable, oversized, and unreadable JPEGs.

Grid thumbnails use the same JPEG limits and candidate order, with a decoded output limit of 128 pixels on either axis. A per-window, 128-entry in-memory cache retains rendered thumbnails and their source stamps. Periodic checks of visible cells compare filesystem identity, size, modification time, and change time. An unchanged source can reuse its thumbnail without reading or hashing JPEG bytes again. Catalog switches discard the cache. A cached thumbnail can remain visible while its next source check is pending.

The selected-photo worker runs one request at a time. It checks for cancellation between reads and at LibRaw progress callbacks. New selections and catalog switches suppress obsolete image and metadata results even if a decoder step is still running. The Qt-free imaging adapter uses LibRaw's built-in decoders and reads source files without changing them. It caps encoded input at 128 MiB and identified dimensions at 16,384 pixels per axis and 48 million pixels. It requests a 256 MiB decoder allocation limit, checks the half-size RGB bitmap against a 12-million-pixel budget, and leaves final scaling to the desktop's 1,024-pixel limit. Grid thumbnails continue to use JPEG sources. Preview results are transient and require no catalog schema change.

The selected-photo panel saves exposure from −5.0 to +5.0 EV in steps of a tenth. Each preview render starts with the unadjusted raster. Recipes 2 through 4 interpret JPEGs in sRGB after Qt's profile conversion and treat untagged JPEGs as sRGB. Their RAW fallback requests linear 16-bit RGB with sRGB primaries and disables LibRaw's automatic brightening. The Qt-free evaluator multiplies floating-point linear RGB by 2 raised to the exposure value. Values above display white survive in the scanline until display or export conversion clips and encodes them. One floating-point scanline bounds the working storage for x86. Source rendition clipping is irreversible.

Recipe 1 preserves the legacy 8-bit RAW rendition and its brightness defaults, the legacy sRGB interpretation, and the legacy exposure lookup. Migrated schema-v5 edits retain this recipe. Recipes 1 and 2 replay with identity white balance. New recipes use version 4 with identity white balance and an identity master curve.

## Rendered RGB white balance

Recipes 3 and 4 apply three independent user-edit gains to floating-point linear RGB after source interpretation and before exposure. Each gain defaults to exactly 1.000 and can be set from 0.250 to 4.000 in increments of 0.001. Identity leaves the working pixels exact. The correction preserves values above 1.0 for exposure and later processing. Preview and export start from their decoded source and call the same evaluator.

The gains are rendered-RGB multipliers. LibRaw continues to use the same source interpretation, demosaic, and camera white-balance settings as recipe 2. A gain change to a recipe 2 photo upgrades it to recipe 3. Later gain edits preserve recipe 4 and its points. Recipe 1 retains its original rendition and exposure path, with the gain controls disabled.

## Master point tone curve

Recipe 4 defines a master RGB curve on the normalized linear `[0, 1]` domain after exposure. The same scalar function runs independently on red, green, and blue. Recipes 1 through 3 have effective identity curves. A curve edit promotes recipe 2 or 3 to recipe 4 and preserves exposure and gains. Recipe 1 retains its original rendition and its curve control stays disabled.

The **Master Tone Curve** dialog accepts pairs such as `0,0; 0.5,0.35; 1,1`. A curve has 2 to 16 points. Coordinates use integer thousandths and both axes range from 0 to 1. Inputs must start at 0, end at 1, and increase by at least 0.010. Outputs can rise, fall, or repeat. Each knot maps exactly to its stored output. The default `0,0;1,1` and any curve with every point on the diagonal return the input exactly, including values outside the domain.

Between knots the evaluator uses shape-preserving piecewise cubic Hermite interpolation. Interior tangents are zero when either adjacent secant is zero or the secants have opposite signs. Otherwise, the tangent is their weighted harmonic mean. For left and right interval widths `hL` and `hR`, the weights on the left and right secants are `2*hR+hL` and `hR+2*hL`. Each endpoint uses the one-sided PCHIP estimate `((2*h0+h1)*d0-h0*d1)/(h0+h1)`, with `h0,d0` nearest that endpoint. A tangent with the wrong sign becomes zero. Across a reversal, its magnitude is limited to three times the nearest secant's magnitude. Its final magnitude is at most 4. A two-point curve uses its secant at both endpoints.

Outside the domain the evaluator extends the endpoint line using that same final tangent, so the line joins the cubic with the same derivative. Tangents and curve evaluation use double precision, then return each sample to the existing floating-point scanline. Extended values remain available to histogram analysis and output conversion. The evaluator passes non-finite samples through to the established histogram diagnostics. The recipe version fixes interpolation, extrapolation, the domain, and the master RGB channel semantics.

## Histogram v1

Histogram v1 measures uniformly binned high-precision linear RGB in the nominal `[0, 1]` range after white balance, exposure, and the tone curve, before display or export conversion. The preview histogram includes every pixel of the existing preview render. It uses three separate sets of 256 bins with 64-bit counts. Bin count does not affect the render's precision.

- Finite values in `[0, 1)` go to `floor(value × 256)`. Zero goes to bin 0. Exactly one goes to bin 255.
- Finite values below zero or above one increment their channel's under-range or over-range counter and stay out of the bins. The image totals count a pixel once in each applicable category, even if several channels are out of range.
- NaN and either infinity increment the affected channel's non-finite counter. They contribute to neither bins nor range counts. The preview widget reports this diagnostic if present.
- For each channel, the bins, two range counts, and non-finite count sum to the total pixels measured.

Recipes 2 through 4 supply rendered floating-point scanlines. Recipe 1 supplies the exposed linear values from its existing lookup calculation before the values are encoded as legacy output bytes. All recipes use the same analysis. The export path uses the same rendering math and requests no histogram for its output file.

## JPEG export

The selected variant supplies the edit recipe. Export requires a successful preview for that photo and variant using the current recipe snapshot and resolved source revision. Every variant of a photo shares the same source candidates. The source revision records the chosen asset ID, decoder, and a SHA-256 digest of the encoded bytes passed to the decoder. Export resolves the current cataloged candidates again and compares that revision with the displayed preview. If the source differs or is unavailable, export stops before staging an output and refreshes the current variant if the photo is still selected. Refresh Preview can retry a missing source once it is restored.

JPEG exports default to the resolved source's native rendered dimensions. JPEG inputs use their decoded dimensions within the source limits, and RAW fallback uses its bounded half-size rendition. A maximum-edge override reduces the result with its aspect ratio intact. Quality defaults to 92 on the Qt JPEG encoder's scale. Orientation is baked into pixels, the output embeds sRGB ICC, and source EXIF, IPTC, XMP, and comments are omitted.

The worker creates a unique temporary file in the destination directory, writes and closes the JPEG, validates its dimensions and end marker, and publishes it atomically without replacement. An occupied destination stays intact, including entries created during encoding. A failed cleanup reports the temporary path. Atomic publication covers process-visible replacement behavior. Power-loss durability has not been qualified. The preview and export never write the source image or its catalog fingerprint.

## Imaging roadmap

The implemented order is source interpretation, rendered-RGB white balance, exposure, master point tone curve, histogram analysis, and output conversion. Catalog-backed variants let the user keep independent recipes for the same photo throughout this pipeline.

First-class RAW processing is the next phase, pending design review. It will cover decoder-based identification, sensor metadata, embedded preview access, and a RAW-to-working-RGB path. Decisions include source selection for RAW photos with companions, preservation of existing RAW appearance, normalization and camera interpretation, the working color representation, and resource limits at native resolution. Further tone tools, richer curve editing, display-referred histograms, and final color management remain separate design decisions.
