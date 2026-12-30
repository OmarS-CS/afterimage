# Noise Reduction v1 in a native preview region

## Start at the pixel being inspected

Suppose the photographer changes Chrominance at 100%. The upright source, negative conversion, tone and color adjustments, crop, straightening and rotation have already determined the **input** to Noise Reduction. The new strength changes the guided output, any subsequent sharpening and the final monitor pixels. It leaves those input pixels reusable.

[NativeDelivery](../src/frontend/native_delivery.cpp) takes a new immutable rendering request. A serial worker visits the visible centre first and alternates After and Before where both need new content. It skips valid overlap and asks for the bounding rectangle of the missing pixels in each 256 × 192 cell. A pan can therefore request a narrow off-grid rectangle. [NativeRegionEvaluator](../src/frontend/native_region.cpp) processes it by tracing two dependencies backwards. All coordinates here are **native composition pixels**, after the committed geometry. A pixel occupies one unit on each axis and intervals exclude the right and bottom edges.

1. Sharpening needs the denoised rectangle expanded around the requested output by `s = ceil(3σ)` per side, or zero for a disabled Amount. This covers its local halo limiter as well.
2. Each guided output needs the local linear models in a radius-`r` window. Each of those models needs original moments in another radius-`r` window. Luminance and chrominance read those moments together. Neither filtered channel feeds the other's guidance. The combined mathematical radius is therefore `s + 2r`, with zero guided support if both strengths are zero.
3. Clip to the real composition. When reflection is needed, the guided pass reflects the original samples for the moments and the model samples for their average. Sharpening reflects the resulting denoised samples. The outer sample is not repeated. A singleton dimension maps to itself. A viewport boundary does not define a new photographic edge.

### Why a 17-pixel halo needs extra input for exact arithmetic

[spatialPlan](../src/imaging/noise_reduction.hpp) calculates the output, denoised and upstream rectangles. It also accounts for the order of the floating-point additions. A rolling box sum updated by adding a new sample and removing an old one need not round identically to a sum restarted at the current patch origin. The qualification implementation rebased vertical sums at intervals of 64. Production anchors **both axes** at the same period, measured from composition coordinate zero, and recomputes each active sum at its anchor. Full-frame and regional calls now start a given pixel's arithmetic from the same samples in the same order. Horizontal rebasing is a numerical distinction from the original test candidate. It does not increase the mathematical radius.

For a nonnegative coordinate `u` let `A(u) = 64 floor(u/64)`. On each axis, let `d` be the clipped start of the denoised rectangle. The first output-sum centre is `A(d)`. Its first required model is at `max(0, A(d) − r)`. Replay model sums from that model's anchor too. Thus when Noise Reduction is enabled the input starts at

```text
max(0, A(max(0, A(d) − r)) − r)
```

The end needs no replay beyond the mathematical support. It is the denoised exclusive end plus `2r`, clipped to the composition. Both sums run forwards. No extra prefix participates as an image sample beyond the two radius-`r` windows. The prefix recreates the running arithmetic. With Noise Reduction disabled the upstream and denoised rectangles coincide.

For a sufficiently large image, output origin (200, 200), maximum sharpening radius 3.0 and maximum guided radius 4, the independent check in [native_region_check.hpp](../tests/frontend/native_region_check.hpp) exercises the worst anchor offset.

| Rectangle | Horizontal interval | Vertical interval | Size |
|---|---|---|---|
| Requested output | [200, 456) | [200, 392) | 256 × 192 |
| Required denoised output | [191, 465) | [191, 401) | 274 × 210 |
| Mathematical input footprint | [183, 473) | [183, 409) | 290 × 226 |
| Actual input including replay | [60, 473) | [60, 409) | 413 × 349 |

Both denoised starts are 191. Their preceding output anchor is 128. The first model centre needed there is 124, whose preceding anchor is 64. Its window begins at 60. A later, narrower subrequest can use the same stored rectangle if it contains that subrequest's **actual** input.

## Cache admission and invalidation

`verifiedPreSpatialIdentity` requires the current verified source revision, interpretation and verification epoch, native raster, matching bound crop and negative sample, and valid composition. Its key includes the upstream recipe, geometry, native and composed dimensions and linear ROMM float32 representation. It resets both spatial groups only in the disposable key. The committed recipe and display request retain their own values.

