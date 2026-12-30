# Native-region preview qualification

## Activation decision

Use adaptive progressive delivery for eligible 100% sharpening. The leading outcome is earlier exact centre detail on already verified sources. A continuously live preview at 100 ms p95 remains beyond this build on the development host.

| Acceptance question | Evidence |
|---|---|
| Current pixels and coverage | Every non-superseded measured pane reached full native coverage against the full-composition oracle. Independent synthetic filter, placement and display checks passed. |
| Feedback improves repeatably | Centre arrived earlier in **44 of 44** matched final requests, including every JPEG and RAW request. Median/p95 went from **3,168/9,631 ms** to **148/334 ms**. The uncached path measured **207/482 ms**. |
| Provisional target | Missed. 14 of 44 adaptive centre paints arrived within 100 ms. Just 13 of 88 slider requests did so when including rapid reversals. |
| Complete coverage | Adaptive median/p95 **2,419/6,552 ms**, legacy **3,168/9,631 ms**. Adaptive won 35 of 44 matched requests. Large or complex views still take seconds. |
| Safe ownership and priority | Failed observation, zero and partial headroom, optional allocator failure, recovery, cancellation and export while the mailbox was full were exercised. The forced stall reached four queued display patches. |
| Photographic independence | No additional measured loads on unchanged inputs. Original hashes, committed histogram and history checks passed. Individual and batch JPEG bytes matched while GUI delivery was held. |
| Scope | No new serialized values, persistent preview caches, source interpretations, noise reduction, packages or version changes. |

The [implementation guide](native-preview.md) follows one adjustment through the worker. The [memory guide](native-preview-memory.md) describes admission separately from evaluation.

## What was measured

Windows x64 Release, two logical CPUs, one study process at a time. A Qt offscreen MainWindow used the production catalog, loader, buttons, sliders, middle-button events, monitor conversion and paint path. The real sources were the existing digital JPEG (1023 × 1280 upright), Nikon D40 NEF and Ektar color-negative JPEG strip. The geometry arm used D40 with source crop, 2.50° straightening and a clockwise quarter turn. The negative used the saved manual base and per-channel endpoint fixture. Each arm included WB, exposure, highlights/shadows and chroma edits. No fixture is distributed here.

The three arms rotate starting order by repetition. Legacy uses the pre-existing monolithic native inspection worker under the same 100% requests. This is a matched native control. Before this change a slider drag normally switched to a reduced Fit draft, so these numbers cannot be read as a timing of that different UI. Uncached runs the exact progressive worker without retaining linear pixels. Adaptive uses the same worker plus admission. The private mode selector is available to the friend test harness only.

The clock starts before input. The test application observes the return of real widget paint events. It intersects damage with valid composition coverage, checks monitor bytes against an independently traversed full composition and unions unique covered pixels. An additional untimed widget grab checks physical placement. Background, labels, obsolete completions and Before repainting cannot satisfy a changed After request. A 10 ms heartbeat measures gaps in event servicing. These are Qt widget results, excluding monitor scanout and desktop compositor latency. Instrumentation has a cost. The median accumulated paint audit in the adaptive headline sample was 32 ms. CPU contention varied substantially between runs.

For each repetition the main table counts four requests per arm, covering cold native entry at Amount 95, a change to 150, reversal to 95, and final settling at 95 after alternation. Radius was 1.7 and threshold 0.003. The superseded requests are accounted for separately below. Width labels mean requested 960 × 640, 1600 × 900 or 2560 × 1440 widget extents. The actual image intersection excludes the widget frame and letterboxing. Times are median/nearest-rank p95 in milliseconds. The small samples make p95 the maximum in most rows. Coverage averages per-request percentages, rounded to whole percentages. A displayed 0% can include small nonzero coverage.

