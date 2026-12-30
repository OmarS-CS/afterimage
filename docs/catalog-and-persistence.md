# Catalog and persistence

The abstract `CatalogRepository` provides general insertion through `addPhotoWithAssets` and duplicate-aware import through `addImportedPhotoWithAssets`. The SQLite adapter writes the photo, its assets, and its required default variant in one transaction. It validates the photo/asset relationship and primary-asset rules before insertion. `findAssetsForPhoto` orders by role then ID. `findAssetsByContentHash` orders by ID. Use IDs for relationships and avoid assuming that stored asset query order is the caller's input order.

`listPhotoSummaries` returns a bounded page of photos, their optional primary assets, and companion paths in one query. It limits photos before joining companions. The default order is Photo ID, and the capture-date modes add a local timestamp key to the exclusive page cursor. Full asset details are retrieved separately for the selected photo.

Catalog browsing combines an optional exact rating, favourites-only, and an optional pick state in SQLite before selecting each page. Rating 0 selects unrated photos and pick state `None` selects unflagged photos. Changing the query can load the matching prefix through an existing selection so earlier matches remain visible. Edits update only the requested culling fields in one SQLite statement and return the resulting row to the frontend. Culling uses the fields already present in schema version 4.

`LibrarySession::open` opens an existing file and checks its SQLite application ID, schema version, and schema objects before browsing or upgrading. The expected tables, constraints, indexes, and triggers come from the historical migrations. The check ignores SQL whitespace and SQLite's internal schema objects. Foreign identifiers, missing or changed definitions, and unexpected user objects are rejected. This checks schema metadata on open. It does not scan every data page. `LibrarySession::create` initializes a database in a sibling staging directory, closes SQLite, and publishes the complete catalog using the same no-replace operation as managed imports. This preserves an existing entry at the chosen path and requires that the parent directory already exist.

`SqliteDatabase`, `SqliteStatement`, and `SqliteTransaction` wrap the SQLite C API. Connections enforce foreign keys. Transactions use `BEGIN IMMEDIATE` and scoped rollback on failure. Paths cross the SQLite boundary as UTF-8 and are reconstructed with `std::filesystem::u8path`. Binding preserves empty text and blobs as their own SQL types. Preparing whitespace or comments alone fails at the wrapper boundary.

| Schema version | Behavior |
| --- | --- |
| 0 | Migration accepts an empty database and rejects unrelated user schema objects |
| 1 | Creates STRICT `photos` and `assets` with checks and an `assets(photo_id)` index |
| 2 | Adds the non-unique `assets_content_hash_index` on `(hash_algorithm, content_hash)` |
| 3 | Adds the managed-import recovery journal. Existing catalog rows and representations are preserved |
| 4 | Stamps SQLite `application_id` with `0x4444524D` (`DDRM`). The table definitions and stored rows are unchanged |
| 5 | Adds the STRICT `photo_edits` table. Each row stores a photo ID and exposure in integer tenths of an EV from −50 to +50 |
| 6 | Adds `recipe_version` to `photo_edits` and assigns version 1 to existing rows |
| 7 | Rebuilds `photo_edits` to admit recipe 3 and add three integer rendered-RGB gains in thousandths |
| 8 | Rebuilds `photo_edits` to admit recipe 4 and store master curve point lists |
| 9 | Replaces `photo_edits` with STRICT `photo_variants` and gives every photo exactly one default variant |
| 10 | Stores the source interpretation version and explicit RAW source mode on each variant |
| 11 | Adds the encoded-color interpretation version and keeps existing variants on their legacy color path |
| 12 | Adds rebuildable, revision-keyed Asset metadata snapshots and field provenance |
| 13 | Adds Photo metadata resolution v1, indexed comparison keys, and discovery-unavailability observations |
| 14 | Extends Asset metadata provenance to RAW and adds field-level Photo metadata resolver v2 |
| 15 | Stores photographic sensitivity kind and extends RAW-first Photo resolution to capture settings |
| 16 | Persists RAW lens evidence and supports RAW discovery v3 with pair-aware lens resolution |
| 17 | Persists independent XMP sidecar snapshots and indexed descriptive subject keys |
| 18 | Builds the versioned Photo descriptive projection and FTS5 index from persisted metadata |
| 19 | Adds manual collections and unique Photo-level membership pairs |
| 20 | Builds versioned capture-date sort keys and direction indexes from current resolved metadata |
| 21 | Adds the versioned optional crop component to Variant recipes |
| 22 | Adds the Rotation v1 quarter-turn component to Variant recipes, with zero for existing rows |
| 23 | Adds the Straightening v1 signed centidegree component, with zero for existing rows |
| 24 | Adds the Highlights and Shadows v1 signed integer components, with zero for existing rows |
| 25 | Adds the Saturation and Vibrance v1 signed integer components, with zero for existing rows |
| 26 | Adds optional `negative_v1` conversion and source-bound sampling provenance, empty for existing rows |
| 27 | Adds independent `film_rolls` and Photo-level `film_roll_memberships` with unique optional frame numbers per roll |
| 28 | Adds checked fixed-precision Sharpening v1 settings, with amount zero for existing Variants |
| 29 | Adds checked [Noise Reduction v1](noise-reduction.md) luminance, chrominance and native radius with defaults 0, 0, 2 |

