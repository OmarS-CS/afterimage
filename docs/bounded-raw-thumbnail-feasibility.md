# Bounded-memory Bayer RAW thumbnail feasibility

This study compares the full native renderer with a qualification-only consumer of its AHD output. The established full-resolution edited-thumbnail pilot and Source Thumbnail v1 remain the Library paths. See the [half-size study](reduced-raw-thumbnail-qualification.md) for the rejected candidate and the unchanged numerical acceptance gates.

## Allocation lifetimes

The pinned LibRaw decoder opens an in-memory stream over the encoded input. Unpack allocates the full unsigned 16-bit sensor mosaic. The M50 CRX decoder can allocate planes, per-tile data, and codec scratch during unpack, then releases that scratch before returning. LibRaw's `raw2image` allocates an independent four-slot unsigned 16-bit image of the active area. AHD allocates one scratch block of `26 × 512 × 512` bytes in the pinned non-OpenMP build and frees it when interpolation returns. LibRaw keeps its sensor allocation and active image until decoder recycle. Its supported `free_image` operation frees the active image. There is no equivalent public operation for releasing only the decoded sensor allocation.

The M50 identifies as 6,288 × 4,056 sensor pixels with a 6,024 × 4,020 active area. Its input buffer is 20.0 MiB. The pinned mosaic allocation formula includes eight extra sensor rows, for a 48.7 MiB allocation. The active packed image is 184.8 MiB and a three-float ROMM raster is 277.1 MiB. These are allocation sizes. At the x64 reference's unpack checkpoint the current private usage was 74.2 MiB and peak commit was 79.4 MiB. The difference includes decoder temporaries and process allocations. It cannot be assigned to a single CRX allocation from those counters alone. The existing path allocates and writes the ROMM raster while the decoder retains both sensor representations and Afterimage retains the encoded input. At that point AHD scratch is already gone.

The prototype uses the same image-wide black and white calibration, WB gains, normalization headroom, packing, and full-frame AHD. It hashes the original buffer, closes LibRaw's input stream with `recycle_datastream`, and releases the buffer between unpack and packing. The packed image stays alive while a synchronous callback reads oriented ROMM scanlines. Each row goes through the shared saved-recipe evaluator, the existing separable area accumulator, and pinned sRGB output. No full-frame ROMM image is allocated. Orientation is applied by indexing the full active mosaic in the exact canonical order, and fractional area weights use the existing formatter-independent accumulator.

Admission before and after unpack uses checked dimensions, a mosaic estimate with pitch allowance, the larger of the encoded buffer plus codec allowance or the packed image plus AHD scratch, and a 96 MiB reserve for process overhead. It caps the estimate at 384 MiB and gives LibRaw a separate 192 MiB unpack allocation limit. It is an admission estimate for a qualification process with one render. Concurrent production decode, I/O, and UI memory would need their own measured margin before discussing rollout.

## Boundaries

The candidate admits ordinary calibrated, square-pixel, three-color Bayer with an unpacked 16-bit mosaic and valid active margins. It rejects X-Trans, monochrome, full-color, packed color or float raster inputs, rotated Fuji layouts, and compressed Phase One data. No source files, authoritative rasters, render versions, or cache identities are written by the candidate.

Independent cropped AHD would need global calibration and normalization, the same CFA origin and sensor margins, a faithful image-border pass, and interior pixels computed with the original AHD grid and neighborhood on both sides of each strip. The pinned implementation tiles AHD internally and writes final values back into a full active canvas. Its public API exposes the finished image, with no stable callback for completed tiles. The row consumer avoids relying on artificial strip borders or committing rows before all AHD dependencies have been resolved.

## Canon M50 stage measurements

The table records two individual Windows x64 Release processes. Each cell gives cumulative milliseconds / current working set / process working-set high water. The operating system records the peak across the full interval, including transient allocations released before a checkpoint. The interval timings varied with host load, so the two runs establish the memory lifetimes without assigning a speedup to any individual stage.

