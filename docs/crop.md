# Crop v1

Crop belongs to the selected Variant. **Crop…** opens the full edited photograph with the current crop outlined. Drag inside a full-frame outline or outside an existing crop to draw a rectangle. Drag inside a smaller rectangle to move it, or drag its edges and corners to resize it. **Apply Crop** saves the draft and refreshes the composition. **Cancel** restores the committed view. **Reset Crop** removes the crop from the current Variant. A virtual copy takes the selected Variant’s saved crop as part of its recipe.

The crop editor starts in Fit and also supports 100% native-pixel inspection. Hold the middle mouse button to pan without moving the crop. Apply and Cancel return to the fitted committed composition. [Preview navigation](preview-navigation.md)

## Precision and keyboard controls

Tab to **Crop…** and press Space. Once the full image is ready, focus moves to the Left edge field. The four edge fields report pixel-edge coordinates in the full quarter-turned, unstraightened upright image. Use Up or Down for a one-pixel nudge. Type an integer directly and commit it with Enter or Tab. Each field limits its value against the corresponding displayed image boundary and opposite edge. The other three edges stay fixed. Invalid entry returns to the previous valid value, and the width and height readout follows the draft. Apply maps the displayed edges back into the original upright source coordinates exactly. A saved straightening angle adds a dashed outline of the derived retained footprint and invalid crop/angle combinations are rejected. [Rotation v1](rotation.md) · [Straightening v1](straightening.md)

Mouse drawing, dragging, and resizing update the same four values. **Full Frame** restores the whole draft image. Tab through the edge controls and buttons to **Apply Crop** or **Cancel**, then press Space. **Reset Crop** remains available in the committed view and removes the saved crop from the selected Variant. Full Frame followed by Apply also saves the identity crop. Standard field focus determines whether keys edit an edge or activate a button.

Precision changes repaint the crop overlay and update the controls. They reuse the current display and developed raster, including when native inspection is active. The saved recipe, committed histogram and export restriction follow the existing draft lifecycle.

## Coordinates and compatibility

The reference raster is the complete, upright raster of the selected source interpretation, before preview scaling. For native RAW it is the developed active image after demosaic and orientation. For JPEG it is the decoded image after EXIF orientation, including mirroring. A migrated RAW rendition uses its own complete, historically bounded raster. The crop stores integer pixel edges. Left and top are inclusive, and right and bottom are exclusive. The rectangle must include at least one pixel. A full-frame rectangle canonicalizes to an absent crop.

The versioned crop component stores the upright reference width and height, four edges, the source interpretation and mode, the resolved Asset ID, and its SHA-256 revision. Schema 21 adds the component to the Variant row transactionally. Empty storage means identity and existing rows retain their recipe and source versions. Changes to a crop, tone curve, exposure, and white balance use the existing recipe save. Virtual copies copy the component in the same insert as the rest of the recipe.

Geometry and revision must match the selected source. A replacement with different bytes requires a new crop even when its dimensions are identical. The conservative byte binding covers orientation changes and re-encoding. A crop made on a native source cannot authorize export from its companion or embedded rendition. An explicitly selected fallback can have a crop of its own after Reset Crop. Temporary proxies keep their existing uncommitted display and authorization policy. A mismatch leaves the saved recipe available for reset and the export action disabled. Export independently verifies the source bytes before publishing.

## Rendering and Library Grid

Source interpretation and orientation establish the reference raster. White balance, exposure, and curve evaluation are pointwise. The renderer can select their input spans and evaluate the retained pixels with the same math. It sends the retained edited pixels through any saved straightening and quarter-turn before the committed histogram, area downsampler and output transform. Native export uses the resulting rectangle dimensions. An explicit export maximum edge can reduce it using the existing resize policy. The JPEG keeps the existing ICC and baked-orientation behavior.

