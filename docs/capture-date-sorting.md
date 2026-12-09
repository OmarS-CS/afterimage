# Library capture-date sorting

The Library **Sort** selector offers Photo ID, Capture Date - Oldest First, and Capture Date - Newest First. Photo ID remains the default when opening a catalog. The current choice carries across All Photos, manual collections, search, and facets during the session.

## Chronology

Capture-date sorting uses the same resolved Photo-level technical capture field as the date facet. It compares the preserved local camera time. A known offset is retained in the original metadata and excluded from the derived sort key. This puts offset-known and offset-unknown captures on the same local timeline, consistent with date filtering. Descriptive XMP sidecars have no role in capture-time resolution.

The V1 key uses the validated ISO local calendar prefix. A date-only value is stored as `YYYY-MM-DD` and sorts before timed captures on the same date in ascending order. A timed value uses `YYYY-MM-DDTHH:MM:SS.` followed by exactly 18 decimal digits, right-padded with zeros. The fractional comparison is exact and uses no floating-point time. For example, .09 precedes .1, and .1 and .10 tie. Equal keys use Photo ID ascending in both directions.

The dated bucket comes first in both directions. Missing, unresolved, stale, malformed, and unavailable capture times share a final undated bucket ordered by Photo ID. These statuses remain separate in the metadata and search evaluation. Scope, search, and facets determine membership and counts independently of sort order.

## Pagination and selection

The cursor carries the last Photo ID and its local capture key from the page snapshot. An empty key indicates the undated bucket. The query uses explicit ranges for remaining equal-time IDs, later or earlier timed keys according to the chosen direction, and the final undated IDs. Each range is bounded before the page is merged, and SQLite reads all ranges in one statement. A new query uses the latest observed catalog metadata. Scoped and metadata result counts use the existing queries, and selection-prefix counting uses the same ordering boundary without sorting.

Changing sort keeps a still-visible selected Photo and Variant, along with the existing render and export authorization. The Library retains the matching prefix when needed to keep that Photo reachable. The SQLite sort reads persisted metadata and opens no photographic source or sidecar. Preview and thumbnail rendering continue to follow normal visibility and selection rules.

## Storage

Schema 20 builds `photo_capture_order_v1` from the persisted v3 Photo metadata resolver. The derived projection stores one row per Photo, a local key, and a generated dated/undated bucket. Its oldest and newest indexes cover bucket, timestamp direction, and ascending Photo ID. Collection scope uses the existing membership index. The migration and subsequent refreshes read persisted metadata only. Changes to Asset observations and relevant metadata refresh the affected Photo in the same SQLite transaction. Future resolver or sort-key changes can rebuild the projection in a versioned migration. [Qualification](testing.md#library-capture-date-sorting-validation)

## Next phase for review

Propose explicit Library batch metadata discovery for a selected set of Photos. Review which Assets and sidecars to inspect, whether existing snapshots may be reused, cancellation and per-Photo error reporting, and how a completed batch refreshes the active search, facets, and chronology.
