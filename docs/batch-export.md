# Batch JPEG Export v1

Select one or more Photos in the Library, including a film roll scope, then choose **File → Export Selected Photos as JPEG…**. Enter or browse to an existing absolute destination directory and review the naming mode, collision policy, JPEG quality and maximum output edge. Native size is available. Changing the destination invalidates the previous review. The review shows the final allocated filename for each Photo's committed default Variant, its source revision candidates, and known skips. Source bytes have not yet been verified at this point. Confirm **Export reviewed filenames** to start the sequential export. Cancel stops new work and cooperatively interrupts the current item at safe points. The final report lists exported, skipped, failed and cancelled targets.

## Naming and destination safety

Original source naming uses the primary Asset's filename stem and `.jpg`. Roll naming is available only when every selected Photo has a frame number in one roll. It uses the roll display name, a hyphen, and the frame number padded to at least three decimal digits. Names retain meaningful Unicode and internal whitespace. Forbidden Windows filename characters and ASCII controls become underscores, leading/trailing whitespace and trailing periods are removed, and reserved device stems receive an underscore prefix. The basename is bounded to 180 UTF-8 bytes and 120 UTF-16 units before suffixing, without splitting a Unicode surrogate pair. An empty basename becomes `photo`.

Allocation follows canonical Photo ID order and uses the existing Unicode comparison key to conservatively reserve case-equivalent destination names across platforms. Existing directory entries, including symlinks, and selected source names in that directory reserve their names. The actual filesystem path is also checked. The skip policy marks a conflict as skipped. Numeric suffix allocation tries `-1`, `-2`, and so on before `.jpg`. The review shows the allocated names. No suffix is selected during execution. A destination occupied after review fails that item. Existing no-replace sibling staging and atomic publication protect occupied entries and originals.

## Plan and authorization

The reviewed plan snapshots Photo ID, default Variant ID, the complete committed recipe and its existing deterministic fingerprint, source interpretation, Asset paths and catalog revisions, applicable source candidates and their ephemeral filesystem observations, destination and export settings. Comparison with the full recipe includes dormant saved values as well as effective rendering parameters. The worker receives this plan by value and uses a separate catalog session. There is no catalog migration or persistent job record.

Modern canonical JPEG/RAW and explicit embedded RAW modes use the primary revision. Explicit companion mode uses the existing JPEG/THM candidate order. Historical RAW replay uses the existing JPEG companion and legacy RAW candidate policy. The review retains the relevant candidate revisions and their availability observations. Known size changes, missing candidates, encoded-size admission failures and incompatible crop or film-base bindings are reported before execution where observable. In the multi-candidate path accessible candidates within the encoded-size limits are hashed before decode so changed earlier bytes cannot silently alter selection. The existing canonical loader resolves the actual source using the saved interpretation and verifies the decoded source digest against the reviewed revision. Temporary preview proxies are ineligible. Crop and negative conversion retain their exact source and geometry binding, including the effective input ICC identity for negative conversion.

The batch path renders a fresh canonical decode, routing through the same decoded-image evaluator, resize policy, JPEG encoder, ICC insertion, staging validation and no-replace publication as individual export. It releases the decoded raster before publication. After staged JPEG validation, the worker rehashes the actual source, verifies candidate observations and rereads the reviewed Variant and Asset rows immediately before publication. This verifies bytes even when size and timestamps match. It never substitutes a changed recipe or a different reviewed filename. A stale item fails independently, retaining completed outputs.

## Execution and resource limits

One worker processes items sequentially. The window temporarily pauses new source and edited-thumbnail work, requests cancellation of obsolete render work, releases the active preview and waits for the existing thumbnail and preview loaders to settle before the batch starts. The progress timer keeps the event loop available during that wait and during rendering. The preview is refreshed after the operation. Other catalog editing commands are suspended during this interval. The existing source, geometry, memory and output limits apply to every item. Individual virtual-copy export remains available through the existing Darkroom operation after the batch.