The version is stored in `PRAGMA user_version`. Unstamped versions 1–3 must match their expected definitions before they can upgrade. Version 4 and later require the Afterimage application ID. All pending migrations, including the application ID and version stamp, commit in one transaction. The connection rereads the header after acquiring the write lock, so another opener can finish the upgrade first. Opening an already-current catalog skips the migration transaction. Builds that support through version 6 reject version 7 as newer. `assets.photo_id` references `photos.id` with cascading delete. UUIDs are text of length 36. Paths must be nonempty. Size is nonnegative, must fit a signed SQLite integer, and is accompanied by a signed UTC nanosecond mtime. The digest is a raw 32-byte BLOB. Persisted values are pick state `0/1/2` for None/Picked/Rejected, role `0/1` for Primary/Companion, availability `0/1/2/3` for Available/Missing/ModifiedExternally/Unknown, and algorithm `1` for SHA-256.

Schema 9 copies all columns from each existing `photo_edits` row into the owning photo's default variant, preserving even the original curve text. Row presence determines whether a recipe was saved. A stored identity recipe keeps its saved version. Photos without an edit row receive the current identity recipe, version 4. The default backfill, removal of `photo_edits`, trigger installation, and schema stamp commit together. Photos, assets, culling fields, fingerprints, and recovery records are preserved. Builds that support through schema 8 reject schema 9 as newer.

The Afterimage rename preserves the catalog application ID and versioned SQLite function and FTS tokenizer identifiers embedded in existing schema definitions. Catalogs retain their original schema and metadata semantics.

`photo_variants` stores a UUID, a foreign key to its photo with cascading delete, a copy number, and a recipe. The default variant uses copy number zero. A uniqueness constraint covers `(photo_id, copy_number)`. Triggers create and verify the current identity default during photo insertion and protect its identity against direct removal, reassignment, or replacement while its photo exists. The repository reports an existing photo with a missing default as invalid. Virtual copies use increasing copy numbers within a photo. A write transaction inserts the selected variant's exact recipe into a new row. Recipe saves update only the given `VariantId`. Source paths and catalog fingerprints belong to Assets. A saved crop records the specific Asset and digest that establish its reference geometry. [Crop v1](crop.md)

The render recipe version is independent of the schema version and the variant identity. A virtual copy keeps the selected recipe version. Recipe 1 stays on version 1 for exposure edits. A gain edit promotes recipe 2 to version 3, and a curve edit promotes recipes 2 and 3 to version 4. Gain values must be in the range 250–4000, and recipe versions 1 and 2 accept identity gains. Versions 1 through 3 accept the identity curve.

Schema 10 backfills every existing variant with source version `1` for edit recipe 1 and source version `2` for edit recipes 2–4. This preserves the previous companion-first selection and the corresponding 8-bit or 16-bit RAW rendition. The backfill copies no asset data and rewrites no recipe parameters. New photos start with source version `3` and source mode `0`. Mode `0` is the canonical source, `1` explicitly selects a companion file, and `2` explicitly selects an embedded JPEG. The catalog accepts modes `1` and `2` only for source version `3`. Virtual copies snapshot the source interpretation and the edit recipe together. Editing the recipe leaves source interpretation independent. Measured RAW metadata is read from its source and held in memory.

Schema 11 records encoded-color version `0` for existing variants and defaults to ICC v1 (`1`) for new variants. Copies retain the saved encoded-color version. This version is part of source interpretation and leaves RAW-native-v1 sensor processing unchanged. The effective input profile and its fingerprint derive from the encoded source and are carried in the render's source revision. Monitor profiles and export destinations stay outside the catalog and edit recipe. [Color interpretation](color-management.md)

Schema 12 adds STRICT tables for snapshot headers, ordered values, and additional origins. Opening an old catalog migrates the schema in the same transaction as other upgrades. It opens no source files. One header per Asset records the observed SHA-256, discovery version, and Ready, Absent, or Malformed status. A missing or unsupported source has no new snapshot, and a stored snapshot is used only for a verified matching digest and version. Snapshots are replaced atomically after checking the Asset still has the recorded path and fingerprint. This leaves the authoritative Asset record intact. Deleting an Asset cascades to its snapshots and origins. [Field policy](metadata.md)

