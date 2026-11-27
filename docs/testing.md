# Testing

Build with `DARKROOM_BUILD_TESTS=ON` and run CTest from the build tree:

```sh
cd out/build/your-configuration
ctest --output-on-failure
```

The suite includes GoogleTest cases for the backend and CPU exposure renderer, plus two Qt offscreen tests. `DarkroomQt.OffscreenSmoke` checks the loaded Qt runtime. `DarkroomQt.CatalogLifecycle` runs catalog and image workflows using temporary files. It checks a fixed legacy RAW render, preview updates during a blocked SQLite write, source revisions, export orientation and ICC, and staged publication failures. A 32-million-pixel JPEG exercises native-size export at the supported pixel limit on both Windows architectures.

To test the backend without a Qt SDK, configure a separate Ninja build directory with `-DDARKROOM_BUILD_DESKTOP=OFF`. The CPU exposure tests run in this configuration. Use the default desktop configuration for the Qt and LibRaw checks below.

The histogram tests cover bin boundaries, separate range and non-finite counts, per-channel totals, and deterministic exposure measurements. The offscreen lifecycle checks histogram updates and reset, clears stale results on catalog switches, and verifies that legacy analysis preserves the encoded image.

The rendered-RGB white-balance checks cover exact identity, independent gains, neutral-target correction, headroom, schema migration and persistence, RAW rendition parity, and the white-balanced preview and histogram after repeated edits. The offscreen lifecycle compares preview and JPEG output and verifies export rejection after a source replacement with the same timestamp.

The master point curve checks cover exact identity, knots and tangents, shape preservation, bounded extrapolation, malformed points, and saved recipe replay. The offscreen lifecycle checks repeated edits, high-precision post-curve bins and highlight counts, compatibility with white-balance edits, and preview-to-JPEG parity.

The edit-variant tests cover exact recipe migration, rollback of a failed migration or default creation, protection of the default identity, independent copies, shared assets, and reopen behavior. The offscreen lifecycle verifies export after selecting and previewing each variant and checks stale previews after a switch, a recipe change, or a source revision change.

The RAW-native tests exercise independently persisted source versions and modes, the legacy companion-first resolver and fixed legacy pixel, two Bayer arrangements, per-site black subtraction, white levels, as-shot and daylight balance, orientation, signed ROMM conversion, full-resolution histogram headroom, malformed calibration, and size budgets. The offscreen lifecycle also exercises temporary proxies, explicit companion and embedded fallback export, embedded thumbnails, repeated edit rendering, stale source rejection, native JPEG parity, and original-file preservation. The optional CC0 corpus and demosaic comparison command are documented in [RAW support](raw-support.md).

Use these configurations when validating platform-sensitive changes:

| Host | Configurations |
| --- | --- |
| Windows 11 | x86 Debug, x86 Release, x64 Debug, x64 Release |
| Ubuntu x64 | Debug, Release |
| Windows 7 SP1 x64 | Execute the tested Windows 11 x64 Release build |

Run Windows 11 tests before a Windows 7 VM check. Copy the same executables, Qt and LibRaw runtimes, and plugins into an isolated staging directory. Exercise both Qt offscreen checks and the native Qt probe. The VM needs its runtime prerequisites, not a compiler.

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