| Checkpoint | Full reference | AHD row consumer |
| --- | ---: | ---: |
| Unpack returned | 543 ms / 84 MiB / 91 MiB | 2,276 ms / 84 MiB / 91 MiB |
| Encoded source released early | — | 2,586 ms / 64 MiB / 91 MiB |
| Active area packed | 769 ms / 269 MiB / 269 MiB | 2,995 ms / 249 MiB / 249 MiB |
| Normalization complete | 1,603 ms / 269 MiB / 269 MiB | 4,931 ms / 249 MiB / 249 MiB |
| AHD returned | 5,751 ms / 270 MiB / 276 MiB | 12,995 ms / 249 MiB / 256 MiB |
| Full float raster allocated | 5,914 ms / 547 MiB / 547 MiB | — |
| Full float conversion and orientation complete | 6,750 ms / 547 MiB / 547 MiB | — |

At the x64 reference peak, private usage was 537 MiB. The row-consumer process reached 246 MiB of peak commit and stood at 239 MiB of private usage after returning from AHD. Closing the encoded input freed approximately 20 MiB of live private allocation before packing. The observed 6.5 MiB rise in process peak at AHD is consistent with the pinned scratch allocation.

Across three x86 M50 row-consumer runs the working-set high water was 255.2–255.3 MiB, with approximately 245 MiB peak commit. Its proactive estimate was 336.2 MiB. In the first run, checkpoints after unpack, early input release, packing, and AHD returned at 693, 849, 1,068, and 8,190 ms. The first thumbnail took an additional 1,005 ms of row conversion, edits, downsampling and ICC output. The conventional x86 reference caps this source before unpack. The half-size comparison generated the first thumbnail in approximately 5.0 seconds at 199.1 MiB working set and 189.1 MiB peak commit on x86 in the same series. Its previous quality decision still applies.

All 32 full/row PNG pairs from the seven Bayer samples and the existing rotated artificial target were byte identical on Windows x64 Release. All 32 row PNGs also matched Windows x86 Release byte for byte. Ubuntu GCC Release independently reproduced all four PNG digests for the Canon M50, Nikon D40, and rotated artificial target. This covers the previously failing artificial target, the odd active Nikon D40 width, and the strong combined edit. Exact encoded identity establishes MAE, p99 and bias of zero and SSIM of one on these fixtures. There were no visual differences in the paired outputs. The X-T1 fixture exercised rejection before unpack.

The synthetic lifecycle also compares strong edits at a 71-pixel output with a rotated native raster and checks repeatability, read-only source hashes and a cancelled row handoff. Since the full-frame AHD path met the M50's 256 MiB target in the x86 measurement, a separate strip demosaicer would add complexity without addressing a demonstrated memory requirement. The measured headroom under the design target is less than 1 MiB in that run. The retained sensor and packed image are the largest remaining costs, and full AHD still dominates generation time.

## Source fallback investigation

The source worker and edited worker already have independent queues. The trace distinguishes the source worker's serialized queue from GUI completion and repaint. The original realistic x64 run's slowest cold observation took 802 ms. Of that, 476 ms was queue time, 160 ms was the two SHA-256 passes including the first pass's file reads, 103 ms was JPEG decode, 12 ms was the second file read, and 43 ms was PNG publication. The publication lock attempt took 11 ms within that interval and succeeded. The same run's slowest warm observation took 407 ms, including 322 ms of queue time and 75 ms of SHA-256 and its reads. GUI delivery and repaint occupied less than 6 ms in both observations.

The source loader now retains a bounded JPEG prefix during the existing SHA-256 lookup. On a cache miss it decodes those exact bytes when the whole observed file fits the 8 MiB limit. The extra captured byte detects growth beyond the observed length. Larger inputs retain the ordinary bounded reader, and the delegate still checks its source stamp before publishing usable pixels. The cache key, exact digest, JPEG decoder, profile conversion, cancellation boundary, PNG publication and queue policies retain their existing roles. This removes the demonstrated second read and second digest for eligible cold JPEGs. A warm hit still reads and verifies the entire image before reuse.

The next measurements pooled visible first paints from three runs per architecture and workload. Each cell gives sample count / median / p95 / worst in milliseconds. The realistic fixture rapidly revisits five viewport positions, uses 12 MP JPEGs of 7,762,659 bytes for most cells, and keeps the production edited worker enabled. It holds the intermediate viewports for 180 ms and the final viewport for 1 s, so cells that leave before a source result are censored. In the corrected realistic runs, 17 of 17 x64 and 16 of 16 x86 cold paints coincided with active edited work at delivery. The corresponding warm counts were 29 of 32 and 26 of 31. There were no unrelated regression test processes during these runs.

