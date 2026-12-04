# Ingestion

## Discovery and grouping

`ImportBatchPlanner` accepts caller-supplied paths. It skips empty paths, lexically normalizes them, and collapses exact normalized duplicates. It classifies extensions with ASCII case folding. It groups candidates by parent path plus stem and sorts paths deterministically within buckets.

`LibrarySession::previewImport` resolves input paths to absolute paths, groups photographic files, and records image fingerprints and XMP association evidence for each importable group. A confirmed sidecar includes its source path, naming form, and fingerprint when readable. Preview shows associated, ambiguous, lower-precedence, and absent sidecars beside their respective images. Import executes the reviewed groups and preserves the ignored and ambiguous entries in the result.

With a catalog open, **Preview Import** in the main window and **File > Preview Import** both open the same multi-file picker. The preview shows planned primaries and companions, ignored files, and ambiguous groups by directory and stem. **Import** runs the displayed plan with the selected storage options. **Keep for Later** saves the plan and options in memory for the active catalog. **File > Review Import Plan** refreshes the remaining source observations and reopens the plan without a file picker. Canceling the preview leaves any previously kept plan available. A successful catalog switch or close clears the kept plan.

| Candidates in a group | Decision |
| --- | --- |
| One RAW | One planned photo with the RAW primary, then JPEG companions, then THM companions |
| No RAW | Each JPEG is standalone. THMs are ignored |
| Multiple RAWs | The entire matching group is ambiguous and requires a decision |
| Unrecognized extension | Ignored by the planner |

JPEG extensions are `.jpg`, `.jpeg`, and `.jpe`. Thumbnail extension is `.thm`. The [classifier](../src/core/photo_file_type.cpp) is authoritative for the 36 RAW extensions, including legacy and obscure cameras. Pairing compares normalized parent and stem directly. The grouping planner performs lexical classification. Review uses the same filesystem XMP matcher as metadata discovery. Competing RAWs on disk can make a sidecar ambiguous even when one of the RAWs is selected for import. Selecting multiple RAWs in one group still invokes the original group-ambiguity rule. Explicit single-file import shares inspection and persistence behavior and accepts the existing range of paths.

## Execution

The desktop window passes the approved plan and storage options to the worker, which borrows the active library session. The default references the original files in place. Managed Copy and Move both require an absolute destination path. Browse selects an existing folder and a typed path can name a new folder. Preview shows allocated names before approval. Move announces post-commit source cleanup before execution.

Progress counts completed groups, including duplicates and failures. Cancellation stops before the next group, preserving completed transactions. Catalog changes are disabled while the worker runs. Attempting to close the window requests cancellation and leaves it open for the results.

The results summarize imported, duplicate, failed, and unprocessed groups and list ignored and ambiguous paths in the details. Failed and unprocessed groups stay in the plan with their original companions and the last confirmed storage options. Review Import Plan can retry those groups with a different destination. Successful imports appear in the browser's import results view with the cataloged paths. Show all photos returns to the ordinary catalog pages.

`ImportService` has single, paired, and grouped entry points. Grouped import checks empty and repeated paths, requires a RAW primary for companions, and validates the companion pairing. Originals are inspected before placement. An early hash lookup avoids copying known duplicates. The catalog repeats the hash check for the primary and every companion inside the same write transaction as insertion. Both lookups yield `DuplicateImportError` with the existing photo and asset IDs. A late match rolls back the losing group's owned destinations through the normal placement guard and leaves its sources intact. Its managed-import journal stays uncommitted and available for review. Repeated bytes within a group are invalid. `BatchImportService` reports successful groups, duplicates with IDs, failures with messages, ignored paths, and ambiguous paths.

| Storage mode | Placement and source behavior |
| --- | --- |
| `LeaveInPlace` (default) | Catalog absolute image paths and discover XMP beside the originals on demand |
| `CopyIntoLibrary` | Copy the photograph group and confirmed sidecars, keeping originals |
| `MoveIntoLibrary` | Use the same verified copy path, then attempt source deletion after catalog commit |

## Managed sidecar units

