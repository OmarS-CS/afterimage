# Adaptive memory observation and admission qualification

This experiment is isolated in test targets. Only `afterimage-tests` and `afterimage-qt-shell-test` link `afterimage-memory-study`. The native evaluator opts in only with `--memory-study`. The [fixed-cache study](native-preview-qualification.md), desktop, catalog, saved recipes, thumbnail cache, RAW limits and rendering contracts remain available unchanged. See the [original assessment](adaptive-memory-review.md) for the design hypotheses and [validation record](testing.md).

## Read the code in this order

1. [Clock, Reading and Observation](../tests/qualification/memory_observation.hpp) separate the injected monotonic clock and a frozen time-stamped value. A missing limit means known inapplicability only in a valid reading. `Observer::observe` samples on one thread and keeps the previous Linux event count.
2. [OS readers](../tests/qualification/memory_observation.cpp) collect evidence without changing settings or claiming an allocation is guaranteed. Measurement starts before querying counters. An inconsistent reading or exception disables optional storage.
3. [Plan, reservations and leases](../tests/qualification/adaptive_admission.hpp) and [policy implementation](../tests/qualification/adaptive_admission.cpp) have no Qt dependency. `evaluate` is pure. `Admission` adds time, ownership and serialization. The tests use a fake clock, byte counters and small lease records without backing the synthetic RAM sizes.
4. [NativeRegionEvaluator](../tests/frontend/native_region.hpp) asks the policy before retaining pre-spatial pixels. [The paired study](../tests/frontend/adaptive_region_study.hpp) drives the existing patch order, source reader, production sharpening kernel, monitor transform and full-frame reference. Storage is optional for every output pixel.

## Observation semantics