| Fixture and viewport | Path | n | Centre | 50% | 90% | 100% | Coverage at 100 / 250 / 500 / 1,000 ms (%) | Centre ≤100 ms |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| JPEG 960 | legacy | 12 | 2873/5421 | 2873/5421 | 2873/5421 | 2873/5421 | 0/0/0/0 | 0 |
| JPEG 960 | uncached | 12 | 294/509 | 1529/1884 | 2643/3566 | 2733/3854 | 0/3/10/28 | 0 |
| JPEG 960 | adaptive | 12 | 202/341 | 1028/1693 | 1646/3273 | 1729/3489 | 1/8/23/51 | 1 |
| D40 960 | legacy | 12 | 1961/3117 | 1961/3117 | 1961/3117 | 1961/3117 | 0/0/0/0 | 0 |
| D40 960 | uncached | 12 | 182/386 | 921/1348 | 1727/2243 | 1891/2325 | 0/7/20/51 | 0 |
| D40 960 | adaptive | 12 | 151/351 | 894/1116 | 1705/2443 | 1791/2515 | 1/11/27/59 | 2 |
| D40 1600 | legacy | 8 | 4812/6261 | 4812/6261 | 4812/6261 | 4812/6261 | 0/0/0/0 | 0 |
| D40 1600 | uncached | 8 | 147/490 | 2573/3748 | 4669/5664 | 5179/6602 | 0/4/9/20 | 1 |
| D40 1600 | adaptive | 8 | 103/216 | 1956/3069 | 3243/5663 | 3491/6028 | 2/6/13/28 | 4 |
| Ektar 1600 | legacy | 4 | 8245/9765 | 8245/9765 | 8245/9765 | 8245/9765 | 0/0/0/0 | 0 |
| Ektar 1600 | uncached | 4 | 306/395 | 3634/5493 | 5889/8332 | 6800/9105 | 0/2/4/10 | 0 |
| Ektar 1600 | adaptive | 4 | 83/256 | 1941/3567 | 3181/5831 | 3498/6798 | 3/5/11/25 | 3 |
| D40 geometry 960 | legacy | 4 | 2318/3340 | 2318/3340 | 2318/3340 | 2318/3340 | 0/0/0/0 | 0 |
| D40 geometry 960 | uncached | 4 | 255/430 | 973/1512 | 1919/2435 | 1992/2521 | 0/4/14/44 | 0 |
| D40 geometry 960 | adaptive | 4 | 153/334 | 610/1968 | 1033/3020 | 1075/3091 | 2/14/35/74 | 1 |
| D40 2560 | legacy | 4 | 9076/11146 | 9076/11146 | 9076/11146 | 9076/11146 | 0/0/0/0 | 0 |
| D40 2560 | uncached | 4 | 75/95 | 2632/2961 | 4241/5223 | 4791/5779 | 1/5/11/22 | 4 |
| D40 2560 | adaptive | 4 | 90/266 | 2951/3665 | 4770/6147 | 5530/6563 | 1/3/8/18 | 3 |

### Reuse, work and presentation

| Adaptive After samples | n | Centre | Complete | Hits / misses | Preparation / sharpening / display (median ms) | p95 largest GUI gap (ms) |
|---|---:|---:|---:|---:|---:|---:|
| Cold entry | 11 | 190/351 | 3091/6798 | 0/297 | 1485/597/1119 | 205 |
| All hits | 20 | 148/231 | 1937/4508 | 562/0 | 0/667/1250 | 200 |
| Some or no reuse | 2 | 244/325 | 2084/2740 | 7/25 | 837/452/764 | 72 |
| End of slider burst | 11 | 101/197 | 1386/3694 | 307/0 | 0/493/892 | 207 |
| Entering comparison | 6 | 198/401 | 2580/7203 | 0/208 | 678/336/1208 | 202 |
| Adjusted After | 12 | 152/228 | 1591/2705 | 135/73 | 299/432/712 | 195 |
| Before on entry | 6 | 268/559 | 2598/7228 | 0/208 | 678/336/1208 | 202 |
| Pan settle | 11 | 9/20 | 639/1402 | 0/146 | 377/145/277 | 154 |
| Return pan | 11 | 17/51 | 19/479 | 0/17 | 0/0/0 | 73 |

| Path and interaction | n | Superseded | No paint | Centre within 100 ms | Complete median/p95 ms for finished requests |
|---|---:|---:|---:|---:|---:|
| legacy slider | 88 | 55 | 55 | 0 | 3117/9765 |
| legacy pan | 66 | 44 | 0 | 66 | 600/2264 |
| uncached slider | 88 | 55 | 55 | 4 | 2953/6156 |
| uncached pan | 66 | 44 | 0 | 66 | 457/948 |
| adaptive slider | 88 | 55 | 55 | 13 | 1826/4508 |
| adaptive pan | 66 | 44 | 0 | 65 | 454/1366 |

