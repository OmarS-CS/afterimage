# Individual Film-Negative Processing v1

Choose **Film Negative…** on an admitted, verified native JPEG or RAW Variant. Choose B&W Negative or Color Negative. The left pane shows the full upright, interpreted source, with ordinary edits and saved geometry bypassed. Select a clean, unexposed film-base rectangle by dragging or entering pixel edges, then choose **Sample Film Base**. The right pane shows a reduced positive draft using the committed composition and ordinary edits. Adjust black and white density endpoints, optionally linking RGB in Color mode. Apply saves the effective values. Cancel discards the draft. Reset Negative Conversion clears the conversion alone.

## Canonical model

Conversion precedes rendered-RGB white balance, exposure, Highlights/Shadows, master curve, Saturation/Vibrance, crop, straightening and rotation. It uses signed interpreted linear ROMM RGB, with the source interpretation, camera white balance and source ICC policy preserved. These components are a working-space approximation to transmittance. No calibrated film-stock response is implied.

For each channel, let `B` be the positive film-base mean, `s` the working sample, and `b,w` the relative black and white density endpoints in stops. Define `A(t) = asinh(256*t)`. The positive value is

```
(A(2^(-b)) - A(s/B)) / (A(2^(-b)) - A(2^(-w)))
```

This cancels the common offset and logarithmic scale from the qualified regularized density model with k = 1/256. B&W uses the pinned ROMM D50 luminance coefficients for both source and base and emits the resulting scalar equally in RGB. Color evaluates each channel with its effective endpoints, including residual color correction. There is one set of six effective endpoints. Link is a temporary input convenience. The stops are stored in units of 1/10000 stop, bounded by −4 and +16, with white at least 0.125 stops greater than black. Evaluation uses double precision and finite float output. The operator is monotone decreasing for signed source values. Values outside the endpoint interval remain extended-range. Nonfinite input or unrepresentable results fail the render. Destination ICC conversion retains its established encoding policy. Very narrow spans at high density may produce substantial amplification and visible destination clipping.

The limiting interval `b=15.875, w=16` has a positive asinh denominator of approximately 0.000353543. Ratios of zero, one and minus one yield about 12.049, −17633 and 17657 respectively. Even the worst finite float-component ratio with a minimum positive float base remains within finite float output. This domain is numerically valid but intentionally permits extreme photographic adjustments. Ordinary editing and the output transform may expose severe clipping at these settings. The specified range and signed working values are preserved.

Disabled conversion is an absent component and bypasses the evaluator exactly. Version 1 of the independently versioned component is serialized in schema 26; existing recipe-version and cache identities remain compatible for disabled conversion. Enabled fingerprints include the serialized component. Virtual copies inherit the component and can be edited or reset independently.

## Sampling and integration

The sample is the arithmetic mean of the three source working components over the selected integer pixel-edge rectangle, accumulated in double precision in upright full-resolution source row order. Every sampled component must be finite and positive. The rectangle, full raster dimensions, normalized base values, source Asset ID, SHA-256, source interpretation and input ICC identity are persisted. Native RAW identifies its existing canonical interpretation directly. Reopening uses the stored means. Source digest, interpretation, profile or geometry mismatch blocks authoritative conversion until the user explicitly resamples or resets. Historical non-managed interpretations and RAW proxy modes are ineligible.

The canonical scanline evaluator applies the conversion in place before the existing geometry and histogram path. The committed histogram, preview, export and edited thumbnails share that evaluation. Source Thumbnail v1 can display the unconverted negative until an edited thumbnail is available. Before-and-After Comparison retains the conversion and geometry on both sides, labeling the baseline **Before (converted, same framing)**.

Sampling and draft evaluation reuse the verified decoded source. Sampling reads bounded rows, and draft rendering uses the existing coalesced reduced-resolution tonal path. Neither experimental RAW thumbnail renderer participates. The original bytes are read-only. The real photographic and numerical candidate evidence, fixture provenance and known residual casts and chroma noise are recorded in the [algorithm qualification](film-negative-qualification.md).

Production qualification and compatibility results are recorded in [testing](testing.md).

## Photographic qualifications

The production studies use the same manually selected rectangles and effective endpoints as the isolated qualification. The production film-base arithmetic mean was checked against the independent estimator. Each study reads the source once, times twelve reduced draft renders from that decoded raster, then renders the full native composition into the bounded display representation and generates an edited thumbnail. Their original SHA-256 digests are checked at completion. No additional source loads are made during these draft and render calls.

The Ektar conversion retains detail and the pastel daylight scene, with a visible pink/yellow residual cast. The Superia RAW retains autumn foliage and shadow detail, with conspicuous chroma noise and a cool cast in shade. The Double-X image renders neutrally, including visible film grain. These photographs provide qualitative evidence for usable manual conversion. The synthetic color target provides known channel values for numerical verification, while the rotated synthetic camera RAW tests the admitted source path. A calibrated physical target is still needed to assess film-stock color accuracy.

The two large real RAWs exceed the established x86 admission limit. Searches for openly licensed smaller camera-digitized Bayer negatives did not identify a suitable additional fixture. The synthetic DNG covers the x86 RAW path, and the real RAW photographic evidence is on x64. See the fixture provenance in the [qualification report](film-negative-qualification.md).

### Release measurements

The following production study runs use MSVC v142 and the established Qt 5.15.19 runtime. Times are milliseconds. Draft p95 is the largest observation in each twelve-render sample. Committed readiness here measures the shared full-resolution evaluation, histogram and reduced display preparation, without GUI delivery. Peak is measured process working set in MiB across the study, including source decode.

| Platform and source | Decode | Sample | Draft median | Draft p95 | Committed | Edited 128px | Peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| x64 Ektar JPEG | 797 | 2.66 | 79 | 140 | 1706 | 1692 | 133.9 |
| x64 Double-X JPEG | 1255 | 1.46 | 83 | 102 | 437 | 277 | 111.8 |
| x64 Superia ARW | 8592 | 0.05 | 42 | 53 | 2986 | 3305 | 550.9 |
| x64 B&W NEF | 5416 | 0.12 | 58 | 67 | 1329 | 933 | 284.8 |
| x64 synthetic DNG | 1201 | 0.03 | 41 | 45 | 642 | 263 | 77.9 |
| x86 Ektar JPEG | 748 | 4.52 | 121 | 127 | 2477 | 1896 | 133.6 |
| x86 Double-X JPEG | 738 | 2.19 | 99 | 105 | 495 | 290 | 111.8 |
| x86 synthetic DNG | 858 | 0.02 | 41 | 47 | 584 | 220 | 77.7 |

The x86 real Superia and B&W RAW inputs returned the existing `TooLarge` rejection in approximately 44 and 22 ms respectively, with peak working sets of 41.7 and 28.5 MiB. Conversion itself did not raise the measured high-water mark beyond decode in the admitted cases. Separate initial-dialog sampling-view preparation, debounce (40 ms), GUI delivery and monitor paint latency are outside these timed intervals. JPEG draft computation alone exceeded the provisional 100 ms p95 target. The 100 ms interactive target therefore remains unqualified. There is no full-frame conversion raster or repeated source decode within the measured adjustments. The initial source-negative display preparation still performs an unedited canonical preview pass.

The production positive PNG and edited 128px PNG were byte-identical between Windows x64 and x86 for the two JPEG negatives and the rotated synthetic RAW. This comparison covers the tested recipes and fixtures. It does not establish platform-wide bitwise equivalence for all input data.