A confirmed XMP participates as a physical file in the managed group. Photo, Asset, and default Variant rows describe the photographic files, including ordinary photographic companions. The XMP file has no photographic Asset row. Ready-to-read and malformed XMP bytes follow the same placement protocol. A confirmed sidecar that could not be fingerprinted fails that managed group before publication. Ambiguous and lower-precedence sidecars stay in the source directory. Preview shows this consequence for Move, and successful import results report ambiguity.

Groups with a confirmed sidecar reserve all destination paths during preview. When necessary, the whole group receives a common suffix such as `-2` before each image extension. An XMP stem follows the allocated RAW stem, and an extension-qualified XMP follows the allocated full image filename. The final XMP extension keeps its spelling. An XMP collision, an occupied image destination, or a competing destination RAW for a planned stem association can cause reallocation. Image-only groups retain their existing occupied-destination behavior. A late collision cannot change an approved destination name.

At execution the importer verifies the approved image and sidecar fingerprints and runs the shared matcher again. A new, disappeared, competing, or changed sidecar makes the reviewed group stale. A changed image or occupied reviewed destination also fails the group. Review the remaining plan again to approve updated observations. Known duplicate images are rejected before placement, and a late duplicate rolls back the managed group. Their XMP files stay untouched.

Managed placement uses one destination directory. It copies each file into a unique staging directory on the destination volume, holds the staged file's identity open, and publishes it with a same-volume rename that fails if its final name is occupied. The move-only `PreparedImportFiles` guard attempts to roll back only entries that still match the files it published. If the destination filesystem cannot publish without replacing an existing entry, placement fails and preserves the originals.

Both managed modes re-inspect every required image and XMP at the final path and compare sizes and exact SHA-256 hashes with their approved fingerprints. The shared matcher checks the destination XMP association before catalog commit. The import service rechecks the published entries before persisting them. After the catalog commits, it disarms destination rollback. Move mode checks the published entries again before source cleanup. If a destination has changed, move mode keeps all sources and reports their paths through `sourceCleanupFailures`. Grouped and batch results identify the sidecar path, its owning image, and the cleanup diagnostic. Cleanup reports do not undo the committed Photo. The established Details discovery reads any verified destination XMP beside its new image path. Import does not publish parsed metadata.

Managed move records each source's filesystem identity and metadata before fingerprinting. Cleanup preserves a source whenever identity, metadata, or fingerprint checks fail. Windows marks the revalidated file for deletion through a handle that denies competing writes and deletes. Linux claims the source entry in a private sibling directory, rechecks its identity and fingerprint there, and then unlinks the verified entry. If cleanup fails, Linux attempts to restore the source without overwriting the original path. If restoration fails, the cleanup warning identifies the retained file in the private directory.

### Interrupted managed imports

The SQLite journal records planned source, final destination, staging, and applicable Linux recovery paths for every required file, including associated XMP, before placement begins. The catalog transaction marks the journal committed along with the photo, its assets, and its required default variant. A clean completion retires the journal. Failed attempts, interrupted attempts, and post-commit cleanup warnings retain their records for review.

On catalog open and after imports finish, the desktop checks SQLite for pending recovery records and shows a review button when any remain. File > Import Recovery also opens the review directly while the active catalog is idle. The dialog probes the recorded paths on demand and distinguishes present, missing, and unavailable paths. It shows copy or move mode, whether the catalog transaction committed, and any recorded staging or recovery paths. A present path can belong to a different file, including a pre-existing collision.

The review keeps the active catalog attached and pauses imports in the current window. Stop managed imports in other windows using the same catalog before acknowledging a record. Acknowledgement removes only the selected journal record and its journal path rows. Catalog photos, assets, and every filesystem entry remain intact. Review any records left by ordinary failures as well as by process interruptions.

Rollback is best-effort and process-local. An already-open writer can still modify a Linux source between the final check and unlink. An external change to a destination after the post-commit check can still race source cleanup. The journal describes process interruptions and does not flush managed file data or directory metadata for power-loss durability.

## Next phase for review

Proposed next is Library descriptive metadata search over persisted title, caption, creator, and copyright. Review field scope, exact versus token-based matching, Unicode comparison, and how the UI should distinguish a known non-match from metadata that has not been discovered.
