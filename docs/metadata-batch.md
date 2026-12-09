# Explicit batch metadata discovery

In All Photos or a manual Collection, select Photos and choose **Discover Selected Metadata**. The temporary import-results view follows the existing query-control policy. Return to All Photos to start discovery from there. The command takes a snapshot of the distinct Photo IDs and processes them in ascending ID order. Collection, search, facet, sort and selection changes can continue while the batch runs. The progress line shows processed, total and remaining Photos. Cancel requests a cooperative stop. The final summary gives counts for already current, refreshed, partially discovered, and failed or unavailable Photos. Details show the affected Photo IDs, contributor paths where available, and the reason each needs attention.

## Contributors and reuse

The catalog's existing Photo metadata source projection selects the contributors. A JPEG primary contributes its embedded metadata and applicable sidecar state. A RAW primary contributes native metadata, its own sidecar state, and embedded metadata from the first eligible representative JPEG in Asset ID order, if present. A lower-priority JPEG, a THM, or a RAW companion's JPEG sidecar does not contribute. The normal sidecar association engine supplies confirmed, missing, and ambiguous states. The batch records ambiguity without assigning an owner. RAW discovery uses LibRaw identification and metadata callbacks.

The persisted image fingerprint does not include a durable file identity and change-time token that could prove byte equality across sessions. Discovery uses the existing file observation and SHA-256 logic. It checks file identity and revision stamps around the read and before publication, then compares the actual digest, metadata container and discovery version against the snapshot. Current reusable results skip Adobe XMP or LibRaw parsing, including current RAW snapshots whose digest can be calculated without retaining a RAW buffer. Unavailable observations are retried. Sidecars are validated against their own path, association, digest and discovery version, independent of the image. Missing, malformed, unreadable, and ambiguous sidecars follow the current resolution and diagnostic rules. There is no force-reparse mode.

## Execution and publication

One Qt worker owns a separate catalog session and processes one Photo at a time through the Qt-free batch service. Before it starts, the Library drains any ordinary Details discovery. While it runs, Details can show persisted metadata and catalog reads remain available. Catalog switching and close commands are disabled during discovery. Closing the window requests cancellation and waits for the worker to stop. The service reads and parses outside the write transaction. Before publication it validates the association and filesystem observations again. Inside the transaction it confirms the Photo and selected Assets still match the plan, stages the embedded and sidecar changes, and checks revision/cancellation guards before committing. Existing schema 20 projections update keyword and comparison keys, descriptive FTS and capture ordering in that transaction. Each committed Photo remains available independently of later work.

Cancellation is checked before each Photo, between contributors, during cancellable file work, before parser invocation and before commit. A running third-party parser is allowed to return. If cancellation is observed before the current Photo commits, its staged changes are abandoned. A Photo committed before the cancellation is counted as completed. A cancellation received after the final commit leaves a completed batch.

A missing Photo or unstable revision is reported for that Photo. A contributor failure can leave usable metadata from other contributors, with detailed diagnostics and existing fallback behavior. A repository or transaction error rolls back the current Photo and stops the batch. The summary identifies the current Photo and the unprocessed remainder. No batch-wide transaction is held.

Completion, cancellation, and fatal stop each refresh the current Library query once, after any already-running catalog change completes. The refresh uses the current scope, search, facets and sort. It preserves a surviving selected Photo, Variant and valid preview/export authorization under existing rules. Details can display committed results without starting another parse. The metadata operation reads sources and sidecars and writes only catalog metadata state.

## Validation and performance

See [Testing](testing.md#batch-metadata-discovery-validation) for fixture coverage, timings, and platform results.

## Next phase for review

Propose a small edited-Variant thumbnail pilot. Review whether to generate these thumbnails only on demand, how they share the existing disk budget, which render identity and recipe revisions belong in their keys, and which source-thumbnail fallback the Library should show while they are unavailable. The existing source-thumbnail format and authoritative preview/export path would retain their own contracts.
