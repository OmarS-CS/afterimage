# Before-and-After Comparison v1

The Darkroom Compare button opens two aligned panes. Before (same framing) uses the committed source revision and interpretation, recipe version, crop, straightening and quarter-turn rotation. Exposure, rendered-RGB white balance, highlights/shadows, master curve, saturation/vibrance, both noise reduction strengths and sharpening amount are set to their established identities in an in-memory recipe copy. Historical encoded replay keeps its version and existing decoded raster, including where the committed decode was scaled. The committed After, histogram, export authorization and recipe continue to own photographic truth.

Comparison uses two equal physical-pixel pane widths and one image-space centre. Fit uses the shared pane dimensions and never enlarges above native scale. At 100%, both panes use the same native region and pixel alignment, with middle-mouse panning and explicit pending coverage. Exiting preserves the centre and zoom. A temporary proxy cannot start comparison. An authoritative scaled historical preview can compare in Fit, with native inspection unavailable.

Before preparation shares the existing inspection worker and verified raster. It renders a reduced Fit result using the normal preview path, then renders requested native regions when needed. The display conversion follows the current monitor profile and stale work is discarded using the viewport generation. Identity recipes share the committed Fit data. Both panes retain overlapping native pixels when panning, rendering only the exposed strips. Each pane gets half of the 4,194,304-pixel native allowance, or 2,097,152 pixels. The existing canonical memory admission still applies to source preparation. Compatibility replay can require a transient encoded full raster during Fit preparation.

Comparison is ephemeral. It cannot establish a new authoritative render, change the histogram or write a persistent thumbnail. At eligible [100% native inspection](native-preview.md), [noise reduction](noise-reduction.md) and sharpening controls update After independently while Before retains its current baseline. The usual Variant save, history, histogram and export rules apply to a committed edit. Other editing controls stay disabled during comparison. A selection or incompatible upstream change ends comparison. Source checks include export verification.

For an enabled Film-Negative v1 recipe, both sides preserve the committed conversion and its sampled source binding. The baseline is labeled Before (converted, same framing). This compares the ordinary positive-image adjustments using the same inversion. [Film-Negative Processing v1](film-negative.md)

## Qualification method

The lifecycle fixture `--comparison-check` constructs an asymmetric JPEG-domain raster, compares Before against an independently constructed identity-tonal recipe retaining crop, straightening and quarter-turn rotation, and measures actual painted physical pixels. It also checks the neutral identity, scaled historical replay, proxy refusal and cancellation. The existing color integration fixture checks comparison during monitor changes and export.

Run `--comparison-study <source> <existing-output-directory>` with the Release lifecycle executable to reproduce the real-file measurements. The 902 × 562 offscreen view starts with a single committed loader request, then enters comparison, waits for a complete Fit paint and a complete 100% paint, and pans with 120 steps and an 8 ms dwell. The study observes the fraction of the requested native region actually populated on each repaint and confirms the committed recipe, After working preview and source digest. Screenshots are saved locally beside the measurements.

The initial x64 Release implementation reused the previous After region but prepared the entire Before region again for each native-region job. Three JPEG runs showed median per-run mean coverage of 45%, and three Nikon D40 runs showed 73%. Both had median input-dispatch and immediate repaint time near 1 ms. These gaps motivated sharing the existing overlap-copy and exposed-strip logic between the two panes.

## Final Windows Release measurements

The final measurements use the 3039 × 2014 photographic JPEG fixture from the straightening study and the 3039 × 2014 Nikon D40 native RAW. Each row is the median of three independent runs at 1× display scale. Both sources were admitted on both architectures.

| Architecture and source | Initial committed preparation | Comparison entry | Complete Before and After Fit paint | First complete dual 100% paint | Pan repaint median / p95 | Full paints out of 120 | Mean / minimum native coverage | Process peak before / after comparison |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| x64 JPEG | 2,904 ms | 24 ms | 2,410 ms | 339 ms | 1.54 / 3.26 ms | 5 | 39% / 0% | 80.7 / 84.2 MiB |
| x64 Nikon D40 | 2,704 ms | 12 ms | 403 ms | 186 ms | 1.89 / 3.90 ms | 8 | 79% / 34% | 157.5 / 157.5 MiB |
| x86 JPEG | 6,178 ms | 31 ms | 4,709 ms | 789 ms | 1.48 / 3.04 ms | 1 | 27% / 0% | 79.8 / 83.4 MiB |
| x86 Nikon D40 | 3,906 ms | 16 ms | 703 ms | 341 ms | 1.62 / 3.44 ms | 12 | 38% / 0% | 156.7 / 156.7 MiB |

Entry includes starting Before preparation and repainting the view. Complete Fit includes the asynchronous Before result and its first complete paint. Complete dual 100% includes the native region for both panes and its first repaint. The pan repaint timing includes immediate input dispatch and painting currently available pixels. It therefore measures UI responsiveness separately from native-pixel delivery. Comparison and navigation submitted zero additional source loader requests after the initial request. All measured runs retained the committed After working preview, recipe and original SHA-256.

The final runs followed completed guest-platform validation, with the virtual machines still running and no concurrent regression tests scheduled. Initial preparation was slower than in the earlier pass, especially for JPEG, so the before/after measurements do not isolate the effect of overlap reuse. The x64 RAW coverage improved to 79%, while the JPEG coverage and x86 RAW coverage remained limited. The implementation eliminates repeated rendering of retained pixels, and the measurements show mixed throughput results. At fast pan speeds the requested region may temporarily outrun the worker. Both panes explicitly indicate incomplete native preparation. Settled native inspection uses corresponding canonical output pixels. In these historical runs the largest limitation was slow native-pixel delivery on x86 JPEGs. The x86 builds also imposed stricter canonical RAW admission limits on larger sources.

The local Fit and synchronized native screenshots are in `out/comparison-v1/final/<architecture>-<source>/`. See [testing](testing.md#before-and-after-comparison-v1) for the compatibility results.
