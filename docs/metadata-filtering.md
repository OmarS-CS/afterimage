# Library metadata filtering

Open **Metadata filters** in the Library and enter one value per active text field. Camera make and model match whole values. A flat keyword matches one whole member of the keyword set. Blank fields are inactive, and active fields combine with AND. **Apply** runs the query and **Clear** removes the metadata criteria. Rating, favourite, and flag filters also apply to the result and its counts.

Opening the panel offers up to 100 discovered values for each text field. Suggestions come from successful representative snapshots, use original spelling, and group equivalent comparison keys. Values outside the suggestion list can be entered directly.

## Photo-level resolution v3

The catalog uses the Primary Asset when it is a JPEG. For a RAW primary, make, model, and capture time each prefer a valid, current native RAW value. The first JPEG companion in Asset ID order supplies a fallback for a field the RAW cannot establish. The representative JPEG is fixed by the catalog relationship and file classification. Flat keywords use the primary Asset’s XMP subject property when present, including explicit empty sets. Otherwise they use the existing JPEG snapshot. THM and embedded preview metadata remain outside this resolver. A RAW Photo may match a camera facet without a JPEG companion.

The policy lives in versioned v3 SQL views and reuses the Qt-free file classifier. The historical v1 view supplies the same representative JPEG selection. The same resolver supplies capture settings to Details and keeps the existing four indexed filter fields. Future changes to eligible types, field scope, or sidecar precedence require resolver-policy review. [RAW field and conflict rules](raw-metadata.md#photo-metadata-resolver-v3)

## Comparison keys v1

Afterimage pins [utf8proc 2.12.0](https://github.com/JuliaStrings/utf8proc/releases/tag/v2.12.0) at commit `79cdd5ab40c79afa559f689ffc13b76812dee1ac` with archive SHA-256 `f564011d38b2888d583d510b08e69ffa15aa117155db1b9b49ef1dfe1fa25111`. It builds the upstream C source statically with `UTF8PROC_STATIC` and uses its bundled Unicode 18.0 data. The pinned license notice covers the MIT implementation and the Unicode data.

The comparison applies stable canonical decomposition, then full locale-independent case folding and stable canonical composition. The index compares the resulting UTF-8 bytes. The same key function runs on bound filter values. Canonically equivalent spellings match, including composed and decomposed accents. For example, `CAFÉ` matches `Café`, and `Straße` matches `STRASSE`. Diacritics, compatibility distinctions outside Unicode full case folding, punctuation, and whitespace remain significant. The original display values and their provenance remain in the schema 12 tables. Hierarchical keywords stay separate from flat membership.

The capture date uses the first ten characters of the normalized, Gregorian ISO local capture timestamp. A validated `YYYY-MM-DD` date orders lexicographically. Both ends are inclusive, and either may be left blank. A date-only capture value participates. Explicit offsets and unknown offsets are compared by the same local date, and stored offsets and subsecond data are retained. A completed snapshot without a capture date is a known non-match for a date filter.

## Result status and freshness

The repository reports matched, known non-match, and unknown counts over Photos that meet the active culling filters. It pages matching Photos in the active Library order. A ready or absent snapshot supports a definite match decision. Missing, outdated, malformed, or observably unavailable metadata is unknown. The result count identifies incomplete evaluation and includes unavailable and malformed subtotals when applicable. [Capture-date sorting](capture-date-sorting.md)

Catalog queries read persisted rows and never open a source file. When the catalog records a different Asset content hash, it invalidates that Asset's snapshot. An explicit discovery read that cannot obtain the source records unavailability, and a successful read clears it and replaces the snapshot when the observed bytes or parser version changed. File changes made outside Afterimage become visible to filtering after the catalog or discovery observes them. A regular filter evaluation has no independent observation of offline or changed file bytes. With an active metadata filter, Details uses saved values and offers explicit refresh. Browsing without an active filter retains the earlier on-selection discovery behavior.

## Schema and query design

Schema 13 adds `asset_metadata_key_v1`, a partial expression index over the four supported fields. Indexed probes use Asset ID, field, and normalized key or local date bounds. The database rebuilds the index from persisted normalized values when migrating schema 12. It keeps the schema 12 display values and origins as stored. An independent catalog table records discovery unavailability. Snapshot invalidation and replacement update the index in SQLite as part of the write. There is no filtering state on Variants.

The versioned SQL key function and index define which comparison semantics a database contains. A future Unicode or key-policy change requires a new version and a transactional index rebuild. Pages use indexed membership checks before the page limit, and exact counts evaluate the culling-qualified Photo set in the database. [Qualification](testing.md)

See [XMP association, precedence, and the next phase](xmp-sidecars.md).

[Descriptive search](descriptive-search.md) adds a plain-text constraint across four resolved descriptive fields. It combines with facets and uses the same Unknown accounting and Photo order.
