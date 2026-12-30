# Testing

Afterimage now targets x64 only. [0.1.0-alpha.1](alpha-release-notes.md) is the final supported Windows x86 release. Historical test records retain the configurations that actually ran, including the project owner's confirmation that the rename to Afterimage passed all six builds and the Windows 7 SP1 runtime check under the previous matrix.

## Validation policy going forward

Select validation according to the development stage and the risk of the change. The supported platforms and compatibility requirements remain those in [Compatibility](compatibility.md).

| Development stage | Required validation |
| --- | --- |
| During implementation | Build the affected code and run focused regression tests for the behavior being changed. |
| Ordinary feature completion | Run the complete Windows 11 x64 Release suite. |
| Persistence, dependency or platform-sensitive changes | Run the ordinary feature-completion checks and any additional Debug, Ubuntu or Windows 7 configurations relevant to the affected behavior. Document the additional checks selected. |
| Milestone completion or release qualification | Run the full compatibility matrix defined below. |

An approved phase or feature prompt may explicitly require the full matrix at any stage. Otherwise, use the stage-appropriate default above. Milestone and release qualification always require the full matrix, including Windows 7 SP1. Documentation-only changes require review of the changed material.

The local Windows development host has 12 GB of RAM. Limit testing and compilation to two logical CPUs and at most two compiler jobs. Prefer serial regression execution. The Ubuntu and Windows 7 SP1 VMs each have 2 GB of RAM to exercise compatibility under constrained resources. These allocations do not establish minimum system requirements. Run only one VM at a time and suspend it after its required checks. Use one compiler job when memory pressure warrants it. Keep VM allocations and host settings unchanged unless the developer approves a change.

Record the actual build configurations and tests run, relevant configurations deferred, resource failures, retries and timeout limitations. Keep established test deadlines and functional assertions. Report a missed deadline even if a direct functional retry succeeds. If a required check cannot finish within these resources, identify the failing step and propose a targeted workaround for review. Leave the configuration unqualified until the required checks pass.

Build with `AFTERIMAGE_BUILD_TESTS=ON` and run CTest from the build tree:

```sh
cd out/build/your-configuration
ctest --output-on-failure
```

The suite includes GoogleTest cases for the backend and CPU exposure renderer, plus two Qt offscreen tests. `AfterimageQt.OffscreenSmoke` checks the loaded Qt runtime. `AfterimageQt.CatalogLifecycle` runs catalog and image workflows using temporary files. It checks a fixed legacy RAW render, preview updates during a blocked SQLite write, source revisions, export orientation and ICC, and staged publication failures. A 32-million-pixel JPEG exercises native-size export at the supported pixel limit.

To test the backend without a Qt SDK, configure a separate Ninja build directory with `-DAFTERIMAGE_BUILD_DESKTOP=OFF`. The CPU exposure tests run in this configuration. Use the default desktop configuration for the Qt and LibRaw checks below.

The histogram tests cover bin boundaries, separate range and non-finite counts, per-channel totals, and deterministic exposure measurements. The offscreen lifecycle checks histogram updates and reset, clears stale results on catalog switches, and verifies that legacy analysis preserves the encoded image.

The rendered-RGB white-balance checks cover exact identity, independent gains, neutral-target correction, headroom, schema migration and persistence, RAW rendition parity, and the white-balanced preview and histogram after repeated edits. The offscreen lifecycle compares preview and JPEG output and verifies export rejection after a source replacement with the same timestamp.

The master point curve checks cover exact identity, knots and tangents, shape preservation, bounded extrapolation, malformed points, and saved recipe replay. The offscreen lifecycle checks repeated edits, high-precision post-curve bins and highlight counts, compatibility with white-balance edits, and preview-to-JPEG parity.

The edit-variant tests cover exact recipe migration, rollback of a failed migration or default creation, protection of the default identity, independent copies, shared assets, and reopen behavior. The offscreen lifecycle verifies export after selecting and previewing each variant and checks stale previews after a switch, a recipe change, or a source revision change.

The RAW-native tests exercise independently persisted source versions and modes, the legacy companion-first resolver and fixed legacy pixel, two Bayer arrangements, per-site black subtraction, white levels, as-shot and daylight balance, orientation, signed ROMM conversion, full-resolution histogram headroom, malformed calibration, and size budgets. The offscreen lifecycle also exercises temporary proxies, explicit companion and embedded fallback export, embedded thumbnails, repeated edit rendering, stale source rejection, native JPEG parity, and original-file preservation. The optional CC0 corpus and demosaic comparison command are documented in [RAW support](raw-support.md).

