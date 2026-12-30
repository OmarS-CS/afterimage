# Non-destructive Noise Reduction v1

## Working with a photograph

Use **Noise reduction** beside Sharpening in the Darkroom. The controls are Variant-specific. Begin at 100% over an area with both flat texture and an edge. Try Chrominance first for colored speckle. Raise Luminance while watching the finest texture you want to keep. Compare the result with sharpening off and on. Grain in a scan can be part of the photograph. No film, ISO or source automatically enables smoothing.

| Control | Stored units | Default | Meaning |
|---|---|---:|---|
| Luminance | integer 0–100% | 0 | Fraction of the filtered luminance change |
| Chrominance | integer 0–100% | 0 | Fraction of both filtered chromatic changes |
| Radius | integer 1–4 native pixels | 2 | Half-width of each of two square statistical windows |

Tab to a slider or its numerical input. Use the arrow keys or enter a number directly. **Reset Noise Reduction** restores all three defaults and preserves sharpening and every other edit. Copy Edits offers a single Noise reduction group independent of the Sharpening group. Copying a neutral group also replaces the target radius. Before keeps the same composition and film conversion with ordinary positive adjustments and both spatial effects disabled. At 100%, changing either effect edits After. Comparison at Fit keeps its previous editing restrictions.

At Fit the worker evaluates both enabled filters at native sampling scale before reducing to the draft display. Check the pending indicator before judging the update. At 100% each new patch is exact for the current controls. Dark gaps await delivery. A draft has no authority to change the committed histogram or enable export.

## Photographic contract

The input is signed linear ROMM RGB D50, following verified source interpretation and orientation, any source-bound negative inversion, rendered-RGB white balance, exposure, Highlights and Shadows, master curve, saturation and vibrance, crop, straightening with trim and exact quarter turns. Filtering precedes native sharpening. The resulting working samples feed histogram analysis before display or export conversion. Output-size choices occur downstream. Sampling the film base still reads the unedited upright negative.

The [versioned component](../src/core/noise_reduction.hpp) validates both integer percentages and radius. In [noise_reduction.hpp](../src/imaging/noise_reduction.hpp), `noise_detail::decompose` uses the pinned working-profile coefficients. For an exactly neutral pixel it takes Y directly from R.

```text
kr = 0.28807112822929337
kg = 0.7118432178101014
kb = 0.00008565396060525903
Y = kr R + kg G + kb B
U = R − Y                      V = B − Y
W(u,v) = −(kr u + kb v) / kg
C²(u,v) = u² + W(u,v)² + v²
```

Let M be the mean over a reflected square with side 2r+1. Each pixel first supplies five moments Y, U, V, Y² and C². `GuidedRows::prepareCoefficient` derives a local straight-line model for each component. The chromatic pair shares one slope. A color edge can raise chromatic variance even when its two sides have identical luminance.

```text
μY, μU, μV = M(Y), M(U), M(V)
vY = max(0, M(Y²) − μY²)
vC = max(0, M(C²(U,V)) − C²(μU,μV))
aY = vY / (vY + 0.020²)
aC = (vY + vC) / (vY + vC + 0.030²)
bY = (1 − aY) μY
bU = (1 − aC) μU               bV = (1 − aC) μV
```

The two standard deviations are fixed absolute linear working units. The larger regularizers used in the original stress study are excluded. The variance floor only protects against subtraction roundoff. In a flat region the slope approaches zero and the local mean dominates. In a high-variance region the slope approaches one. Real texture and noise can both raise variance.

`GuidedRows::read` averages these five coefficients over a second window. Both models use the same original components. Strength is applied once during reconstruction.

```text
Yf = M(aY) Y + M(bY)
Uf = M(aC) U + M(bU)           Vf = M(aC) V + M(bV)
dy = (Luminance / 100) (Yf − Y)
du = (Chrominance / 100) (Uf − U)
dv = (Chrominance / 100) (Vf − V)
RGBout = (R + dy + du, G + dy + W(du,dv), B + dy + dv)
```

With Chrominance zero, the same delta reaches all channels, preserving U and V. With Luminance zero the weighted chromatic delta sums to zero. The invariants hold to rounding accuracy. A monochrome composition stays exactly neutral. There is no division by Y. Negative and above-unity values survive. The active pass rejects nonfinite input and nonrepresentable output. Components, moments, sums, coefficients and reconstruction use double arithmetic, then one checked conversion to float32 per channel before sharpening. When both strengths are zero, the input goes directly to the prior sharpening path or the unfiltered traversal. Inactive radii never perturb pixels.

The scalar [test oracle](../tests/imaging/noise_reference.hpp) independently enumerates both windows, including centred variances in long double. The established error bound is 3 × 10⁻⁶ × max(1, |reference|) per channel. Region versus full-composition checks require identical working bytes and exact final display codes. See [measurements](noise-results.md).

## Follow a Chrominance gesture to a reopened export

