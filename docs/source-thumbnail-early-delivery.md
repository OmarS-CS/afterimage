# Source thumbnail early delivery

The source worker prepares monitor-independent pixels and checks the selected asset's source stamp after decode and whole-file verification. It then posts the valid cold result to the Library before attempting persistent publication. The Library accepts the handoff only for its active request. Catalog and model invalidation still discard that request. The cache publisher uses the existing content key, budget, lock, validation, and atomic no-replace operation. A refused or failed store leaves the accepted memory result usable.

The first experiment keeps publication on the source worker. A warm hit uses the ordinary completion path because it has no pending cache write. A cold worker owns its verified pixels and cache namespace until it finishes, and the Library receives an immutable snapshot of the result. No monitor-specific pixels are sent for storage.

## Measurement

Run `afterimage-qt-shell-test -platform offscreen --measure-fallback-latency realistic publication-baseline` to wait for cache publication, or substitute `early` for the early handoff. Both options enable the production Windows verifier, active-request cancellation, and edited-thumbnail worker. The paired runs use the existing 39-row realistic workload, the same viewport dwell, and fresh source and edited cache roots.

The visible timer starts at the first paint with a missing source tile. It ends at the first paint with usable source pixels. A separate trace measures from request admission to persistent publication completion and counts successful stores and unsuccessful attempts. Departure before first paint is reported as a censored interval, with the time observed before departure. The deadline coverage denominator includes those intervals. Publication can complete for a request whose row is already offscreen, so publication counts and visible paints can differ.

### Windows 11 Release realistic scroll

Each architecture ran three repetitions per mode, with mode order reversed in the second pair. The fixture used production edited-thumbnail generation, brief 180 ms viewports, and a 1,000 ms final viewport. Every completed cold paint overlapped edited work. The fixture exercises mixed catalog rows with JPEG source thumbnails, including RAW companions. It does not measure embedded RAW decode latency separately. The timings use Qt offscreen first usable paint and the process working-set high-water mark.

The latency columns show median / p95 / worst in milliseconds, among intervals with a usable paint. Each row observed 69 visible intervals. The deadline coverage column uses all 69, including intervals that left the viewport before usable paint. A departure before the deadline is unresolved as a latency sample and contributes zero to coverage. One x64 early cold departure and two x86 baseline cold departures were still unpainted when their deadline elapsed.

| Build | Handoff | Cache | Painted / departed | Painted by deadline | Paint latency | Peak MiB |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| x64 | After write | Cold | 27 / 42 | 23 / 69 | 173 / 659 / 666 | 125.8 |
| x64 | Before write | Cold | 22 / 47 | 17 / 69 | 147 / 738 / 843 | 126.1 |
| x86 | After write | Cold | 19 / 50 | 14 / 69 | 222 / 926 / 926 | 122.8 |
| x86 | Before write | Cold | 21 / 48 | 15 / 69 | 200 / 769 / 842 | 122.7 |
| x64 | After write | Warm | 57 / 12 | 57 / 69 | 90 / 177 / 182 | 127.4 |
| x64 | Before write | Warm | 51 / 18 | 50 / 69 | 89 / 214 / 301 | 127.3 |
| x86 | After write | Warm | 44 / 25 | 42 / 69 | 89 / 242 / 295 | 123.7 |
| x86 | Before write | Warm | 49 / 20 | 49 / 69 | 102 / 221 / 248 | 123.7 |

Cold worker stages below use median / p95 / worst in milliseconds. Queue, ready service, and decode timings are for painted intervals. Ready service ends at the handoff, so the baseline column includes the publication step. Persistent publication runs from enqueue to store completion. Store costs include PNG encoding, cache bookkeeping, staging, validation, and atomic publication. No write is needed on a warm hit.

| Build and handoff | Queue | Ready service | Decode | Enqueue to publication | Store | Successful stores / attempted |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| x64 after write | 26 / 489 / 506 | 151 / 169 / 173 | 85 / 103 / 105 | 170 / 654 / 662 | 29 / 34 / 35 | 30 / 30 |
| x64 before write | 57 / 572 / 620 | 121 / 211 / 218 | 86 / 144 / 152 | 173 / 770 / 878 | 31 / 46 / 56 | 22 / 22 |
| x86 after write | 78 / 709 / 709 | 181 / 375 / 375 | 108 / 216 / 216 | 218 / 920 / 920 | 31 / 54 / 54 | 19 / 19 |
| x86 before write | 61 / 602 / 660 | 152 / 178 / 178 | 108 / 122 / 126 | 225 / 792 / 868 | 28 / 32 / 33 | 21 / 21 |

| Build and handoff | Warm queue median / p95 / worst (ms) | Warm worker service median / p95 / worst (ms) |
| --- | ---: | ---: |
| x64 after write | 44 / 138 / 139 | 37 / 55 / 60 |
| x64 before write | 44 / 160 / 226 | 45 / 70 / 89 |
| x86 after write | 19 / 176 / 222 | 60 / 72 / 82 |
| x86 before write | 50 / 161 / 177 | 51 / 69 / 73 |

