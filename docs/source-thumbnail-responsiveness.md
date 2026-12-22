# Source thumbnail responsiveness and verification

This study measures the existing Source Thumbnail v1 worker and the separate production edited-thumbnail worker. Both reduced-memory RAW prototypes remain qualification-only. The prior phase established the eight-MiB verified JPEG buffer and the initial fallback targets. [Bounded-memory RAW feasibility](bounded-raw-thumbnail-feasibility.md)

## What the measurements count

The realistic offscreen Library fixture uses 39 rows, primarily copies of a 12 MP, 7.8 MB JPEG, with representative RAW-companion rows. It moves through five viewport positions, spending 180 ms in each intermediate viewport and 1 s at the last one. An interval starts at the first visible paint that requests a missing source tile. It ends at the first paint with usable source pixels. A tile that leaves the viewport first is recorded with its elapsed lower bound. These intervals are excluded from completed-paint percentiles and reported with their own counts. Completion before the deadline is also reported against the total of completed and departed intervals.

The queue trace counts accepted requests, deduplication, pending drops, worker starts and finishes, useful results delivered to the view, and requested interruption or discard. The worker records service time from thread entry to result handoff. The experiment marks an active request obsolete when its model index first lies outside the viewport after deferred layout. Work after that observation is reported separately. GUI delivery and repaint have their own intervals. Queue metrics and visible paint intervals count different events because an active worker can finish after its tile leaves.

The trace splits verification into open/read, SHA-256 updates and finalization, and total verification. Total verification also includes buffer retention and small overhead. Cache lookup includes path checks, PNG read and decode when present, entry validation, and recency maintenance. JPEG decode and PNG publication are separately measured. A missing RAM entry still performs byte verification before a disk hit, and an eligible JPEG cache miss continues to decode the exact retained verified bytes.

## Verification candidates