Schema 13 builds the versioned expression index from those stored values in the migration transaction. The resolver view chooses a single representative JPEG, and a separate table tracks unavailable discovery. Changing an Asset's recorded content hash invalidates its metadata snapshot. Ordinary queries read the current persisted discovery version, successful status, and availability policy. [Filter and index design](metadata-filtering.md)

Schema 14 assigns existing snapshots the JPEG container and keeps their values, origins, and discovery versions. It admits LibRaw provenance and adds views for RAW-primary field selection. The migration rebuilds the same schema-13 comparison index from unchanged values. It does not read any source files. [Native RAW metadata](raw-metadata.md)

Schema 15 adds a sensitivity-kind column to the stored Asset values, a separate RAW capture-setting diagnostic, and v3 resolver views for capture settings. Existing rows retain their values and origins and receive legacy/unknown sensitivity kind. The migration makes no source reads and keeps the existing comparison index. RAW v1 identity fields remain usable, and current capture settings come from RAW discovery v2. [Capture settings](raw-metadata.md#capture-settings)

Schema 16 adds a cascading Asset lens-evidence table. Lens names use the existing metadata values and origins. The migration retains prior snapshots and comparison indexes and reads no source files. [RAW lens policy](raw-lens-metadata.md)

Schema 17 adds a separately revisioned XMP sidecar snapshot and its normalized property rows. Explicit empty values claim a field. A partial expression index supports subject queries, and a unique active sidecar path prevents a stale association from serving two Assets. The migration reads no source files. [XMP sidecars](xmp-sidecars.md)

Schema 18 indexes resolved title, caption, creator, and copyright. The persisted Asset snapshots remain the source for rebuilding the projection and FTS5 index. The catalog checks authoritative schema objects before repairing known missing FTS storage. [Descriptive search](descriptive-search.md#catalog-index)

Schema 19 adds empty collections and membership tables. Library paging, facets, and search use the collection primary key as an optional base scope. [Manual collections](manual-collections.md#catalog-storage)

Schema 20 projects the existing resolved Capture Time into an exact local sort key. It backfills from persisted metadata inside the migration transaction and maintains the derived keys when relevant metadata or Asset state changes. [Capture-date sorting](capture-date-sorting.md#storage)

Selected-Photo metadata discovery uses schema 20 as-is. One catalog transaction publishes the selected Photo's embedded observations and applicable sidecar state. The existing projections update in the same transaction. [Batch metadata discovery](metadata-batch.md#execution-and-publication)

The catalog stores master curve points as canonical ASCII decimal pairs such as `0,0;0.500,0.350;1,1`. A comma separates coordinates and a semicolon separates points. The coordinates have 0.001 precision and the identity string is `0,0;1,1`. The renderer recipe version defines the meaning of these points. The repository validates the point list when reading a saved edit and reports invalid data as an error. The migration and its schema stamp commit together.

Batch editing uses the existing schema and Variant recipe serialization. A reviewed change includes the expected Variant and replacement recipe. One write transaction rechecks every target and optional primary-Asset binding, skips no-op writes, validates that geometry and negative provenance are retained, and commits all accepted recipes together. Source hashing is completed before acquiring the transaction. [Copy/Paste and Batch Editing](edit-clipboard.md)

The preflight hash lookup returns just the first matching photo and asset IDs. The import operation still takes the SQLite write transaction before checking each incoming asset against the catalog by hash algorithm and digest. A match returns the existing photo and asset IDs without inserting any assets from that group. The query uses the existing non-unique hash index and preserves ID ordering when legacy data has multiple matches. General insertion continues to permit repeated hashes. Each concurrent importer uses a separate connection to the same catalog. SQLite connections install the five-second busy timeout before FTS5 tokenizer registration, so it also covers schema access during initialization. An exhausted wait is a database failure and can be retried.

The recovery journal uses `managed_imports` for group-level state and `managed_import_files` for ordered path records. Recording intent is a separate transaction before filesystem placement. Marking the journal committed shares the photo, assets, and default variant transaction. Retiring or acknowledging the journal removes its path rows by cascade and leaves catalog photos, assets, and variants intact.

Relinking a missing asset verifies a user-selected regular file. The original path must remain missing during verification. The replacement must match the stored size and SHA-256, and its identity and metadata must remain stable while it is read. A single conditional update compares the previously displayed asset row with the current row, then updates only its path, observed modification time, and availability. Photo and asset IDs, role, size, and hash are preserved. Relinking makes no filesystem changes.
