# Architecture

| Layer | Responsibility |
| --- | --- |
| [Core](../src/core) | Strong IDs, domain objects, file inspection, hashing, and no-replace publication |
| [Catalog](../src/catalog) | Storage interfaces and query contracts |
| [Application](../src/application) | Library sessions, import planning, placement, recovery, and Asset metadata discovery |
| [Persistence](../src/persistence) | SQLite connections, transactions, migrations, and repository queries |
| [Composition](../src/bootstrap) | Library session creation and SQLite wiring |
| [Imaging](../src/imaging) | Qt-free CPU white balance, exposure, highlights/shadows, master RGB tone curve, saturation/vibrance, linear RGB histogram analysis, and bounded LibRaw adapter |
| [Frontend](../src/frontend) | Qt Widgets UI, image presentation, and JPEG export |

The application owns catalog orchestration. A library session owns one SQLite connection and uses it from one thread at a time. The window disables other catalog access while workers borrow that session for import, relinking, or an edit save. Edit changes can continue on the same variant while its save runs. The window writes the latest pending recipe to that `VariantId` after a successful save and restores the last confirmed recipe if saving fails.

Preview, thumbnail, and export workers use file and settings snapshots. The preview loader keeps the newest pending selection or edit render and discards obsolete results. Native RAW edit rerenders reuse the immutable, oriented, full-resolution float working image. Preview and export call the same scanline edit evaluator. The Qt-free RAW adapter uses LibRaw for identification, unpacking, metadata, and demosaic kernels. Afterimage owns level normalization, camera balance policy, RGB conversion, and orientation. Export can run while the user browses another photo or catalog. Closing the window during export requests cancellation and waits for the worker to finish. The grid schedules visible rows and invalidates cached images when source stamps change.

A successful edit preview carries the `PhotoId`, `VariantId`, full `EditRecipe` snapshot, source interpretation version and mode, and resolved source revision. A temporary proxy has no export revision. After the save dialog, the window checks the preview identity again and rereads the saved recipe and source interpretation. To reuse an approved native raster, the export worker verifies the primary asset and hashes its current bytes against the preview revision. For JPEG and legacy RAW it resolves and decodes the same source mode again. The source check happens before writing a JPEG. Reopening starts on the default variant.

Batch export snapshots the reviewed default Variants and destination names. It obtains a fresh canonical decode under the same source and recipe semantics, then uses the shared JPEG rendering and atomic publication path. An independent catalog session and final file/recipe checks guard each publication. One sequential worker runs after existing preview and thumbnail work has settled, preserving the established memory admission policy. [Batch JPEG Export](batch-export.md)

The preview worker accumulates a histogram from every rendered linear RGB pixel before conversion to display bytes. Image and histogram travel in the same result and share the same cancellation and selection checks. The Qt widget draws the counts it receives. The analysis uses read-only inputs and is independent of edit operations and catalog persistence.

Library thumbnail requests carry asset IDs, paths, and a disposable catalog namespace. The existing worker uses them to populate the memory and disk caches with pinned-sRGB source thumbnails. The grid maps those pixels to its current monitor profile. Authoritative previews and exports use their existing independent workers and render identities. [Library thumbnail cache](library-thumbnail-cache.md)

Library Details keeps one metadata worker and the latest selection. The worker opens its own catalog session and reads the selected Asset with a Qt-free JPEG adapter or the LibRaw identification-only path. A completed snapshot belongs to the Asset and is reused for a matching source digest and discovery version. Discovery and persistence are independent of import, edits, thumbnail caching, and authorizing export. [Asset metadata](metadata.md)

The Library metadata filters query catalog snapshots through the Qt-free repository. SQLite resolves camera and capture-setting fields for RAW primaries with an independent fallback to the representative JPEG per field, then checks versioned Unicode and local-date index keys. Flat keywords consult an independently persisted primary-Asset XMP sidecar first when it explicitly provides a subject property. The UI receives paged matches and counts of evaluated and unevaluated Photos. Applying filters does not start metadata discovery. Library Details resolves RAW lens make and model as an identity pair and keeps source evidence on its Asset. [Metadata filtering](metadata-filtering.md) · [RAW lens identity](raw-lens-metadata.md)

The Qt-free color adapter owns the pinned LittleCMS transforms. New encoded RGB source interpretation converts decoded pixels into linear ROMM RGB. Native RAW enters in the same working space. The worker retains the edited float preview for destination conversion and measures the authoritative histogram before the preview downscale. Monitor association and cached ICC transforms live in the view. Export uses its own output configuration and reads the same edit semantics in float scanlines. [Color management](color-management.md)

The Variant recipe can select a rectangle on its complete upright raster. Crop records bind those coordinates to the resolved source revision and interpretation. The shared renderer processes only retained spans for histogram and output, and the crop overlay uses the view's displayed image rectangle. An asynchronous draft display reuses the decoded source where available. The committed preview, histogram, and recipe stay available for cancellation. [Crop v1](crop.md)

Fit uses the display preview. At 100%, a bounded monitor-correct region comes from the current decoded or developed raster through the same edit evaluator. Viewport navigation tracks its own zoom, pan, and region validity. The display worker uses a source snapshot and releases obsolete work on selection changes. [Preview navigation](preview-navigation.md)