### Deadline population audit

The 14/44 and 13/88 figures refer to different sets. The original log identity is (fixture and extent, zero-based repetition, arm, pane, case, occurrence within case). The later noise study also prints a monotonic local request ID. Each interval starts before dispatch. Only the first actual paint that includes the current After centre qualifies. A negative timestamp is a miss. Superseded requests remain in the interactive denominator, even when never painted.

| Adaptive After case | Requests | Centre within 100 ms | In settled comparison | In slider sequence |
|---|---:|---:|---|---|
| Cold entry | 11 | 1 | Yes | No |
| Change | 11 | 2 | Yes | Yes |
| Reverse | 11 | 6 | Yes | Yes |
| Final settle | 11 | 5 | Yes | Yes |
| Superseded burst | 55 | 0 | No | Yes |

Rechecking all eleven case sequences gave the same 13 hits among the 33 shared requests. The additional hit was D40 2560, repetition 0, adaptive After entry. The two headline counts are therefore consistent. The nine slower completions were five cold entries (JPEG 960 rep 0, D40 960 reps 0 and 2, D40 1600 rep 0, geometry rep 0), two changes (JPEG and D40 960 rep 0), one reversal (D40 1600 rep 1) and one settle (D40 960 rep 1). The four non-entry requests were full hits. Cold work explains only part of the tail. The control timed the old monolithic 100% inspector, while ordinary pre-integration slider dragging used a separate reduced Fit presentation.

### Cost by workload

| Fixture | Peak working set MiB | Maximum observed charge MiB | Hits / misses / evictions / fallback or denial | Cancellations / coalesced | Release to Fit paint / authority ms |
|---|---:|---:|---:|---:|---:|
| JPEG 960 | 79 | 8.4 | 157/144/76/22 | 27/0 | 6952 / 6968 |
| D40 960 | 181 | 8.4 | 151/156/85/32 | 27/0 | 9566 / 9537 |
| D40 1600 | 196 | 19.7 | 241/226/134/40 | 18/0 | 11237 / 11244 |
| Ektar 1600 | 184 | 19.7 | 143/135/91/7 | 5/4 | 7634 / 7640 |
| D40 geometry 960 | 178 | 8.4 | 57/77/38/21 | 9/0 | 14712 / 14723 |
| D40 2560 | 257 | 50 | 305/308/188/39 | 9/0 | 5232 / 5242 |

The pooled rows weight the repeated 960 workloads more heavily. The final real runs emitted 519 After and 18 Before records. Each comparison uses one shared worker. Work and charge counters are shared across panes, so avoid summing the Before and After rows. The per-workload cost table sums observed deltas from adaptive After intervals and uses the highest observed charge. A cancellation can be observed during the next interval. Evictions include working-set changes. Rejections include direct fallback. Process high water includes references, retained source, GUI and all arms in the same process. It is not an estimate of cache size. The largest observed real mailbox was 442,368 bytes. The maximum observed delay from the most recent replacement to the retiring job noticing cancellation was 35.4 ms. Queueing, coalescing and delayed paint remain distinct events.

The first changed request after entry is not necessarily a hit. Of 22 ordinary changes and reversals, 20 hit every requested patch. Classifying those by observed hits avoids assuming that a previous entry implies retention. On full hits the median input preparation time rounded to zero. Sharpening and display conversion remained material. Display time includes transform preparation and encoding. On a cold geometry request, producing the linear pixels alone took 1,485 ms of 3,091 ms, compared with 1,417 ms total on the monolithic path. Five of nine slower completions were cold entries. Split traversal, repeated neighbourhood support, optional fills, display transforms and paint auditing all cost work. The large D40 case also shows that reuse need not outperform an uncached traversal on every run. No change was made to the ICC algorithm.

