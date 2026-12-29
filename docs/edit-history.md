# Non-destructive Undo/Redo v1

Edit → Undo Edit and Redo Edit restore the exact committed Variant recipe. The menu names the next operation and identifies an affected Variant outside the current selection. Batch entries show their Variant count and require confirmation with the affected Photo count. The standard Qt Undo and Redo shortcuts use native text-editing behavior when a text control owns focus. Crop, straightening, tonal drafts, comparison, pending catalog writes and export temporarily disable history actions.

The history belongs to the active `LibrarySession`. It begins empty when opening or creating a catalog and is released when closing or switching catalogs. Entries contain a descriptive operation label and a stable `Variant` before snapshot (Photo ID, Variant ID, copy number, source interpretation and recipe), plus the exact after `EditRecipe`. A batch paste records all changed Variants as one entry. Unchanged targets are still checked by the existing reviewed paste transaction. There are no history tables, source-file edits, persistent cache entries or rendering-state snapshots in history.

## Commit and restore paths

- `MainWindow::saveRecipe` captures the last saved recipe and selected interpretation when posting the existing sequential save worker. The worker calls `LibrarySession::commitRecipeEdit`, which checks the expected committed Variant and prepares history storage before the checked catalog write. The worker records the entry only after commit. The existing tonal slider press/release draft boundary saves one final recipe for a continuous pointer gesture. Geometry and negative dialogs retain their Apply/Cancel boundaries. Numerical controls use their established committed changes.
- `LibrarySession::applyEditPaste` prepares one entry for the reviewed batch and records it after the existing verification and atomic recipe transaction. Cancelled reviews, failed commits and unchanged edits leave history and its redo branch unchanged.
- `LibrarySession::restoreHistory` constructs the reverse or forward recipe changes from its next entry. It checks current Photo and Variant identities, copy number, source interpretation and exact recipe. For either snapshot containing saved crop or negative conversion, the stored Asset ID, digest and source interpretation must agree with a current Asset of that Photo. The existing file inspector verifies whole-file SHA-256 and size outside the database write transaction. Canonical path and ephemeral file identity/change-time observations are checked again before commit. Incompatible or unavailable sources reject the entire restore. Both snapshots retain their original geometry, sample values, profile binding and semantic versions.
- `SqliteCatalogRepository::applyVariantRecipes` uses the same `BEGIN IMMEDIATE` transaction and full expected-state checks for paste, individual commits and history restores. Paste keeps its existing component and geometry restrictions. Only history restoration and ordinary individual commits may restore a different saved recipe version or geometry. Source-bound restores require the verified Asset to remain part of the Photo with its reviewed role, path, fingerprint and availability. Any failed write, stale target or final observation rolls back the entire entry. The history cursor advances after the transaction commits. A new successful edit discards the redo branch.
- The frontend reuses the batch-paste invalidation path after successful restoration. It invalidates affected default-Variant edited-thumbnail requests, refreshes controls and the active preview using the existing developed raster where available, and leaves unrelated Photos and virtual copies untouched. Geometry changes reset navigation to Fit. Histogram and export authorization follow the existing preview identity checks. An offscreen Variant can be restored without changing the current selection.

The ordinary source-mode selector remains catalog source interpretation state. Changing it can make an older recipe entry stale. Restorations are rejected when their expected state no longer matches. A stale entry stays at the cursor; changing catalog starts a fresh history session.

## Bounded storage

`EditHistory` retains at most 100 entries and 32 MiB of accounted snapshot memory across both the undo and redo branches. The budget includes reserved entry and change storage, label allocation, tone-curve backing capacity and film-negative profile identity string capacity, with conservative per-allocation overhead allowances. On a successful new edit, redo entries are discarded and the oldest retained entries are evicted as required. Entries are indivisible. An operation exceeding the entire budget is rejected before any recipe writes, with a message to select fewer targets. History publication uses reserved entry storage and moves the prepared snapshot after successful commit.

A prepared entry can temporarily coexist with retained history; restoration similarly builds a temporary transactional change set. These allocations are bounded by the admitted entry budget, with source verification and catalog transaction bookkeeping additional. No developed images or preview rasters are retained by history. Signed working pixels, rendering identities and source-thumbnail independence retain their established semantics.

Large source-bound batch restorations run synchronously and may incur noticeable hashing and catalog-I/O time. The memory budget and entry cap describe the retained session history, and older undoable operations may expire. Persistent history, catalog-operation undo and named snapshots remain future work.

## Performance qualification

The disk-backed 36-target application fixture invokes `LibrarySession::applyEditPaste` and `restoreHistory` in both directions, with the exact committed recipe comparisons and repository transaction. The redo interval includes the preceding undo result checks. The existing 10,000-Photo in-memory catalog fixture measures a 36-member roll followed by a 9,000-target paste with 8,964 changed recipes (36 unchanged targets). It builds the same prepared history snapshot, performs the repository restoration transactions, and checks each undo result. These are single-run Release measurements from the full suites, with two-logical-CPU host affinity and no other regression execution. Memory is the conservative retained history accounting, including the reserved entry storage. It excludes transient review/transaction state, file hashing on source-bound photographs and OS process working set.

| Windows Release | 36 disk-backed paste (ms) | 36 undo (ms) | 36 redo (ms) | Retained bytes |
| --- | ---: | ---: | ---: | ---: |
| x64 | 18.52 | 18.09 | 33.01 | 39,728 |
| x86 | 30.08 | 19.68 | 48.87 | 35,600 |

| Windows Release | 9,000-target commit including history preparation (ms) | 8,964 undo (ms) | 8,964 redo (ms) | Retained bytes |
| --- | ---: | ---: | ---: | ---: |
| x64 | 708.19 | 956.88 | 851.12 | 8,253,488 |
| x86 | 843.82 | 957.25 | 1,081.01 | 7,820,816 |

The in-memory undo/redo measurements include constructing the restoration change vector and the repository transaction. The application's additional current-recipe and source observations, preview preparation and thumbnail refresh are outside that large fixture. The 32 MiB budget accommodates the measured large operations on both architectures. A source-bound restoration with large RAW inputs can take longer due to required whole-file verification.

The optional Ubuntu Release disk-backed 36-target fixture recorded paste 4.95 ms, undo 9.18 ms and redo 11.88 ms, with 39,728 accounted retained bytes on the single-vCPU guest. Both complete Windows Release suites passed, as did the targeted Ubuntu backend and Qt coverage. See [testing](testing.md#non-destructive-undoredo-v1).