| Build and handoff | Cache | Dropped pending | Workers finished | Interrupted | Deduplicated requests | Mean full worker service (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| x64 after write | Cold | 30 | 39 | 12 | 74 | 104 |
| x64 before write | Cold | 34 | 35 | 13 | 51 | 131 |
| x86 after write | Cold | 38 | 31 | 12 | 49 | 161 |
| x86 before write | Cold | 36 | 33 | 12 | 51 | 138 |
| x64 after write | Warm | 3 | 66 | 9 | 135 | 34 |
| x64 before write | Warm | 8 | 61 | 9 | 127 | 40 |
| x86 after write | Warm | 16 | 53 | 9 | 111 | 49 |
| x86 before write | Warm | 11 | 58 | 9 | 132 | 42 |

The peak visible queue was five on both builds. In the early runs, painted cold tiles with a successful store appeared a median 25 ms ahead of persistent completion on each architecture. In the baseline they appeared 4–5 ms after completion. Warm observed p95 remained within 250 ms on both builds, though individual intervals and runs could exceed it. Cold exceeded 500 ms on both builds. Median cold latency improved on both builds. The tail and deadline coverage varied with decode service and queue contention, and did not show a consistent platform-wide improvement. The measured process peak changed by less than 1 MiB in these runs.

Early cold p95 was 843, 738, and 629 ms on x64 and 769, 749, and 842 ms on x86. Early warm p95 was 213, 301, and 175 ms on x64 and 221, 230, and 248 ms on x86. The x64 warm miss and all six cold misses preclude claiming that both targets were met reliably.

The two RAW-companion rows produced six first paints per build and mode in each cache leg. Cold median/p95 changed from 53/76 to 60/118 ms on x64 and from 74/174 to 42/68 ms on x86. Warm median/p95 changed from 17/23 to 16/23 ms on x64 and from 20/30 to 17/24 ms on x86. With six samples, the p95 is also the observed maximum. The bulk JPEG rows drive the larger aggregate cold tail.

### Publication deferral experiment

The 28–31 ms median writing cost occupied the single source worker even after early delivery. A separate experiment used the same slot for idle publication and gave pending visible requests priority. It retained up to eight completed results, deduplicated by catalog namespace and content key, dropped the oldest result at capacity, and cleared queued writes when the catalog or cache context changed. No extra worker pool was used. The experiment ran three more times per architecture after the alternating baseline and early pairs.

| Build | Cache | Painted / departed | Painted by deadline | Paint median / p95 / worst (ms) | Queue p95 (ms) | Peak MiB |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| x64 | Cold | 23 / 46 | 16 / 69 | 170 / 855 / 964 | 617 | 125.4 |
| x86 | Cold | 21 / 48 | 14 / 69 | 274 / 903 / 939 | 708 | 122.5 |
| x64 | Warm | 43 / 26 | 42 / 69 | 101 / 215 / 300 | 154 | 126.9 |
| x86 | Warm | 38 / 31 | 34 / 69 | 95 / 302 / 381 | 237 | 123.5 |

Cold publication backlog reached eight on x64 and seven on x86. The runs published 10 and 13 PNGs respectively, with 13 and eight discarded deferred entries including teardown. Successful x64 stores finished a median 1,260 ms after enqueue, with a p95 of 1,751 ms. x86 stores took 1,545 ms and 1,738 ms respectively. Cold ready service averaged 137 ms on x64 and 143 ms on x86 across all finished source requests, including cancellations. Among cold visible paints, decode p95 was 164 ms on x64 and 157 ms on x86. The warm pass was explicitly seeded and has no publication backlog. Its variability and the differing decode timings across modes limit causal comparisons between sessions.

The deferral experiment did not improve cold coverage or tail latency and was removed. Its results support retaining early handoff for the verified tile and leaving persistence on the same worker. Publication adds measurable delay, but moving it out of the visible queue did not resolve the remaining tail. Cold decode and accumulated queue waiting remain the larger constraints. There is insufficient evidence to justify another source-thumbnail scheduling phase. The remaining risk is most visible on a sustained cold scroll, while the pooled warm passes meet the current p95 target.

The production change uses the existing cache identity and budgets, whole-file verification, cancelable source reads, and one source worker. The early handoff changes only the order of UI delivery and optional cache persistence. The regression suite exercises failed publication, repeated requests, catalog invalidation, and cache recovery, plus the existing original-file and canonical render checks. [Compatibility results](testing.md#source-thumbnail-early-delivery)

## Next phase review

The targeted source-thumbnail responsiveness investigation is closed. Bounded-memory Bayer production qualification remains deferred. The next implementation phase is [Crop v1](crop.md).

The Library already has import review, source and edited grids, culling states, persisted metadata facets, search, collections, and capture-date sorting. The Afterimage's persisted adjustments cover exposure, white balance, and the master tone curve. A non-destructive, variant-scoped crop would add a core editing capability for JPEG and RAW users. Decisions for review include the coordinate model after source orientation, exact pixel-boundary rules shared by preview and export, the histogram region, and whether the first controls include aspect-ratio presets. Existing recipes without a crop should preserve their pixel output.

Bounded-memory Bayer production qualification would improve access to edited Grid tiles for some RAW files on x86. Its qualification evidence also shows a narrow memory margin and significant full-AHD runtime. That phase still needs live application headroom, cancellation, and contention qualification. A crop phase offers broader editing value and is the recommended next architectural review. Both RAW prototypes remain qualification-only.
