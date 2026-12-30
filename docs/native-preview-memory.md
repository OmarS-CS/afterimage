# Native preview memory ownership

The developed photograph is the expensive input. The native preview worker borrows it and can always evaluate a patch directly, subject to the existing photographic limits and bounded scratch. The only disposable working-image allocation here holds pixels **after geometry and before both spatial operators**. It can save a repeat of source color conversion, edits and geometry. It cannot authorize a source, approve an export, replace the committed histogram or become a catalog asset.

The worked sizes here cover sharpening alone. [Noise Reduction v1](noise-region.md) adds guided support, deterministic running-sum prefixes and a 2 MiB native execution reservation when enabled. The cache holds the same pre-spatial pixels.

## Follow a request

1. [PhotoPreviewView](../src/frontend/photo_preview.cpp) limits native inspection to 4,194,304 visible pixels across the panes. Its display buffers hold monitor-transformed RGB888. An incoming request can reuse validated display overlap. NativeDelivery replaces the pending request and drops queued results from the obsolete generation.
2. [NativeDelivery::Mailbox::run](../src/frontend/native_delivery.cpp) owns one serial worker, one `PreviewMemory` registration and one evaluator. The evaluator dies before its registration. A request holds shared references to the verified source for the duration of evaluation. Completion releases these references, including on cancellation. Retained entries only keep their upstream identity, region, pixels and charge.
3. [NativeRegionEvaluator::begin](../src/frontend/native_region.cpp) checks the source revision, interpretation, verification epoch, source-bound edits and geometry. It builds a key with sharpening neutralized. A changed upstream edit or incompatible geometry disqualifies the old pixels. A monitor change invalidates display data while preserving reusable working pixels. Equivalent, aligned Before and After patches incur one demand. Different pre-spatial recipes need separate pixels.
4. The worker visits the centre first. A hit borrows an entry during filtering. For a miss, `State::lookup` obtains a lease **before** allocating, fills with the canonical reader, marks the charge filled and transfers it to the entry. The list releases the array before destroying the lease. Eviction never refunds a charge held by a remaining owner. Under a short budget, the worker keeps useful entries and computes later misses directly. Panning prunes entries that can no longer supply a complete patch with its required neighbourhood.
5. The same sharpening and display conversion consume either retained pixels or rows from [PreSpatialReader](../src/frontend/native_region_detail.hpp). The GUI receives display pixels only. A stalled consumer can leave at most four completed patches and 589,824 payload bytes in the mailbox. A posted Qt wake carries no image. Queue waits run maintenance, so an essential operation does not have to wait for the GUI to paint.

## What gets charged

The checked plan counts 256 × 192 regions, including partial last rows and columns. For each region allow nine pixels on every side for the largest supported sharpening kernel. Actual arrays stop at true composition edges. The maximum RGB32F payload is `274 × 210 × 12 = 690,480` bytes. The charge adds 1,024 bytes for the entry, shared-key reference, list and ledger nodes, lease and allocator headers, plus a 4,096-byte allowance for large-array page rounding. The shared key is per active upstream identity. This raises the earlier experimental bookkeeping allowance. It does not change pixel values.

| Single pane | Entries | Upper bound including overhead |
| --- | ---: | ---: |
| 960 × 640 | 16 | 8,899,328 B |
| 1600 × 900 | 35 | 20,684,080 B |
| 1920 × 1080 | 48 | 29,670,144 B |
| 2560 × 1440 | 80 | 52,491,520 B |

These figures describe demand. No allowance is preallocated. One serial worker can have one pending fill. The shared ledger allows at most two across workers. Old generations still holding leases consume capacity.

Outside the cache, a native worker budgets 1 MiB for bounded execution and 36 MiB for display work in both physical and commit calculations. Execution includes 19 sharpening rows at maximum support, bounded strips, the straightening block and one output patch. The display envelope covers replacement and in-flight RGB888 buffers, scanline padding, queue and delivery overhead. Already resident source and visible images contribute to the OS reading. No extra source-sized floating-point buffer is reserved here. The allowances are conservative estimates. Heap fragmentation, Qt backing stores and private ICC or codec allocations can make observed process peaks differ from these figures.

## Computing the allowance

