# Catalog and persistence

The abstract `CatalogRepository` provides general insertion through `addPhotoWithAssets` and duplicate-aware import through `addImportedPhotoWithAssets`. The SQLite adapter writes a photo and its assets in one transaction. It validates the photo/asset relationship and primary-asset rules before insertion. `findAssetsForPhoto` orders by role then ID. `findAssetsByContentHash` orders by ID. Use IDs for relationships and avoid assuming that stored asset query order is the caller's input order.

`listPhotoSummaries` returns a bounded page of photos, their optional primary assets, and companion paths in one query. It limits photos before joining companions, orders by photo ID, and takes the last ID as an exclusive cursor for the next page. The order is deterministic and has no date semantics. Full asset details are retrieved separately for the selected photo.

Catalog browsing combines an optional exact rating, favourites-only, and an optional pick state in SQLite before selecting each page. Rating 0 selects unrated photos and pick state `None` selects unflagged photos. All pages keep the same photo-ID order and exclusive cursor. Changing filters can load the matching prefix through an existing selection so earlier matches remain visible. Edits update only the requested culling fields in one SQLite statement and return the resulting row to the frontend. These operations use the fields already present in schema version 4.

`LibrarySession::open` opens an existing file and checks its SQLite application ID, schema version, and schema objects before browsing or upgrading. The expected tables, constraints, and indexes come from the historical migrations. The check ignores SQL whitespace and SQLite's internal schema objects. Foreign identifiers, missing or changed definitions, and unexpected user objects are rejected. This checks schema metadata on open. It does not scan every data page. `LibrarySession::create` initializes a database in a sibling staging directory, closes SQLite, and publishes the complete catalog using the same no-replace operation as managed imports. This preserves an existing entry at the chosen path and requires that the parent directory already exist.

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

The version is stored in `PRAGMA user_version`. Unstamped versions 1–3 must match their expected definitions before they can upgrade. Version 4 and later require the Darkroom application ID. All pending migrations, including the application ID and version stamp, commit in one transaction. The connection rereads the header after acquiring the write lock, so another opener can finish the upgrade first. Opening an already-current catalog skips the migration transaction. Builds that support through version 5 reject version 6 as newer. `assets.photo_id` references `photos.id` with cascading delete. UUIDs are text of length 36. Paths must be nonempty. Size is nonnegative, must fit a signed SQLite integer, and is accompanied by a signed UTC nanosecond mtime. The digest is a raw 32-byte BLOB. Persisted values are pick state `0/1/2` for None/Picked/Rejected, role `0/1` for Primary/Companion, availability `0/1/2/3` for Available/Missing/ModifiedExternally/Unknown, and algorithm `1` for SHA-256.

Existing photos start at 0.0 EV through a default read when no edit row exists. One SQLite upsert saves the selected value and reports success after the statement completes. A deleted photo's edit row cascades with its other dependent data. The migration preserves photos, assets, culling fields, fingerprints, and recovery records.

The render recipe version is independent of the schema version. Unsaved photos default to recipe 2. A migrated recipe stays on version 1 when its exposure is adjusted or reset. The migration and its schema stamp commit together.

The preflight hash lookup returns just the first matching photo and asset IDs. The import operation still takes the SQLite write transaction before checking each incoming asset against the catalog by hash algorithm and digest. A match returns the existing photo and asset IDs without inserting any assets from that group. The query uses the existing non-unique hash index and preserves ID ordering when legacy data has multiple matches. General insertion continues to permit repeated hashes. Each concurrent importer uses a separate connection to the same catalog. Catalog connections allow SQLite to wait up to five seconds on a busy lock. An exhausted wait is a database failure and can be retried.

The recovery journal uses `managed_imports` for group-level state and `managed_import_files` for ordered path records. Recording intent is a separate transaction before filesystem placement. Marking the journal committed shares the photo-and-assets transaction. Retiring or acknowledging the journal removes its path rows by cascade and leaves catalog photos and assets intact.

Relinking a missing asset verifies a user-selected regular file. The original path must remain missing during verification. The replacement must match the stored size and SHA-256, and its identity and metadata must remain stable while it is read. A single conditional update compares the previously displayed asset row with the current row, then updates only its path, observed modification time, and availability. Photo and asset IDs, role, size, and hash are preserved. Relinking makes no filesystem changes.
