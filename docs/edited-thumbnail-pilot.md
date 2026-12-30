# On-demand edited-Variant thumbnails

The pilot runs for visible Grid cells in All Photos and Manual Collections, including their search and facet results. The tile resolves the saved default Variant, identified by copy number zero. Choosing or editing a virtual copy leaves the tile on the default Variant. Library List, import review and results, Details, Afterimage previews, and export use their existing paths.

An identity default keeps Source Thumbnail v1. Exposure and the Highlights and Shadows v1 component apply in all recipe versions. Recipes 3 and 4 can also become non-identity through rendered RGB gains. Recipe 4 adds the master curve. A curve with every point on the diagonal is identity. Recipe versions 1 and 2 ignore stored gains, and versions 1 through 3 ignore stored curves.

## Pixel path

On a miss, the thumbnail worker uses the canonical source loader shared by preview and export. This includes saved interpretation and fallback mode, full-size oriented JPEG decoding, and LibRaw's full native raster for RAW-native Variants. Native development uses the same [RAW admission checks](raw-support.md#memory-policy) as the canonical full-resolution renderer. An over-budget RAW keeps its source fallback. A companion or embedded JPEG contributes edited pixels only when the saved source policy uses it as the canonical source.

Managed output uses the canonical scanline edit evaluator at full source resolution with histogram accumulation disabled. The existing separable area sampler integrates pixel coverage horizontally and vertically in linear working RGB. It accumulates in double precision with a float intermediate row and an aspect-preserving fit inside 128 × 128. Images already within the box retain their dimensions. The worker streams edited scanlines into the sampler. Native RAW still holds the full decoded float source raster. Color version 1 uses the pinned ROMM-to-sRGB2014 media-relative ICC transform with black point compensation, followed by RGB888 quantization. Compatibility sources use the established legacy renderer first, preserving its version-specific encoded output. Resizing that output interprets the sRGB codes into linear light for area averaging and pinned sRGB output.

## Identity and storage

The persistent filename is SHA-256 over a colon-delimited UTF-8 record. In order, the fields are the `edited-thumbnail` tag, Photo UUID, default Variant UUID, resolved Asset UUID, exact source byte SHA-256, decoder kind, source interpretation version, saved source mode, encoded-color version, recipe fingerprint, requested square edge, edited render version, edited color version, and pinned sRGB profile SHA-256. Render version 1 covers full decode and orientation, edit evaluation, aspect fit and the area sampler. The source bytes and interpretation determine any embedded ICC input profile. The key is shared across Grid scopes, filters, search and sort. The monitor transform runs on the retrieved sRGB image at display time.

The recipe fingerprint is SHA-256 over ASCII `recipe:1:<recipe-version>:<exposure-tenths>`. Recipes 3 and 4 append red, green and blue gains as decimal thousandths separated by colons. Recipe 4 appends the canonical point list from `MasterToneCurve::toText()`. Coordinates are `0`, `1`, or three decimal digits after the point. A diagonal curve is encoded as `0,0;1,1`. A saved crop appends `:crop:` and its versioned serialization. Nonzero user rotation appends `:rotation:1:<quarter-turn>`. Nonzero straightening appends `:straightening:1:<signed-centidegrees>`. Nonneutral highlights and shadows append `:highlights-shadows:1:<highlights>:<shadows>`. Nonneutral saturation and vibrance append `:saturation-vibrance:1:<saturation>:<vibrance>`. Each component participates before downsampling and omits identity values to preserve existing cache keys. Ignored recipe fields are omitted. [Rotation v1](rotation.md) · [Straightening v1](straightening.md) · [Highlights and Shadows v1](highlights-shadows.md)

Edited Thumbnail v1 uses lossless RGB PNG, pinned `sRGB2014.icc`, and the same validation, atomic publication, and approximate LRU implementation as Source Thumbnail v1. It uses a separate `library-edited-thumbnails/<catalog-sha256>/<key>.png` root under Qt's per-user cache location with a 256 MiB budget across catalogs. A separate 128-entry memory cache holds edited tiles and recent probe outcomes. The source cache retains its own 128-entry memory cache and 1 GiB disk budget. Each disk root has its own eviction and publication lock. Missing, corrupt, mis-keyed or misprofiled PNGs become misses. Deleting the edited root loses disposable images only.

Enabled Film-Negative v1 conversion is an effective edit and appends `:film-negative:` followed by the versioned persisted component to the recipe fingerprint. Disabled conversion contributes nothing to the existing key. The default Variant's source-bound inversion is evaluated before ordinary tonal edits, geometry and downsampling. Source Thumbnail v1 can remain visible as an unconverted negative if edited generation is unavailable or inadmissible. [Film-Negative Processing v1](film-negative.md)