- `Pane::required` calls the spatial planner with the requested controls. `Pane::prepared` uses the maximum sharpening support and, for an active guided pane, maximum guided support. A common Before and After input can share the larger preparation. Distinct upstream edits require distinct arrays.
- `demand` sums those checked prepared extents over the actual patch grid, accounting for final partial rows and columns. Equal aligned patches under a shared key count once. A sharpening-only plan preserves the earlier conservative allowance, including nine pixels on both sides at an edge.
- `State::lookup` requires both matching content and a stored rectangle containing the entire required upstream rectangle. A spatial-only gesture may hit the cache even when the result changes. Enabling Noise Reduction on a sharpening-only entry, changing radius or panning requires a new read where support is missing. A profile change can reuse linear pixels but requires new monitor output. A source or upstream edit invalidates incompatible entries.
- [PreviewMemory](../src/core/preview_memory.cpp) aggregates demand across workers. [Admission](../src/core/adaptive_admission.cpp) checks both total headroom and the active maximum entry charge. Each worker also checks its own entry bound. The [adaptive rates, reserve, pressure recovery and essential-work guards](native-preview-memory.md) continue to apply. Nothing preallocates the budget.
- The worker acquires a charge before allocating, fills the array via `PreSpatialReader` and marks the lease filled. Destruction frees the array before refunding the charge. An interrupted optional fill can be discarded and replayed directly. A cancelled generation cannot publish. Cache hits and direct reads feed exactly the same row calculator.

The largest example above holds 144,137 RGB32F samples or 1,729,644 bytes. With the existing 1,024-byte record allowance and 4,096-byte rounding allowance its charge is **1,734,764 bytes**. The corresponding maximum sharpening-only charge remains 695,600 bytes.

The following are **calculated plan demands**, not physical allocation measurements. They describe one unclipped interior pane with enabled Noise Reduction. A shift of even one pixel can cross a 64-pixel anchor. All full cells on an axis have the same phase because the grid steps are multiples of 64. At maximum prepared support an unclipped extent adds 94–157 pixels per axis to each cell, including the last partial one. The range reflects those phase extremes. Actual image boundaries can reduce demand.

| Visible extent | Cells | Minimum bytes | Maximum bytes |
|---|---:|---:|---:|
| 960 × 640 | 16 | 16,370,432 | 24,244,928 |
| 1600 × 900 | 35 | 37,300,720 | 54,752,980 |
| 1920 × 1080 | 48 | 52,958,976 | 77,308,224 |
| 2560 × 1440 | 80 | 92,473,600 | 134,023,360 |

## Where transient memory goes

The native worker reserves **2 MiB** of execution scratch if either pane needs Noise Reduction. The disabled path keeps 1 MiB. This is separate from the existing 36 MiB display allowance and from charged optional input arrays. The serial worker needs only one filter invocation at a time.

For the 413 × 349 example, `spatialScratchBytes` bounds the guided and sharpening allocations together. The code checks this estimate against the reservation before attempting an optional fill or direct evaluation.

| Component | Estimated bytes |
|---|---:|
| 17 original rows of RGB32F, three doubles and five double moments per sample, nine coefficient rows and three temporary or total rows | 731,836 |
| Denoised-width sharpening output and 19 rows of RGB32F plus two doubles per sample | 149,056 |
| Small records, kernel and vector allocation allowances | 32,768 |
| Total operator estimate | **913,660** |

[filterPatch](../src/frontend/native_region_detail.hpp) reserves a further 512 KiB within the execution allowance. Its largest 16-row direct input strip, working display strip, RGB888 delivery image, encoded strip and monitor conversion row together require at most 291,264 bytes of pixel payload. This leaves space for bounded straightening blocks, row padding, container records and allocation slack. Codec, profile and GUI backing-store behavior still matters to total process memory. No filter owns a full-frame intermediate.

If disposable admission fails, `PreSpatialReader` pulls at most 16 rows at a time from the same verified raster. If bounded scratch itself cannot be admitted, the worker reports unavailable coverage. It never turns off an enabled filter to make the request fit.

## From rows to paint

[spatialCompositionRows](../src/imaging/noise_reduction.hpp) pulls the original rows, reconstructs the denoised rows needed by sharpening and emits the requested interior. Only that output goes through the monitor transform. The mailbox holds at most four completed RGB888 patches and 589,824 payload bytes across generations. A queued notification carries no pixels. The GUI verifies the request identity and placement, then paints only the covered portion. The source, lease and float strips remain on the worker side. The same procedure applies during a low-memory fallback.

The full committed composition is still independently responsible for histogram measurement and export authorization. Native coverage grants neither. See [the original walkthrough](native-preview.md) for cancellation, comparison and GUI ownership. The guided filter changes upstream support and scratch accounting. The publication machinery is shared.