Mouse movements only update the overlay. During a draft the histogram still measures the committed composition and export is unavailable. For managed JPEG and native RAW, entering crop on an uncropped preview can display the current pixels immediately. Reopening an existing crop builds an uncropped display proxy from the existing decoded raster. Native RAW crop-only interaction reuses the developed image. Migrated encoded previews that used scaled decoding read the complete rendition on first draft entry. Canceling restores their saved preview.

A non-identity crop makes the default Variant eligible for the edited Grid thumbnail. Crop’s versioned serialization participates in the deterministic recipe fingerprint. Existing uncropped fingerprints and Source Thumbnail v1 keys stay valid. The edited render crops before area downsampling and publishes monitor-independent pixels using the existing cache. A failed or over-budget edited RAW thumbnail retains its source fallback. Both RAW renderer prototypes remain in the qualification harness.

## Qualification

The crop study uses an asymmetric gradient fixture with a mirrored landscape JPEG and a rotated portrait JPEG. A separately oriented reference supplies the expected working pixels. It checks edge-aligned and single-pixel bounds, a rotated Bayer DNG, combined edits, committed histogram counts, native export dimensions and ICC, and source hashes. The UI study covers drawing, moving, resizing, cancellation, failed persistence, reset, source replacement, and catalog switches. It temporarily hides a synthetic RAW during crop Apply and draft reopen to establish that these operations reuse developed pixels.

Run `afterimage-qt-shell-test -platform offscreen --crop-study [existing-screenshot-directory]` for the isolated interaction measurement. The larger study develops a 1,602 × 960 synthetic Bayer RAW. Process working-set high-water readings include the reference renders and fixture setup. They are not allocation measurements for crop alone. [Compatibility results](testing.md#crop-v1)

Three isolated runs per Windows 11 Release build produced the following medians. Apply includes the catalog save and return to an export-ready preview.

| Build | 80 drag updates and paints | JPEG Apply | Native RAW Apply | Native RAW draft reopen | Peak working set before / after RAW crop |
| --- | ---: | ---: | ---: | ---: | ---: |
| x64 | 91 ms | 28 ms | 138 ms | 171 ms | 91.2 / 91.2 MiB |
| x86 | 96 ms | 43 ms | 233 ms | 296 ms | 88.9 / 88.9 MiB |

The working-set peak stayed at its previous high-water mark in every run. Reopening an existing crop evaluates a full-frame display proxy, so its latency depends on retained raster size and active edits. The study establishes responsiveness for the synthetic fixture. Larger RAW files were outside the timing sample.

### Precision interaction qualification

The extended crop study drives the standard controls with Tab, Space, arrow keys and numeric key events. It checks dynamic ranges, invalid text, a single-pixel composition, Full Frame, mouse-to-field synchronization, field-to-draft synchronization, and keyboard Apply, Cancel and Reset. It saves a panned crop at 100%, edits a virtual copy independently, and checks exact exported dimensions for the rotated JPEG and oriented RAW. A SQL audit around the mirrored JPEG keyboard draft counts recipe updates. It observed zero.

The RAW study hides the synthetic source after development, then performs 100 pairs of single-pixel nudges and immediate overlay paints at 100% on the 1602 × 960 Bayer fixture. The committed histogram and recipe, working preview, and inspection job count stay the same throughout the adjustments.

| Windows 11 Release at 1× | 200 keyboard nudges and paints | Inspection jobs during nudges | Process peak before / after |
| --- | ---: | ---: | ---: |
| x64 | 123–235 ms | 0 | 94.2–94.5 MiB, unchanged |
| x86 | 139–246 ms | 0 | 91.5–91.8 MiB, unchanged |

These ranges cover two isolated runs per architecture and include the preceding fixture preparation in their process high-water marks. The exact keyboard geometry was also exercised at 1.25×, 1.5×, and 2× display scale on both Windows Release architectures. [Precision compatibility results](testing.md#crop-v1-precision-and-keyboard-accessibility)