## Scheduling and fallback

Grid painting queues the existing source request first. The edited queue accepts visible rows after the source worker has returned a result or placeholder. The source tile stays available during edited work. One edited worker and a queue of at most 32 visible requests are independent of the source worker. There is no prefetch. Scrolling drops queued work and current visibility is checked before dispatch and completion. Duplicate requests for a Photo share one current worker result. A still-running obsolete render may finish, but its result cannot replace a cell that has changed identity or left the viewport.

Each edited request checks the saved default Variant and existing filesystem identity and revision stamps. A current memory entry can be reused after stamp comparison. On a cold request, the canonical source loader offers candidates in its normal decode order. A candidate can use disk after hashing its current bytes. A failed candidate permits the usual fallback rules to proceed. Publication rechecks source paths, stamps and the saved default Variant. The window invalidates a default recipe's tile when saving starts and uses its source fallback until saving completes. Changes observed by the worker clear an older visible tile before replacement generation. Failed renders retain the source tile and are suppressed in memory while their recipe and source observations stay current. Cache write failure leaves the generated image usable in memory.

The selected source needs a filesystem revision stamp before a new edited result can be displayed. If validation cannot establish that stamp, the Grid continues to use the source fallback.

The cache integrates with Grid display only. It writes disposable PNGs and is independent of catalog edits, source metadata, the authoritative render and export eligibility.

## Measurements

Release measurements use a new catalog and initially empty cache per sample on Windows 11. The JPEG is a generated 4,032 × 3,024 RGB gradient. The D40 and M50 are the existing RAW qualification samples. Source time includes canonical source resolution, the cold lookup's digest, and full decoding or native development. Full edit time includes scanline source color conversion and editing, with the measured area and output work excluded. Area and color includes sampling, ICC output and quantization. PNG time includes cache validation and publication. Peak is process working-set high water, including fixture setup. Disk-hit time includes digest verification.

| Build and sample | Cold wall | Source | Full edit | Area and color | PNG publication | Peak working set | Disk hit | PNG bytes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| x64, 12 MP JPEG | 3,044 ms | 134 ms | 2,700 ms | 169 ms | 24 ms | 99 MiB | 8 ms | 3,990 |
| x64, Nikon D40 | 1,578 ms | 1,439 ms | 19 ms | 83 ms | 21 ms | 155 MiB | 43 ms | 19,465 |
| x64, Canon M50 | 7,193 ms | 6,765 ms | 62 ms | 308 ms | 26 ms | 551 MiB | 157 ms | 16,033 |
| x86, 12 MP JPEG | 4,540 ms | 152 ms | 4,184 ms | 161 ms | 23 ms | 99 MiB | 12 ms | 3,989 |
| x86, Nikon D40 | 1,991 ms | 1,837 ms | 23 ms | 90 ms | 21 ms | 154 MiB | 62 ms | 19,466 |
| x86, Canon M50 | 217 ms | 210 ms | — | — | — | 49 MiB | — | — |

On x86 the M50 hit the existing RAW memory limit and produced no edited PNG. Its test companion was usable as a source fallback in 42 ms. Across both builds, RAW companion fallbacks took 36–45 ms. The five published files averaged 12.3 KiB. Those are sample sizes, with no estimate of a production catalog's size distribution. [RAW corpus and memory policy](raw-support.md#reproducible-camera-corpus)

With other tests running, filesystem revalidation of a memory hit took 8–9.5 ms on the small JPEG fixture in the Windows Release retest. A current in-memory tile is already available to paint during revalidation. The initial Grid fallback took 121–132 ms. The 39-Photo fixture jumped across four viewports. Its final visible fallback took 1.70–2.33 s, with the 5 ms UI timer firing 338–461 times while waiting. The edited cache held 17–18 entries at that point. The small-budget fixture evicted one of two edited entries and left its Source Thumbnail cache entry present. The representative runs did not fill the 256 MiB budget.

The same fixture in the final Ubuntu Release retest took 6.4 ms to revalidate a memory hit and 5.1 ms to hit disk. The initial fallback took 106 ms. The final visible fallback took 391 ms, with 58 UI timer events and five edited entries published by then.

## Next decision

The LibRaw half-size qualification found quality failures in Bayer and X-Trans. The production pilot continues to use this full-resolution path. [Qualification and proposed next candidate](reduced-raw-thumbnail-qualification.md)

Sharpening v1 is evaluated at native composition resolution before the existing edited-thumbnail area downsampler. Its version and three fixed-precision parameters enter the recipe fingerprint only when amount is nonzero, preserving all unsharpened cache keys, including recipes with dormant sharpening parameters. The qualified rolling-row filter does not change the production RAW decoder or Source Thumbnail v1. [Sharpening v1](sharpening.md)