[Observer](../src/core/memory_observation.cpp) takes a timestamp before reading counters. Windows uses physical and virtual availability, process and system commit, immediate job limits where applicable and the low-memory notification. Linux uses MemAvailable, finite process limits, visible unified cgroup v2 limits and pressure events. It checks PSI full stalls where available. Strict overcommit includes remaining system commit. Heuristic and always-overcommit modes use at most 5%. Hidden or unreadable mandatory containment data disables optional admission. OS measurements are snapshots, and Windows does not expose every outer job limit through the immediate-job query.

[Admission::update](../src/core/adaptive_admission.cpp) debits pending physical and commit costs separately. It includes each active lease still filling or filled at or after the observation timestamp. A newer sample can reflect a completed allocation. This avoids spending the same unobserved headroom twice.

~~~text
safety = max(256 MiB, ceil(usable RAM / 20))
room   = max(0, min(physical remaining, commit remaining) - safety)
target = min(active demand, floor(usable RAM / 20), floor(rate × (room + charged)))
growth = min(room, max(0, target - charged))
~~~

Each remaining amount already accounts for its applicable limits and outstanding reservations. Zero room overrides retention. Adding charges back for percentage sizing gives existing storage a stable place in the target. Only remaining room can fund a new allocation.

An eligible first observation permits 5%. Where supported, three healthy observations spaced at least one second apart can raise retention to 10%. Ordinary growth uses the lowest voted target and suppresses increments smaller than the larger of one maximum patch or 10% of the current limit, unless reaching full demand. Shrinkage is immediate at reassessment. Pressure, exhaustion and invalid or stale observations close admission and require three fresh healthy votes. An optional allocation failure also starts a five-second cooldown. During interaction and retained idle periods the worker polls roughly once a second. Observations older than two seconds cannot fund a fill.

## Giving essential work priority

[EssentialWork](../src/core/preview_memory.cpp) is a background-thread guard. It closes the process-wide gate before checking live bytes. One known reservation can retain existing entries when the last valid pre-operation sample covers its peak. New fills remain suspended. Any overlapping reservation or unknown peak drains live cache allocations. This avoids inferring which portions of overlapping commitments have already materialized.

| Entry point | Action before allocating |
| --- | --- |
| [PhotoPreviewLoader::startPending](../src/frontend/photo_preview.cpp) | Drain for new source development or compatibility rendering. Reserve 256 MiB for managed rendering from an existing raster. |
| Comparison Fit and existing native inspection workers | Drain for comparison Fit preparation. Reserve 64 MiB for the existing native inspection worker. |
| [Single JPEG](../src/frontend/photo_edit.cpp) and [batch JPEG](../src/frontend/batch_export.cpp) | Drain through output processing, including the single-export retained RAW path. Each batch item has its own guard. |
| [Source thumbnail](../src/frontend/thumbnail_cache.cpp) and [edited thumbnail](../src/frontend/edited_thumbnail.cpp) | Reserve 32 MiB for bounded verification and disk probes, including the source path's eligible 8 MiB JPEG prefix. Drain before cold decoder or development work. |

The coordinator sets an atomic drain request and signals the worker. It releases the grant gate mutex before waiting on the ledger's zero-charge condition. The evaluator abandons an interrupted fill, releases borrowed pixels and evicts retained arrays. Final lease destruction signals the condition. The wait depends on actual charges, including pinned entries, rather than a worker acknowledgement. After the last guard exits, new fills require another OS observation. Essential guards preserve the existing concurrency and RAW admission rules. They do not serialize unrelated essential jobs.

When retention fails, the exact uncached path remains available. A valid observation too small for the workers' combined bounded scratch and display reservations rejects native work. Failed observation alone cannot authorize cache growth. No OS sampling or drain wait is required on the GUI thread.

## Verification

[MemoryBudget tests](../tests/qualification/memory_budget_tests.cpp) independently sum partial patches and simulate physical, containment and commit limits. [AdaptiveAdmission tests](../tests/qualification/adaptive_admission_tests.cpp) cover growth, stale samples, simultaneous attempts and pinned storage. `ProductionReservationsCloseTheGateAndWaitForFinalOwner` overlaps a bounded operation with an unbounded one and holds a final reader. `EssentialWorkCannotMaskInsufficientCombinedScratch` checks two registered workers during essential work. These simulations validate decisions and ownership. Actual widget latency, process memory and cache hits must be measured separately. The [earlier qualification](adaptive-memory-qualification.md) retains its original bookkeeping costs and historical results.