1. [MainWindow](../src/frontend/main_window.cpp) starts one spatial gesture and takes the currently committed selection. `tonalRecipe` reads the three controls for each spatial group. During a drag `showNativeSpatialDraft` accepts a change only when the verified raster is available and every non-spatial recipe parameter still matches. Fit uses the coalesced tonal timer and the same native row traversal in `renderTonalDraft`. The existing dedicated reduced straightening alignment view explicitly omits spatial work. Committed straightened viewing uses both filters.
2. [PhotoPreviewView](../src/frontend/photo_preview.cpp) advances the display generation and removes obsolete After coverage. [NativeDelivery](../src/frontend/native_delivery.cpp) replaces pending work. On an unchanged verified source, the worker reuses the developed JPEG or RAW. A Chrominance change can reuse signed upstream arrays. A larger radius must have enough real support. A monitor change replaces transformed pixels without changing eligible linear inputs.
3. [The worked region example](noise-region.md) follows a 256 × 192 request through the 17-pixel mathematical halo, the longer numerical input prefix and adaptive admission. One process-wide ledger charges an array until the last owner releases it. A denied lease switches to bounded input strips. If essential scratch cannot be admitted, that region stays unavailable. No enabled effect is dropped.
4. [The input reader and output sink](../src/frontend/native_region_detail.hpp) supply actual composition rows and transform the filtered inner pixels to the monitor in strips. The GUI accepts matching generation, pane, rectangle and scale only. A bounded mailbox and one notification separate worker completion from actual widget painting. Valid panning overlap belongs to the same image coordinates. The full request identity and cancellation sequence are in the [preview walkthrough](native-preview.md).
5. On release, the existing edit path saves one recipe snapshot for the gesture. The separate full render in [managed_render.cpp](../src/frontend/managed_render.cpp) calls `spatialCompositionRows`. Its reader does the same upstream work as before. The sharpening ring pulls denoised rows. Only requested output samples reach `consumeRow`, which measures the committed histogram and then invokes the linear area sampler. Even complete viewport coverage cannot replace this job.
6. [Schema 29](../src/persistence/catalog_schema.cpp) adds checked, non-null integer columns `noise_luminance_v1`, `noise_chrominance_v1` and `noise_radius_v1` transactionally with defaults 0, 0, 2. [The repository](../src/persistence/sqlite_catalog_repository.cpp) binds, reads, validates and copies these effective values. Component semantics are version 1. Existing recipe replay versions 1–4, source and output versions remain unchanged. Historical unmanaged sources cannot activate the filter. Use a copy when opening a valuable old catalog in a newer schema.
7. Reopening retrieves the exact Variant, including a dormant radius. Virtual copies inherit values at creation and can diverge. [History](edit-history.md) and reviewed recipe comparisons include all three values. [Clipboard v3](../src/core/edit_clipboard.hpp) supports atomic batch transfer without copying geometry or source-bound negative samples. A stale target invalidates the batch. The default-Variant [edited-thumbnail fingerprint](../src/frontend/edited_thumbnail.cpp) adds the group version and all three values only when enabled. A dormant radius can invalidate an edit plan without invalidating the rendered cache key. Source Thumbnail v1 and the experimental RAW renderers are unchanged.
8. Individual export still requires an authorized committed render. [Batch export](../src/frontend/batch_export.cpp) retains its reviewed source and recipe checks. Each uses the same working-row chain and destination policy, including when resized. Monitor pixels and viewport cache entries never supply export data.

## Storage and execution cost

Each original row stores RGB32F, three double components and five horizontally accumulated double moments. A circular window of at most 4r+1 rows keeps the original centre until both passes finish. The model ring retains up to 2r+1 rows of five horizontally accumulated coefficients. Additional rows hold temporary values and two vertical totals. The outgoing coefficient is subtracted before its slot can be overwritten. The vertical and horizontal sums restart at fixed composition anchors. This preserves running arithmetic across arbitrary partitioning. Each row is checked for cancellation. With the fixed radius range, time is linear in traversed samples and scratch scales with width, independent of image height after the rings fill.

`spatialScratchBytes` bounds both filter stages at 37,978,112 bytes for the largest supported width and both maximum radii, including 32 KiB of bookkeeping. This is a bound, not observed process memory. Canonical rendering also owns input and filtered rows, the prior geometry strips, sampler, requested output and any retained display representation. No second complete float image is introduced for denoising. [Preview work](../src/frontend/photo_preview.cpp) allows 40 MiB additional headroom in the existing 256 MiB managed rerender reservation and the 64 MiB legacy inspection reservation when guided filtering is active. Fresh development, full comparison preparation, exports and cold edited thumbnail work drain conflicting optional retention under the [existing guards](native-preview-memory.md). Histogram traversal consumes the filtered rows directly. Adaptive rates, essential-work priority, native display caps and RAW admission limits stay unchanged.