| Windows Release workload | Architecture | Cold generation | Warm disk |
| --- | --- | ---: | ---: |
| Small fixture, before | x64 | 42 / 196 / 332 / 359 | 42 / 20 / 45 / 54 |
| Small fixture, before | x86 | 42 / 253 / 888 / 1,090 | 42 / 31 / 81 / 151 |
| Small fixture, corrected | x64 | 42 / 132 / 259 / 261 | 42 / 22 / 43 / 50 |
| Small fixture, corrected | x86 | 42 / 127 / 328 / 1,940 | 42 / 20 / 41 / 53 |
| Small fixture, concurrent four-slot CTest | x64 | 28 / 249 / 1,316 / 1,426 | 28 / 127 / 684 / 705 |
| Small fixture, concurrent four-slot CTest | x86 | 28 / 221 / 357 / 425 | 28 / 46 / 90 / 95 |
| Realistic, before | x64 | 10 / 150 / 802 / 802 | 20 / 118 / 478 / 670 |
| Realistic, corrected | x64 | 17 / 138 / 913 / 913 | 32 / 119 / 470 / 544 |
| Realistic, corrected | x86 | 16 / 103 / 879 / 879 | 31 / 131 / 508 / 557 |

Two of the original x64 realistic passes completed both series. The old minimum of five visible paints ended the remaining x64 pass and all original x86 realistic passes during cold generation. The partial x64 pass recorded three cold paints with median 126 ms and p95 and worst 888 ms. The partial x86 passes recorded nine cold paints with median 126 ms and p95 and worst 775 ms. They never reached the warm measurement and their cold values are highly censored. The updated harness reports the visible samples even when fewer than five become ready.

The correction removes a measured stage, but the realistic p95 targets of 500 ms cold and 250 ms warm were still missed. In the corrected x64 and x86 cold p95 observations, queue time was 663 and 617 ms, JPEG decode was 109 and 136 ms, and SHA-256 with file reads was 87 and 78 ms. The publication lock attempts succeeded in approximately 8 ms each. At the warm p95, the two architectures showed 357 and 360 ms of queueing, with 105 and 138 ms spent hashing and reading the requested source. Those traces identify the dominant costs. They do not establish a stable wall-clock speedup for the realistic workload.

The concurrent rows pool two corrected runs per architecture alongside that architecture's Release CTest suite. The x64 result reproduced the multi-second-class tail. The worst cold paint spent 1,337 ms queued and 77 ms in publication. The worst warm paint spent 667 ms queued and 20 ms reading the cache. The x86 concurrent runs met both p95 targets under their observed load. These runs sampled different host load intervals and do not demonstrate that x86 is intrinsically faster.

## Reproduction

Run `afterimage-qt-shell-test -platform offscreen --qualify-half-size <source-or-synthetic> <existing-output-directory> <full|half|rows>` in fresh processes. The `rows` mode retains full AHD and uses incremental ROMM conversion. Use `--compare-half-size <full.png> <rows.png>` for the pinned-sRGB measurements. The runner emits monotonic checkpoint times, working-set high water, and Windows private usage and peak process commit counters.

Run `afterimage-qt-shell-test -platform offscreen --measure-fallback-latency` for the small scroll fixture. Add `realistic` for a short-dwell scroll over 12 MP edited JPEGs with the production worker enabled. Timed events separate queueing, file stamps, hashing and its reads, cache lookup, bounded JPEG reads and decode, color transform, cache publication and its lock and eviction subintervals, GUI dispatch, and visible repaint. Embedded RAW probe, read, and embedded JPEG decode are grouped together in the decode column.

## Next decision

The next proposed phase is a bounded source-verification throughput study. Start by benchmarking byte-identical SHA-256 implementations and file-read costs under the realistic viewport workload. Preserve exact verification and the existing cache-key bytes. Consider reducing time spent on obsolete viewport work only if the traces still attribute long waits to those requests after verification is faster. Keep incremental AHD in the qualification harness while its 256 MiB margin and full AHD latency are this workload-dependent. Hold production RAW integration, X-Trans, and a separate strip implementation for architectural review.
