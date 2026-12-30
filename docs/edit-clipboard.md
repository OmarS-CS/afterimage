# Copy/Paste and Batch Editing v1

The Edit menu provides **Copy Edits from Active Variant**, **Paste Edits to Active Variant**, **Copy Edits from Selected Photo**, and **Paste Edits to Selected Photos**. The Library commands use the default Variant of each explicitly selected Photo, including Photos in film rolls. Select one Photo when copying and one or more when pasting. The active-Variant commands can target a virtual copy independently.

## Clipboard and compatibility

Clipboard semantic version 3 is an application-local value snapshot of the selected committed adjustments and their rendering compatibility context. It carries independent optional values for rendered-RGB white balance, exposure, Highlights, Shadows, master point curve, Saturation, Vibrance, film-negative density endpoints and separate groups for [Noise Reduction v1](noise-reduction.md) and Sharpening v1. The two strengths and shared noise radius transfer together. A selected neutral value replaces the existing adjustment just like any other value. An absent component leaves the target value intact. Catalog switches and closure clear the clipboard. Pending saves, active editing drafts and comparison prevent transfers.

The clipboard conservatively requires equal recipe version and source interpretation, including encoded-color version and RAW source mode. White balance and curve transfers require recipe versions that support those operators. This prevents a transfer from upgrading a historical recipe, activating dormant parameters or crossing incompatible encoded and working-space paths. No recipe, source or output-transform semantic version changes for this feature.

Density endpoint transfers additionally require enabled Negative v1 conversions of the same mode. Only the effective black and white endpoint arrays are captured. The target's own sampled base, patch, geometry, profile, Asset ID, digest and interpretation remain part of its saved conversion. The application verifies the source when copying and each target when preparing and applying the review, using full SHA-256 file inspection and ephemeral source identity checks. Exact source bytes preserve the original sample's source binding. The existing renderer still validates geometry and input ICC identity during rendering and export. Geometry, source interpretation, roll and photographic metadata remain independent of transfer.

## Review and publication

The review lists target filenames and stable Photo and Variant IDs, chosen components, before/after values, no-op targets and incompatibilities. Expand a target to inspect the values. Cancel to change the Library selection or copy a different component set. Apply explicitly confirms replacement. An incompatible target disables the entire operation. Draft and failed reviews publish no edits.

The application checks the reviewed target's full committed recipe and source interpretation in the repository transaction. The catalog also checks stable Variant identity, membership of the primary Asset and the reviewed path and fingerprint where negative endpoints are involved. The final source observation is checked before commit using the same ephemeral identity and change-time mechanism as existing source verification. Whole-file hashing occurs outside the transaction. A duplicate, disappeared or changed target, verification failure or write failure rolls back the complete batch. No-op targets participate in stale-plan checks but require no write.

SQLite reuses the existing Variant recipe storage and `BEGIN IMMEDIATE` transaction. There is no schema migration. Successful changes invalidate the affected default-Variant edited thumbnail requests, preserving other thumbnail entries and Source Thumbnail v1. An affected active Variant rerenders the committed recipe using the existing developed-raster path when available. Export authorization follows the existing exact recipe and source checks. Original files are read-only.

The review and verification run synchronously from the Edit command. Ordinary transfers are catalog-only. Verifying large negative batches may take considerably longer due to source I/O and hashing, including a second verification at Apply. The application does not decode a source merely to transfer adjustments.

See [testing](testing.md) for qualification. A successful paste is now one atomic [Undo/Redo v1](edit-history.md) entry. Presets and geometry transfer require separate review.

## Catalog performance

The existing 10,000-Photo in-memory fixture measures review construction and atomic commit for a 36-frame roll and a 9,000-Photo selection. Each review reads the default Variant for every target and computes replacements, and the transaction rechecks the committed snapshots. These measurements exclude UI row construction, disk-backed catalog synchronization, file hashing for negative endpoints, rendering and later thumbnail generation.

| Windows Release, MSVC v142 | 36 review (ms) | 36 commit (ms) | 9,000 review (ms) | 9,000 commit (ms) |
| --- | ---: | ---: | ---: | ---: |
| x64 | 2.61 | 12.39 | 435.37 | 1360.60 |
| x86 | 1.43 | 6.98 | 387.38 | 1272.67 |

The full fixture, including catalog construction and existing Library queries, took 127.57 seconds on x64 and 139.27 seconds on x86. These single-run measurements qualify the catalog operations and do not establish user-visible latency for a real 36-frame negative batch.
