# Imaging

The implemented boundary includes file-type classification, catalog ingestion, and selected-photo JPEG and RAW previews. The file-type classifier controls catalog grouping independently of decoder support. See [RAW support](raw-support.md) for the qualified samples.

A JPEG primary previews directly. For a RAW primary, the desktop tries its cataloged JPEG companions in order until one decodes, including when the RAW file is missing. It can show the JPEG while it reads the RAW camera make, model, and visible image dimensions. If no companion decodes, the worker renders a supported RAW file. The selection shows distinct fallbacks for unavailable, unsupported, oversized, and unreadable RAW inputs. Some damaged headers share LibRaw's unsupported-identification status. Embedded RAW previews and THM decoding remain future work.

The Qt 5 JPEG plugin honors image orientation metadata and requests scaled decoding. Each input is limited to 32 MiB of encoded data, 16,384 pixels on either axis, and 32 million source pixels. The decoded preview fits within 1,024 pixels on either axis. The desktop gives separate fallbacks for missing or unavailable, oversized, and unreadable JPEGs.

Grid thumbnails use the same JPEG limits and candidate order, with a decoded output limit of 128 pixels on either axis. A per-window, 128-entry in-memory cache retains rendered thumbnails and their source stamps. Periodic checks of visible cells compare filesystem identity, size, modification time, and change time. An unchanged source can reuse its thumbnail without reading or hashing JPEG bytes again. Catalog switches discard the cache. A cached thumbnail can remain visible while its next source check is pending.

The selected-photo worker runs one request at a time. It checks for cancellation between reads and at LibRaw progress callbacks. New selections and catalog switches suppress obsolete image and metadata results even if a decoder step is still running. The Qt-free imaging adapter uses LibRaw's built-in decoders and reads source files without changing them. It caps encoded input at 128 MiB and identified dimensions at 16,384 pixels per axis and 48 million pixels. It requests a 256 MiB decoder allocation limit, checks the half-size RGB bitmap against a 12-million-pixel budget, and leaves final scaling to the desktop's 1,024-pixel limit. Grid thumbnails continue to use JPEG sources. Preview results are transient and require no catalog schema change.

The selected-photo panel saves exposure from −5.0 to +5.0 EV in steps of a tenth. Each preview render starts with the unadjusted raster. Recipe 2 interprets JPEGs in sRGB after Qt's profile conversion and treats untagged JPEGs as sRGB. RAW fallback requests linear 16-bit RGB with sRGB primaries and disables LibRaw's automatic brightening. The Qt-free evaluator multiplies floating-point linear RGB by 2 raised to the exposure value. Values above display white survive in the scanline until display or export conversion clips and encodes them. One floating-point scanline bounds the working storage for x86. Source rendition clipping is irreversible.

Recipe 1 preserves the legacy 8-bit RAW rendition and its brightness defaults, the legacy sRGB interpretation, and the legacy exposure lookup. Existing saved edits use this recipe after migration. New edits use recipe 2.

## Histogram v1

Histogram v1 measures uniformly binned linear RGB in the nominal `[0, 1]` range after exposure and before display or export conversion. The preview histogram includes every pixel of the existing preview render. It uses three separate sets of 256 bins with 64-bit counts. Bin count does not affect the render's precision.

- Finite values in `[0, 1)` go to `floor(value × 256)`. Zero goes to bin 0. Exactly one goes to bin 255.
- Finite values below zero or above one increment their channel's under-range or over-range counter and stay out of the bins. The image totals count a pixel once in each applicable category, even if several channels are out of range.
- NaN and either infinity increment the affected channel's non-finite counter. They contribute to neither bins nor range counts. The preview widget reports this diagnostic if present.
- For each channel, the bins, two range counts, and non-finite count sum to the total pixels measured.

Recipe 2 supplies exposed floating-point scanlines. Recipe 1 supplies the exposed linear values from its existing lookup calculation before the values are encoded as legacy output bytes. Both use the same analysis. The export path uses the same rendering math and requests no histogram for its output file.

## JPEG export

The source revision records the chosen asset ID, decoder, and a SHA-256 digest of the encoded bytes passed to the decoder. Export resolves the current cataloged candidates again and compares that revision with the displayed preview. If the source differs or is unavailable, export stops before staging an output. The selected photo refreshes automatically. Refresh Preview can retry a missing source once it is restored.

JPEG exports default to the resolved source's native rendered dimensions. JPEG inputs use their decoded dimensions within the source limits, and RAW fallback uses its bounded half-size rendition. A maximum-edge override reduces the result with its aspect ratio intact. Quality defaults to 92 on the Qt JPEG encoder's scale. Orientation is baked into pixels, the output embeds sRGB ICC, and source EXIF, IPTC, XMP, and comments are omitted.

The worker creates a unique temporary file in the destination directory, writes and closes the JPEG, validates its dimensions and end marker, and publishes it atomically without replacement. An occupied destination stays intact, including entries created during encoding. A failed cleanup reports the temporary path. Atomic publication covers process-visible replacement behavior. Power-loss durability has not been qualified. The preview and export never write the source image or its catalog fingerprint.

## Imaging roadmap

The preview now includes the linear RGB histogram. The next edit stages are rendered-RGB white balance and then a tone curve. The intended order is source interpretation, white balance, exposure, tone curve, histogram analysis, and output conversion. As stages are added, the histogram will measure their combined result. Display-referred histograms, luminance views, clipping overlays, and final color management remain separate design decisions.
