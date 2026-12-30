# Native-region interactive preview integration qualification

The [adaptive memory follow-up](adaptive-memory-qualification.md) measured repeat traversal and pressure fallback in a separate test command. The widget results here still describe the original fixed budget.

**Recommendation** — Keep progressive native delivery in qualification. It delivers exact centre detail earlier, but the large viewport repeatedly evicts its working set and the 100 ms p95 target remains unmet. See [test outcomes and retries](testing.md#native-region-interactive-preview-integration-qualification).

## Findings

Every one of the 180 Windows viewport requests reached complete coverage. All 2,436 checked display rectangles matched the corresponding full-composition reference exactly. All eight final burst images passed the separate full-frame check. Each real study verified the original file digest after completion. The x64 and x86 studies used the same fixture digests.

**The 100 ms p95 first-useful-paint target was missed overall.** Across the same five fixture and extent combinations per build, pooling six samples each gives the following descriptive results. D40 appears at two sizes. This mix establishes no fixed performance ranking between processor architectures. Each arm ran in a fixed order, and elapsed times varied substantially under host load.

| Build | Path | First median/p95 ms | Complete median/p95 ms | First within 100 ms |
|---|---|---:|---:|---:|
| x64 | Production native | 1770/4185 | 1770/4185 | 0/30 |
| x64 | Cold | 189/437 | 2369/3175 | 3/30 |
| x64 | Warm | 109/217 | 1336/3425 | 9/30 |
| x86 | Production native | 958/5245 | 958/5245 | 0/30 |
| x86 | Cold | 114/286 | 1351/5938 | 14/30 |
| x86 | Warm | 47/247 | 500/5896 | 20/30 |

- At the smaller sizes all 768 warm patch lookups hit. Cold median preparation across these cases took 318–1,402 ms per viewport and warm preparation took at most 0.02 ms. The remaining warm median filter time was 107–486 ms and ICC time was 312–901 ms. Monitor setup alone accounts for very little of the warm cost. The last ready patch reached the completed widget paint within 31 ms across the paired requests. GUI timer gaps still reached 322 ms during an x64 cold run.
- At 1600 × 900 the visible float32 RGB alone would require 16.48 MiB. Neither build reused a single patch on a complete repeat. Fixed centre-first traversal of 35 patches evicted the survivors before reaching them. The warm D40 workload on each build incurred 210 misses and 210 evictions. The benefit there comes from progressive delivery. At one second, average exact coverage was only 27.7% on x64 and 22.6% on x86. Complete median time increased on x64. On x86 the warm median improved but the p95 remained above the baseline. No larger cache or alternate eviction policy was tested.
- The 96 superseded burst submissions comprised six coalesced pending requests and 90 obsolete workers. They consumed about 803 ms of worker wall time summed across runs. No obsolete worker completed an output row in these bursts. Maximum observed cancellation-to-worker-exit time was 26.4 ms. No queued stale handoff arrived in the bursts. The pending-change checks exercise the generation guard independently. No adjustment caused an extra source-loader request.
- Fit still requires seconds. One post-burst D40 Fit took 22.77 s on x86. A centre patch cannot stand in for this work. Screen availability for actual slider interaction, concurrent full rendering and sustained multi-pane performance remain unqualified.
- Sampled private memory rose by 10.88–21.02 MiB relative to first Fit. None of the measured serial interactive sequences exceeded the earlier process high-water marks. The largest x86 peak through interaction was 152.70 MiB working set and 140.84 MiB committed. Even the largest cache only used 11.96 MiB of pixel payload. These admitted fixtures leave the near-limit RAW and concurrent headroom questions open.

## Isolation and ownership

Only the Qt shell test executable's `--native-check` and `--native-study` commands activate this investigation. The production view grants the harness access to its viewport mapping through a friend declaration. The test installs an event filter on a real `PhotoPreviewView`. Fit, middle-drag, native zoom, pane bounds and committed comparison state use the existing view. The filter takes over native painting for the experiment. The test drives request changes explicitly. This is an integration experiment below the MainWindow controls and catalog commands. The test exercises snapshot transitions at the preview boundary. It leaves authorization and undo stack mutation with their existing owners.

The source comes from the existing verified native decode or RAW development path. A request holds implicitly shared Qt rasters or the existing shared RAW image. `PhotoPreviewLoader::render` handles production tonal drafts and committed Fit, including the committed histogram. The experimental native request carries no histogram or export token. Settled Fit and final native export still require their respective full-composition traversals. A current visible patch only supplies display pixels.

### Native evaluation

`tests/frontend/native_region.hpp` implements the sharpening-only evaluator. The requested rectangle is in the final upright, cropped, straightened and quarter-turned composition. Expand by the production Gaussian support `(3 * radiusTenths + 9) / 10` on each side for active sharpening. This also covers the local 3 × 3 halo limiter. Intersect the expanded rectangle with the composition. Run the production sharpening row traversal on the resulting domain and emit only the interior. Any artificially reflected exterior tap is beyond the support of every retained pixel. The production reflection rule still applies at true composition boundaries.

The reader uses the previously qualified signed linear ROMM float32 pre-spatial pixels, including negative conversion and the ordinary edits before geometry. A cache miss may fill the expanded rectangle or stream the required rows directly in strips of 16. The same production filter, row output and monitor conversion serve both cases. The output working strip holds at most 16 rows, and the display patch is RGB888. No viewport-sized working raster is needed.

### Lifetime, cache and pressure

One evaluator belongs to a single test inspection session. Only one QThread at a time may enter it. It retains a most-recently-used list of at most 32 rectangles with a shared 12 MiB pixel payload limit. A patch contains up to 256 × 192 requested pixels plus at most nine pixels of pre-spatial support on each side. The maximum interior allocation is 274 × 210 × 12 = 690,480 bytes. Eighteen full interior entries fit. An entry can supply a smaller requested footprint through containment. Hits move it to the front. Evict from the tail **before** allocating a replacement. An interrupted fill cannot enter the list.

The cache key uses verified Asset identity, content SHA-256, decoder, source interpretation and input ICC identity, native and composition dimensions, a verification epoch, numerical representation and the complete pre-spatial recipe. The three sharpening values are removed only from this intermediate key. A new source lifetime or catalog requires a new epoch. Variant and recipe changes always supersede display delivery. Identical verified pre-spatial inputs may share working pixels. Exposure, white balance, tone curves, color, negative conversion and geometry changes require fresh pre-spatial evaluation. A changed monitor digest replaces the output transform and display generation while preserving reusable working pixels.

The evaluator reserves 512 KiB of explicit per-patch scratch before permitting cache payload and falls back to direct evaluation if a cache entry cannot fit. Smaller budgets reject the request. This reservation covers bounded pixel and row storage. Qt runtime allocations, ICC internals, the already developed source, published display patches and pending handoff require additional headroom. A production owner must grant this budget from the remaining application allowance. The test exercises injectable limits and retains the existing source and native display limits. It does not establish a global concurrent allocation guarantee.

### Concurrent headroom

The production RAW check in `rawMemoryFits` reserves 160 MiB for concurrent output on x86 inside a 768 MiB estimate. On x64 it reserves 704 MiB inside 4,096 MiB. These figures already cover other work. They are neither available-heap measurements nor new cache entitlements. For scale, the x86 display cap permits 6 MiB of tightly packed RGB888 pixels across panes. Together with 12 MiB of cached floats and 0.5 MiB scratch, that is 18.5 MiB in named allowances before row padding, queued images, Qt backing storage, ICC internals, thread and allocator costs. One queued 256 × 192 comparison pair accounts for up to another 288 KiB of packed pixels. A second pair may be in progress. These figures are a planning estimate.

The [previous contention runs](spatial-preview-qualification.md) measured x86 working-set peaks of 242.30 MiB for the D40 and 309.61 MiB for the SX100 alongside an independent thumbnail loader. That was a different workload. The new paired runs isolate sharpening and do not repeat that concurrent experiment. A correct integration must admit retained working storage alongside the already verified raster and other admitted work, cancel and drain the previous worker before a second one begins, and drop optional storage before competing for output reserves. The synthetic pressure checks demonstrate that correctness survives losing the cache.

### Delivery protocol

The gated worker follows the loader's single-active/latest-pending QThread pattern. The GUI captures a generation, immutable inputs, monitor, epoch and exact visible rectangle. A new request supersedes the old one and requests interruption. The worker checks cancellation at row and patch boundaries. Each handoff carries the generation. A changed source, catalog, Variant, recipe, monitor or viewport must issue a new request or cancel explicitly. The GUI also checks current native mode, comparison state and requested rectangle. It rejects obsolete delivery even if computation finished before cancellation. The GUI owns accepted patches. A semaphore permits one queued result while the worker can prepare the next. Destruction cancels outstanding work and waits for the worker.

Centre-first patches give an early useful area. The view paints received pixels at native scale and shows pending coverage elsewhere. Comparison pairs the same physical region on both sides before delivery and uses the committed comparison baseline. Both panes share the display budget, which is 2,097,152 total native pixels on x86 and 4,194,304 on x64. The 1600 × 900 case exceeds the pre-spatial budget even without halos. The disposable LRU can evict or refill entries as it advances.

## Measurement protocol

The [photographic fixtures](noise-qualification.md#reproduction-and-fixtures) include the NASA digital JPEG, Nikon D40 NEF, cropped D40 with +2.50° straightening and 90° clockwise rotation, and color-converted Ektar JPEG negative. The production native baseline uses `renderPreviewRegion` once over the requested viewport. The candidate uses the same widget, request clock, source, monitor and visible extent. This measures a fresh native request for changed parameters and excludes the existing pan-only overlap optimization. The production full-image tonal draft, committed Fit and full-frame RGB reference are timed separately. Production native, cold progressive and warm progressive runs use two repetitions of a three-setting sharpening sequence. Amount, radius and threshold are 70%/0.8/0.002, 145%/1.7/0.003 and 190%/3.0/0.006. Cold clears the evaluator each time. Warm continues with the last cold cache and permits eviction. It does not guarantee hits.

Time begins at request submission. The first useful and last complete times come from completed Qt widget paints of current-generation pixels. Coverage counts the area of disjoint current patches actually painted by each deadline divided by visible native image area. Superseded work and placeholders cannot complete a sample. A 5 ms precise timer records GUI servicing gaps. Measurements use Qt offscreen and exclude desktop compositor scan-out, slider debounce and user input-device latency. Median and p95 use nearest rank. With six samples the p95 is the observed maximum. These small paired series support feasibility judgments and have limited precision under host contention.

Validation records SHA-256 over RGB row data excluding alignment padding after the timed paint. The test then renders the entire native composition at each setting, checks each corresponding rectangle and drops that reference. The process high-water measurements for interaction precede this separate reference allocation. A separate continuous burst submits twelve changes at approximately 12 ms intervals, allowing the event loop to run, then measures the final paint and restored committed Fit.

## What the checks establish

The focused synthetic check compares every byte of 81 native RGB888 region results against the corresponding rectangle of a complete production frame. Cases include a single pixel, two-pixel strips, a narrow crop, edge intersections, orientation, nonzero straightening, monitor substitution and cache pressure. The worker can render with the cache disabled, directly stream under a 512 KiB scratch allowance, refill after eviction, and refuse admission one byte below that allowance. Tests reject an unverified epoch and embedded proxy and interrupt a fill before it enters the cache. The numerical check at this integration boundary concerns display bytes. The independent [sharpening qualification](sharpening-qualification.md) and [working-pixel region checks](spatial-preview-qualification.md) cover earlier numerical boundaries.

The interaction check drives the view from Fit into native mode and changes the visible rectangle by middle drag and resize. It supersedes pending work with different sharpening, undo and redo snapshots, monitor profile, Variant, source revision, catalog lifetime, geometry and comparison mode. Both comparison sides and the restored frame are checked. Region coverage is calculated at widget paint, and the oracle checks the handed-off RGB pixels. No screen capture or compositor timing is implied.

There are three limits on interpreting these checks.

- The test controller injects invalidations. It cannot discover a missed production signal for a same-sized image. Production must invalidate on every such transition, including loss of authorization, before any queued delivery can be painted. The actual MainWindow controls, history stack, catalog validation and export gates remain outside the experiment.
- Comparison pairs both sides before presentation. One active pre-spatial identity means that differing Before and After tonal recipes can evict one another on every patch. Both sides leave gaps black, with a shared pending indication on the After side. The comparison check establishes alignment and content, without a dual-pane latency claim.
- The experiment measures a fresh native request on each edit. It excludes the production already-full-size display shortcut and pan overlap copying. The maximum timer gap estimates GUI availability during timed requests only. It cannot measure how a physical input event waits before submission.

## Windows Release measurements

Runs used the same two logical CPUs and serial tests. All timings are milliseconds. Each row below represents six completed requests. Native sizes are physical pixels. The four values in each coverage cell are mean percentages at 100, 250, 500 and 1,000 ms. Gap is the largest measured interval between GUI timer or paint service observations. It includes delays in scheduling the test process.

| Fixture | Extent | Path | First median/p95 | Complete median/p95 | Coverage 100/250/500/1000 | Max gap |
|---|---|---|---:|---:|---:|---:|
| x64-d40 | 960x640 | production | 1208/1921 | 1208/1921 | 0.0/0.0/0.0/0.0 | 116 |
| x64-d40 | 960x640 | cold | 146/273 | 1403/2037 | 1.3/13.3/33.3/70.4 | 38 |
| x64-d40 | 960x640 | warm | 99/267 | 1197/1614 | 4.0/16.0/38.7/80.2 | 48 |
| x64-d40 | 1600x900 | production | 2929/3710 | 2929/3710 | 0.0/0.0/0.0/0.0 | 39 |
| x64-d40 | 1600x900 | cold | 116/196 | 2610/3628 | 1.1/5.7/15.4/35.7 | 50 |
| x64-d40 | 1600x900 | warm | 138/217 | 3378/4140 | 0.6/5.1/11.9/27.7 | 41 |
| x64-digital | 960x640 | production | 1908/4214 | 1908/4214 | 0.0/0.0/0.0/0.0 | 47 |
| x64-digital | 960x640 | cold | 236/437 | 2335/3077 | 0.0/4.0/13.3/34.7 | 40 |
| x64-digital | 960x640 | warm | 168/212 | 1541/1763 | 0.0/9.3/24.0/63.9 | 50 |
| x64-ektar | 960x640 | production | 1249/1407 | 1249/1407 | 0.0/0.0/0.0/0.0 | 100 |
| x64-ektar | 960x640 | cold | 189/652 | 2439/3175 | 0.0/8.0/18.7/37.4 | 322 |
| x64-ektar | 960x640 | warm | 62/140 | 821/1381 | 5.3/26.7/53.1/88.7 | 121 |
| x64-geometry | 939x640 | production | 1683/2807 | 1683/2807 | 0.0/0.0/0.0/0.0 | 53 |
| x64-geometry | 939x640 | cold | 228/330 | 2090/2674 | 0.0/6.8/19.1/41.8 | 38 |
| x64-geometry | 939x640 | warm | 104/153 | 1229/1656 | 1.4/15.0/35.9/74.4 | 47 |
| x86-d40 | 960x640 | production | 875/958 | 875/958 | 0.0/0.0/0.0/100.0 | 29 |
| x86-d40 | 960x640 | cold | 217/268 | 1896/3242 | 1.3/9.3/20.0/44.9 | 163 |
| x86-d40 | 960x640 | warm | 117/191 | 1219/1620 | 1.3/16.0/40.0/78.7 | 75 |
| x86-d40 | 1600x900 | production | 3631/6498 | 3631/6498 | 0.0/0.0/0.0/0.0 | 89 |
| x86-d40 | 1600x900 | cold | 187/466 | 5610/8442 | 0.0/3.4/9.1/19.3 | 236 |
| x86-d40 | 1600x900 | warm | 127/368 | 3097/6866 | 0.6/4.6/10.8/22.6 | 51 |
| x86-digital | 960x640 | production | 960/1919 | 960/1919 | 0.0/0.0/0.0/50.0 | 36 |
| x86-digital | 960x640 | cold | 89/158 | 1271/3278 | 5.3/14.7/33.3/69.1 | 32 |
| x86-digital | 960x640 | warm | 43/47 | 471/530 | 16.0/46.7/98.2/100.0 | 14 |
| x86-ektar | 960x640 | production | 989/1254 | 989/1254 | 0.0/0.0/0.0/50.0 | 17 |
| x86-ektar | 960x640 | cold | 97/143 | 1119/1579 | 4.0/13.3/37.3/82.0 | 14 |
| x86-ektar | 960x640 | warm | 36/56 | 430/466 | 17.3/53.8/100.0/100.0 | 12 |
| x86-geometry | 939x640 | production | 819/828 | 819/828 | 0.0/0.0/0.0/100.0 | 12 |
| x86-geometry | 939x640 | cold | 79/90 | 896/1269 | 8.2/23.2/49.5/96.1 | 22 |
| x86-geometry | 939x640 | warm | 38/77 | 488/688 | 16.4/48.2/93.9/100.0 | 17 |

### Time in the candidate worker

Counts are totals across six requests. Clearing before each cold sample is separate from eviction under capacity pressure. Times are per-request medians of total work on that viewport. Prepare includes generation of pre-spatial pixels, input profile work and cache lookup. Filter includes traversing production sharpening rows and copying output. ICC includes monitor setup, display transformation and copying RGB888 strips. Setup is also shown separately. Overlap with GUI painting and differences between medians prevent adding columns to recover the median paint latency.

| Fixture | Extent | Path | Hits/misses/evictions | Prepare | Filter | ICC | Setup | Max cache MiB |
|---|---|---|---:|---:|---:|---:|---:|---:|
| x64-d40 | 960x640 | cold | 0/96/0 | 318.16 | 345 | 650 | 28.82 | 8.41 |
| x64-d40 | 960x640 | warm | 96/0/0 | 0.02 | 412 | 736 | 0.00 | 8.41 |
| x64-d40 | 1600x900 | cold | 0/210/72 | 753.78 | 667 | 1148 | 14.31 | 11.96 |
| x64-d40 | 1600x900 | warm | 0/210/210 | 854.85 | 775 | 1552 | 0.01 | 11.96 |
| x64-digital | 960x640 | cold | 0/96/0 | 1196.29 | 361 | 732 | 26.38 | 8.41 |
| x64-digital | 960x640 | warm | 96/0/0 | 0.02 | 468 | 901 | 0.00 | 8.41 |
| x64-ektar | 960x640 | cold | 0/96/0 | 1402.19 | 379 | 601 | 21.14 | 8.41 |
| x64-ektar | 960x640 | warm | 96/0/0 | 0.02 | 291 | 541 | 0.00 | 8.41 |
| x64-geometry | 939x640 | cold | 0/96/0 | 958.45 | 416 | 683 | 26.55 | 8.09 |
| x64-geometry | 939x640 | warm | 96/0/0 | 0.02 | 486 | 697 | 0.00 | 8.09 |
| x86-d40 | 960x640 | cold | 0/96/0 | 640.88 | 335 | 924 | 11.34 | 8.41 |
| x86-d40 | 960x640 | warm | 96/0/0 | 0.02 | 318 | 877 | 0.01 | 8.41 |
| x86-d40 | 1600x900 | cold | 0/210/72 | 1722.65 | 1084 | 2767 | 12.24 | 11.96 |
| x86-d40 | 1600x900 | warm | 0/210/210 | 1109.17 | 572 | 1548 | 0.02 | 11.96 |
| x86-digital | 960x640 | cold | 0/96/0 | 748.05 | 155 | 360 | 5.80 | 8.41 |
| x86-digital | 960x640 | warm | 96/0/0 | 0.02 | 111 | 340 | 0.00 | 8.41 |
| x86-ektar | 960x640 | cold | 0/96/0 | 680.02 | 113 | 325 | 5.93 | 8.41 |
| x86-ektar | 960x640 | warm | 96/0/0 | 0.01 | 119 | 312 | 0.00 | 8.41 |
| x86-geometry | 939x640 | cold | 0/96/0 | 461.48 | 107 | 301 | 5.87 | 8.09 |
| x86-geometry | 939x640 | warm | 96/0/0 | 0.01 | 107 | 327 | 0.00 | 8.09 |

### Settled work and process memory

Each timing pair gives median/p95 across three settings. Draft and Fit include production loader callbacks and widget repaint. Full times a native full-frame RGB888 display reference traversal, excluding verification and export. Parts counts the baseline rectangles and progressive patches independently checked against the full-frame references. Sampled private growth is the largest recorded private allocation above the initial Fit sample during the interactive sequence. Peak values are Windows process high-water counters for resident working set and committed memory, including source development. All memory figures use MiB.

| Fixture | Production draft | Committed Fit | Full | Parts | Sampled private growth | Peak working/commit through interaction |
|---|---:|---:|---:|---:|---:|---:|
| x64-d40 | 7854/9851 | 7098/7570 | 10876/11029 | 624 | 21.02 | 153.73/141.01 |
| x64-digital | 2953/3562 | 3794/4935 | 4738/4818 | 198 | 11.24 | 55.67/42.93 |
| x64-ektar | 4612/9973 | 4527/7195 | 6624/7897 | 198 | 11.28 | 135.44/122.68 |
| x64-geometry | 1564/2414 | 2233/4389 | 2323/2826 | 198 | 10.98 | 153.82/141.14 |
| x86-d40 | 3811/5120 | 4807/6643 | 6205/18876 | 624 | 20.35 | 152.67/140.74 |
| x86-digital | 4709/5343 | 7769/9198 | 5038/9299 | 198 | 11.56 | 54.49/42.33 |
| x86-ektar | 2472/2517 | 2599/2721 | 2914/4122 | 198 | 11.00 | 134.24/122.30 |
| x86-geometry | 1151/1270 | 1530/1717 | 1568/1612 | 198 | 10.88 | 152.70/140.84 |

The following table separates high-water growth from sampled growth. A zero increase means an earlier allocation already set a higher peak. It does not imply free storage. The final column includes the later oracle allocation.

| Fixture | Peaks through first Fit | Increment through interactions | Peaks through final reference |
|---|---:|---:|---:|
| x64-d40 | 153.73/141.01 | 0.00/0.00 | 153.73/141.01 |
| x64-digital | 55.67/42.93 | 0.00/0.00 | 67.66/51.51 |
| x64-ektar | 135.44/122.68 | 0.00/0.00 | 135.44/122.68 |
| x64-geometry | 153.82/141.14 | 0.00/0.00 | 153.82/141.14 |
| x86-d40 | 152.67/140.74 | 0.00/0.00 | 152.67/140.74 |
| x86-digital | 54.49/42.33 | 0.00/0.00 | 65.84/51.25 |
| x86-ektar | 134.24/122.30 | 0.00/0.00 | 134.24/122.30 |
| x86-geometry | 152.70/140.84 | 0.00/0.00 | 152.70/140.84 |

### Rapid changes

Each burst includes an initial cold request and twelve updates. Only the final request is timed as a completed adjustment. Dropped counts replaced pending requests. Cancelled counts obsolete workers. Stale counts rejected queued handoffs. Cancel max measures time from requesting interruption to worker exit. Obsolete ms includes all time spent by superseded workers, including partial preparation before any output row. The additional loader count excludes initial source acquisition and the independent final file digest check.

| Fixture | Dropped/cancelled/stale | Cancel max | Obsolete ms/rows | Final first/complete | Restored Fit | Extra loads |
|---|---:|---:|---:|---:|---:|---:|
| x64-d40 | 3/9/0 | 7.8 | 38.9/0 | 185/1656 | 9120 | 0 |
| x64-digital | 2/10/0 | 26.4 | 16.7/0 | 176/2085 | 4779 | 0 |
| x64-ektar | 1/11/0 | 16.9 | 109.5/0 | 287/2821 | 5675 | 0 |
| x64-geometry | 0/12/0 | 3.7 | 87.3/0 | 195/1894 | 4571 | 0 |
| x86-d40 | 0/12/0 | 1.5 | 128.3/0 | 102/1216 | 22767 | 0 |
| x86-digital | 0/12/0 | 1.3 | 138.4/0 | 82/1205 | 8900 | 0 |
| x86-ektar | 0/12/0 | 1.8 | 147.5/0 | 106/1072 | 2627 | 0 |
| x86-geometry | 0/12/0 | 1.4 | 136.4/0 | 94/897 | 1630 | 0 |

## Integration decision

**Keep the path gated.** The exact native evaluator and bounded handoff are suitable building blocks for production sharpening. Visible centre detail can arrive substantially earlier. The measured behavior falls short of a general real-time interaction promise. Full-coverage latency, Fit settlement and the large-view eviction pattern should be visible to the reviewer deciding what the next Alpha can reasonably offer.

A narrow production design could reuse the verified developed source and grant a per-view disposable cache only from measured spare memory. Account for both monitor-correct pane buffers, concurrent loader and thumbnail work, pending delivery, decoder peak and allocator overhead. On pressure first evict working pixels and stream directly. If even the fixed scratch or current native display allowance cannot fit, explicitly report native detail unavailable and keep the established Fit path. A production owner must release or invalidate the working cache on catalog and source lifetime changes, even when there is no next native request. A single active computation and one latest pending request suffice for this experiment.

Make the UI owner responsible for the generation stamp, cancellation, pending coverage and reauthorization. Clear old coverage immediately when parameters change. Deliver the current centre first and show explicit gaps until the rest arrives. Keep the committed histogram while editing and allow only the existing committed full result to refresh histogram and export authorization. At 100% preserve exact native pixels, including during comparison. Retain the production Fit path and its draft distinction. No lower-resolution spatial approximation has qualified. A production review must explicitly accept seconds to completion and delayed Fit, or keep this path experimental. The measurements do not justify a new scheduler, GPU project or larger x86 budget.

### Reuse boundaries

- A later guided noise filter could reuse verified region coordinates, generation handling, row intake, disposable pre-spatial identity, admission and paired display delivery. Two radius-r statistics passes followed by sharpening of support R require 2r + R input support, up to 17 pixels under the earlier candidate settings. The nine-pixel sharpening allocation here is insufficient for that case. Independently qualify the larger footprint, intermediate rows, reflected edges, memory and cancellation before admitting combined processing. The timings in this report include **only sharpening**. Combined measurements belong to the [previous investigation](spatial-preview-qualification.md).
- Pointwise edits such as exposure, white balance, curves and color could reuse exact region evaluation of the verified raster. They change pre-spatial values and therefore cannot use this cache to skip their own evaluation. Keep regional input, working storage and monitor output separate. Defer additional intermediate stages, dependency-aware rendering and ordinary-edit acceleration to future M5 planning.
- No recipe, source interpretation, catalog, thumbnail identity, production rendering path or dependency changes are required for this test. Both experimental RAW thumbnail renderers remain qualification-only.

## Reproduction

Build the Qt shell tests with the ordinary Release tools. Use the matching Qt runtime and the offscreen platform. Run each study separately with the configured CPU limit. Pass the original fixture path and the corresponding recipe token. The mode-specific samples depend on the exact referenced negative. No photographs are distributed with this test.

```text
afterimage-qt-shell-test --native-check
afterimage-qt-shell-test --native-study <NASA-JPEG> photo
afterimage-qt-shell-test --native-study <D40-NEF> photo
afterimage-qt-shell-test --native-study <D40-NEF> geometry
afterimage-qt-shell-test --native-study <Ektar-JPEG> ektar
```

The test creates a temporary catalog and checks the original SHA-256 before and after the study. A sample reports the request index, actual native extent, elapsed time to first and last paint, worker readiness, stage costs, GUI gaps, cache and scratch bytes and deadline coverage percentages. Summary lines report process memory, obsolete work, settled traversal times and exact reference counts. A failed comparison fails the command.
