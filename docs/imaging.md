# Imaging

The implemented boundary includes file-type classification, catalog ingestion, and JPEG and native RAW development. File extensions determine import grouping. LibRaw probes the contents of candidate RAW sources and determines decoder support. See [RAW support](raw-support.md) for RAW-native-v1 stages, bounds, and qualification.

A JPEG primary previews directly. For a new RAW photo, the native sensor render is canonical. A readable companion JPEG, a JPEG-formatted THM, or an embedded JPEG can appear with a temporary preview label while native processing runs. A temporary image yields no authoritative histogram or export revision. If native processing fails, the panel identifies the failure and offers available companion and embedded fallbacks. Selecting a fallback saves that mode on the variant and requires a new successful preview. An explicitly selected fallback exports the decoded JPEG source at its own dimensions. **Use RAW sensor** switches back to the canonical attempt.

Migrated variants retain companion-first compatibility. They try cataloged JPEG companions in order, including when the RAW original is missing. When no companion decodes, they use the bounded legacy RAW rendition. The legacy source path reports unavailable, unsupported, oversized, and unreadable inputs. Some damaged headers share LibRaw's unsupported-identification status.

The Qt 5 JPEG plugin honors image orientation metadata and requests scaled decoding. Each input is limited to 32 MiB of encoded data, 16,384 pixels on either axis, and 32 million source pixels. The decoded preview fits within 1,024 pixels on either axis. The desktop gives separate fallbacks for missing or unavailable, oversized, and unreadable JPEGs.

Grid thumbnails retain the existing JPEG candidate order and 128-pixel limit. The 128-entry, per-window memory cache revalidates visible source stamps. The worker hashes the source on a memory miss and can reuse its lossless, pinned-sRGB PNG from the persistent cache. A catalog switch clears the memory cache and selects its own disk namespace. The Library applies the monitor profile when it makes the display icon. [Library thumbnail cache](library-thumbnail-cache.md)

The Grid pilot can replace a visible source tile with a pinned-sRGB thumbnail of the saved default Variant's effective edits. It reuses the canonical decoder and full-resolution edit evaluator, with a separate worker and cache. [Edited thumbnail pilot](edited-thumbnail-pilot.md)

The selected-photo worker runs one request at a time. It checks for cancellation during file reads, pixel loops, and LibRaw callbacks. New selections and catalog switches suppress obsolete results. Both source families cap RAW input at 128 MiB, identified dimensions at 16,384 pixels per axis, and images at 48 million pixels. The legacy half-size bitmap remains bounded to 12 million pixels with a 256 MiB decoder limit. The native path has separate peak-memory limits, keeps a full-resolution float working image, and scales the edited image to the desktop's 1,024-pixel limit after output conversion.

The selected-photo panel saves exposure from −5.0 to +5.0 EV in steps of a tenth. Each edit render starts from the unadjusted raster. New variants interpret encoded JPEGs through [the source ICC policy](color-management.md) and edit in linear ROMM RGB, as does native RAW. Migrated variants retain their legacy JPEG profile interpretation and RAW rendition. The evaluator multiplies each floating-point sample by 2 raised to the exposure value. The working scanline retains negative and over-white values through the edit and histogram stages.

Migrated recipe 1 variants preserve the 8-bit RAW rendition, its brightness defaults, and the legacy exposure lookup. Recipes 1 and 2 replay with identity white balance. New recipes use version 4 with identity white balance and an identity master curve. Source versioning applies independently of edit versioning.

## Rendered RGB white balance

Recipes 3 and 4 apply three independent user-edit gains to floating-point linear RGB after source interpretation and before exposure. Each gain defaults to exactly 1.000 and can be set from 0.250 to 4.000 in increments of 0.001. Identity leaves the working pixels exact. The correction preserves values above 1.0 for exposure and later processing. Preview and export start from their decoded source and call the same evaluator.

The gains are rendered-RGB multipliers. LibRaw continues to use the same source interpretation, demosaic, and camera white-balance settings as recipe 2. A gain change to a recipe 2 photo upgrades it to recipe 3. Later gain edits preserve recipe 4 and its points. Recipe 1 retains its original rendition and exposure path, with the gain controls disabled.

## Highlights and Shadows v1

Independent signed integer controls adjust working RGB by a shared luminance-dependent gain after white balance and exposure. A four-stop smooth transition on either side of 0.18 controls the shadow and highlight response, with exact neutral identity. [Operator and qualification](highlights-shadows.md)

## Master point tone curve

Recipe 4 defines a master RGB curve on the normalized linear `[0, 1]` domain after exposure and optional highlights/shadows. The same scalar function runs independently on red, green, and blue. Recipes 1 through 3 have effective identity curves. A curve edit promotes recipe 2 or 3 to recipe 4 and preserves exposure and gains. Recipe 1 retains its original rendition and its curve control stays disabled.

The **Master Tone Curve** dialog accepts pairs such as `0,0; 0.5,0.35; 1,1`. A curve has 2 to 16 points. Coordinates use integer thousandths and both axes range from 0 to 1. Inputs must start at 0, end at 1, and increase by at least 0.010. Outputs can rise, fall, or repeat. Each knot maps exactly to its stored output. The default `0,0;1,1` and any curve with every point on the diagonal return the input exactly, including values outside the domain.

