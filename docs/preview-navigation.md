# Preview Navigation v1

**Fit** shows the whole composition and caps its scale at one developed pixel per physical display pixel. **100%** inspects native developed pixels. Drag with the middle mouse button to pan. The view centres each axis that fits and clamps each larger axis at the image edges. A return from Fit to 100% can reuse the last inspection centre for the current composition.

The viewport calculation snaps the 100% image origin in window-relative physical pixels and projects it back into Qt logical coordinates. Paint and crop gestures use the same bounds. The mapping retains Crop v1’s integer source edges. Normal viewing uses the committed composition, and crop editing starts in Fit on the full upright source. Apply and Cancel return to the fitted committed view. Photo and Variant changes reset navigation. Compatible tonal edits, monitor changes, and resize preserve the inspection centre.

[Progressive native inspection](native-preview.md) handles eligible sharpening gestures and sharpened compositions. It reuses monitor pixels by image coordinates when panning and marks pending coverage. Its two-pane display cap is shared, with separate accounting for optional pre-spatial data.

The preview worker still produces the reduced Fit image and the committed histogram. For ordinary unsharpened inspection, a single display worker reads a bounded region from the existing decoded or developed raster. It uses the same pointwise edits, source color interpretation, and monitor transform as preview. The first request prepares only the visible pixels. Later requests retain their overlap with the last monitor-correct region, render the missing strips, and add a small margin when the memory budget permits. A native-size Fit image can be shared directly. The view draws available native pixels and labels uncovered areas while it prepares the current region. Navigation never issues a file load or changes the committed recipe, histogram, or export token.

The visible region and margin together are capped at 4,194,304 pixels on x64. [Comparison](comparison.md) divides this allowance equally between panes. The worker omits the margin when only the visible area fits. Display storage consists of the published region, one in-flight region, and at most one temporary strip. RGB888 storage for these regions is bounded independently of the source dimensions. Some input formats also use bounded conversion scratch. When the visible area exceeds the limit, the pane offers Fit or a smaller viewport. Temporary proxies and historical previews for which only a scaled decode is retained disable 100%. An explicitly selected fallback may be inspected at native scale once its complete rendition is ready. The existing canonical RAW admission policy applies before inspection becomes available.

## Qualification

`afterimage-qt-shell-test -platform offscreen --navigation-geometry` compares pixels from actual widget paint against the full render. Set `QT_SCALE_FACTOR` before starting the executable to vary display scale. The fixture also checks pan bounds, resize, same-geometry tonal edits, monitor conversion, a small cropped composition, temporary proxies and exact crop edges while zoomed and panned.

`afterimage-qt-shell-test -platform offscreen --navigation-study <source> [existing-screenshot-directory]` measures initial file preparation through the Fit result, first 100% paint, 120 timed middle-button pan steps, region job counts and process working-set high water. Preparation runs on the existing preview loader. The study takes no samples from ingestion or thumbnail workers.

The first experiment redrew the whole bounded region when a pan left its margin. The retained-overlap path reduced cold 100% latency on each admitted fixture. The first covered region could then appear while subsequent pans still produced short uncovered intervals. Fast alternating pans on the large JPEG remain the hardest case. The final renderer labels incomplete display regions and always draws the available pixels at native scale.

The real-file study uses Windows’ `img0.jpg` as a 3840 × 2400 JPEG and the verified Nikon D40, Canon EOS M50 and Sony A6000 samples. The M50 and A6000 both produce about 24 MP on x64. The M50 returned the existing canonical `TooLarge` status on x86 and never enabled 100%. The Nikon D40 exercised native RAW on x86. [Pinned RAW samples and digests](raw-support.md#reproducible-camera-corpus)

The table reports medians of three Windows 11 Release runs per row. The Qt offscreen widget measured 902 × 562 logical pixels at 1×. Fit preparation includes the existing decode or RAW development and committed preview render. First 100% ends at a fully populated view and its first paint. The pan moves 12 logical pixels per step with an 8 ms dwell, then reverses direction. Paint timing measures input dispatch and immediate repaint. Coverage measures the share of actual viewport pixels available at native scale and includes incomplete paints.

| Build and source | Fit preparation | First 100% before → after region reuse | Pan paint median / p95 | Full paints out of 120 | Mean / minimum native coverage | Process peak before / after navigation |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| x64 JPEG | 2,205 ms | 801 → 256 ms | 0.91 / 1.54 ms | 35 | 96% / 75% | 92.7 / 92.7 MiB |
| x64 Nikon D40 | 1,854 ms | 356 → 211 ms | 0.94 / 2.00 ms | 52 | 97% / 80% | 156.9 / 156.9 MiB |
| x64 Canon EOS M50 | 6,498 ms | 376 → 211 ms | 0.93 / 1.64 ms | 49 | 97% / 77% | 553.4 / 553.4 MiB |
| x64 Sony A6000 | 6,053 ms | 416 → 201 ms | 0.90 / 1.51 ms | 54 | 97% / 82% | 556.4 / 556.4 MiB |
| x86 JPEG | 3,987 ms | 881 → 480 ms | 0.86 / 1.60 ms | 9 | 80% / 44% | 92.1 / 92.1 MiB |
| x86 Nikon D40 | 2,271 ms | 471 → 292 ms | 0.94 / 1.98 ms | 36 | 96% / 75% | 156.2 / 156.2 MiB |

The study submitted one loader request for Fit and zero for navigation per admitted run. Across the pan, the display worker completed or attempted a median of 13 region jobs except on the x86 JPEG, where it ran nine. Navigation did not increase process high water in these runs. The x86 M50 rejection took a median 357 ms and peaked at 46.5 MiB. The recorded high-water values include initial preparation and are separate from the bounded storage limit.

The x86 JPEG still leaves substantial uncovered areas during this fast pan. It stays responsive to gestures, with native pixels arriving after the color transform catches up. The first 100% result and uncovered areas are explicitly labelled while pending. The x64 benchmark finished its course in about 1.9 s and x86 in about 1.9–2.0 s. These are workload measurements at 1×. The 100%, 125%, 150%, and 200% scale checks qualify pixel mapping separately. [Compatibility results](testing.md#preview-navigation-v1)

During crop editing the numerical edge fields operate at full source-pixel resolution in both Fit and 100%. Keyboard nudges remain available while native-pixel coverage is incomplete. The previous x86 large-JPEG fast-pan result averaged 80% native coverage, with a median per-run minimum of 44%. This limitation applies to the viewport's display preparation. [Precision crop controls](crop.md#precision-and-keyboard-controls)

Quarter-turn user rotation resets navigation to Fit. Native inspection then uses the rotated composition dimensions and maps the requested physical-pixel region back to the upright retained source pixels. Crop editing uses the whole rotated source, and its numerical fields follow the rotated pixel edges. [Rotation v1](rotation.md)

Straightening drafts show a bounded reduced preview scaled to the final composition framing, with native inspection disabled. Committed straightened inspection uses one actual resampled output pixel per physical display pixel. [Straightening v1](straightening.md)

Highlights/shadows and saturation/vibrance slider drags temporarily show a reduced fit preview. Native inspection is suspended during the drag, with its prior zoom and pan centre restored on the compatible committed render. Direct numerical changes use the normal asynchronous canonical preview. [Highlights and Shadows v1](highlights-shadows.md)

Before-and-After Comparison shares the same native mapping and centre across two physically aligned equal-width panes. [Comparison v1](comparison.md)