Each slider sequence included five intermediate requests spaced approximately 32 ms apart. The final run superseded all 55 per arm before their first paint. All remain in the 88-request deadline denominator. A pan can immediately redisplay correct existing overlap, including the centre. Its time to complete the exposed strip is the more informative measure. Four of five outward positions were superseded per repetition. No pan showed coverage from an unrelated setting. The six real comparison entries completed both panes. The 12 After adjustments did not need a new Before. The Fit row for each source is a single release to a real centre-bearing Fit paint, with the independent committed-preview eligibility check beside it. The sampling order can differ by one event-loop turn. The existing canonical full render remains a significant limitation.

## Iteration and failure checks

The initial study reached all six real workloads. It exposed a short reverse-pan penalty. In each 960 JPEG and plain D40 trial the progressive worker had to fill seven cells again on return. Their completed return times ranged from 256 to 1,144 ms. The final version keeps proven overlap in a margin of up to 96 pixels where the existing cap permits and computes the bounding rectangle of missing pixels within each grid cell. The six corresponding return requests took 9–43 ms and needed zero fills. The 2560 case can lack room for a margin. Across all final sizes, returning took 19/479 ms with adaptive delivery and 8/668 ms on the legacy control.

The initial JPEG centre median was 43 ms with progressive delivery and 579 ms with the old worker. After the reverse-pan correction it was 202 ms and 2,873 ms respectively. This large variation in the control itself is why the main comparison uses paired requests in the final runs. The first series used three repetitions at 960 for JPEG and plain D40 and at 1600 for plain D40, two for geometry and Ektar, and one at 2560. The final series used three, three, two, one, one and one respectively. Neither series establishes a hardware guarantee.

The reported paired runs include the reverse-pan correction. A subsequent lifecycle test identified a separate unsharpened Fit round-trip regression. The final fix preserves that ordinary monitor buffer and leaves progressive sharpening delivery unchanged. The full suite and focused production checks passed on the corrected build. The six paired real workloads were not repeated after that fix.

The synthetic check used an asymmetric JPEG, real application selections and a 607 × 417 requested physical viewport. Separate Windows runs reported DPR 1, 1.25, 1.5 and 2. They covered held deliveries, settings, maximum radius, threshold, zero bypass, resize, pan, monitor changes, reversed drafts, commit, Undo/Redo, maximum-strength virtual copy, a different catalog and closing with pending output. Controlled observations and allocation failure exercised uncached execution without creating real memory exhaustion. The dedicated region check adds tiny shapes, seams, different recipes, changing support, interruption while reading pinned data and invalid source keys. The existing sharpening tests provide the direct independent convolution checks. The complete compatibility record is in [testing](testing.md#production-native-region-preview-v1).

## Reproduction

Use the [standard build and resource policy](testing.md). Run each command serially from the configured Qt runtime environment. The app has no path switch for users. Replace the fixture arguments with the matching local files. The Ektar coordinates are specific to the established strip. The optional last directory receives untimed captures of the actual preview widget. Set `QT_QPA_FONTDIR` to a suitable fonts directory with the offscreen plugin. The real photographic captures stay local with the qualification outputs.

```text
afterimage-tests --gtest_filter=MemoryBudget.*:AdaptiveAdmission.*:SharpeningQualification.*
afterimage-qt-shell-test -platform offscreen --native-check
afterimage-qt-shell-test -platform offscreen --sharpen-production-check
afterimage-qt-shell-test -platform offscreen --production-native-check
afterimage-qt-shell-test -platform offscreen --production-native-study photo digital.jpg 960 640 3
afterimage-qt-shell-test -platform offscreen --production-native-study photo camera.nef 960 640 3 captures
afterimage-qt-shell-test -platform offscreen --production-native-study photo camera.nef 1600 900 2
afterimage-qt-shell-test -platform offscreen --production-native-study ektar ektar-strip.jpg 1600 900 1
afterimage-qt-shell-test -platform offscreen --production-native-study geometry camera.nef 960 640 1
afterimage-qt-shell-test -platform offscreen --production-native-study photo camera.nef 2560 1440 1
```

For the scale matrix run the synthetic check in fresh processes with `QT_SCALE_FACTOR` set to each test value, automatic screen scaling off and pass-through rounding. The real measurement logs, pending, settled and comparison screenshots use the ignored `out/production-native` directory. The full-frame oracle and input generation live in [production_native_study.cpp](../tests/frontend/production_native_study.cpp). No source photograph or rendered test raster is required by the application.