**Windows 7 SP1 and Windows 11.** Read available physical memory and process commit/virtual headroom from [MEMORYSTATUSEX](https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/ns-sysinfoapi-memorystatusex). Use checked page-to-byte conversion for system commit from [GetPerformanceInfo](https://learn.microsoft.com/en-us/windows/win32/api/psapi/nf-psapi-getperformanceinfo). Respect the low-memory notification. When assigned to a job, inspect the [immediate job](https://learn.microsoft.com/en-us/windows/win32/api/jobapi2/nf-jobapi2-queryinformationjobobject). Constrain the process by any process limit minus private usage and the job by any job limit minus [peak aggregate usage](https://learn.microsoft.com/en-us/windows/win32/api/winnt/ns-winnt-jobobject_extended_limit_information). A historical peak can conservatively suppress growth even after other members release memory. Nested outer jobs remain a limitation.

**Ubuntu.** Read [MemTotal, MemAvailable and commit counters](https://docs.kernel.org/filesystems/proc.html) in KiB. In strict overcommit mode 2, treat exhausted system commit as a hard stop. In heuristic mode 0 and always-overcommit mode 1, ignore the advisory system difference and cap the trial rate at 5%. Always respect finite address-space and data limits using VmSize and VmData. Walk visible delegated [cgroup v2](https://docs.kernel.org/admin-guide/cgroup-v2.html) ancestors and consider both memory.high and memory.max, net of current charge. Changes in high, max or OOM event counters, exhausted containment and an available [PSI](https://docs.kernel.org/accounting/psi.html) full avg10 of at least 1% signal pressure. Event totals can overlap. Only changes matter. Legacy controllers, detected re-rooting, changed membership during observation and missing required data fail closed. Arbitrary namespace isolation was not qualified.

## Exact budget and ownership

All sizes are bytes. Let T be usable physical capacity after applicable limits, A available physical bytes, K the tighter applicable system/process commit or address-space headroom and L remaining containment headroom. A known absent bound does not constrain that side. P and Q are the outstanding, **unobserved** physical and commit costs of essential work. The caller replaces this snapshot under one accounting scope. A reservation stops being outstanding as its allocation enters the observed charge. Passing the same reservation twice as two independent costs would understate headroom.

C includes all cache leases. U is the subset still filling or filled at or after the observation started. Include U on both reservation sides until a later sample. This prevents adding a new cache charge to an earlier free-memory reading and spending it again. To avoid unsigned underflow, all remaining margins saturate at zero. Reject invalid inputs and overflow.

```text
H      = max(256 MiB, ceil(T / 20))
room   = min(max(0, min(A,L) - P - U - H),
             max(0, min(K,L) - Q - U - H))
target = min(plan bytes, floor(T / 20), floor((room + C) * rate / 100))
growth = min(room, max(0, admitted target - C))
```

Zero room overrides the entire formula, even with an existing cache. So do pressure, invalid counters, reversed time, a missing mandatory observation and a sample older than two seconds. The supported trial percentages are 5, 10 and 15. Ratio arithmetic divides before multiplying and retains the remainder. The 5% total-memory guard applies independently. There is no 128 MiB ceiling.

A mutex serializes sample application and lease grants. A grant consumes bytes and one slot before optional allocation. Two fills at most may be outstanding per plan. Aliases share one lease, including after eviction. Destruction of the last owner releases the charge. On an aborted fill, cancellation or exception the provisional lease is released. Old generations sharing the ledger keep consuming their actual capacity until released. No unbounded list of past plans is retained.

**Cold start and recovery.** Compare immediate conservative credit at 5% against waiting for three healthy readings. Ordinary growth takes the lowest proposed allowance from three fresh votes at least one second apart. Require an increase of at least one maximum patch or 10% of retention, whichever is greater, unless a smaller increase completes the plan. Shrink immediately. After pressure, invalid data or expiry, require three new healthy observations. After optional allocation failure, also withhold votes for five seconds. Observe at the next patch boundary once a second in the live experiment. A new essential reservation would require an immediate ledger update in a production owner. No OS monitor thread is created.

## Useful demand and exact evaluation

A 256 × 192 patch needs up to nine pixels of production sharpening support on each side. For columns c and rows r use ceiling division of the requested width W and height H by the patch dimensions. The upper estimate for one distinct pane is

```text
entries = c * r
bytes   = (W + 18*c) * (H + 18*r) * 12 + 512 * entries
```

This includes partial final rows and columns. Storage is an exactly sized array of signed linear ROMM float32 triples plus a provisional 512-byte per-entry allowance for allocation overhead, list and ledger nodes and lease control. This is a modeled allowance, not a measurement of allocator internals. Actual pixel charges clip support to true image edges. Worker scratch has a separate 512 KiB reservation per serial evaluator. The experiments use one active pane in physical runs. Plan tests share identical keys or charge two distinct equal-sized panes. They do not establish simultaneous multi-pane paint latency.

Use the existing verified pre-spatial identity including source revision, interpretation, verification epoch, full geometry and pre-spatial recipe. A change of sharpening alone can reuse the entry. The test clears incompatible entries before use. The centre-first policy retains useful entries until capacity is reached and direct-evaluates other patches in strips. The paired least-recently-used arm evicts to make room on misses. Both obey live headroom even when an artificial lower limit is overlaid. Pressure discards evictable entries. A failed optional allocation returns to the same exact row path. The full-frame display oracle lives only in the test harness.

## Simulated evidence

[Budget tests](../tests/qualification/memory_budget_tests.cpp) use independently specified byte expectations for all seven [assessment scenarios](adaptive-memory-review.md#arithmetic-sensitivity-and-proposed-tests). The inputs are 37.5% physical availability, 50% commit headroom, a 256 MiB essential reservation on each side and strict limits. At 8, 12, 16, 32, 64 and 128 GiB all three trial rates cover one 2560 × 1440 pass. The 2 GiB case leaves 256 MiB beyond reservations and safety. At steady state the three rates yield 12.8, 25.6 and 38.4 MiB before clipping to demand.

[Admission tests](../tests/qualification/adaptive_admission_tests.cpp) walk logical rectangles twice, retaining the first entries that fit in raster order. This is a capacity experiment. It uses no pixel arrays. A different traversal can retain a different mix of smaller edge patches.

| Plan | Entries | Planned bytes including metadata | 5% repeat hits | 10% | 15% |
|---|---:|---:|---:|---:|---:|
| 960 × 640 | 16 | 8,825,600 | 16 | 16 | 16 |
| 1600 × 900 | 35 | 20,522,800 | 23 | 35 | 35 |
| 1920 × 1080 | 48 | 29,448,960 | 21 | 42 | 48 |
| 2560 × 1440 | 80 | 52,122,880 | 19 | 39 | 58 |
| 7680 × 4320 | 690 | 467,315,040 | 19 | 39 | 58 |

The 8K plan is arithmetic-only and does not alter the display pixel limit. With ample simulated memory, two distinct 8K keys charged 934,630,080 bytes in 1,380 leases without allocating that pixel payload. Sharing one allocation across readers charged it only once. A second worker lost the race for the last slot, while a cancelled fill released its slot. An old generation stayed charged after removal until both readers released it.

Tests also cover overflow, counter and timestamp failures, commit exhaustion with physical RAM available, reconciliation of future costs, a new essential reservation, pressure and invalidation during fills, out-of-order samples, small fluctuations, oscillating pressure, a minute of sustained shortage, five seconds of cooldown and fresh recovery. Repeated calls in a fraction of one second did not count as independent healthy observations. In a stable simulation, immediate admission provided 12.8 MiB at activation, while the delayed arm had zero. Both reached 25.6 MiB at two seconds.

## Live evaluation

Use a Release build and the matching Qt runtime. The Ubuntu guest ran the synthetic case. The Windows host also exercised a Nikon D40 NEF with its source digest verified before and after. The observer samples real available memory. The pressure and failed-fill probes are injected, and the 6 MiB trial is an additional cap for that experiment only.

```text
afterimage-tests --gtest_filter=MemoryBudget.*:AdaptiveAdmission.*
afterimage-qt-shell-test -platform offscreen --native-check
afterimage-qt-shell-test -platform offscreen --memory-study
afterimage-qt-shell-test -platform offscreen --memory-study <path-to-verified-NEF>
```

The synthetic raster has an asymmetric 2560 × 1440 pattern. Each case uses the same combined photographic edits, 145% sharpening at radius 1.7 and threshold 0.003, and a ROMM monitor profile. Both traversals check every RGB888 patch against the corresponding full-composition reference. The oracle and byte comparisons are excluded from summed evaluation time. First retention is elapsed wall time since activation, including intervening checks. A value of −1 means no retention during the measured window. These are isolated worker observations in a fixed order. They establish neither a p95 distribution nor a time to visible paint.

### Repeat traversal results

Each cell reports second-pass hits / requested patches and the two complete worker times in milliseconds, rounded to the nearest millisecond. First passes had zero hits. Misses are the remaining patches. There were zero evictions in all these immediate-admission runs.

| Extent | Windows 11 synthetic | Windows 11 D40 RAW | Ubuntu VM synthetic |
|---|---:|---:|---:|
| 960 × 640 | 16/16 · 1511 → 658 | 16/16 · 1191 → 349 | 16/16 · 2070 → 936 |
| 1600 × 900 | 35/35 · 4793 → 2781 | 35/35 · 949 → 763 | 35/35 · 3671 → 1262 |
| 1920 × 1080 | 48/48 · 2913 → 4036 | 48/48 · 1459 → 2926 | 48/48 · 6925 → 3823 |
| 2560 × 1440 | 80/80 · 14221 → 5805 | 80/80 · 3001 → 3253 | 59/80 · 12273 → 8411 |

All 1,704 paired patch evaluations (568 per input, including the experimental arms below) and nine additional pressure/failure evaluations matched the monitor-transformed reference. The NEF digest remained `44e88bc77b7a531b22647bcd07b9393c4568062e8f0906d3bbdecb42fbe29e03`. The earlier [fixed 12 MiB and 32-entry experiment](native-preview-qualification.md) saw zero repeat hits at 1600 × 900. The new 35/35 result isolates a capacity problem. Timing comparisons with that earlier UI workload would mix different delivery paths and host conditions.

**Costs that remain.** For the D40 1600 × 900 repeat, the first exact patch took 30.38 ms. Total preparation, sharpening and monitor conversion took 0.10, 274 and 488 ms. At 2560 × 1440 they took 1.12, 1,168 and 2,079 ms, even though all entries hit. The synthetic Ubuntu 2560 × 1440 repeat required 21 direct patches and took 1,790, 1,485 and 5,110 ms for those stages. Warm passes occasionally took longer than cold ones. Cache reuse removes work from one stage without guaranteeing interactive whole-viewport delivery. The earlier 100 ms p95 user-visible goal remains unqualified.

### Start and overload experiments at 1600 × 900

| Workload | Immediate / delayed first retention, ms | Immediate / delayed repeat hits | 6 MiB LRU / selective repeat time, ms |
|---|---:|---:|---:|
| Windows synthetic | 86 / 2532 | 35 / 25 | 3656 / 1982 |
| Windows D40 | 34 / 2072 | 35 / 0 | 1364 / 1216 |
| Ubuntu synthetic | 156 / 2232 | 35 / 12 | 5421 / 3675 |

The delayed arm used direct rows until the third eligible sample. In the D40 case it retained nothing in pass one and began filling in pass two. It still produced its first exact patch in 32.47 ms. Delaying retention costs reuse, even though it need not block exact output.

In each live 6 MiB pair, LRU missed 35 times and evicted 22 entries in pass one. Pass two missed 35 times and evicted another 35. The centre-first selective arm kept nine patches, served the other 26 directly in each pass, hit nine times on pass two and never evicted. Its charge reached 6,218,928 bytes. Forced pressure evicted the first entry, while the failed-allocation probe interrupted a new fill. Both returned the exact direct result and left zero optional bytes. These trials use the same centre-first order. A long pan will need explicit retention decisions for past and newly visible regions.

### Memory observations

| Run | Working-set peak through reference, MiB | Final peak, MiB | Largest accounted cache, MiB |
|---|---:|---:|---:|
| Windows synthetic | 40.87 | 89.93 | 48.82 |
| Windows D40 | 153.79 | 157.10 | 49.71 |
| Ubuntu synthetic | 41.63 | 79.00 | 36.98 |

The D40 process was already at 106.54 MiB working set with the reference present and ended at 157.10 MiB. Its earlier decode peak dominates the initial high-water mark. Windows peak commit reached 78.18 MiB synthetic and 144.08 MiB D40. The Ubuntu guest had 1,914 MiB usable RAM, non-strict accounting and about 1,028 MiB available at the start of the synthetic study. Its final live target was 39,013,580 bytes against 52,122,880 planned. No artificial memory pressure was applied to the OS. These are separate process observations and modeled cache charges. They cannot establish headroom during a simultaneous large RAW development.

### Recommendation for a separate production review

Adopt immediate conservative 5% cold credit on a fresh valid reading. Use 10% after healthy growth on Windows and strict Linux, 5% on non-strict Linux pending further evidence. Keep the demand limit, 5% total backstop, independent headroom tests, single ownership ledger and explicit direct path. A 15% allowance bought six additional 1080p hits in the constrained simulation, but did not cover the 1440p pass. No physical test establishes that its extra memory risk is worthwhile. There is no demonstrated need for an additional fixed 128 MiB limit. Use no optional credit if essential overlap cannot be bounded reliably.

**Proposed Production Native-Region Preview v1** covers exact 100% sharpening only. Use the existing verified developed raster, viewport map, one bounded worker, newest-request coalescing and progressive centre-first patches. Share the owner across panes and generations, deduplicate pre-spatial identities, drop obsolete off-screen storage, charge outstanding work, reserve essential overlap before grants and reject stale results on the GUI thread. Keep incomplete coverage explicit. Monitor changes invalidate display pixels independently. Keep committed Fit, histogram, export authorization and the uncached full-composition path unchanged.

Require paired current-pixel paint and complete-coverage measurements, comparison and sustained pan checks, verified cancellation and exact references on both sides, real peak and commit monitoring during concurrent RAW work and a demonstrated pressure fallback. Include allocation overhead profiling, reservation reconciliation and unavailable-observer tests. The trials above did not measure simultaneous pane paints, contention with large RAW work, outer job hierarchies or an integrated application-wide reservation owner. Keep the observation code experimental until those risks are reviewed. Ordinary-edit acceleration, production noise reduction, GPU work and M5 remain separate.