Between knots the evaluator uses shape-preserving piecewise cubic Hermite interpolation. Interior tangents are zero when either adjacent secant is zero or the secants have opposite signs. Otherwise, the tangent is their weighted harmonic mean. For left and right interval widths `hL` and `hR`, the weights on the left and right secants are `2*hR+hL` and `hR+2*hL`. Each endpoint uses the one-sided PCHIP estimate `((2*h0+h1)*d0-h0*d1)/(h0+h1)`, with `h0,d0` nearest that endpoint. A tangent with the wrong sign becomes zero. Across a reversal, its magnitude is limited to three times the nearest secant's magnitude. Its final magnitude is at most 4. A two-point curve uses its secant at both endpoints.

Outside the domain the evaluator extends the endpoint line using that same final tangent, so the line joins the cubic with the same derivative. Tangents and curve evaluation use double precision, then return each sample to the existing floating-point scanline. Extended values remain available to histogram analysis and output conversion. The evaluator passes non-finite samples through to the established histogram diagnostics. The recipe version fixes interpolation, extrapolation, the domain, and the master RGB channel semantics.

## Histogram v1

Histogram v1 measures uniformly binned high-precision linear RGB in the nominal `[0, 1]` range after white balance, exposure, highlights and shadows, the tone curve, saturation and vibrance, and committed geometry, before display or export conversion. For native RAW and new ICC-managed JPEGs it measures the full-resolution ROMM RGB image before display downscaling. Migrated encoded variants retain their established preview sample grid. Histogram v1 uses three separate sets of 256 bins with 64-bit counts.

- Finite values in `[0, 1)` go to `floor(value × 256)`. Zero goes to bin 0. Exactly one goes to bin 255.
- Finite values below zero or above one increment their channel's under-range or over-range counter and stay out of the bins. The image totals count a pixel once in each applicable category, even if several channels are out of range.
- NaN and either infinity increment the affected channel's non-finite counter. They contribute to neither bins nor range counts. The preview widget reports this diagnostic if present.
- For each channel, the bins, two range counts, and non-finite count sum to the total pixels measured.

Recipes 2 through 4 supply rendered floating-point scanlines. Recipe 1 supplies the exposed linear values from its existing lookup calculation before the values are encoded as legacy output bytes. All recipes use the same analysis. The export path uses the same rendering math and requests no histogram for its output file.

## JPEG export

The selected variant supplies the edit recipe and source interpretation. Export requires a successful preview for the photo, variant, recipe snapshot, source interpretation version, source mode, and resolved source revision. The revision records the chosen asset ID, decoder, SHA-256 digest of the encoded source, and the effective input ICC fingerprint and fallback status for color-managed JPEGs. Native export checks the current primary and its bytes before applying edits to the same full-resolution float raster approved in preview. For the other modes export resolves the same source candidates again. If a revision differs or is unavailable, export stops before staging and refreshes the current variant if the photo is still selected. Refresh Preview can retry a restored source.

JPEG exports default to the resolved source's rendered dimensions. Native RAW uses the full oriented active image, the migrated RAW path uses its bounded half-size rendition, and a JPEG source uses its own decoded dimensions. A maximum-edge override reduces the result with its aspect ratio intact. Quality defaults to 92 on the Qt JPEG encoder's scale. Orientation is baked into pixels, the output embeds the exact pinned sRGB2014 ICC bytes, and source ICC, EXIF, IPTC, XMP, and comments are omitted. [Export color configuration](color-management.md#export-and-precision)

The worker creates a unique temporary file in the destination directory, writes and closes the JPEG, validates its dimensions, ICC bytes, and end marker, and publishes it atomically without replacement. An occupied destination stays intact, including entries created during encoding. A failed cleanup reports the temporary path. Atomic publication covers process-visible replacement behavior. Power-loss durability has not been qualified. The preview and export never write the source image or its catalog fingerprint.

Batch JPEG Export uses a reviewed default-Variant plan and a fresh authoritative source decode for each item rather than requiring the Photo to have been opened in Darkroom. It shares the decoded export evaluator, resize, encoding and publication paths with individual export. Each target verifies the reviewed source bytes and catalog recipe before publication. [Batch JPEG Export](batch-export.md)

## Imaging roadmap

The implemented order is source interpretation and orientation, optional film-negative conversion, rendered-RGB white balance, exposure, highlights and shadows, master point tone curve, saturation and vibrance, crop, straightening with automatic trim, orthogonal user rotation, [Noise Reduction v1](noise-reduction.md), Sharpening v1, histogram analysis, and output conversion. [Sharpening v1](sharpening.md) Catalog-backed variants let the user keep independent recipes for the same photo throughout this pipeline. [Crop v1](crop.md) · [Rotation v1](rotation.md) · [Straightening v1](straightening.md)

Color Management v1 adds versioned encoded-color interpretation and destination transforms. The Library offers list and grid views, import review, and a persistent source-thumbnail cache. Library metadata filters use persisted camera, capture date, and flat keyword values. For RAW primaries, camera identity, capture time, and the four qualified capture settings prefer native RAW discovery. Library Details also resolves RAW lens identity with distinct provenance and an explicit unknown or ambiguous state. Read-only XMP sidecar discovery adds a descriptive metadata overlay with independent revision tracking. Managed ingestion preserves confirmed XMP with the owning image. The Library searches resolved descriptive metadata, supports manual collections, and orders Photos by capture date. The Library can refresh metadata for an explicit Photo selection in the background. [Batch metadata discovery](metadata-batch.md)

A display-referred histogram remains a separate semantic decision.

The on-demand edited-thumbnail pilot develops the full native RAW when it fits existing memory limits. The half-size study missed the approved 128-pixel quality gates on Bayer and X-Trans fixtures. The Bayer feasibility study then retained full AHD and avoided a full-frame ROMM allocation by consuming oriented scanlines. The scanline path is qualification-only. [Bounded-memory RAW feasibility](bounded-raw-thumbnail-feasibility.md)