The current backend uses the pinned stbrumme SHA-256 implementation and a C++ buffered file stream. The tested alternatives use Qt Core's SHA-256 and the Windows CNG Microsoft Primitive Provider. CNG is already part of Windows. The trial uses the Windows 7-compatible allocation and hashing entry points, with an ordinary provider handle and a fresh hash object per digest. CPU dispatch is the platform provider's responsibility. No new third-party dependency or CPU baseline is required. [Qt SHA-256 API](https://doc.qt.io/archives/qt-5.15/qcryptographichash.html) · [CNG hash creation](https://learn.microsoft.com/en-us/windows/win32/api/bcrypt/nf-bcrypt-bcryptcreatehash)

The microbenchmark uses the generated scroll JPEG and two existing RAW files, a Nikon D40 NEF and Canon M50 CR3. Hash-only timings come from resident bytes. Combined timings use 64 KiB, 256 KiB and 1 MiB reads over the same file, with per-read and per-hash timings. Repeats are warm at the OS file-cache level. The initial buffered read is logged separately. No filesystem or OS cache was flushed, so these timings do not isolate physical storage throughput.

### Verification measurements

Each cell shows median hash-only / combined verification time in milliseconds over five paired rounds with 1 MiB buffers. The JPEG is 7,762,659 bytes, the NEF 5,844,273 bytes, and the CR3 20,948,692 bytes.

| Windows Release | Source | Portable | Qt | CNG |
| --- | --- | ---: | ---: | ---: |
| x64 | JPEG | 42.3 / 49.1 | 56.7 / 60.7 | 23.3 / 24.9 |
| x64 | NEF | 31.1 / 37.1 | 43.3 / 45.3 | 17.2 / 18.7 |
| x64 | CR3 | 115.3 / 133.1 | 155.6 / 158.2 | 63.6 / 67.4 |
| x86 | JPEG | 45.0 / 65.9 | 69.5 / 69.7 | 41.1 / 40.1 |
| x86 | NEF | 33.1 / 39.5 | 48.2 / 50.6 | 26.9 / 29.3 |
| x86 | CR3 | 116.8 / 136.7 | 175.2 / 182.0 | 102.2 / 101.7 |

The independently measured hash-only and combined samples contain timing noise. Buffered CNG JPEG verification at 64 KiB, 256 KiB, and 1 MiB was 24.9, 24.1 and 24.9 ms on x64, and 39.3, 38.1 and 40.1 ms on x86. No buffer size consistently led across the three files, so the production limit stays at 1 MiB. The paired OS-cached file read component for the JPEG was about 7–9 ms with the original reader and about 2 ms with the QFile reader used by CNG.

A separate read-only Windows storage probe repeated aligned 1 MiB reads with and without `FILE_FLAG_NO_BUFFERING`. Every byte stream matched the fixture's SHA-256. Median buffered / OS-cache-bypassed read times were 2.8 / 6.6 ms for the NEF and 6.9 / 21.3 ms for the CR3. The bypass still allows device caching. These are local storage-path observations, and the production worker retains its buffered I/O. [Windows file buffering](https://learn.microsoft.com/en-us/windows/win32/fileio/file-buffering)

## Viewport results

The table pools three successful runs per row. Each cold and warm cell shows **painted / left before paint**, then **median / p95 / maximum** in milliseconds. Deadline coverage counts paints within the applicable 500 ms cold or 250 ms warm limit out of all 69 visible intervals. One x86 idle attempt timed out while draining the previous edited render before the timed window. The replacement trial completed, and the diagnostic drain has a separate 15-second allowance.

| Windows Release | Workload | Cold painted / left · ms | Warm painted / left · ms | On-time cold / warm |
| --- | --- | ---: | ---: | ---: |
| x64 | Edited active, baseline | 21 / 48 · 321 / 919 / 945 | 37 / 32 · 124 / 350 / 368 | 13 / 32 |
| x64 | Edited active, CNG only | 21 / 48 · 171 / 688 / 775 | 53 / 16 · 99 / 182 / 213 | 16 / 53 |
| x64 | Edited active, CNG and cancellation | 25 / 44 · 168 / 680 / 707 | 54 / 15 · 89 / 173 / 179 | 21 / 54 |
| x86 | Edited active, baseline | 19 / 50 · 238 / 896 / 896 | 36 / 33 · 110 / 336 / 360 | 13 / 31 |
| x86 | Edited active, CNG only | 19 / 50 · 340 / 933 / 933 | 44 / 25 · 106 / 263 / 278 | 12 / 41 |
| x86 | Edited active, CNG and cancellation | 21 / 48 · 222 / 835 / 887 | 44 / 25 · 84 / 252 / 347 | 15 / 41 |
| x64 | Standalone, baseline | 21 / 48 · 188 / 682 / 845 | 43 / 26 · 108 / 265 / 329 | 16 / 40 |
| x64 | Standalone, corrected | 26 / 43 · 152 / 620 / 713 | 64 / 5 · 81 / 165 / 173 | 22 / 64 |
| x86 | Standalone, baseline | 21 / 48 · 269 / 863 / 889 | 41 / 28 · 104 / 262 / 337 | 14 / 38 |
| x86 | Standalone, corrected | 23 / 46 · 179 / 712 / 736 | 50 / 19 · 98 / 194 / 266 | 17 / 49 |

In the separately repeated portable-hash cancellation trial, x64 warm p95 went from 457 to 353 ms and on-time paints from 26 to 31. On x86 it went from 384 to 284 ms and on-time paints rose from 27 to 36. Cold on-time paints rose from 12 to 15 on x64 and from 12 to 14 on x86. Qt's verification trial produced fewer on-time warm paints on both builds, so production uses CNG on Windows.

Across the edited-active trials, the 69 accepted jobs per leg arrived at roughly 13.3/s. The backlog reached five requests against a cap of 32. This table reports worker finishes, source results delivered to the model, pending drops, interrupt/discard requests, and milliseconds spent serving already-obsolete requests. Drain at the end of the window can discard a result in any mode.

| Windows Release | Leg | Finished → delivered | Pending drops | Interrupt/discard | Obsolete worker ms |
| --- | --- | ---: | ---: | ---: | ---: |
| x64 baseline → corrected | Cold | 33 → 33 / 37 → 25 | 36 → 32 | 0 → 12 | 1,282 → 155 |
| x64 baseline → corrected | Warm | 46 → 46 / 64 → 55 | 23 → 5 | 0 → 9 | 379 → 21 |
| x86 baseline → corrected | Cold | 30 → 28 / 33 → 21 | 39 → 36 | 2 → 12 | 1,564 → 479 |
| x86 baseline → corrected | Warm | 45 → 45 / 53 → 47 | 24 → 16 | 0 → 6 | 282 → 22 |

Completed visible cold service medians fell from 183 to 154 ms on x64 and 204 to 188 ms on x86. Warm medians fell from 74 to 40 ms and 71 to 57 ms. JPEG decode and publication remained about 87 and 33 ms on x64 and 108 and 29 ms on x86 in the corrected cold run. Delivery and repaint together typically took about 4 ms. Queue wait and throughput dominated the slow paints. Rows leaving early account for many departures, so completed-paint p95 on its own understates the responsiveness problem.

The two RAW-companion rows each painted in all three corrected contended runs. Their six samples per leg had cold median/p95 of 85/135 ms on x64 and 63/81 ms on x86, and warm median/p95 of 17/23 ms on x64 and 18/22 ms on x86. An isolated D40 embedded-RAW proxy measured approximately 162/59 ms cold/warm on x64 and 161/44 ms on x86 using the portable verifier. The matching warm entries bypassed embedded extraction. Process working-set high water was approximately 122–126 MiB across the contended viewport runs, including fixture setup and both workers. The CNG provider and source cancellation use the existing bounded input buffers and worker count.

**Outcome.** The corrected warm p95 meets the target in both standalone runs and in the x64 contended run. The x86 contended warm result of 252 ms narrowly misses 250 ms. Cold p95 remains above 500 ms on both architectures. CNG and offscreen cancellation earned production use through more completed visible paints and lower measured obsolete work. The exact content digest, verified byte reuse, cache identities, and final source-stamp validation still apply.

## Next review

Another hashing change has limited leverage after the measured reduction. The follow-up tested earlier handoff of verified pixels, bounded publication deferral, and deadline coverage. [Early delivery qualification](source-thumbnail-early-delivery.md)

## Reproduction

Run `afterimage-qt-shell-test -platform offscreen --measure-fallback-latency realistic <mode> [idle]` for the viewport measurement. Modes are `baseline`, `qt`, `cancel`, `combined` (Qt and cancellation), `cng`, and `cng-cancel`. Use `idle` to run with the edited-thumbnail worker drained and disabled. The realistic `micro` mode measures its generated JPEG and stops before the viewport test. `--measure-thumbnail-sha256 <file>` benchmarks an existing input. An eligible RAW additionally reports isolated cold and warm embedded-proxy timings.
