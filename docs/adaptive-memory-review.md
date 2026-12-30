# x64 transition and adaptive memory review

The following is the original assessment. The subsequent [isolated qualification](adaptive-memory-qualification.md) tests the proposed calculations, including conservative cold admission and separate pressure recovery. Production policy is unchanged.

## Decision and boundary

The supported build targets are now x64. The [platform matrix](compatibility.md) and [test policy](testing.md#validation-policy-going-forward) govern the transition. Afterimage 0.1.0-alpha.1 remains the final Windows x86 release. The next planned feature release is 0.2.0-alpha.1. This change does not issue that release or modify the Alpha assets, tag, schema, saved editing semantics, source hashes, rendering or persistent caches.

**Recommendation for a future experiment** — Consider a lazy, shared allowance of 10% of *unreserved* physical and commit headroom, subject to a 5% total-RAM backstop and actual bounded working demand. Compare 5%, 10% and 15% in paired trials. The 128 MiB proposal is withdrawn. No percentage has been demonstrated optimal. This document specifies a candidate contract only. There is no new memory observer, allocator, spatial cache, production preview or noise filter.

## Hardware and constraints

The developer's provisional planning targets are Core i7-3720QM or i7-6600U class CPUs and approximately 8–12 GB RAM. Quadro K2000M and Intel HD Graphics 520 class devices are future GPU qualification targets only. These targets carry no minimum-system certification or GPU requirement. Larger systems should benefit when the actual photographic demand and available resources warrant it.

The Windows host has 12 GB installed. The Ubuntu and Windows 7 SP1 compatibility guests have 2 GB each. Keep the allocations, run one guest at a time, suspend it after use, constrain local builds and tests to two logical CPUs, cap compiler concurrency at two and reduce it to one on the single-vCPU Linux guest. The guests test compatibility, including low headroom. Their ability to run a particular photo is not a hardware recommendation.

The current x64 RAW check estimates encoded bytes plus 16 bytes per raw pixel and 48 per visible pixel, plus 96 MiB overhead and a 704 MiB concurrent-output allowance, against 4 GiB. The native decoder limit remains 768 MiB. Limits also apply to file size, dimensions, pixel count, export and inspection. A 4 GiB admission estimate cannot guarantee allocation on a 2 GB VM. Keep the checked arithmetic, decoder protections, cancellation and fallback rules. The 704 MiB term already accounts for output work. Never turn it into spare cache capacity or double-charge the same reservation. Conditional narrow-address-space safety checks and their tests remain useful as defensive arithmetic coverage.

The [native preview study](native-preview-qualification.md) used a disposable 12 MiB test cache with a 32-entry limit. The production path remains unchanged. Its x64 D40 repeat at 1600 × 900 recorded 210 misses, 210 evictions and no hits. The viewport has **35** patches, so relaxing the byte allowance alone cannot retain one full pass. Canonical sharpening and ICC still cost time on every changed setting, even with a perfect hit rate. The policy needs to complement useful region selection. It cannot guarantee a 100 ms paint.

## Observation boundary for later review

Use a small Qt-free interface that returns a timestamped immutable observation in bytes, plus explicit validity, pressure and limit semantics. Inject an observation provider and a monotonic clock. The policy should be a pure calculation over an observation, an application reservation snapshot, bounded demand and the previous state. It returns a retention target, growth credit, reason and next evaluation time. Unit tests supply records and advance a fake clock. No memory allocation proportional to simulated RAM is needed.

- **Windows 7 SP1 and modern Windows.** Use [GlobalMemoryStatusEx](https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/nf-sysinfoapi-globalmemorystatusex) for usable and available physical bytes. [MEMORYSTATUSEX](https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/ns-sysinfoapi-memorystatusex) supplies process commit headroom via `ullAvailPageFile`. For system commit use checked subtraction of `CommitTotal` from `CommitLimit` and checked multiplication by `PageSize` from [GetPerformanceInfo](https://learn.microsoft.com/en-us/windows/win32/api/psapi/nf-psapi-getperformanceinfo). Take the tighter bound. Address-space and any known process or job limits are additional guards. A successful observation makes no promise about the next allocation.
- **Linux.** Read `MemTotal` and `MemAvailable` from [procfs](https://docs.kernel.org/filesystems/proc.html), converting kB by 1024 with overflow checks. Treat `CommitLimit − Committed_AS` as a hard headroom input only under [strict overcommit accounting](https://cdn.kernel.org/doc/html/latest/filesystems/proc.html). In heuristic or always-overcommit modes the difference is diagnostic. Keep applicable finite process address-space limits separate from resident bytes. For a constrained process consider ancestor [cgroup v2](https://docs.kernel.org/admin-guide/cgroup-v2.html) limits and current charges, including `memory.max`, `memory.high` and `memory.events`. Use the tightest remaining margin. Treat active reclaim throttling or OOM events as pressure. [Pressure stall data](https://docs.kernel.org/accounting/psi.html) can inform qualification where available. Do not change any OS tunables.
- Explicitly distinguish a documented unbounded or non-strict limit from a failed mandatory query. For known Linux non-strict accounting, use remaining finite limits and physical availability, with an initial 5% rate until separately qualified. Unknown effective constraints, malformed mandatory data or a stale observation prevent growth. Extra swap never increases the physical allowance.

## Budget and ownership

Use one process-wide accounting scope across views and workers. Count each shared allocation once. Account for capacity, padding and metadata, including pinned or obsolete storage still referenced by readers. All arithmetic uses checked unsigned bytes, floor division for budgets and upward rounding for costs. Reject overflow, inconsistent time or impossible input. Never interpret a missing value as unlimited RAM.

| Symbol | Meaning |
|---|---|
| T | Usable physical memory, reduced by any applicable finite containment limit |
| A | Available physical bytes, also bounded by applicable remaining containment margins |
| K | Tightest reliable remaining commit, process or application limit where applicable |
| C | Current bytes charged to this disposable cache, including in-use entries |
| F | Incremental essential reservations still outstanding and absent from the observation |
| H | Provisional safety margin, max(256 MiB, ceil(T / 20)) |
| D | Verified useful demand from distinct eligible visible regions and their true support, including storage overhead |

Deduct future reservations only once. Already resident or committed source buffers, other caches, Qt storage and completed allocations have reduced the measured headroom. Include newly granted allocations since the observation in the ledger until reconciled. Reserve the actual overlapping phases of RAW decoding, full-resolution development, Fit, comparison, display, export, thumbnails, scratch, handoff and thread overhead before optional cache growth. If physical and commit reservations differ, deduct their own outstanding amounts from their respective margins.

For a valid sample without pressure, the simplified common-reservation calculation is

```text
room   = saturating_sub(min(A, K), checked_add(F, H))
target = min(D, floor(T / 20), floor((room + C) * rate))
growth = min(room, saturating_sub(target, C))
```

Omit only a known inapplicable K term. If room is zero, pressure is critical or a required observation is invalid, target and growth are zero. C compensates for an existing cache depressing its own observed free space. It is included only for sizing the desired total. No existing allocation earns a second reservation. Growth also requires a fresh single-owner admission against the current ledger. Credit already used since a sample must reduce subsequent grants. Evicted bytes still pinned by an outstanding view remain charged until released.

**Examples.** On an 8 GiB system with 3,072 MiB available, 4,096 MiB of commit headroom, a 256 MiB future reservation and no retained cache, the example gives 240.64 MiB before the demand cap. Retaining 40 MiB and seeing both free figures fall by 40 MiB gives the same total target. With 49.67 MiB demand, the remaining credit is at most 9.67 MiB. An additional 2,500 MiB essential reservation leaves no room. Stop optional growth and evict immediately. A 12 GiB host with 5 GiB physically available and only 512 MiB commit headroom must also deny cache growth.

### Retention and pressure

- Allocate only on an actual cacheable miss. Keep the source verified and the evaluator correct with zero cache. Bound D by the admitted current composition and active panes, deduplicating identical entries. Do not allocate according to catalog size, hypothetical future monitors or a percentage alone. Old and new generations share the same budget.
- Prefer reusable current visible support. Drop obsolete or off-screen unpinned entries first. Stop insertion when one full pass cannot be retained and a measured reuse policy predicts churn. A bounded central subset plus direct evaluation elsewhere is a candidate. Any entry-count limit should derive from the bounded patch plan, including both comparison sides.
- Observe on activation and at most once per second during ordinary interaction. Re-evaluate the ledger immediately on major reservations, pressure events, source replacement or allocation failure. On shrink, stop new fills immediately and trim to the lower target. On pressure, discard all evictable entries and mark pinned entries for release. Cancel obsolete fills at safe boundaries. Never wait for a cache hit to finish essential work.
- For growth require three consecutive healthy one-second observations with a target increase of at least the larger of one useful patch and 10% of current retention. Use the smallest qualifying target. Allow the final smaller patch when it completes the known working set. After allocation failure, stay uncached for at least five seconds and require fresh healthy samples. Treat a sample older than two seconds as stale. Reset growth history on shrink, pressure or invalid data. These timings are planning proposals.
- A failed optional allocation falls back to exact direct rows when essential scratch fits. Otherwise keep the existing explicit pending or unavailable result. No substitution of source trust, pixels, histogram or export authority is permissible. Drain retained storage on closure or invalidation.

**Absolute cap decision.** With checked useful demand, a physical proportion backstop, finite admission and verified pressure behavior, an extra fixed cache ceiling provides little protection and can limit larger valid working sets. A fixed ceiling also fails to protect a small, already stressed system. Retain independent bounds on individual allocations, patch count and in-flight work. Without reliable admission, keep caching disabled. A large host alone never authorizes a large allocation.

## Arithmetic sensitivity and proposed tests

These are arithmetic projections in binary units. Hardware performance remains unmeasured. Each starts empty with available physical memory at 37.5% of usable RAM, reliable remaining commit at 50%, and 256 MiB of outstanding essential reservations. The three rate columns show potential MiB *before* useful demand. The last column limits 10% to the pixel payload of a single 2560 × 1440 sharpening viewport. Actual grants would account for overhead and whole entries. The inputs are deliberately synthetic. The current host was never asked to allocate these amounts.

| Usable GiB | Available MiB | Commit MiB | Safety MiB | 5% | 10% | 15% | 10% with demand |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 2 | 768 | 1024 | 256.0 | 12.8 | 25.6 | 38.4 | 25.6 |
| 8 | 3072 | 4096 | 409.6 | 120.3 | 240.6 | 361.0 | 49.7 |
| 12 | 4608 | 6144 | 614.4 | 186.9 | 373.8 | 560.6 | 49.7 |
| 16 | 6144 | 8192 | 819.2 | 253.4 | 506.9 | 760.3 | 49.7 |
| 32 | 12288 | 16384 | 1638.4 | 519.7 | 1039.4 | 1559.0 | 49.7 |
| 64 | 24576 | 32768 | 3276.8 | 1052.2 | 2104.3 | 3156.5 | 49.7 |
| 128 | 49152 | 65536 | 6553.6 | 2117.1 | 4234.2 | 6351.4 | 49.7 |

For 256 × 192 patches and nine native pixels of support on each side, sum `12 × (patchWidth + 18) × (patchHeight + 18)` for each patch, including the smaller last row and column. This upper estimate assumes all halos are interior and ignores metadata. It yields 8.41 MiB at 960 × 640, 19.55 MiB at 1600 × 900, 28.06 MiB at 1920 × 1080 and 49.67 MiB at 2560 × 1440. The latter has 80 entries. All four fit the current x64 single-pane display pixel limit. Do not extrapolate from this table to an unadmitted viewport.

At baseline capacity, 5% already covers the example. On the constrained example, 5% cannot retain the 1600 × 900 pass and 10% can. A 15% rate permits the 1920 × 1080 pass but competes more aggressively with the OS on a 2 GiB guest. Treat 10% as a conservative *trial point* with explicit pressure fallback. At 128 GiB an uncapped percentage alone could suggest several GiB for a 50 MiB workload. Demand, accounting and admission matter more than the nominal percentage.

### Deterministic test plan for a later implementation

| Input sequence or condition | Required result |
|---|---|
| Each size in the sensitivity table | Checked integer bounds agree within rounding to whole entries. No actual backing allocation in a policy test. |
| Identical free memory reduced only by a 40 MiB cache charge | Total target remains stable. Charge each shared entry once. A second caller cannot reserve the same credit. |
| 2 GiB with 384 MiB available and 256 MiB future use, held low for a minute | Zero growth, immediate eviction of unpinned entries, eventual drain after readers finish. Normal verification and direct rendering still required. |
| 12 GiB with plentiful RAM and exhausted process commit | Deny optional retention even if physical and system-wide counters appear healthy. |
| Alternating healthy and stressed samples every second, then three healthy samples | Shrink immediately, suppress repeated growth, permit recovery only after the healthy window. |
| Missing or stale observation, counter wrap, invalid page size, malformed input, hidden effective limit | Fail closed for optional memory. No use of old high-water credit. Distinguish a documented optional field from failed observation. |
| Concurrent RAW reservation, second view, comparison and stale generation | Reserve essential work first, pin in-use data until released and deduplicate across readers. Reject duplicate grants. Never let eviction invalidate a live pixel span. |
| Cache allocation fails just after an apparently valid observation | Release the failed grant, trigger cooldown and use the established admitted direct path. Never relax a source or output guard. |

## M5 implications

Keep evaluation independent of storage. Identify the precise upstream dependencies of any reusable pixels. A changed spatial setting may reuse pre-spatial pixels, while a changed exposure, white balance, curve, color, negative sample, source revision or geometry must invalidate dependent values. Monitor changes affect display representations independently. A memory observation cannot authorize stale pixels.

Before enabling an adaptive policy, seek separate review of the observation and reservation interface. Compare fixed test-cache, uncached and proportional variants on the same exact native requests, including panning, pressure, repeated parameters, comparison and overlapping RAW development. Report cache hits and evictions, first and complete current-generation paints, exact output, memory and pressure effects separately. Require identical canonical pixels and no increase in admission failures for essential work. A cache cannot eliminate sharpening or ICC transformation cost. This review authorizes no production integration, general rendering graph or new cache stages.
