# Contributor guide

| Topic | Guide |
| --- | --- |
| Approved milestone scope and MVP sequence | [Project roadmap](roadmap.md) |
| Alpha preview installation and photographic workflows | [Alpha quick-start](alpha-quick-start.md) |
| Published prerelease notes and verified package manifest | [Alpha release notes](alpha-release-notes.md) |
| M3/M4 integrated workflows, package and compatibility evidence | [MVP Alpha qualification](mvp-alpha-qualification.md) |
| Build and platform requirements | [Compatibility](compatibility.md) |
| x64 transition, hardware targets and proposed cache budgeting | [Adaptive memory policy review](adaptive-memory-review.md) |
| Memory policy calibration and simulated demand | [Adaptive memory qualification](adaptive-memory-qualification.md) |
| Windows build and packaging menu | [Developer tools](dev-tools.md) |
| Code organization and threading | [Architecture](architecture.md) |
| Photo and variant identity, assets, and file metadata | [Domain model](domain-model.md) |
| SQLite schema, migrations, and updates | [Catalog and persistence](catalog-and-persistence.md) |
| File grouping, placement, and recovery | [Ingestion](ingestion.md) |
| JPEG and RAW behavior | [Imaging](imaging.md) |
| Variant-scoped highlights and shadows | [Highlights and Shadows v1](highlights-shadows.md) |
| Variant-scoped saturation and vibrance | [Saturation and Vibrance v1](saturation-vibrance.md) |
| Variant-scoped crop and reference coordinates | [Crop v1](crop.md) |
| Variant-scoped orthogonal rotation and crop coordinate mapping | [Rotation v1](rotation.md) |
| Variant-scoped straightening, trim geometry and interpolation | [Straightening v1](straightening.md) |
| Fit, native-pixel inspection, and pan | [Preview navigation](preview-navigation.md) |
| Read-only aligned tonal comparison | [Before-and-After Comparison v1](comparison.md) |
| Test-only individual negative inversion qualification | [Film-negative algorithm qualification](film-negative-qualification.md) |
| Variant-scoped film-base sampling and negative conversion | [Individual Film-Negative Processing v1](film-negative.md) |
| ICC source, display, and export transforms | [Color management](color-management.md) |
| Library source-thumbnail storage and recovery | [Library thumbnail cache](library-thumbnail-cache.md) |
| Source-thumbnail queue and verification measurements | [Source thumbnail responsiveness](source-thumbnail-responsiveness.md) |
| Source-thumbnail first paint and persistent publication measurements | [Source thumbnail early delivery](source-thumbnail-early-delivery.md) |
| On-demand Library Grid edited thumbnails | [Edited thumbnail pilot](edited-thumbnail-pilot.md) |
| Reduced RAW thumbnail candidate, quality gates and memory evidence | [RAW thumbnail qualification](reduced-raw-thumbnail-qualification.md) |
| Full-resolution Bayer row consumption and source fallback timings | [Bounded-memory RAW feasibility](bounded-raw-thumbnail-feasibility.md) |
| Embedded JPEG EXIF, IPTC, and XMP | [Asset metadata](metadata.md) |
| Representative Assets, comparison keys, and Library metadata filters | [Metadata filtering](metadata-filtering.md) |
| Library descriptive metadata search and index recovery | [Descriptive search](descriptive-search.md) |
| Manual Library scopes, membership and naming | [Manual collections](manual-collections.md) |
| Film roll organization, frame assignments and numbering | [Manual film rolls](film-rolls.md) |
| Committed edit snapshots and atomic batch application | [Copy/Paste and Batch Editing](edit-clipboard.md) |
| Bounded session-scoped committed recipe restoration | [Undo/Redo v1](edit-history.md) |
| Production native-resolution Variant sharpening | [Sharpening v1](sharpening.md) |
| Native-resolution sharpening candidate evaluation | [Sharpening algorithm qualification](sharpening-qualification.md) |
| Production Noise Reduction v1 | [Controls and algorithm](noise-reduction.md) · [Native regions](noise-region.md) · [Results](noise-results.md) |
| Initial noise reduction experiment | [Noise reduction algorithm qualification](noise-qualification.md) |
| Test-only exact spatial region reuse and paint latency | [Bounded spatial preview qualification](spatial-preview-qualification.md) |
| Production native inspection and sharpening delivery | [Walkthrough](native-preview.md) · [Memory](native-preview-memory.md) · [Evidence](native-preview-results.md) |
| Historical progressive inspection experiment | [Native preview integration qualification](native-preview-qualification.md) |
| Reviewed default-Variant JPEG export | [Batch JPEG Export](batch-export.md) |
| Library capture-date order, pagination, and persisted keys | [Capture-date sorting](capture-date-sorting.md) |
| Explicit refresh for selected Photos | [Batch metadata discovery](metadata-batch.md) |
| Qualified camera sample coverage | [RAW support](raw-support.md) |
| Native RAW camera metadata and companion fallback | [RAW metadata](raw-metadata.md) |
| Read-only lens evidence and RAW/JPEG lens resolution | [RAW lens identity](raw-lens-metadata.md) |
| Read-only XMP sidecar association, revision, and precedence | [XMP sidecars](xmp-sidecars.md) |
| Native and offscreen testing | [Testing](testing.md) |

The [validation policy](testing.md#validation-policy-going-forward) defines the ordinary feature, risk-based additional, and full milestone or release checks. Consult it when planning and reporting validation for each change.

## Commits

Use a concise, imperative subject. A prefix such as `fix:` or `feat:` may identify the change. Add a blank line before a body, and wrap prose at about 72 columns. Explain why the change is needed and record the verification that matters. Keep formatting-only changes separate when practical.

Use the repository's `.clang-format` for C++ changes. The current baseline was formatted with clang-format 22.