Comparison copies the committed recipe in memory and neutralizes its tonal and color controls. It shares the verified raster, geometry and display worker, and divides the native inspection budget across the synchronized panes. Its results stay within the view. [Before-and-After Comparison v1](comparison.md)

Manual film rolls form a Photo-level Library scope. The catalog query applies membership before its existing metadata filters and descriptive search, orders the scope by frame number, and retains the shared paginated model. Frame assignments validate the previewed membership and existing values, then change selected rows in one transaction. [Manual film rolls](film-rolls.md)

Copy/Paste and Batch Editing constructs a Qt-free clipboard snapshot and reviewed recipe changes in the application. The SQLite adapter checks the complete expected Variant and applicable source state and publishes the batch atomically. The window refreshes changed default-Variant thumbnails and the affected active preview after commit. [Copy/Paste and Batch Editing](edit-clipboard.md)

Undo/Redo uses the active LibrarySession's bounded in-memory history of committed Variant snapshots. The application prepares a complete entry before writing recipes and advances the history cursor only after successful transaction publication. Restore checks exact expected state and verifies source-bound geometry and conversion using the existing filesystem observation mechanisms before the shared SQLite transaction. The frontend reuses committed recipe invalidation for the affected Variants. [Undo/Redo v1](edit-history.md)

Individual film-negative conversion is an optional independently versioned Variant component. Film-base sampling reads the verified upright, unedited source by rows and retains its source and ICC binding. The regularized density operator runs in the canonical scanline evaluator before positive-image controls. A temporary modal edit dialog uses the shared source raster and reduced draft evaluation. Comparison preserves committed conversion on both sides. [Film-Negative Processing v1](film-negative.md)

Descriptive search uses the Library's paged repository query and shared Unicode normalization. SQLite registers a Afterimage FTS5 tokenizer and indexes a rebuildable projection of resolved Photo metadata. Search and facets combine their evaluation states before returning matches and incomplete counts. [Descriptive search](descriptive-search.md)

Manual collection scope is an optional constraint on the same repository query. Membership writes use the catalog transaction boundary and affect only Library organization. [Manual collections](manual-collections.md)

Capture-date order reads indexed local-time keys derived from the authoritative Photo metadata resolver. Library cursors retain the timestamp key and Photo ID from the page query. [Capture-date sorting](capture-date-sorting.md)

Selected-Photo metadata discovery runs sequentially on a worker with its own catalog session. It stages the shared resolver's contributors, commits each Photo and its projections together, and refreshes the active Library view once the batch stops. [Batch metadata discovery](metadata-batch.md)

The Library Grid's edited-thumbnail pilot has an independent worker and cache. It reads each visible Photo's saved default Variant and uses the shared canonical source loader. Only the small device-independent image reaches the Library delegate. [Edited thumbnail pilot](edited-thumbnail-pilot.md)

The Bayer memory qualification runs the pinned full-resolution AHD kernel and reads oriented ROMM rows directly into the shared edit and area accumulator. Only the qualification harness uses this row consumer. Production render authorization still depends on the canonical path. [Bounded-memory RAW feasibility](bounded-raw-thumbnail-feasibility.md)

The source-thumbnail worker drops pending requests on scroll and requests cancellation of the active row when layout places it outside the viewport. Windows verification can use the system SHA-256 provider at the Grid boundary. Whole-file verification, the bounded queue and the existing cache and stale-result checks still apply. [Source thumbnail responsiveness](source-thumbnail-responsiveness.md)

The source worker can deliver verified pixels before writing the optional PNG. The Library checks the active request at handoff. Persistent publication retains its original cache identity and atomicity and cannot revoke the pixels the Library has accepted. [Source thumbnail early delivery](source-thumbnail-early-delivery.md)

The recipe 4 curve evaluator computes its segment tangents once per render and evaluates the same scalar function independently on the three linear channels. Both preview and export call the canonical evaluator. Image quality and numerical correctness set the default. Any later interactive approximation needs an explicit preview mode, and optimization must preserve canonical output semantics.

A filesystem publication and a SQLite commit are separate operations. Managed import verifies and publishes files before committing the catalog, then disarms its destination rollback guard. Export publishes a completed staging file without replacing an occupied destination. See the [ingestion](ingestion.md) and [catalog](catalog-and-persistence.md) guides for failure boundaries.

[CMake](../CMakeLists.txt) links SHA-256 and SQLite into the Qt-free core. The desktop links the core, Qt Widgets, the CPU renderer, and the imaging and metadata adapters. A backend-only configuration builds the core, CPU renderer, and metadata discovery without Qt or LibRaw.

[Noise Reduction v1](noise-reduction.md) runs after geometry and supplies native sharpening from a bounded guided-filter row stream. The [shared spatial plan](noise-region.md) also drives regional support and admission.

Native composition sharpening is a Qt-free rolling-row operator after all committed geometry. The renderer supplies source rows and consumes the filtered rows in the established histogram and destination paths. Inspection expands its composition-space rectangle by the Gaussian support and crops the resulting display region, preserving the same true boundaries as full-frame rendering. Fit sharpening drafts use native sample neighborhoods at a reduced display size, coalesced by the existing preview worker. [Sharpening v1](sharpening.md)

[Progressive native inspection](native-preview.md) delivers exact 100% sharpening patches through one serial worker and a bounded mailbox. Only the GUI owns displayed coverage. A Qt-free [memory coordinator](native-preview-memory.md) admits disposable upstream pixels after essential work, with a direct uncached path.