The color tests exercise embedded ICC v2 and v4, sRGB, Display P3, Adobe RGB, and linear ROMM profiles, distinct missing and invalid fallbacks, malformed/truncated/oversized profile input, and JPEG APP2 reassembly. The numerical cases compare reference color patches and signed working-coordinate round trips. The lifecycle test switches simulated monitor targets and validates display colors, canonical and histogram retention, the exact destination ICC bytes in the export, and schema-10 compatibility. [Reference tolerances](color-management.md#export-and-precision)

## Full compatibility matrix

Use the following complete configuration set for milestone completion, release qualification, and explicitly requested full-matrix feature validation. Select additional individual configurations from this set when the risk of an ordinary feature change warrants them.

| Host | Configurations |
| --- | --- |
| Windows 11 x64, MSVC v142 | Debug, Release |
| Ubuntu 24.04 x64, GCC 13 | Debug, Release |
| Windows 7 SP1 x64 | Execute the tested Windows 11 x64 Release build |

Run Windows 11 tests before a Windows 7 VM check. Copy the tested x64 Release executables, Qt and LibRaw runtimes, and plugins into an isolated staging directory on the configured Windows 7 SP1 x64 target. Exercise the backend suite, both Qt offscreen checks and the native Qt probe. The VM needs the runtime prerequisites only.

For package changes, test the extracted build without adding the SDK to the runtime search path. On Linux, confirm the bundled Qt and LibRaw libraries resolve from the extraction directory. Record the OS, compiler, architecture, build type, Qt version, and test results.

## Exposure stabilization baseline

The November 26, 2026 validation used Qt 5.15.19 and LibRaw 0.22.3 for desktop builds.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x86 and x64, Debug and Release | 145 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 146 tests passed per build |
| Windows 11, MSVC v142, x64 Release backend-only | 143 tests passed |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 143 backend cases, offscreen smoke and lifecycle, and native Qt smoke passed |

## Histogram v1 validation

The November 26, 2026 validation started from commit `814cfd0` and used Qt 5.15.19 and LibRaw 0.22.3 for desktop builds. The offscreen lifecycle verified histogram updates, legacy RAW replay, and byte-for-byte legacy render parity with analysis enabled.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x86 and x64, Debug and Release | 150 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 151 tests passed per build |
| Windows 11, MSVC v142, x64 Release backend-only | 148 tests passed |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 148 backend cases, offscreen smoke and lifecycle, and native Qt smoke passed |

## Rendered RGB white-balance validation

The November 26, 2026 validation started from commit `394193d` and used Qt 5.15.19 and LibRaw 0.22.3 for desktop builds.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x86 and x64, Debug and Release | 154 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 155 tests passed per build |
| Windows 11, MSVC v142, x64 Release backend-only | 152 tests passed |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 152 backend cases, offscreen smoke and lifecycle, and native Qt smoke passed |

## Master point tone-curve validation

The November 26, 2026 validation started from commit `692d0ef` and used Qt 5.15.19 and LibRaw 0.22.3 for desktop builds.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x86 and x64, Debug and Release | 161 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 162 tests passed per build |
| Windows 11, MSVC v142, x64 Release backend-only | 159 tests passed |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 159 backend cases, offscreen smoke and lifecycle, and native Qt smoke passed |

## Catalog-backed edit-variant validation

The November 26, 2026 validation started from commit `1f3ec43` and used Qt 5.15.19 and LibRaw 0.22.3 for desktop builds. The Windows offscreen fixture waits to rename a temporary JPEG while a thumbnail reader can briefly hold it open.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x86 and x64, Debug and Release | 166 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 167 tests passed per build |
| Windows 11, MSVC v142, x64 Release backend-only | 164 tests passed |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 164 backend cases, offscreen smoke and lifecycle, and native Qt smoke passed |

## First-class RAW processing validation

The November 27, 2026 validation started from commit `504793a`. The desktop builds used Qt 5.15.19 and the pinned shared LibRaw 0.22.3 build. The final Windows x64 and x86 Release binaries also ran the eight-camera [qualification corpus](raw-support.md#reproducible-camera-corpus). The four camera files admitted on both architectures matched dimensions and over-white counts. All successful corpus renders had finite working values. The other four returned the x86 size-limit status. The regression suite replayed the schema-9 companion resolver and the fixed legacy RAW pixel, and exercised explicit companion and embedded export, rotation, and original-file safety.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x86 and x64, Debug and Release | 167 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 168 tests passed per build |
| Windows 11, MSVC v142, x64 Release backend-only | 165 tests passed |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 165 backend cases, offscreen smoke and lifecycle, and native Qt smoke passed |

## Color Management v1 validation

The December 2, 2026 validation started from commit `b1f5a88`. The builds used the pinned LittleCMS 2.19 base engine, with Qt 5.15.19 and LibRaw 0.22.3 for the desktop. All configurations matched the working-profile SHA-256 and the independent numerical reference tolerances. The lifecycle suite replayed migrated encoded and RAW renders, checked managed JPEG export and no-overwrite publication, and confirmed that a simulated monitor change preserves the working preview, histogram, and export authorization.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x86 and x64, Debug and Release | 173 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 174 tests passed per build |
| Windows 11, MSVC v142, x64 Release backend-only | 171 tests passed |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 171 backend cases, offscreen smoke and lifecycle, and native Qt smoke passed |

On Ubuntu, the system colord service resolved the active output and reported no assigned profile. A private D-Bus service exercised a default profile with an apostrophe in its filename. An isolated Xvfb session verified profile discovery through the X11 root atom and precedence for the named XRandR output. The optional X11 adapters were built for that check with a separate SDK. The automated monitor switch used simulated destinations. Physical multi-monitor movement and association changes were outside this test run.

The Windows x64, Windows x86, and Ubuntu x64 Release ZIPs each passed packaging checks, contained the LittleCMS MIT notice, and launched offscreen after extraction using their own Qt and LibRaw libraries.

## Persistent Library thumbnail cache validation

The December 2, 2026 validation started from commit `d62e3ff`. The offscreen lifecycle checks source-byte, asset, source-mode, version, and size keys, exact pinned-sRGB PNG bytes, disk reuse by a recreated cache, and separate catalog namespaces. It tests corrupt and missing entries, oversized dimensions, invalid metadata, skipped concurrent publication, orphaned staging cleanup, shared-budget LRU, and regeneration after cache deletion. The grid exercises source replacement, companion and embedded JPEG selection, and a simulated monitor change. It also verifies that a Library thumbnail leaves a failed RAW export ineligible and that recipe edits and virtual copies preserve the source-thumbnail key.

The performance fixture generates a 128 × 64 thumbnail from a synthetic 2048 × 1024 JPEG. Windows x64 Release measured 37.5 ms for generation and publication and 2.1 ms for a reopened disk hit. GCC x64 Release measured 4.6 ms and 0.4 ms respectively. Both paths include a source-byte SHA-256 read. The disk hit skips JPEG decode. These measurements characterize the fixture and its build environments. [Cache behavior](library-thumbnail-cache.md)

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86, Debug and Release | 173 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 174 tests passed per build |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 171 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Asset metadata discovery validation

The metadata tests build controlled JPEG metadata segments for EXIF, IPTC, XMP, and Extended XMP. They cover field-level precedence, independent origins, overlapping keywords, GPS, local capture time with subseconds and signed offsets, and damaged APP, TIFF, IPTC, and XML input. Catalog tests verify lazy schema-11 migration, snapshot replacement by source digest and discovery version, transaction rollback, virtual-copy independence, and original-file hashes.

The offscreen lifecycle embeds metadata into a decodable JPEG, imports it, and opens Library Details. It checks photographer-facing shutter and capture-time formatting, persisted metadata, a separate catalog rating, and byte-for-byte preservation of the source. [Discovery rules](metadata.md)

Validation started from commit `8265e97`. The separate parser qualification checked the original embedded standards against Adobe's reconciled JPEG view and confirmed that the source hashes survived both ordinary and malformed XMP reads.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86, Debug and Release | 178 tests passed per build |
| Windows 11, MSVC v142, x64 Release backend-only | 176 tests passed without Qt |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 179 tests passed per build |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 176 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Library metadata filter validation

The filter suite covers canonical Unicode equivalence, full case folding in Latin, Greek and Cyrillic, accent distinctions, date bounds with known and unknown offsets, and timezone-independent membership. It checks primary and deterministic companion selection, metadata conflicts and flat keyword provenance, catalog reopen and migration, revision invalidation, and matching at Photo granularity after a virtual copy is edited.

The offscreen lifecycle checks exact filter entry, incomplete counts with zero and nonzero matches, original display spelling, original bytes, and preservation of an already authorized preview for a surviving selection. The 10,000-Photo in-memory benchmark measures the first page of 100 results and complete counts separately after populating the fixture. Run `afterimage-tests --gtest_filter=MetadataFilter.MeasuresIndexedQueryOnTenThousandPhotos` to reproduce it. [Filter semantics](metadata-filtering.md)

Windows x86 Release measured 7.2 ms for the first page and 73.9 ms for complete counts. Ubuntu GCC x64 Release measured 8.2 ms and 74.9 ms respectively. The fixture returned 1,333 matches, 7,667 known non-matches, and 1,000 unevaluated Photos. The timings cover SQLite queries and construction of the returned page, with no source I/O.

Validation started from commit `d384767`.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86, Debug and Release | 183 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 184 tests passed per build |
| Windows 11, MSVC v142, x64 Release backend-only | 181 tests passed without Qt |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 181 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Native RAW metadata discovery validation

The deterministic DNG cases cover EXIF tag order, malformed timestamps, invalid optional offsets and subseconds, wrong tag types, oversized callback text, and unqualified offset tags. They check the same local capture metadata under three process timezones. The Fuji S9500 fixture preserves its reported model through the adapter despite LibRaw's S9000 alias mapping.

The offscreen catalog flow checks discovery in Library Details, original-byte preservation, exact native float pixel equality before and after discovery, reopen, source revision invalidation, and filtering after an edit and virtual copy. Repository tests exercise per-field fallback, losing JPEG values, unknown and unavailable sources, outdated RAW discovery versions, and preserved JPEG filtering. [Corpus qualification and reproduction](raw-metadata.md#qualification-and-next-phase)

The existing 10,000-Photo filter fixture returned the same match counts with resolver v2. Three standalone Windows x86 Release runs measured a median of 18.5 ms for the first page and 141.1 ms for exact counts. The earlier resolver v1 measurements on this fixture were 7.2 ms and 73.9 ms.

Validation started from commit `0e8d5b8`.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86, Debug and Release | 184 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 185 tests passed per build |
| Windows 11, MSVC v142, x64 Release backend-only | 182 tests passed without Qt or LibRaw |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 182 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## RAW capture settings validation

The synthetic DNG fixtures cover exact EXIF rationals, signed APEX shutter and unsigned APEX aperture, extended ISO 12232 values, malformed types and counts, and the distinction between actual and 35 mm-equivalent focal length. The schema-14 migration and reopen test checks typed sensitivity storage, equivalent ratios, APEX conflict tolerance, RAW-first resolution, deterministic JPEG fallback, and independent camera/date filter status when capture settings are malformed.

The offscreen lifecycle verifies the four fields in Details, tests snapshot reuse and refresh after source changes and Variant operations, compares source bytes, and compares canonical linear RAW pixels exactly before and after discovery. The eight-camera harness checks exact normalized fields, provenance, and source SHA-256. [Corpus and reproduction](raw-metadata.md#qualification-and-next-phase)

Validation started from commit `3d711af`.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 Debug and Release | 185 tests passed per build |
| Windows 11, MSVC v142, x86 Debug and Release | 185 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 186 tests passed per build |
| Windows 11, MSVC v142, x64 Release backend-only | 183 tests passed without Qt or LibRaw |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 183 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## RAW lens identity validation

Synthetic DNG fixtures exercise standard EXIF strings and UTF-8, explicit Canon maker-note fallback, malformed and oversized values, conflicting standard models, and separate exact lens specifications and shooting values. Backend tests cover contextual synthetic ID qualification, accessory ambiguity, schema-15 migration, typed evidence reopen, Unicode-equivalent agreement, and incompatible RAW/JPEG pairs.

The offscreen lifecycle checks the displayed lens model, original bytes, exact canonical RAW float pixels, per-source invalidation, and Variant independence. The eight-camera harness verifies selected lens identities, persisted provenance, prior camera and capture values, and source SHA-256. [Corpus and reproduction](raw-lens-metadata.md#corpus)

Validation started from commit `58c8c7c`.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86, Debug and Release | 187 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 188 tests passed per build |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 185 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Read-only XMP sidecar validation

The sidecar tests cover RAW and JPEG association, extension-qualified precedence, extension casing, competing RAW files, separate directories, and source/sidecar availability. Descriptive tests exercise all seven fields, explicit empties, losing embedded provenance, Unicode keyword deduplication, XML limits and encoding, and the pinned Adobe character-reference workaround.

Catalog tests cover schema-16 migration, persisted digest and reuse after reopen, subject replacement and removal, embedded fallback, and separation from catalog ratings and Variants. The offscreen lifecycle checks JPEG export authorization across sidecar refresh and removal. It also compares the RAW fixture’s canonical float pixels before and after Details discovery and verifies original image and sidecar bytes. [Sidecar policy](xmp-sidecars.md)

Validation started from commit `0b7a336`.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86, Debug and Release | 190 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 191 tests passed per build |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 188 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Sidecar-aware ingestion validation

Backend fixtures cover RAW stems, extension-qualified JPEG XMP, precedence, competing RAWs, unparseable but confirmed XMP, unreadable associations, sidecar-only collisions, source and destination staleness, and duplicate imports. They verify original and managed byte hashes, preservation on Leave and Copy, source cleanup on Move, destination rediscovery, and photographic Asset and Variant counts.

Injected failures exercise sidecar hash verification, late XMP publication collision, and catalog failure after all files are placed. The cleanup test changes original XMP after commit and checks that the managed file remains valid, the original is retained, and the warning identifies its owning photograph. Offscreen Preview checks the confirmed XMP row and its approved destination, and the GUI import verifies both copies. [Ingestion policy](ingestion.md#managed-sidecar-units)

Validation started from commit `f8470a9`.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86, Debug and Release | 195 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 196 tests passed per build |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 193 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Descriptive metadata search validation

The backend fixtures exercise Unicode case folding, canonical accents, whole-token boundaries, cross-field AND, query limits, literal operator words, and combination with existing facets. A schema 17 fixture upgrades without the source image present. The recovery fixture removes FTS storage, changes the index version, and damages the postings while preserving authoritative snapshots. It verifies identical winners after repair and tests explicit-empty, removed, malformed, and unavailable XMP, stale discovery, source revision invalidation, and Variant independence.

The offscreen lifecycle checks that submitting a matching search keeps the selected Photo and preview authorization. It also checks that a prefix miss reports previously undiscovered Photos as unevaluated without starting discovery. [Search policy](descriptive-search.md)

To reproduce the performance fixture, run the Release test executable with `--gtest_filter=MetadataFilter.MeasuresIndexedQueryOnTenThousandPhotos`. It measures retrieval of up to 100 Photos and exact tri-state counts for four consecutive search terms. The catalog holds 10,000 Photos, including 1,000 with undiscovered metadata.

Release fixture timings in milliseconds, shown as first page / exact counts. Each value is one observed run after fixture setup.

| Query | Confirmed matches | Windows 11 x86 | Windows 11 x64 | Ubuntu x64 |
| --- | ---: | ---: | ---: | ---: |
| `sunset` | 9,000 | 11.67 / 24.43 | 9.89 / 24.60 | 9.20 / 20.58 |
| `sunset winter` | 2,000 | 4.76 / 15.11 | 4.03 / 13.87 | 3.43 / 11.40 |
| `Archive` | 90 | 1.36 / 10.89 | 1.33 / 10.13 | 1.12 / 8.76 |
| `unrecorded` | 0 | 0.38 / 10.45 | 0.43 / 10.07 | 0.38 / 8.43 |

Validation started from commit `f91386f`.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86, Debug and Release | 198 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 199 tests passed per build |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 196 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Manual Library collections validation

The backend fixtures exercise Unicode names and stable IDs, schema 18 migration, multi-Photo changes, duplicate membership, foreign keys, rollback, reopen, deletion, cursor order, scoped facet suggestions, and descriptive and facet tri-state counts. The offscreen lifecycle tests the collection controls, multi-selection, preview continuity when remaining visible, and reselection after removal. Backend tests compare JPEG, RAW, and XMP source hashes and check the persisted Variant and metadata after organizational changes. [Collection policy](manual-collections.md)

A connection-initialization regression holds an exclusive catalog write while a second connection opens. It verifies that the lock wait is active before FTS5 registration and that the reader sees the committed result.

The existing `MetadataFilter.MeasuresIndexedQueryOnTenThousandPhotos` fixture adds overlapping collections of 50, 1,429, and 9,000 Photos. It measures retrieval of up to 100 Photos, exact membership counts, and exact metadata counts for facets, descriptive search, and combined queries in the medium collection.

Release timings are first page / exact count in milliseconds. Each value is one observed run after fixture setup.

| Scope and criteria | Windows 11 x86 | Windows 11 x64 | Ubuntu x64 |
| --- | ---: | ---: | ---: |
| 50 members | 0.82 / 0.02 | 0.77 / 0.02 | 0.88 / 0.02 |
| 1,429 members | 1.96 / 0.20 | 1.82 / 0.10 | 2.16 / 0.12 |
| 9,000 members | 5.63 / 0.55 | 5.33 / 0.53 | 9.46 / 0.66 |
| 1,429 members with facets | 28.97 / 32.86 | 27.15 / 32.46 | 28.10 / 30.09 |
| 1,429 members with search | 5.72 / 6.04 | 5.15 / 5.36 | 4.47 / 4.69 |
| 1,429 members with search and facets | 18.55 / 36.20 | 15.62 / 34.17 | 15.82 / 33.54 |

Validation started from commit `c62972f`.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86, Debug and Release | 202 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 203 tests passed per build |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 200 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Library capture-date sorting validation

The capture fixture checks both directions across exact ties, fractional values, date-only values, opposite offsets, and the undated bucket. It checks the same Photo ID sequence at several page sizes and across host timezones after upgrading a schema 19 catalog whose sources are unavailable. The resolver fixture checks RAW and representative JPEG precedence, metadata and source changes, exclusion of technical sidecar fields, and unchanged source hashes. Collection tests compare scoped membership and counts with existing descriptive search, camera, keyword, and date filters.

The offscreen lifecycle checks that changing sort retains the selected Photo, working preview, and export authorization. It then follows a capture-date cursor into the remaining undated Photos. [Ordering policy](capture-date-sorting.md)

Run the Release tests with `--gtest_filter=MetadataFilter.MeasuresIndexedQueryOnTenThousandPhotos` to reproduce the benchmark. The fixture includes overlapping collections, dated and undated Photos, and repeated capture timestamps. It measures 100-row pages in Photo ID and both capture-date orders, both near the start and after dated and undated cursors. Collection measurements include counts with and without search and facets.

Release timings below are milliseconds from one observed run per platform after fixture setup.

All Photos cells show 100-row page retrieval at cursor depths 0 / 100 / 5,000 / 8,500. At 8,500 the capture-date cursors are inside the undated bucket.

| Library order | Windows 11 x86 | Windows 11 x64 | Ubuntu x64 |
| --- | ---: | ---: | ---: |
| Photo ID | 1.68 / 1.66 / 1.69 / 1.72 | 0.93 / 0.84 / 0.81 / 0.83 | 1.43 / 1.36 / 1.36 / 1.25 |
| Oldest | 1.76 / 1.89 / 1.90 / 1.43 | 1.53 / 1.60 / 1.59 / 1.09 | 2.40 / 3.01 / 2.55 / 1.70 |
| Newest | 1.95 / 1.92 / 1.92 / 1.26 | 1.50 / 1.53 / 1.66 / 1.10 | 2.46 / 2.64 / 2.45 / 1.68 |

The 1,429-member collection cells show first page / exact count in Photo ID order, followed by those measurements in Capture Date - Newest First order.

| Collection criteria | Windows 11 x86 | Windows 11 x64 | Ubuntu x64 |
| --- | ---: | ---: | ---: |
| Collection only | 1.85 / 0.09 → 3.59 / 0.12 | 1.73 / 0.09 → 3.94 / 0.19 | 1.86 / 0.10 → 5.37 / 0.21 |
| Facets | 31.38 / 38.45 → 43.43 / 40.01 | 28.88 / 33.51 → 39.11 / 32.36 | 47.24 / 55.38 → 61.32 / 52.09 |
| Descriptive search | 6.41 / 6.02 → 13.33 / 5.99 | 4.64 / 5.03 → 12.53 / 5.27 | 8.05 / 8.32 → 18.11 / 8.18 |
| Search and facets | 18.69 / 40.84 → 40.72 / 43.45 | 16.23 / 38.31 → 36.91 / 37.07 | 26.20 / 57.45 → 59.05 / 59.27 |

Validation started from commit `63d8258`.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86, Debug and Release | 205 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 206 tests passed per build |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching runtime | 203 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Batch metadata discovery validation

The batch tests cover RAW primary, representative JPEG, and sidecar selection, with ambiguity and lower-priority companions. They assert parser counts, independent revision invalidation, preservation of partial results, and rollback after cancellation, stale revision, or injected catalog failure. They query camera facets, flat keywords, descriptive search and capture ordering after publication. The Qt lifecycle test changes scope, selection criteria and order during a batch, checks captured IDs and the final refresh, and verifies surviving selection, Variant and export authorization. The native fixture compares exact float pixels and original bytes before and after discovery. The source-safety fixtures compare JPEG, RAW and XMP contents. [Batch design](metadata-batch.md)

Run the backend benchmark with `--gtest_filter=MetadataDiscoveryBatch.MeasuresSelectedWorkAndFinalQuery`. It selects 100 or 1,000 Photos, measures a cold JPEG pass and an unchanged pass, and then changes one JPEG and one sidecar and makes one image unavailable. The final-query timing covers one page, exact counts and a camera facet suggestion using collection scope and capture-date ordering. The native Qt lifecycle fixture adds a 100-Photo mixed DNG/JPEG/XMP batch and repeats it with current snapshots. Its final-query measurement covers a capture-sorted keyword page and exact counts.

Observed Release results report batch wall time and final repository query time in each platform cell. Fixture creation and Qt repaint are outside the measurements. Fixtures use small synthetic files, so revalidating larger sources will take longer. The Windows measurements ran alongside other Release tests.

| Fixture | Photos | Snapshots reused | JPEG / RAW / XMP parses | Windows 11 x86 | Windows 11 x64 | Ubuntu x64 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Cold JPEG | 100 | 0 | 100/0/0 | 3.82 s / 64.1 ms | 6.53 s / 86.3 ms | 0.94 s / 18.9 ms |
| All current | 100 | 100 | 0/0/0 | 1.17 s / 69.2 ms | 2.02 s / 107.6 ms | 0.24 s / 19.2 ms |
| Mostly current, changes and unavailable | 100 | 98 | 1/0/1 | 1.19 s / 64.8 ms | 1.70 s / 75.1 ms | 0.27 s / 19.4 ms |
| Cold JPEG | 1,000 | 0 | 1000/0/0 | 35.70 s / 137.4 ms | 51.20 s / 115.5 ms | 10.36 s / 40.5 ms |
| All current | 1,000 | 1,000 | 0/0/0 | 12.41 s / 167.0 ms | 11.05 s / 155.1 ms | 2.50 s / 42.8 ms |
| Mostly current, changes and unavailable | 1,000 | 998 | 1/0/1 | 15.06 s / 138.4 ms | 11.63 s / 105.3 ms | 2.43 s / 43.3 ms |
| Mixed DNG/JPEG/XMP, cold | 100 | 0 | 75/50/25 | 5.97 s / 126.2 ms | 4.59 s / 63.9 ms | 1.23 s / 22.6 ms |
| Mixed DNG/JPEG/XMP, current | 100 | 150 | 0/0/0 | 2.19 s / 92.2 ms | 1.50 s / 66.0 ms | 0.34 s / 22.3 ms |

Validation started from commit `788f88c`.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86, Debug and Release | 210 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 211 tests passed per build |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and matching Qt 5.15.19 runtime | 208 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Edited thumbnail pilot validation

The Qt lifecycle fixture checks default versus virtual-copy display, recipe-version and identity rules, fixed fingerprint serialization, cache-key fields, independent area averaging for JPEG, native RAW output versus a different companion, source safety, disk reuse, corrupt PNG recovery, independent eviction, unavailable RAW fallback, stale recipe rejection, collection reuse, monitor-only remapping, and rapid viewport changes.

Run `afterimage-qt-shell-test -platform offscreen --measure-edited-thumbnail <source>` in the corresponding Release Qt runtime to measure a fresh catalog and cache. The optional benchmark reads the supplied source, measures working-set high water in that process, and checks the original hash. [Design and measurements](edited-thumbnail-pilot.md#measurements)

An earlier Windows 7 Qt fixture run reported a temporary-directory cleanup warning after its checks. The established staging cleanup completed, and a follow-up existence check confirmed removal of the staging directory.

The Windows Debug runs found a viewport queue reentrancy hazard and an unstable comparison during cache eviction. After the fixes, x64 Debug passed three consecutive Qt lifecycle runs. x86 Debug passed its Qt suite serially after an earlier concurrent run timed out waiting for the existing ICC preview fixture.

Validation started from commit `154db79`. The unchanged backend suites were retained from the full matrix runs and the Qt tests were repeated after the viewport and eviction fixes.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86, Debug and Release | 208 backend tests and both Qt tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 209 backend tests and both Qt tests passed per build |
| Windows 7 SP1 x64 with the tested Windows 11 x64 Release binaries and Qt 5.15.19 | 208 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Reduced RAW thumbnail qualification

The Qt lifecycle suite checks the isolated half-size candidate using a rotated Bayer fixture. It covers repeated output, orientation, camera balance, source digest, cancellation and checked memory admission. The existing edited-thumbnail tests continue to exercise source fallback, rapid scrolling, stale completion, independent caches and authoritative preview/export behavior.

Run `afterimage-qt-shell-test -platform offscreen --qualify-half-size <source-or-synthetic> <existing-output-directory> <full|half>` in separate processes, then use `--compare-half-size <full.png> <half.png>` on each matching recipe. The runner reports development stage timings, process peak, dimensions, and PNG size. `--measure-fallback-latency` measures the first usable visible paint on the rapid-scroll fixture for cold generation and warm disk hits. [Algorithm, gates, and measurements](reduced-raw-thumbnail-qualification.md)

Validation started from commit `5d9d9be`. The compatibility tests exercise the existing production renderer and the synthetic qualification case. The camera-corpus measurements are separate from the compatibility suite.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86, Debug and Release | 210 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 211 tests passed per build |
| Windows 7 SP1 x64 with the tested Windows 11 x64 Release binaries and Qt 5.15.19 | 208 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Bounded-memory Bayer and source fallback study

The Qt lifecycle checks an oriented Bayer row consumer against the full native AHD raster with strong white balance, exposure, and curve edits and fractional area downsampling. It compares a second pass to the reference, verifies the same source SHA-256, and cancels during row handoff. The corpus checks compare each of the four 128-pixel recipes from fresh processes and exercise X-Trans rejection. The fallback fixture can record each visible painted source tile and its queue, observation, SHA-256, decode, cache, and GUI intervals. [Reproduction and results](bounded-raw-thumbnail-feasibility.md)

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 and x86 Release | 210 tests passed per build |
| Windows 11, MSVC v142, x64 Debug | 210 tests passed |
| Windows 11, MSVC v142, x86 Debug | 208 backend tests passed, and both Qt tests passed on the serial retry |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 211 tests passed per build |
| Windows 7 SP1 x64 with the tested Windows 11 x64 Release binaries and Qt 5.15.19 | 208 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

The concurrent Windows x86 Debug run timed out while waiting for the ICC preview to become authoritative. Both Qt tests passed when rerun serially with the same build.

GCC Release initially exposed a type mismatch in the estimate that was corrected with an explicit `std::uint64_t` scratch size. An SSH interruption stopped the first Release suite on the corrected build. All 211 tests passed on that build after restarting the Ubuntu guest.

## Source thumbnail responsiveness

The lifecycle suite checks the portable and Qt verification paths and the Windows CNG provider against independent SHA-256 vectors. It covers empty input, partial and complete read chunks, exact retained bytes, missing files, and cancellation. Source replacement uses a JPEG of different bytes with the same size and restored modification time. The ordinary suites also exercise ingestion, catalog and viewport changes, cache corruption, unavailable sources, and source revision checks. The performance fixture reports visible paints, departed intervals, queued and running work, and digest and read intervals. [Benchmark commands and results](source-thumbnail-responsiveness.md)

| Configuration | Result |
| --- | --- |
| Windows 11 x64 and x86, MSVC v142, Debug and Release | 210 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 211 tests passed per build |
| Windows 7 SP1 x64, using the tested Windows 11 x64 Release binaries and Qt 5.15.19 | 208 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

Both Windows Release runs used four CTest slots and both Windows Debug runs used two. All configurations passed without a serial retry in this phase. The x86 idle benchmark retry described in the responsiveness report applies to a measurement fixture, separate from the compatibility suite.

## Source thumbnail early delivery

The Qt lifecycle fixture blocks the source publisher after the worker prepares pixels. It checks usable pixels before a PNG exists, one publisher across repeated paints, successful load from the published cache, and retained pixels after a failed store. A catalog switch while publication is held clears the result and rejects the late completion. The existing cases also cover source replacement, stale viewport and catalog requests, cache corruption and recovery, and preview/export separation. [Reproduction and measurements](source-thumbnail-early-delivery.md)

The initial concurrent Windows Release runs passed the backend tests and Qt smoke but failed the ICC grid cache assertion. The legacy assertion now waits for persistent publication, and the early-delivery fixture restores the shared cache settings before later tests use them. Both Qt cases passed on the final serial reruns on Windows x64 and x86 Release.

| Configuration | Result |
| --- | --- |
| Windows 11, MSVC v142, x64 Release | 210 tests passed in the final full run before staging Windows 7 |
| Windows 11, MSVC v142, x86 Release | 208 backend tests passed. Both Qt cases passed on the final serial rerun. |
| Windows 11, MSVC v142, x64 and x86 Debug | 210 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 211 tests passed per build |
| Windows 7 SP1 x64, using the tested Windows 11 x64 Release binaries and Qt 5.15.19 | 208 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Crop v1

The backend suite checks schema 20 migration, geometry validation, the full-frame identity, and independent Variant copies. The lifecycle suite exercises a source-relative crop through the renderer, histogram, JPEG export, editing controls and edited-thumbnail cache. Reference fixtures cover mirrored and rotated JPEGs and oriented Bayer RAW. The crop study times mouse movement and repaint, apply through preview readiness, and reopening a native crop. [Coordinate contract and study command](crop.md)

| Configuration | Result |
| --- | --- |
| Windows 11 x64 and x86, MSVC v142, Debug and Release | 212 tests passed per build |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 213 tests passed per build |
| Windows 7 SP1 x64 using the tested Windows 11 x64 Release binaries and Qt 5.15.19 | 210 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

## Preview Navigation v1

The lifecycle check compares actual 100% paints with a full-render reference and checks native pan bounds, resize, monitor changes, proxy rejection, and exact crop edges at 100%. It also saves a panned crop through the Afterimage controls and checks navigation reset on a Variant change. `--navigation-geometry` runs the pixel comparison independently at a chosen `QT_SCALE_FACTOR`. [Navigation usage and qualification](preview-navigation.md)

| Configuration | Result |
| --- | --- |
| Windows 11 x64 and x86, MSVC v142, Debug and Release | 212 tests passed per build |
| Windows 7 SP1 x64 with the tested Windows 11 x64 Release binaries and Qt 5.15.19 | 210 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 213 tests passed per build |

The four device scales 1×, 1.25×, 1.5×, and 2× passed the isolated pixel comparisons on both Windows Release architectures.

The first GCC builds exposed a missing direct `<cmath>` include in the viewport geometry code. Both Ubuntu configurations were rebuilt and passed after the include was added.

## Crop v1 Precision and Keyboard Accessibility

The lifecycle fixture tests actual keyboard focus and key events, numerical and mouse synchronization, invalid input, dynamic limits, one-pixel crops, Full Frame, and keyboard-only draft creation, Apply, Cancel and Reset. It saves exact panned crop edges at 100%, verifies independent Variant edits, and exports precisely cropped rotated JPEG and oriented RAW rasters. A SQL audit verifies zero recipe updates during a keyboard draft. The hidden-source RAW study checks retained working pixels and inspection job count during precision adjustments. [Interaction and measurements](crop.md#precision-interaction-qualification)

The isolated `--crop-study` and `--navigation-geometry` runs exercise the precision changes and existing reference display mapping at display scales 1×, 1.25×, 1.5× and 2×.

| Configuration | Result |
| --- | --- |
| Windows 11 x64, MSVC v142, Release | 212 tests passed after rebuilding the corrected lifecycle fixture |
| Windows 11 x64, MSVC v142, Debug | 212 tests passed |
| Windows 11 x86, MSVC v142, Release | 212 tests passed |
| Windows 11 x86, MSVC v142, Debug | 212 tests passed |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 213 tests passed per build |
| Windows 7 SP1 x64, using the tested Windows 11 x64 Release binaries and Qt 5.15.19 | 210 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed on the final runtime sweep |

The initial Windows x64 Release sweep exposed a viewport-dependent assumption in the lifecycle fixture. A second drag could produce slightly different source edges after a layout change. The test now compares Apply with the actual draft immediately before committing it. All six build configurations passed with the corrected test. The first Windows 7 run passed with the preceding test fixture and the same production binaries. The next host test run passed with the rebuilt fixture, then SSH reported a permission error before Windows 7 staging. The authorized retry passed the complete host and guest checks with the final binaries.

## Non-destructive Rotation v1

Schema 22 migration tests verify identity rotation for existing recipes and the database constraint. The existing virtual-copy reopen test exercises independent rotations. The lifecycle fixture compares exact working pixels and rendered RGB codes against independent quarter-turn mappings for mirrored and rotated JPEGs and an oriented Bayer RAW, including combined exposure, white balance, curves and crops. It checks histogram bins, native export dimensions and ICC, rotated 100% inspection and panning, source-relative crop persistence, independent resets, failed saves, virtual copies, source replacement and edited-thumbnail identity. The hidden-source RAW test and real-file study verify zero additional source-loader requests on rotation.

The final isolated `--crop-study` and `--navigation-geometry` tests passed at 1×, 1.25×, 1.5× and 2× display scale on both Windows Release architectures. The earlier x64 focused run revealed a stale status message in the adjacent injected crop failure test. Clearing the status before the next injection made the failure assertion independent of the rotation test. [Rotation study measurements](rotation.md#windows-release-resource-measurements)

| Configuration | Result |
| --- | --- |
| Windows 11 x64, MSVC v142, Release | 213 tests passed |
| Windows 11 x64, MSVC v142, Debug | 213 tests passed on the authorized retry |
| Windows 11 x86, MSVC v142, Release | 213 tests passed |
| Windows 11 x86, MSVC v142, Debug | 213 tests passed on the authorized retry |
| Ubuntu 24.04 x64, GCC 13, Debug and Release | 214 tests passed per build |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and Qt 5.15.19 | 211 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

The initial Windows Debug builds stopped at MSVC C1902 (program database manager mismatch) in the restricted tool execution context. Both compiled with the same v142 toolchain and passed all tests on the authorized retry outside that context. No compiler, SDK, dependency or platform configuration changes were needed.

## Non-destructive Straightening v1

The Qt-free suite covers the signed centidegree representation, integer trim geometry, all angles in the supported range across representative aspect ratios, complete interpolation neighbourhoods, and independent Hermite scalar reconstruction. Schema 23 migration and virtual-copy reopen tests cover identity defaults, angle bounds and independent recipes. The lifecycle fixture checks the exact resampled working values and output rotation against an independent reference, histogram counts, native regions, crop/angle combinations, export dimensions and ICC, original bytes, source replacement, draft cancellation, failed persistence and catalog switching. The default edited-thumbnail key includes nonzero straightening. The existing crop and navigation tests remain active.

On both Windows Release architectures, `--straightening-check`, `--navigation-geometry`, and `--crop-study` passed at 1×, 1.25×, 1.5× and 2× display scaling. The independent scalar maximum error was `1.18523e-7` in working-channel units. The isolated real-file study verified source hashes, output determinism, zero source reloads, draft latency and memory high water. [Interpolation and resource measurements](straightening.md#interpolation-qualification-results)

| Configuration | Result |
| --- | --- |
| Windows 11 x64, MSVC v142, Release | 216 tests passed |
| Windows 11 x86, MSVC v142, Release | 216 tests passed |
| Windows 11 x64, MSVC v142, Debug | 216 tests passed |
| Windows 11 x86, MSVC v142, Debug | 216 tests passed |
| Ubuntu 24.04 x64, GCC 13, Release | 217 tests passed |
| Ubuntu 24.04 x64, GCC 13, Debug | 217 tests passed |
| Windows 7 SP1 x64, Windows 11 x64 Release binaries and Qt 5.15.19 | 214 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

All six build/test configurations and the Windows 7 runtime checks completed successfully. The Windows 7 qualification repeated the Windows 11 x64 Release suite (216 tests passed) before staging the tested binaries. No dependency, compiler, SDK or platform support changes were required.

## Non-destructive Highlights and Shadows v1

The Qt-free tests cover the independent ROMM luminance reference, all integer adjustment values, exact neutral replay, signed input and operation ordering. Schema 24 migration and virtual-copy tests verify persistence and identity defaults. The Qt lifecycle fixture uses `--highlights-shadows-check` for draft and commit behavior, resets, catalog switching, failed persistence, stale source/export checks, native dimensions, histogram and thumbnail equality. The straightening reference fixture also includes nonneutral highlights and shadows.

The Windows Release study uses `--highlights-shadows-study <source> <existing-output-directory> [--no-straightening]`. Isolated x64 and x86 runs passed on the Nikon D40, its native-size photographic JPEG and the high-ISO Canon SX100 RAW, with and without straightening as documented. Seven of eight final study cases met the provisional draft p95 target. Both Release builds also passed `--highlights-shadows-check` at 1×, 1.25×, 1.5× and 2× display scaling. [Operator, visual qualification and measurements](highlights-shadows.md)

| Configuration | Result |
| --- | --- |
| Windows 11 x64, MSVC v142, Release | 220 tests passed |
| Windows 11 x86, MSVC v142, Release | 220 tests passed |
| Windows 11 x64, MSVC v142, Debug | 220 tests passed |
| Windows 11 x86, MSVC v142, Debug | 220 tests passed |
| Ubuntu 24.04 x64, GCC 13, Release | 221 tests passed |
| Ubuntu 24.04 x64, GCC 13, Debug | 221 tests passed |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and Qt 5.15.19 | 218 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

The initial complete matrix passed. After inspection of the draft color-conversion and fit paths, both Windows Release builds, Windows x64 Debug and Windows 7 were rebuilt or rerun for the final revision. Windows x86 Debug and both Ubuntu configurations had already tested that revision. All six final configurations and the final Windows 7 runtime checks passed. No dependency or platform configuration changes were required.

## Non-destructive Saturation and Vibrance v1

The independent Qt-free tests cover neutral replay, monochrome endpoints, ROMM luminance and chromatic direction, monotonic chroma response, signed/HDR samples, invalid inputs, and operation ordering. The Qt fixture `--saturation-vibrance-check` exercises keyboard and drag edits, native navigation, independent reset, save rollback, source-revision rejection, stale drafts, catalog reopen, variant copies, histogram, native export and edited-thumbnail equivalence. Schema 25 migration preserves the previous tonal recipe with new controls set to zero. The independent straightening reference also runs with both new controls nonneutral.

Use `--saturation-vibrance-study <source> <existing-output-directory> [--no-straightening]` in the Release lifecycle binary to repeat the photographic and performance study. [Model, qualification and measurements](saturation-vibrance.md)

| Configuration | Result |
| --- | --- |
| Windows 11 x64, MSVC v142, Release | 224 tests passed |
| Windows 11 x86, MSVC v142, Release | 224 tests passed |
| Windows 11 x64, MSVC v142, Debug | 224 tests passed |
| Windows 11 x86, MSVC v142, Debug | 224 tests passed |
| Ubuntu 24.04 x64, GCC 13, Release | 225 tests passed |
| Ubuntu 24.04 x64, GCC 13, Debug | 225 tests passed |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and Qt 5.15.19 | 222 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

All six build/test configurations and Windows 7 runtime checks passed. The initial Windows x64 build caught a missing include in the lifecycle fixture. The corrected build and test matrix used the established toolchains and dependencies.

## Before-and-After Comparison v1

The Qt lifecycle fixture `--comparison-check` uses a distinguishable asymmetric synthetic image and independently constructs the identity-tonal baseline while preserving crop, straightening and rotation. It compares both displayed images and actual physical-pixel paint samples, checks identity sharing and historical encoded replay, rejects temporary proxies and rejects obsolete Before work after leaving comparison. The existing managed ICC fixture also enters comparison during monitor-profile changes and exports the committed result while retaining its preview and histogram.

The initial 150% physical-pixel check exposed fractional rounding in the shared pane width. The corrected layout allocates widths in integer physical pixels before converting to widget coordinates. Both architectures passed the focused checks at 100%, 125%, 150% and 200%. The first performance pass also exposed repeated Before-region work during rapid pan. The final implementation reuses overlapping display pixels in both panes through the existing inspection worker.

Run `--comparison-study <source> <existing-output-directory>` with the Release Qt lifecycle executable for repeatable JPEG and native RAW comparison timings and screenshots. [Comparison semantics and measurements](comparison.md)

| Configuration | Final result |
| --- | --- |
| Windows 11 x64, MSVC v142, Release | 224 tests passed |
| Windows 11 x86, MSVC v142, Release | 224 tests passed |
| Windows 11 x64, MSVC v142, Debug | 224 tests passed |
| Windows 11 x86, MSVC v142, Debug | 224 tests passed |
| Ubuntu 24.04 x64, GCC 13, Release | 225 tests passed |
| Ubuntu 24.04 x64, GCC 13, Debug | 225 tests passed |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and Qt 5.15.19 | 222 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

All six configurations and Windows 7 runtime checks passed. The final Windows Release runs repeated the four display-scale checks, the real-file studies and the complete regression suites after the overlap-reuse correction. Windows 7 repeated its runtime qualification using the final tested x64 Release binaries. Both Debug configurations and both Ubuntu configurations tested the final implementation. Dependency pins and supported platforms are unchanged.

## Film-negative algorithm qualification

The five `FilmNegativeQualification.*` tests are test-only independent reference and invariant checks for film-base normalized linear inversion, density inversion, and regularized density inversion. They cover monotonically decreasing response in negative input, exact anchors, signed and extended values, invalid samples, base sensitivity, residual endpoint correction, and the failure of physical ratio equivalence after RGB channel mixing. The opt-in `--negative-probe`, `--negative-study`, and `--negative-synthetic` lifecycle commands exercise existing full-resolution JPEG and RAW source interpretation with bounded display preparation. [Parameters, fixture provenance, results and production proposal](film-negative-qualification.md)

| Configuration | Result |
| --- | --- |
| Windows 11 x64, MSVC v142, Release | 229 tests passed |
| Windows 11 x86, MSVC v142, Release | 229 tests passed |
| Windows 11 x64, MSVC v142, Debug | 229 tests passed |
| Windows 11 x86, MSVC v142, Debug | 228 tests passed in the concurrent suite, and the timed-out Qt lifecycle test passed on a serial retry |
| Ubuntu 24.04 x64, GCC 13, Release | 230 tests passed |
| Ubuntu 24.04 x64, GCC 13, Debug | 230 tests passed |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and Qt 5.15.19 | 227 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

The initial synthetic-fixture build needed explicit lambda captures for MSVC v142. After that correction both Release qualification studies passed. The concurrent Windows x86 Debug lifecycle test exceeded its established 220-second timeout while the large-catalog benchmark ran. All other tests passed. The same lifecycle binary passed the serial retry in approximately 130 seconds with the original timeout. No test timeouts or production behavior were changed. The five new numerical cases passed in every configuration, including the Windows 7 backend run. The final JPEG and synthetic RAW qualification PNGs were byte-identical across the two Windows architectures, and both large real RAW negatives were rejected on x86 by existing admission limits.

## Production Individual Film-Negative Processing v1

`FilmNegativeProduction.*` tests the pinned regularized density model against the independent reference over signed ramps and extreme endpoint spans, checks monochrome neutrality, invalid parameters and known synthetic RGB target recovery. Schema 25 migration preserves prior recipe values and introduces an empty disabled component. Library persistence tests exercise independent virtual copies, reset and catalog reopen. The `--negative-production-check` Qt regression also participates in CatalogLifecycle, covering numeric rectangle sampling in the actual dialog, Apply, Cancel, committed crop and rotation, histogram, native export, edited-thumbnail identity and stale source binding. The `--negative-production-study` command repeats the existing real-negative study inputs with production sampling and canonical rendering, times twelve reduced drafts, committed rendering and edited thumbnail generation, and verifies original digests. [Model, photographic evidence and performance](film-negative.md)

| Configuration | Result |
| --- | --- |
| Windows 11 x64, MSVC v142, Release | 233 tests passed |
| Windows 11 x86, MSVC v142, Release | 233 tests passed |
| Windows 11 x64, MSVC v142, Debug | 232 tests passed concurrently; lifecycle passed on a bounded serial retry in 209 seconds |
| Windows 11 x86, MSVC v142, Debug | 232 tests passed concurrently; focused production-negative Qt regression passed; lifecycle wrapper timed out on the bounded serial retry; identical lifecycle executable passed directly in 261.34 seconds |
| Ubuntu 24.04 x64, GCC 13, Release | 234 tests passed following an SSH transport retry |
| Ubuntu 24.04 x64, GCC 13, Debug | All 234 tests passed across recovered and resumed execution on the same build |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and Qt 5.15.19 | 231 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

The initial x64 and x86 Debug runs failed existing crop/straightening and batch metadata UI readiness checks respectively while other tests ran. With host CPU contention, subsequent Below Normal two-logical-CPU serial runs failed an existing sidecar Details readiness check and JPEG decode readiness check. Normal-priority two-CPU serial scheduling passed the x64 lifecycle without changing any test definitions. The x86 lifecycle exceeded its established 220-second wrapper deadline under the same cap. The focused negative Qt test passed separately, and direct offscreen execution of the identical complete lifecycle binary passed in 261.34 seconds. The prescribed wrapper's deadline remains unqualified under the restricted host workload. Neither Debug backend suite reported a failure, and the existing committed timeout remains unchanged.

The first Linux Release SSH connection was interrupted during compilation. The normal build and complete regression suite subsequently passed with a temporary extended SSH keepalive tolerance and two compiler jobs. Linux Debug compiled, ran tests 1–164 to CTest completion, and returned a successful GoogleTest result from test 165 before SSH disconnected. That guest log was recovered. Tests 166–234 passed in a resumed serial run, and the binary retrieval build reported `ninja: no work to do`. The recorded Windows 11 x64 Release binary digests were unchanged before deploying the existing Windows 7 guest test helper and matching Qt runtime; the redundant host re-test was stopped to conserve CPU. Dependency pins, source interpretations, canonical render semantics for existing recipes, and the two experimental RAW thumbnail renderers are preserved.

## Manual Film Roll Management v1

The roll-specific tests exercise schema 26 migration, cascading membership cleanup, empty and populated deletion, independent RAW/JPEG group Variants including negative conversion, catalog reopen, original-file digests, frame constraints, overlapping renumbering, conflict and stale-plan rejection, and rollback on an injected write failure. The scope tests cover frame order, pagination, rating, descriptive search, facet choices and incomplete metadata counts. The `--film-roll-check` Qt lifecycle fixture exercises actual numbering and confirmation dialogs, cancellation, conflict rejection, reverse selection-click order and refreshed frame ordering. It also participates in the complete CatalogLifecycle test. The existing 10,000-Photo query fixture additionally measures assigning and numbering a 36-frame roll, roll browsing, and descriptive search plus counts. No separate large catalog fixture is needed. [Manual film rolls](film-rolls.md)

| Configuration | Result |
| --- | --- |
| Windows 11 x64, MSVC v142, Release | 237 tests passed |
| Windows 11 x86, MSVC v142, Release | 237 tests passed |
| Windows 11 x64, MSVC v142, Debug | 236 CTest passes, lifecycle wrapper timed out at 220 seconds; identical lifecycle binary passed directly in 211.52 seconds |
| Windows 11 x86, MSVC v142, Debug | 237 tests passed |
| Ubuntu 24.04 x64, GCC 13, Release | 238 tests passed |
| Ubuntu 24.04 x64, GCC 13, Debug | 238 tests passed |
| Windows 7 SP1 x64, tested Windows 11 x64 Release binaries and Qt 5.15.19 | 235 backend tests, Qt offscreen smoke and lifecycle, and native Qt smoke passed |

The focused x64 Release database and Qt numbering checks passed before the matrix. All remaining host checks ran serially with two-logical-CPU affinity, and the local compiler job count remained two. The x64 Debug lifecycle initially exceeded its unchanged 220-second wrapper deadline under the restricted workload, then passed on direct offscreen execution of the same binary. The recorded x64 Release binary digests were matched before the Windows 7 deployment, and the matching guest runtime and test helper were used without a redundant host suite. The temporary SSH transport tolerance was retained for the guest runs and neither Ubuntu run required recovery. No CTest deadlines, supported platforms or dependency pins changed. The three Release roll performance measurements are in [Manual film rolls](film-rolls.md#performance-qualification).

## Copy/Paste and Batch Editing v1

`EditClipboardTests.*` covers independent committed snapshots, each ordinary adjustment and neutral replacement, historical compatibility rejection, negative-mode and endpoint compatibility, target film-base preservation, a same-size/same-timestamp source replacement, persistence on reopen, independent virtual copies, stale batch plans and rollback after a post-write source-state rejection. The Qt `--film-roll-check` fixture additionally exercises selecting a source Photo, reviewing and cancelling a paste, applying the copied snapshot after the source recipe changes, default-Variant targeting and requesting the edited thumbnail after paste. It participates in the complete CatalogLifecycle test. The existing `MetadataFilter.MeasuresIndexedQueryOnTenThousandPhotos` fixture measures 36- and 9,000-target review and transaction costs. [Clipboard semantics and measurements](edit-clipboard.md)

The approved standard validation retains all supported platforms. Ubuntu Release was selected for additional cross-platform source-state checks. Its configured SSH target timed out before compilation, and a separate key-only connection retry also timed out. No schema, dependency, renderer or cache semantic version changes are required. The initial x64 build completed on an intermediate revision and its test run was deliberately stopped when additional source-state safeguards and regression cases were ready. The final Windows runs used two compiler jobs and serial CTest. The earlier checks inherited a four-logical-CPU affinity mask. The remaining x86 work, including the Qt lifecycle process, was verified with the restored two-logical-CPU mask. No test deadlines were increased.

| Configuration | Final result |
| --- | --- |
| Windows 11 x64, MSVC v142, Release | 241/241 passed, 319.78 s total, 59.93 s lifecycle |
| Windows 11 x86, MSVC v142, Release | 241/241 passed, 378.00 s total, 85.89 s lifecycle |
| Ubuntu 24.04 x64, GCC 13, Release | Blocked before build by configured SSH connection timeout, including one retry |
| Windows Debug x64 and x86, Ubuntu Debug, Windows 7 SP1 | Deferred to milestone/release qualification under the standard policy |

The Windows Release standard suites passed in full. Ubuntu qualification for the new path is still outstanding. The full supported matrix remains mandatory for M3/M4 integration and release qualification.

## Batch JPEG Export v1

The opt-in Qt `--batch-export-check` fixture is also part of the full CatalogLifecycle test. It imports a 36-frame roll with 35 distinguishable JPEGs and a native Bayer DNG, exercises a source-bound color negative and combined crop, straightening and rotation, and compares every batch JPEG against the corresponding individual export byte-for-byte. It checks the pinned ICC, Unicode and reserved filename handling, original-path and planned case-equivalent collision protection, deterministic suffix allocation, changed recipes, same-size/timestamp source replacement, a destination occupied after review, a missing shared directory, late publication collision and staging cleanup, partial success and cancellation, unchanged original hashes and independent virtual copies. The actual Library command reviews and exports all 36 selected default Variants, with an event-loop heartbeat during the asynchronous worker.

The first focused build passed, but the Unicode fixture's narrow/native literals did not agree on MSVC v142. Explicit UTF-8 and Unicode literals corrected the fixture. The next focused runs passed the backend batch and byte comparisons but the offscreen directory chooser automation selected the catalog's parent instead of the intended temporary output. The review now accepts an editable destination and an optional Browse action, invalidating the previous plan on destination entry changes. The real review Apply button and all 36 GUI outputs passed the corrected focused run within the original test deadline. The subsequent final build adds known encoded-size checks and keeps individual export-request validation ordering intact.

`--batch-export-study <jpeg> <raw>` uses the documented Ektar negative and Nikon D40 RAW fixtures with representative saved edits, native-size export and individual-reference byte comparisons. `--batch-export-roll-study <directory>` uses an existing 36-JPEG fixture and applies representative ordinary tonal edits, numbering the selected Photos by filename order. It runs the actual batch executor on a sequential worker with a Qt event-loop heartbeat, checks all source digests, and measures per-item service times, total batch time and process working-set high water. [Batch export semantics and measurements](batch-export.md)

The approved standard validation uses serial Windows Release suites, two compiler jobs, and the two-logical-CPU affinity inherited from the starting validation process. No established test timeout is increased. Ubuntu Release is selected for targeted filesystem portability checks. The configured SSH target timed out on both the initial probe and the retry after the Windows suites. The platform-specific no-replace implementations are unchanged. Windows 7 SP1 and the Debug configurations remain required at milestone qualification.

| Configuration | Result |
| --- | --- |
| Windows 11 x64, MSVC v142, Release | 241/241 passed, 335.89 s total, 71.28 s lifecycle |
| Windows 11 x86, MSVC v142, Release | 241/241 passed, 343.40 s total, 83.85 s lifecycle |
| Ubuntu 24.04 x64, GCC 13, Release | Outstanding, configured SSH target timed out twice before build |
| Windows Debug x64/x86, Ubuntu Debug, Windows 7 SP1 | Deferred to mandatory milestone/release qualification |

The previous Copy/Paste and Batch Editing Ubuntu qualification remains outstanding as well. Both must be resolved before M3/M4 closure. The final Windows suites pass without regression failures or deadline extensions. The real and synthetic export study results are recorded in [Batch JPEG Export](batch-export.md#qualification-measurements).

## M3/M4 MVP integration and Alpha qualification

The opt-in `afterimage-mvp-qualification` executable exercises the real JPEG and Nikon D40 digital workflow, real color and monochrome negatives, the 36-frame JPEG film scan roll, actual film-negative dialog positive-image paint timing, source-bound recipe transfers, individual/batch export equivalence and source preservation. It requires local fixture and roll directories and a separate new output location. It is intentionally excluded from installable archives. The initial full established matrix was exercised serially with two compiler jobs and host two-logical-CPU affinity under the existing deadlines. The approved final Windows Debug reruns use a 450-second lifecycle child watchdog and a 485-second outer CTest deadline, retaining all internal checks, other test deadlines and resource settings.

| Configuration | Result |
| --- | --- |
| Windows 11 x64 Debug | Build passed, 241/241 CTest, 1413.55 s total, lifecycle 336.81 s |
| Windows 11 x64 Release | Build passed, 241/241 CTest, 370.58 s |
| Windows 11 x86 Debug | Build passed, 241/241 CTest, 1411.27 s total, lifecycle 337.21 s after the focused ICC readiness correction |
| Windows 11 x86 Release | Build passed, 241/241 CTest, 532.17 s |
| Ubuntu 24.04 GCC Debug | Build passed, 242/242 CTest, 447.14 s |
| Ubuntu 24.04 GCC Release | Build passed, 242/242 CTest, 312.33 s |
| Windows 7 SP1 x64 | 239 backend tests, complete lifecycle, Qt native and offscreen and extracted x64 package native startup passed |

The original Windows Debug suites both exceeded the 220-second lifecycle wrapper deadline, while identical direct lifecycle binaries passed in 263.46 s on x64 and 325.84 s on x86. The approved watchdog adjustment was limited to Windows Debug and both regenerated builds retained identical executable and LibRaw SHA-256 digests. CTest and its lifecycle children used normal priority, two logical CPUs and serial suites. The x64 full rerun passed. The first x86 full rerun reached a separate failure in the generic five-second wait for a color-managed source to become authoritative, with 240 tests passing and no wrapper timeout. A single isolated CTest rerun passed all lifecycle assertions in 388.46 s under the approved watchdog.

A focused test-only diagnostic then reproduced the ICC readiness failure with a correct request still running at five seconds. The same request became authoritative in 5845 ms, and the subsequent ICC workflow passed. The corrected fixture waits for asynchronous loader completion with a 10-second test synchronization bound, then asserts export authority, one source load and no premature authorization. The generic wait and all production and performance criteria retain their existing definitions. Three serial runs of `afterimage-qt-shell-test --icc-readiness-check -platform offscreen` passed both an idle-start case and an in-flight source-switch case, including a 7768 ms idle-start preparation. Only the lifecycle test executable was rebuilt, and the application, backend, Qt probe and LibRaw binaries remained byte-identical. The subsequent complete x86 Debug CTest suite passed 241/241 tests, including all ICC checks, using the same two-logical-CPU and two-job allocation and fixed lifecycle watchdogs.

The Ubuntu Debug and Release passes resolve the outstanding batch editing and batch export qualification. All three extracted Alpha packages passed the real workflow using their own Qt and LibRaw runtime. Final archive verification matched all recorded SHA-256 checksums, the existing qualified Release payloads and the common candidate build inputs. The other configurations retain their passing qualification evidence, and the final x86 Debug test-only correction closes the remaining matrix condition. See the [full qualification report](mvp-alpha-qualification.md) for the diagnostic evidence, measurements, precise admission limitations, artifact provenance and screenshots, and the [release notes](alpha-release-notes.md) for the manifest. Formal M3/M4 closure and prerelease publication were subsequently approved and completed.
## Non-destructive Undo/Redo v1

The five `EditHistoryTests.*` regressions cover exact committed recipes and historical version restoration, atomic multi-Variant writes and rollback, independent virtual copies, branch replacement, no-op/failed operations, session reopen, source-bound crop and negative provenance, same-size/same-timestamp source replacement, and the entry/byte limits. `EditClipboardTests.*` retain their previous transfer-specific validation. The existing 10,000-Photo fixture measures history preparation and restoration on a 36-member roll and a 9,000-target selection. The opt-in `afterimage-qt-shell-test --undo-redo-check -platform offscreen` exercises the actual history actions, native text undo, a continuous slider gesture, crop draft cancellation, preview authorization, redo branching and catalog reopen. The `--film-roll-check` fixture additionally verifies batch restore confirmation and cancellation, default-Variant targeting, independent copies and the edited-thumbnail change. These Qt checks participate in the full lifecycle.

The initial focused x64 Release build and all nine history/clipboard backend and both Qt interaction checks passed. The final Windows suites ran serially, with two logical CPUs and two compiler jobs. Ubuntu Release was built and selected for focused source-revision and transactional portability checks. The remaining configurations are deferred under standard validation, with the full matrix retained for milestone/release qualification. No test deadlines, dependency pins or version numbers changed.

| Configuration | Result |
| --- | --- |
| Windows 11 x64 Release | 246/246 passed, 284.17 s total, 69.97 s CatalogLifecycle |
| Windows 11 x86 Release | 246/246 passed, 483.42 s total, 94.93 s CatalogLifecycle |
| Ubuntu 24.04 GCC Release | Build passed; 9/9 focused backend, individual history and film roll Qt checks passed |
| Windows Debug x64/x86, Ubuntu Debug and Windows 7 SP1 | Deferred under standard validation |

No test retries or deadline failures occurred. The 36-target and 8,964 changed-target measurements and accounted history sizes are in [Undo/Redo v1](edit-history.md#performance-qualification). The feature uses the existing Variant storage and canonical rendering/cache paths without introducing persistent history, changing recipe/source semantics or modifying the Alpha packages.

## Non-destructive Sharpening v1 — algorithm qualification

The test-only `SharpeningQualification.*` checks separable rolling-row Gaussian sharpening against independent direct 2D convolution, exact identity, signed/HDR and tiny-image boundaries, threshold and noise response, halo limits, chromaticity reconstruction, complete-composition neighborhood mapping and cancellation. The opt-in `afterimage-qt-shell-test --sharpen-study` exercises verified real JPEG, RAW, B&W and color negatives, crop/straightening/rotation, native output ROI comparisons, and a procedural 24 MP memory/timing workload. The study does not change production rendering, persistent recipes or caches. The [qualification report](sharpening-qualification.md) defines the candidate, provenance, measured visual and numerical results, memory and remaining integration requirements.

| Configuration | Result |
| --- | --- |
| Windows 11 x64 Release | 251/251 passed, 426.45 s aggregate logged test duration, lifecycle 80.69 s; seven photographic studies and 24 MP synthetic workload passed |
| Windows 11 x86 Release | 251/251 passed, 403.89 s total, lifecycle 82.80 s; five admitted photographic studies and 24 MP synthetic workload passed; two larger RAW negative sources rejected by existing canonical memory admission |
| Ubuntu 24.04 GCC Release | Build passed; 5/5 focused tests and real D40 RAW smooth study passed |
| Windows Debug x64/x86, Ubuntu Debug and Windows 7 SP1 | Deferred under standard validation |

Windows suites ran serially with two logical CPUs and two compiler jobs. No test retries or deadline failures occurred. All 50 common photographic PNGs were byte-identical between the two Windows architectures and all four smooth D40 PNGs matched Ubuntu. Maximum independent synthetic working-channel error was 2.22e-16 approximately, and all admitted real smooth reference comparisons showed zero measurable error. All examined source digests matched the original fixtures. Both experimental RAW thumbnail renderers remain qualification-only and no new packages or version were produced.

## Production Non-destructive Sharpening v1

The [Sharpening v1 report](sharpening.md) records schema 28, versioned exact native-composition filtering, production/reference working-pixel and region checks, histogram, actual paint timings, bounded row memory, persisted controls, grouped edit transfer and Undo/Redo, individual/batch export equivalence, native source rejection and original-file preservation. The initial x64 compilation detected a Qt `slots` macro conflict in the shared operator; after renaming the local row-count variable, the focused suite passed all 40 tests and the focused Qt production check passed. The standard Windows suites then ran serially with the existing two logical CPU affinity and two compiler jobs, unchanged deadlines. All 254 tests passed on both architectures. The final x64 study-only rebuild included the explicit in-flight supersession measurement; it changed no production source or CTest assertion.

| Configuration | Result |
| --- | --- |
| Windows 11 x64 Release | 254/254 passed, 581.40 s total; CatalogLifecycle 103.22 s |
| Windows 11 x86 Release | 254/254 passed, 504.60 s total; CatalogLifecycle 133.60 s |

All twelve admitted real production native-pixel region PNGs matched the qualified full-composition outputs byte for byte. The seven x64 and five x86 paint studies each processed ten draft updates, cancellation, commit and fully covered native inspection with zero additional source-loader requests. Two larger RAW negative inputs hit the existing x86 admission boundary. Real-image p95 draft response missed the provisional 100 ms target; see the measured limitations rather than treating the asynchronous scheduling latency as a complete paint measurement. No test retries or deadline changes were required for the Windows suites. The full matrix remains required for release qualification.

Ubuntu GCC Release built and passed 40/40 focused numerical, migration, clipboard and history tests, the production sharpening/Comparison/negative Qt checks and the admitted real D40 production study. Its native region matched the Windows SHA-256, with complete inspection coverage and no additional source loading. Windows Debug x64/x86, Ubuntu Debug, full Ubuntu Release and Windows 7 SP1 remain deferred under standard validation. No runtime dependency or compatibility policy changes were introduced.

## Noise Reduction v1 algorithm qualification

This is a test-only phase. `NoiseQualification.*` exercises an independent direct 2D reference and guided rolling-row candidates, neutral and independent component behavior, signed/HDR working values, reflected tiny domains, synthetic noise and edge/texture metrics, combined sharpening neighborhood agreement and cancellation. The `--noise-study` harness compares native photographic patches and complete composition outputs, isolates operator/reader/sink time and measures bounded process memory and explicitly approximate reduced widget paint. See the [qualification report](noise-qualification.md) for source provenance, proposed mathematics, measurements, fidelity limitations and next-phase recommendation.

Initial focused compilation exposed MSVC C++17 issues involving local capture and nested templated lambdas; these were corrected within the test harness before the passing focused tests. The subsequent running-sum refinement passed all four focused tests. The Windows Release suites used serial execution, two logical CPUs, two compiler jobs and unchanged deadlines. Both full suites passed without test retry or deadline failure.

| Configuration | Result |
| --- | --- |
| Windows 11 x64 Release | 258/258 passed, 394.77 s total, CatalogLifecycle 111.33 s; eight real studies and 24 MP benchmark passed |
| Windows 11 x86 Release | 258/258 passed, 504.81 s total, CatalogLifecycle 142.93 s; six admitted real studies and 24 MP benchmark passed; two larger RAW negatives safely rejected |

The synthetic guided direct/rolling/reference comparison measured zero working-channel error at float precision on Windows. All 90 common cross-architecture PNGs matched byte for byte. An unsuccessful external corpus download was resolved by verifying the existing ISO 800 RAW fixture against its pinned digest. All original files retained their hashes. No production source, persistence, cache, version, dependency or deadline was changed.

Ubuntu GCC Release built and passed 10/10 targeted noise and sharpening tests plus the real D40 study. All fifteen comparison PNGs matched Windows, and native region/full output and the independently calculated working pixels matched. Other configurations are deferred under the standard validation policy. The measured performance and visual limitations support a separately reviewed spatial preview qualification before approving production noise reduction.

## Bounded spatial preview responsiveness qualification

The test-only `--spatial-check` and `--spatial-study` paths exercise verified native-region evaluation, a disposable bounded pre-spatial cache, cumulative guided-noise/sharpening neighborhoods, paired actual current-generation widget paints, pan, coalescing, cooperative cancellation and settled full-composition traversal. The synthetic reference comparison is also exercised in the catalog lifecycle. See the [qualification report](spatial-preview-qualification.md) for the architecture, measured results, ordinary-adjustment dependency analysis and scope limitations.

Windows x86 Release passed 258/258 tests (754.83 s total; lifecycle 148.20 s). Windows x64 Release initially passed 257/258 tests (542.84 s total), with the CatalogLifecycle wrapper timing out at the existing 220 s deadline. Its first isolated retry also timed out at 220.43 s. The preserved pre-qualification executable then passed the same wrapper in 130.73 s; the subsequent current executable passed the isolated CTest in 218.56 s. Both focused x64 runs passed 80 working-pixel comparisons at zero maximum error, and the x86 lifecycle passed the same checks. The results therefore include a recovered x64 test timeout and do not establish an unqualified first-pass Windows x64 suite or conclusively isolate the source of the timeout. No deadline was increased. The two initial x86 JPEG negative study invocations used an incorrect mode argument and were rerun with their documented fixture-specific modes; both passed. All eight x64 and six admitted x86 photographic studies passed with 540/540 identical paired images and 12/12 identical cross-architecture saved PNGs. Two larger RAW negatives were rejected by the unchanged x86 admission. All completed and explicitly rejected source hashes remained unchanged. The 100 ms p95 paint target was not met; qualification does not authorize production integration.

Ubuntu GCC Release built and passed 10/10 independent reference tests, the 80-region focused spatial check (zero maximum working-pixel error), and the real Nikon D40 study (60/60 paired identical images). Both saved PNGs matched the Windows hashes. Windows Debug x64/x86, Ubuntu Debug, full Ubuntu Release and Windows 7 SP1 are deferred under standard validation. No production source semantics, dependency, recipe, cache, admission policy or release version changed.

## Native-region interactive preview integration qualification

The opt-in Qt shell test commands `--native-check` and `--native-study` exercise production sharpening, progressive current-generation native paints and the production Fit loader. See [native preview integration qualification](native-preview-qualification.md) for commands, workloads, exact display comparisons, memory ownership and the integration decision. The ordinary lifecycle command does not execute the new studies. Use the existing Release watchdogs and two logical CPUs with two build jobs. Run the timed workloads and regression suites serially.

### Windows lifecycle investigation

The preserved x64 Release Qt shell executable from before this change had SHA-256 `7fc4fe19b889dc2e7ec6f96ed71d2d960979a577b4cb7ea63f27ad4a75f82e29`. Its isolated `AfterimageQt.CatalogLifecycle` CTest first failed at 87.60 s in the same-timestamp replacement thumbnail wait, then timed out on retry at 220.47 s. The earlier spatial check alone passed 80 comparisons with zero maximum error. On the new x64 binary, the complete suite passed **258/258** in 1,107.62 s, including lifecycle at 168.76 s. The same 220 s inner and 255 s outer deadlines and original assertions apply throughout.

The test-only argument dispatch adds no new region study to the default lifecycle. The previous executable already exhibited both short asynchronous wait failures and a wrapper deadline miss. The current suite recorded substantial host variability. The 10,000-Photo metadata fixture took 555.21 s and the metadata discovery benchmark took 176.09 s. A mid-run process observation during the former showed about 141 s of CPU time after 444 s elapsed. Waiting on I/O and scheduling can both contribute. This evidence does not establish a specific cause for earlier timeouts or reproduce a regression attributable to the new path. Keep the timeouts visible in future qualification.

Windows x86 Release passed **258/258** in 415.04 s, including lifecycle at 100.15 s. Its 10,000-Photo and discovery fixtures took 179.26 s and 62.95 s respectively. Both Windows Release suites passed on their first full runs with this change. Both focused runs passed 81 native comparisons, the interaction transitions and source-load checks. Four photographic studies per build compared JPEG, RAW, RAW with geometry and a converted color negative to complete canonical display frames. All 180 paired viewport requests completed with all 2,436 region checks passing. The additional eight rapid-change series also settled correctly. No original digests changed. The overall 100 ms p95 first-paint goal was missed.

Targeted Ubuntu 24.04.5 x64 GCC Release qualification on one vCPU passed all six `SharpeningQualification.*` tests and the focused native interaction check including all 81 exact display comparisons. The independent 2D kernel reference reported maximum absolute working-channel error of 2.22 × 10⁻¹⁶. The Nikon D40 study passed 36 complete viewport requests and 624 display rectangle checks at both sizes, plus the final rapid-change image. All 12 superseded workers stopped, with 1,285 obsolete output rows, maximum measured cancellation time of 2.32 ms and zero additional loads. Peak working set was 155.39 MiB. The fixture digest matched Windows and remained unchanged. Each architecture compares to its own canonical result. No cross-platform byte equality is inferred from a common file digest. Windows Debug, the full Ubuntu suites and Windows 7 SP1 remain deferred under standard validation. No persistence, dependency, release or platform contract changed.

## x64 platform transition

The full revised matrix comprises four native builds and Windows 7 SP1 x64 runtime qualification. The build system rejects a non-x64 target before populating dependencies. DevTools selects only x64 configurations, checks the MSVC v142 host and x64 target components, and validates Debug and Release Qt files for the selected architecture. The joint Microsoft installer component ID, Program Files (x86) location, Win32 platform/API spellings, Linux x86_64 identifiers and PE classification of obsolete binaries retain their original meanings. There are no tracked CMake preset or CI matrix files to migrate.

### Repeatable checks

1. Use the existing two-CPU affinity and serial CTest with unchanged timeouts. Check the Windows tools with the old QtX86 property omitted in memory. Verify that build, test, Qt provisioning and package selections reject retired Windows configurations. Leave installed software and archived build trees intact.
2. Build Windows x64 Release and Debug. Run the targeted schema, sharpening and offscreen checks plus both complete suites. Packaging exercises the Release suite. Check the manifest and x64 runtime contents of the local verification ZIP.
3. Exercise the Windows 7 SP1 runtime using the identical tested x64 Release test binaries, Qt libraries, plugins and LibRaw. Run all backend cases, the offscreen probe, the Qt lifecycle and the native Windows probe via the configured SSH target.
4. Build Ubuntu x64 GCC Debug and Release, run both suites and check packaging. Check bundled ELF architecture, application dependencies, licenses and quick-start. Keep the guests separate and inspect resource constraints on failure.
5. Use copies of legacy Alpha catalogs when available. Compare Photo, Asset, Variant, crop, negative, roll and membership data before and after opening with the current x64 application. Confirm that earlier recipes acquire neutral defaults under existing migrations. Keep historical releases and original catalogs untouched.

The [adaptive memory policy review](adaptive-memory-review.md) has analytical scenarios only. No dynamic memory policy is under test.

### Windows and existing catalog evidence

The x64 MSVC v142 Release build passed the 31 focused sharpening, catalog schema and Qt startup checks. The full Windows 11 Debug suite passed 258/258 in 960.04 s with the lifecycle at 193.18 s. The Windows 11 Release suite passed 258/258 in 539.98 s with the lifecycle at 117.33 s through the packaging path. Both ran serially on two logical CPUs with up to two build jobs. Neither needed a test retry or an increased deadline.

An isolated x64 probe linked against the current Release libraries opened copies of the archived package-x86 digital and film qualification databases through `LibrarySession::open`. The existing schema 27 → 28 migration added neutral sharpening. A second open matched every Variant key, source interpretation and recipe. A row comparison of all original columns found unchanged data across 42 Photos, 42 Assets, 44 Variants (including three active negatives), two rolls and 38 memberships. All 20 original Variant columns agreed and foreign-key checks returned no violations. Original database hashes stayed unchanged. An older standalone SQLite utility could not read STRICT tables during inspection. The row audit used SQLite 3.49.1 read-only after the application performed migration with its pinned SQLite.

The local setup check passed without a QtX86 setting. The four build and recovery choices were x64 only. Build, test, package and Qt commands rejected obsolete Windows x86 targets. The local Windows verification ZIP passed the required contents checks. All 17 executable and DLL files checked as x64, the application hash matched the tested build, and the extracted executable reported the expected version offscreen without the SDK on PATH. The three Qt libraries and three plugins matched the previously qualified Windows x64 runtime. The Windows 7 staging step used the packaging suite's tested binaries with hashes checked across the two stages.

Windows 7 SP1 x64 (6.1.7601) ran the same verified Windows 11 x64 Release backend, Qt executables, LibRaw, Qt DLLs and plugins. The configured SSH target passed all 256 backend tests in 199.674 s, the offscreen Qt 5.15.19 probe, the catalog lifecycle and the native Windows Qt 5.15.19 probe. The host checked binary hashes before and after the guest run. The guest reported 2,096,632 KiB of usable physical memory and a spot check during the Qt test showed 298,096 KiB free. This is a point observation only.

### Ubuntu and local packaging checks

Ubuntu 24.04.5 LTS x64 used GCC 13.3.0 and Qt 5.15.19. Release passed 259/259 in 428.98 s with the lifecycle at 97.46 s. The additional Linux case checks subsecond timestamp overflow. The Ubuntu verification ZIP passed ELF64 x86-64 checks. All seven Qt runtime files checked against the archived Alpha matched. The extracted ZIP and program matched their hashes. The application launched offscreen with SDK paths unset, and Qt and LibRaw resolved inside the extraction directory.

An initial SSH readiness probe retried because the optional root cgroup counter was unavailable. The connection worked, so monitoring continued using `/proc/vmstat`, pressure data and `free`. The local post-package audit initially expected the 258 Windows cases and reported failure after the successful Ubuntu suite and package. Checking the original log against the actual 259-case Linux inventory passed. These were harness issues. No functional assertion, deadline or CTest result changed.

Ubuntu Debug built successfully. The full serial run passed 258/259 in 1,003.83 s. The 10,000-Photo filter fixture passed in 627.84 s. `AfterimageQt.CatalogLifecycle` exceeded its unchanged 220 s inner deadline at 220.09 s. A guest sample during that test showed 967 MiB available and zero OOM kills. This sample does not establish the cause of the timeout.

An isolated CTest retry failed at the same deadline in 220.33 s. The unchanged Debug executable (SHA-256 `713a95a719104e7d00ce21302bd9b631f499bc94c55f32f728bd9f54e99f1fbb`) then ran directly with `-platform offscreen` in the same build directory. All assertions passed in 255.61 s. The process used 223.80 s user and 14.30 s system CPU, peaked at 316,400 KiB resident and recorded zero major page faults. The CPU time alone exceeded the inner deadline on this one-vCPU guest. These observations point to a runtime constraint, with no evidence of an out-of-memory failure. They do not identify the cost of each workflow.

**Ubuntu Debug remains unqualified.** The diagnostic run cannot replace the required wrapper pass. For review, time the separate workflows in `tests/frontend/catalog_lifecycle_test.cpp` and identify redundant fixture setup. If needed, propose isolating self-contained cases such as maximum-size export from the stateful catalog sequence, preserving every assertion and evaluating aggregate cost explicitly. Keep the current gate until a change is approved. No test was split or deadline extended here.

The Ubuntu guest reported 1,914 MiB usable with one virtual CPU and about 918 MiB of swap in use before compilation. Both builds therefore used a single compiler job. During the final part of Debug compilation, 41 observations at eight-second intervals recorded a minimum MemAvailable of 372,880 KiB and a maximum sampled compiler RSS of 741,168 KiB. These are sample extrema across that interval. The kernel OOM-kill counter stayed at zero. Existing compiler warnings included aggregate initialization, range-loop copies and test control-flow style. No VM allocation, host setting, dependency version, assertion or test timeout was changed.

A final incremental Windows x64 Release build through the capped job helper required no compilation. All 11 application, test, library and plugin hashes still matched the Windows 7 qualification set. Both guests were suspended after use.

Both local smoke packages used the unchanged working-tree VERSION and were isolated under ignored `out/x64-transition/verification-only`. They are not release artifacts. The three original Alpha ZIPs still matched the published checksum manifest and `v0.1.0-alpha.1` still resolved to `10bf1fa5b2ac08a1b6d1284ebe885b9211c37321`.

## Ubuntu Debug lifecycle follow-up

Both builds use the [same runner](../tests/frontend/run_offscreen_test.cmake) to start the complete offscreen process. Only Windows adjusts the SDK search path. The inner watchdog terminates that child and the outer CTest watchdog covers the runner and error reporting. Neither measures one user interaction. [CTest configuration](../CMakeLists.txt) now gives **both Debug builds** 450 s inside and 485 s outside. Both Release builds retain 220/255 s, the probe retains 20/30 s and no application behavior, readiness check, functional assertion or performance requirement changed. This supersedes the Ubuntu Debug qualification status above while preserving both recorded failures and the direct diagnostic.

The Ubuntu Debug test file generated for this run contained 450 and 485 s. Ubuntu 24.04.5 x64 GCC 13.3.0 Debug passed 259/259 on the first full serial rerun in 1,001.93 s. The lifecycle completed in 197.77 s, also below the old threshold on this occasion. The 10,000-Photo catalog test took 595.62 s. These observations show variability and establish no performance improvement. The guest retained its single CPU, one compiler job and 2 GB allocation. The kernel recorded zero OOM kills. This completes the five-configuration x64 platform transition, carrying forward the Windows 11 x64 Debug and Release, Windows 7 SP1 x64 runtime and Ubuntu x64 Release results above. Their effective deadlines and binaries were unaffected by this correction. The adaptive qualification harness was added separately after this run was staged.

**Separate test-maintenance opportunity.** If the combined lifecycle becomes difficult to diagnose, time individual workflows before considering extraction of self-contained fixtures such as maximum-size export. Preserve the stateful sequence and coverage. No test restructuring was performed.

## Adaptive memory observation and admission qualification

The [study and command guide](adaptive-memory-qualification.md) covers the real OS adapters, memory-only simulations, live patch comparisons, startup and overload experiment. Only the test executables link the observation and admission code. No package was created.

- **Ubuntu 24.04.5 x64 GCC 13.3.0 Release.** Built with one job on the existing single-vCPU guest. A first focused run during compilation passed 14/15. One test incorrectly expected immediate credit for a larger plan after startup. It now verifies refusal before the existing three-observation rule and asserts both concurrent fills after growth. A compiler warning in a test conditional was addressed with braces. The final run passed 15/15, 81/81 independent native display comparisons and the synthetic viewport study. The guest reported unified cgroup v2 and heuristic overcommit. A compilation sample showed 368 MiB available, compiler RSS 679,596 KiB and transient memory stalls. No kernel OOM kills occurred. The Release lifecycle still generated 220/255 s deadlines.
- **Windows 11 x64 MSVC v142 Release.** Passed 21/21 focused memory and sharpening tests, 81/81 native display comparisons, synthetic and Nikon D40 studies. The complete serial run passed 272/273 in 585.93 s. The Qt lifecycle hit its original Release watchdog at 220.46 s. The identical test passed in 97.98 s on its first isolated serial CTest retry under the same 220/255 s deadlines and two-logical-CPU cap. Every case passed across the two runs. The first run remains a deadline failure. This timing variation does not establish its cause. Relative to the transition hashes, only the two test executables changed among the 11 checked files.
- **Windows 7 SP1 x64.** Ran the 15 memory cases only through the developer tools' SSH staging and cleanup path with a targeted GoogleTest filter. All passed using the tested Windows 11 Release backend binary. The live observer read 89,378,816 available physical bytes and 2,392,449,024 bytes of process and system commit headroom. The safety margin ruled out optional growth. Checked hashes before and after guest execution. Both VMs remained at their original 2 GB, ran separately and were suspended after use. VMware reported zero running VMs.

The existing native checks on both development platforms recorded 11 cancellations, no accepted stale results and no reloads. The three live studies verified 1,713 display patches against their corresponding full compositions. This is an exact-output qualification of evaluator work. It does not measure current-parameter GUI presentation. The full platform-transition record above remains separate from these standard validation and targeted platform checks.

## Production native-region preview v1

[Implementation](native-preview.md) · [Memory accounting](native-preview-memory.md) · [Acceptance, widget measurements and reproduction](native-preview-results.md)

Standard validation plus targeted platform checks. Two host logical CPUs, at most two compiler jobs, serial tests. The 2 GB guests ran separately with one Ubuntu compiler job. All watchdogs, readiness checks and photographic assertions remained in force.

### Windows 11 x64 Release

- During development the focused backend set passed 23/23 (7 memory-budget, 10 admission and 6 sharpening cases). The native check passed 25 production evaluator and 104 existing exact display comparisons. The sharpening production check passed. Fresh Qt processes passed the production interaction check at DPR 1, 1.25, 1.5 and 2. The real study ran all six workload combinations. Short reverse pans revealed unnecessary refills. After retaining eligible overlap and narrowing missing rectangles, the focused tests, four scales and all six workloads passed again.
- The first complete run passed 274/275 in 1,233.09 s. The catalog lifecycle watchdog stopped the remaining test after 223.21 s. An isolated retry of the same build failed in 201.22 s on “Returning to a cached inspection region rendered it again.” Releasing the ordinary unsharpened monitor buffer on return to Fit had defeated existing inspection reuse. The retry exposed a specific regression. It does not establish the cause of the initial timeout.
- Restored the ordinary Fit round trip while keeping progressive cancellation. Rebuilt and passed navigation geometry, the native evaluator/display check and the production interaction check at DPR 1. The complete rebuilt suite passed **275/275 in 938.29 s**, including lifecycle in 162.09 s. The paired sharpening measurements precede that final unsharpened-only correction.

### Targeted compatibility

- **Windows 7 SP1 x64 Release** passed all 17 memory and admission cases, the Qt probe, navigation geometry, native checks and the production interaction check using the hash-verified Windows 11 binaries. Live available memory was 156,680,192 bytes, below the optional safety reserve. Cold entry retained zero bytes. All nine patches used exact direct evaluation and covered 251,075 pixels in 1,003.77 ms with first centre paint at 172.27 ms and zero extra loads. The synthetic process peaked at 89,513,984 working-set bytes. Pressure and allocation failure checks passed.
- **Ubuntu x64 GCC Release** built with GCC 13.3.0 and passed the 23 focused backend cases, navigation geometry, 25 production and 104 existing native display comparisons, sharpening and the production interaction check. The live unified cgroup v2 observation was valid. The synthetic process peaked at 96,174,080 bytes. The guest used swap and its OOM-kill counter remained zero.
- **Windows 11 x64 Debug** passed 23/23 focused cases, the same 129 display comparisons, sharpening and the production interaction check at DPR 1, including stalled delivery, cancellation and closing with outstanding work. Synthetic peak was 116,289,536 bytes.

All three targeted configurations passed on the first run. The native interaction checks on each reported 11 cancellations, zero stale results and zero reloads. Windows Debug and Ubuntu Release coverage was focused. Ubuntu Debug and full suites beyond Windows 11 Release were deferred under standard validation.

## Production Noise Reduction v1

See the [operator and developer walkthrough](noise-reduction.md), [region and admission arithmetic](noise-region.md) and [photographic, numerical and widget evidence](noise-results.md). Standard validation used two logical CPUs on the Windows host, at most two compiler jobs and serial tests. The two existing 2 GB guests ran separately. Ubuntu used one compiler job. No test deadline, performance assertion or photographic admission limit changed.

### Initial findings and retries

- MSVC rejected a new test variable named `small` because of a Windows header macro. Renaming it `resizedBatch` fixed the build. The focused Release run passed 69/69 backend cases.
- The first focused native evaluator run failed the new spatial-only reuse assertion. The identical binary passed the immediate isolated retry. The test had run two synchronous full-image oracles inside the retention interval without servicing the memory observer. This could expire the observation, although the initial cause was not proved. Both reference renders now finish before opening that interval. The rebuilt test passed the original hit assertion and every exact comparison. The production observation lifetime and recovery policy are unchanged.
- The Windows 7 launch preflight initially counted only 18 passes because it expected a single space before CTest numbers. Matching CTest padding found the three additional two-digit NoiseProduction results. This happened on the host before starting the guest. The runtime check required all 21 passes and unchanged hashes.

### Final evidence

| Platform | Executed coverage | Result |
|---|---|---|
| Windows 11 x64 Release, MSVC v142 | Rebuilt 69 focused backend tests, native and sharpening checks, both production interaction workflows, six photographic studies, matched widget runs and the complete serial CTest suite | **282/282** on the first complete run in 445.48 s. Catalog lifecycle passed in 61.37 s. |
| Windows 11 x64 Debug, MSVC v142 | Memory and ownership, production noise, sharpening, history and clipboard, native evaluator, sharpening widget and both production workflows | **39/39** focused backend tests and all targeted Qt checks passed. Combined synthetic process peak 122,003,456 bytes. |
| Ubuntu x64 Release, GCC 13.3.0 | Both noise suites, sharpening, memory, schema migrations, clipboard, history and historical replay, navigation geometry, native evaluator, sharpening widget and both production workflows | **69/69** focused backend tests and all targeted Qt checks passed. Combined synthetic process peak 116,326,400 bytes. Swap used, OOM-kill count remained zero. |
| Windows 7 SP1 x64 Release | Same tested Windows 11 binaries and Qt runtime checked by SHA-256, three production noise, seven memory and eleven admission tests, Qt startup probe, navigation geometry, native evaluator and combined production workflow | **21/21** and all targeted Qt checks passed. Combined synthetic process peak 96,194,560 bytes. |

All four configurations passed 56 production and 104 prior exact display comparisons. Each native interaction check reported eleven cancellations, zero stale results and zero reloads. The two production workflows are `--production-native-check` and `--production-native-check noise`. The combined run exercises the geometry fixture, isolated gesture, undo and redo, histogram, thumbnails, stale work, comparison, monitor changes, catalog switch and teardown. An intentional four-patch mailbox stall overlapped native and resized export. Individual and batch output hashes matched at both sizes and the resized JPEG retained the native ICC with a 311-pixel long edge.

Windows 7 reported 613,400,576 available physical bytes in the live observation. The first combined native view painted all 251,075 pixels in 1,918 ms with 8,937,144 bytes charged. Under **injected** optional allocation failure, nine uncached patches retained zero optional bytes and painted the same area in 969 ms. These single timings exercise correctness, not relative speed. No deliberate OS exhaustion was used.

The targeted Debug and guest checks passed on their first test runs. GCC emitted non-fatal warnings including a suggested explicit brace around a Google Test assertion in the new isolation check. The full Ubuntu suites, remaining Debug coverage and broader Windows 7 workflows are deferred to milestone or release validation. These results do not qualify a distributable.