All outputs use the established per-file staging validation (dimensions, exact pinned sRGB2014 ICC and JPEG end marker) and atomic no-replace publication. Completed outputs remain valid after cancellation or failure. Known ineligible and explicitly skipped targets are listed without rendering. An unavailable or unwritable destination and staging I/O failures stop further eligible exports; remaining eligible targets report failure due to the shared destination. Cancellation cannot remove an already published JPEG. Unpublished temporary files are cleaned up using the existing publication helper, with a reported recovery path if cleanup itself fails. No source file, Variant or catalog metadata is written by export.

See [JPEG export](imaging.md#jpeg-export) for the unchanged image semantics and [testing](testing.md) for validation. Explicit virtual-copy batch selection, saved export presets, additional output formats, automatic replacement and generalized scheduling are deferred.

## Qualification measurements

The standalone Windows Release studies use MSVC v142, Qt 5.15.19 and two logical CPUs. These are single-run wall-clock measurements. Process working-set high water includes fixture preparation and any preceding source decode in the same process. The actual GUI fixture includes 35 distinguishable 97×67 JPEGs and one synthetic native Bayer DNG. The direct batch uses quality 91 and an 80-pixel maximum edge, and the GUI uses native size. The test exercises one combined color negative, crop, straightening and rotation. All 36 direct outputs match the individual-export JPEG bytes. The GUI exports the 36 selected default Variants asynchronously. The measured heartbeat gap is the maximum interval between timer callbacks from confirmation until the report, including the initial quiescence wait.

| Architecture | Direct review (ms) | Direct export (ms) | Process peak (MiB) | GUI completion (ms) | GUI maximum event gap (ms) |
| --- | ---: | ---: | ---: | ---: | ---: |
| x64 | 35.45 | 1019.28 | 56.24 | 1149 | 54 |
| x86 | 54.37 | 1119.38 | 54.80 | 1275 | 26 |

The real mixed study uses the documented Ektar negative JPEG, including its qualified film-base patch, endpoints and frame crop, and the Nikon D40 native RAW. Both also receive representative positive tonal adjustments. Quality 92 and native composition dimensions are used. Each final output matched its individual-export reference byte-for-byte on both Windows architectures, preserving the original source digests. [Ektar provenance and reference parameters](film-negative-qualification.md) · [D40 corpus](raw-support.md)

| Architecture | Ektar 1760×1150 (ms) | D40 3039×2014 (ms) | Process peak (MiB) |
| --- | ---: | ---: | ---: |
| x64 | 2224.70 | 3996.87 | 153.38 |
| x86 | 3971.07 | 5786.91 | 153.06 |

The full-resolution roll study uses the existing local 36-JPEG scan fixture under `out/packages/afterimage-Windows-x64-Release-20261222-035333-f805b2c6/test-cases` (112.7 MiB of encoded source data). It applies representative ordinary tonal edits, assigns frame numbers in filename order and exports native-size JPEGs at quality 92 to a temporary directory. These scans are used as workflow/throughput fixtures. The real negative conversion itself is covered by the mixed study above. The roll study uses the production batch executor on a sequential worker and a Qt heartbeat without the main-window layout. Source hashes are checked after export.

| Architecture | Review (ms) | Total (s) | Median item (s) | p95 item (s) | Worst item (s) | Process peak (MiB) | Worker heartbeat max gap (ms) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| x64 | 32.21 | 138.91 | 3.84 | 4.18 | 4.28 | 76.67 | 22 |
| x86 | 37.27 | 247.07 | 6.79 | 7.61 | 7.85 | 76.28 | 23 |

Both architectures exported all 36 full-resolution scans. Processing time includes source verification, decoding, rendering, encoding, final revision validation and publication. The real roll completed in 2 minutes 19 seconds on x64 and 4 minutes 7 seconds on x86, with heartbeat gaps remaining below 24 ms in these runs. The historical x86 build had a narrower address space. Large RAWs remain subject to the [x64 admission checks](raw-support.md#memory-policy). The batch starts without the existing active preview raster or competing thumbnail render. Restoring that preview after publication may require a new decode. No throughput guarantee is inferred from the single 36-frame study.
