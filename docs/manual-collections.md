# Manual Library collections

The **Library scope** selector opens All Photos or a manual collection. All Photos is the whole catalog and the starting scope when a catalog opens. Newly imported Photos appear there and can be added to a collection explicitly after import.

The dedicated Film Rolls selector provides an alternative Library scope with frame order. A Photo can belong to manual collections and a film roll at the same time. Selecting one scope replaces the active scope selection while retaining the existing filters. [Manual film rolls](film-rolls.md)

Use the **Collections** menu to create a collection, rename or delete the current collection, and add or remove selected Photos. Use Ctrl or Shift to select multiple Photos. Creating a collection keeps the current scope and selection so the selected Photos can be added to it. Deleting a collection requires confirmation and returns to All Photos.

## Names and identity

A `CollectionId` is a distinct strong UUID stored in the same canonical lowercase text form as other catalog IDs. Rename changes the name and its comparison key in one SQLite statement. Membership continues to refer to the same ID. Reusing a deleted name creates a new ID.

Collection Name v1 accepts up to 256 UTF-8 bytes before trimming. It rejects invalid UTF-8, NUL, and whitespace-only names. Leading and trailing Unicode White_Space is trimmed using utf8proc categories Zs, Zl, and Zp plus U+0009 through U+000D and U+0085. Internal whitespace, case, and accents are preserved for display.

The comparison key uses pinned utf8proc 2.12.0 and the same stable canonical decomposition, full locale-independent case folding, and stable canonical composition as metadata filters. Names are unique by key within one catalog. `Travel` and `TRAVEL` collide, as do `Straße` and `STRASSE`. `Café` and `Cafe` are distinct. `All Photos` is reserved under the same comparison policy. The collection selector lists names in comparison-key order. [Unicode comparison policy](metadata-filtering.md#comparison-keys-v1)

## Membership and scope

Each membership is a pair of CollectionId and PhotoId. All Variants of that Photo share its membership. The same Photo can belong to multiple collections, and adding an existing pair or removing an absent pair is harmless. Each multi-Photo change is transactional. A Collection deletion cascades to its memberships. A Photo deletion through the catalog cascades to that Photo's memberships in every collection.

The Library applies membership before existing culling, descriptive search, and metadata facets. Match and Unknown counts cover only eligible members, and facet suggestions draw from the collection's persisted metadata. Collection pages use the active Library order and cursor. There is no collection position or added-at ordering. [Capture-date sorting](capture-date-sorting.md)

When the current Photo stays visible, the Library retains its selection and rendered preview. When it leaves the visible set after removal or navigation, the existing selection workflow clears it or selects a visible Photo. Reselecting a hidden Photo follows normal preview validation. Collection writes do not read source files or change Assets, metadata, Variants, render identities, or export rules.

## Catalog storage

Schema 19 adds the STRICT `collections` and `collection_memberships` tables. The unique normalized-name key is checked against the stored display name. Membership has a composite primary key on `(collection_id, photo_id)` and a reverse index on `photo_id` for cascading deletion. Both membership references enforce foreign keys. The migration adds empty tables in the normal schema transaction and preserves existing Photos, Assets, Variants, metadata, FTS contents, and sidecar associations. [Qualification](testing.md#manual-library-collections-validation)
