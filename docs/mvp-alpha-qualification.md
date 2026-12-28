# MVP integration and Alpha qualification

Candidate designation: **Afterimage 0.1.0-alpha.1 — MVP Preview**. The approved milestone scope is in [the roadmap](roadmap.md). The [quick-start guide](alpha-quick-start.md) accompanies the distributable packages. A release and formal closure require explicit review.

## Integrated workflow

`afterimage-mvp-qualification` is a standalone, opt-in Qt qualification executable. It takes a directory containing `digital.jpg`, `camera.nef`, `ektar-strip.jpg`, `double-x.jpg`, `superia.arw` and `bw.nef`, a directory containing the existing 36 JPEG scans, and a new output directory. It uses actual LibrarySession, Darkroom controls, the film sampling dialog, the individual canonical export and the batch-export executor. It writes catalogs, exports and screenshots to the output directory. The fixtures are kept outside distribution archives. The digital JPEG is the NASA image and the camera RAW is the Nikon D40 fixture from earlier qualification. The negative images and source provenance are documented in [film-negative qualification](film-negative-qualification.md) and [production negative conversion](film-negative.md).

The first Windows x64 Release integrated run at candidate commit `10bf1fa` passed. A real Nikon D40 native render with white balance, exposure, Highlights/Shadows, curve, saturation/vibrance, crop, 2.5-degree straightening and quarter-turn rotation produced a composition of 1802×2734 pixels. Its committed histogram included exactly that area. The run exercised aligned comparison, full-resolution inspection, the actual individual export dialog and independent virtual copy. Both recipes survived reopening. Batch and individual RAW JPEG bytes agreed, and the same-size/same-timestamp JPEG replacement was rejected before export. The original JPEG, RAW and sidecar digests remained unchanged.

All four real negative inputs were admitted and manually sampled through the film-negative dialog on this x64 run. The independently sampled target retained its film-base binding during endpoint transfer. Reopened color and monochrome conversions exported byte-identically in individual and batch paths. The real 36-frame roll was numbered, batch-edited, reopened and exported at a maximum edge of 1280 pixels. Individual exports of frames 1, 18 and 36 agreed byte-for-byte. A late destination collision preserved the occupied file, the next export succeeded, and cancellation prevented the third publication. Original hashes and the roll's Photo membership were preserved.

## Negative conversion interactive paint

The opt-in harness timestamps GUI sample and endpoint changes before invoking the actual controls. An event filter observes the next paint of a newly generated positive image, then records elapsed time during the following event-loop turn. This measures an upper bound on widget paint delivery, excluding compositor scan-out. The 12 alternating endpoint changes per fixture are intentionally sequential, with each waiting for a new paint. The p95 is the nearest-rank observation and therefore equals the maximum for this sample count. The existing 100 ms draft target is unchanged.

| Windows x64 Release fixture | First sample paint (ms) | Median (ms) | p95 / max (ms) |
| --- | ---: | ---: | ---: |
| Ektar JPEG | 119.0 | 134.3 | 153.8 |
| Double-X JPEG | 116.5 | 102.6 | 107.5 |
| Superia ARW | 111.9 | 76.3 | 90.5 |
| B&W NEF | 112.4 | 86.8 | 116.6 |

| Ubuntu x64 Release fixture (extracted package) | First sample paint (ms) | Median (ms) | p95 / max (ms) |
| --- | ---: | ---: | ---: |
| Ektar JPEG | 149.9 | 104.7 | 113.6 |
| Double-X JPEG | 171.4 | 128.1 | 161.5 |
| Superia ARW | 92.4 | 84.7 | 110.5 |
| B&W NEF | 407.9 | 134.9 | 336.9 |

These measurements were taken with two-logical-CPU host affinity, the existing Qt offscreen platform, and no other regression run. They qualify the event-loop paint path rather than physical display scan-out. The 100 ms target remains missed on three of four x64 fixtures.

| Windows x64 Release fixture (extracted package repeat) | First sample paint (ms) | Median (ms) | p95 / max (ms) |
| --- | ---: | ---: | ---: |
| Ektar JPEG | 153.5 | 137.3 | 190.3 |
| Double-X JPEG | 138.6 | 127.4 | 153.3 |
| Superia ARW | 117.1 | 96.8 | 116.2 |
| B&W NEF | 87.5 | 83.3 | 91.1 |

| Windows x86 Release fixture (extracted package) | First sample paint (ms) | Median (ms) | p95 / max (ms) |
| --- | ---: | ---: | ---: |
| Ektar JPEG | 379.0 | 253.7 | 829.4 |
| Double-X JPEG | 180.0 | 201.8 | 288.1 |
| Superia ARW | TooLarge | — | — |
| B&W NEF | TooLarge | — | — |

The x86 rejection is the existing proactive canonical source admission limit for these particular RAWs. The real Nikon D40 native digital workflow and both real JPEG negative conversions were admitted. The x86 endpoint transfer exercised a monochrome virtual copy of the real Ektar scan with separately sampled base, retaining its binding on transfer from Double-X. The 36 source scans in the separate roll workload are already-developed JPEG scans; its ordinary batch tonal transfer and numbering/export complement the independently sampled negative transfer on the smaller negative roll. The 36-frame workload is not a 36-negative conversion qualification. The full synthetic lifecycle also checks all 36 individual/batch outputs, negative endpoint preservation, stale plans, transactional rollback and cancellation. The actual interactive paint results confirm the existing responsiveness limitation, particularly on x86.

## Compatibility and packages

Ubuntu GCC Debug passed 242/242 tests (447.14 s, full CatalogLifecycle 105.75 s) using the existing test deadlines. Ubuntu GCC Release passed 242/242 (312.33 s, lifecycle 62.84 s), including the previously outstanding Copy/Paste/Batch Editing and Batch JPEG Export paths. Both builds ran with the configured Ubuntu 24.04.5 x64 VM's single virtual CPU, 2 GiB allocation and two compiler jobs. No timeout changed.

The Ubuntu Alpha archive `afterimage-0.1.0-alpha.1-Linux-x64-Release-20261228-161811-e58c113f.zip` has SHA-256 `b8b40f3488f6a51c9b5a0bc2ca468d4944c8e3cc53887c0aafbd6e41165ddc5c`. Extraction into a separate directory, clean-environment launcher `--version` and a three-second app smoke passed. `ldd` resolved Qt Core, Gui, Widgets and LibRaw to the extracted package itself, with all OS dependencies present. A separate copy of the qualification executable, excluded from the ZIP, ran the complete integrated workflow with the extracted libraries and plugins. It passed all four real negative exports, 36 roll exports, stale and partial publication checks, independent RAW edits and original-file hash checks. The packaged application binary SHA-256 is `26bd9f363104403b5bee6ebab34ffc635e91e5ac93ba5937643500c886796d68` and the LibRaw library SHA-256 is `53f7d7961a252e965dd2600d04fe659f600598a4b67b3d3e9cfc3c057c323825`.

Windows x64 Release passed 241/241 tests (370.58 s, lifecycle 83.19 s). Windows x86 Release passed 241/241 (532.17 s, lifecycle 93.75 s). Both passed with the existing deadlines. The x64 and x86 packages were extracted to independent directories, checked against the corresponding tested application/LibRaw binaries, and invoked with a minimal OS-only PATH augmented by the package directory. Both reported `Afterimage 0.1.0-alpha.1` and remained running for three-second startup smoke checks. The separate qualification executable used the packaged DLLs/plugins and completed the real digital and film workflows on each architecture.

The initial Windows x64 Debug build passed 240/241 CTest tests (1249.88 s total). The only failure was the existing 220-second CatalogLifecycle wrapper deadline (220.30 s), with no assertion failure reported. A separate direct execution of the identical lifecycle binary with two-logical-CPU affinity returned zero in 263.46 s, including the full batch export, film-roll, batch editing, crop, tonal and metadata fixtures. This direct run supplies functional evidence while the initial CTest suite recorded a failure.

The initial Windows x86 Debug build passed 240/241 (1452.70 s total). Its CatalogLifecycle wrapper failed at 220.20 s. The identical direct offscreen lifecycle binary returned zero in 325.84 s, without changing test code or deadline. The 10,000-Photo fixtures took 589.34 s (x64 Debug) and 864.08 s (x86 Debug), reflecting the cost of the full qualification workload under the two-logical-CPU cap. Both original wrapper failures remain part of the qualification record.

### Approved Windows Debug watchdog qualification

The existing 220-second limit is a test-runner watchdog. `AfterimageQt.CatalogLifecycle` passes it to `tests/frontend/run_offscreen_test.cmake`, where CMake's `execute_process(TIMEOUT ...)` stops the offscreen child if the entire integrated test exceeds the deadline. The outer CTest timeout of 255 seconds gives that runner time to report a failure. Commit `5d9d9be` increased the earlier 150-second child watchdog during the edited-thumbnail lifecycle expansion. The test registration and runner establish no performance acceptance criterion for the aggregate suite duration.

The approved final qualification uses a 450-second child watchdog and 485-second outer CTest deadline for Windows Debug. Windows Release and both Ubuntu configurations retain 220/255 seconds, and the offscreen smoke retains 20/30 seconds. The lifecycle fixture, its functional assertions, internal timing limits and photographic performance targets are identical to the original qualified baseline. The 450-second watchdog remains the fixed bound for the final Debug reruns.

Both complete Windows Debug suites were run serially through the configured DevTools workflow on Windows 11 with MSVC v142 and Qt 5.15.19. The qualification process, CTest and both lifecycle child processes were observed at normal priority with affinity mask `0x3` (two logical CPUs). CTest concurrency was one and the configured compiler job count was two. Ninja regenerated both Debug test registrations and reported no compilation work. SHA-256 of `afterimage.exe`, `afterimage-tests.exe`, `afterimage-qt-probe.exe`, `afterimage-qt-shell-test.exe` and `afterimage-libraw.dll` matched before and after regeneration in both configurations. The initial x64 regeneration invocation's diagnostic log pipeline stopped on a dependency CMake warning; the corrected capture completed the build check before either final suite ran.

| Windows Debug configuration | Complete CTest result | Total (s) | 10,000-Photo benchmark (s) | CatalogLifecycle (s) |
| --- | --- | ---: | ---: | ---: |
| x64 | 241/241 passed, exit 0 | 1413.55 | 631.11 | 336.81 |
| x86 | 240/241 passed, exit 8 | 1454.17 | 759.39 | 325.34 (failed) |

The x64 watchdog qualification passed. The x86 lifecycle child returned exit code 1 before the approved watchdog expired. `checkColorManagement` in `tests/frontend/catalog_lifecycle_test.cpp` reported `The ICC source did not become authoritative.` After opening the synthetic color-managed catalog with an embedded linear ROMM profile, the existing `waitFor` helper waits up to 5000 ms for the export button to become enabled, which requires an authoritative preview matching the committed edit. Its readiness assertion failed before the subsequent working-pixel, histogram, display-profile and export checks. The log does not establish whether preview readiness was delayed or an underlying source/render state remained invalid. The 239 backend tests and Qt offscreen smoke all passed.

One isolated diagnostic CTest retry of `AfterimageQt.CatalogLifecycle` on x86, under the same 450/485-second watchdogs, normal priority and two-logical-CPU affinity, passed in 388.46 s (exit 0, 388.68 s total). It used the identical test executable with all internal checks enabled. Both lifecycle registrations have therefore completed successfully under the fixed watchdog, and every x86 CTest case passed at least once. The intermittent internal ICC-authority readiness failure remains a recorded full-suite qualification failure requiring review. The complete x86 suite was run once under the approved bound, followed by the isolated lifecycle diagnostic. Full-suite and diagnostic transcripts, original failure output and binary digest comparisons are retained locally under `out/mvp-alpha/final-debug/`.

Windows 7 Enterprise SP1 x64 (6.1.7601) was verified using the configured key-only SSH target. The already-tested x64 Release backend and Qt test executables and the extracted x64 package libraries, plugins and runtime were staged separately from the development SDK. Guest SHA-256 of the application and LibRaw matched the package and build. The established runtime helper passed all 239 backend tests (350.691 s), the Qt 5.15.19 offscreen probe, complete Qt catalog lifecycle, and native Windows Qt probe. The actual packaged application reported `Afterimage 0.1.0-alpha.1` and completed a native startup smoke check. No redundant host suite was run. SSH keepalive tolerance was increased only for the guest transport; test deadlines and helper behavior were unchanged.

| Configuration | Build | Final test result |
| --- | --- | --- |
| Windows 11 x64 Debug | Pass | 241/241, 1413.55 s, lifecycle 336.81 s under the approved watchdog |
| Windows 11 x64 Release | Pass | 241/241, 370.58 s, lifecycle 83.19 s |
| Windows 11 x86 Debug | Pass | 240/241, 1454.17 s; lifecycle ICC-authority readiness assertion failed at 325.34 s, isolated CTest retry passed in 388.46 s |
| Windows 11 x86 Release | Pass | 241/241, 532.17 s, lifecycle 93.75 s |
| Ubuntu 24.04 x64 GCC Debug | Pass | 242/242, 447.14 s, lifecycle 105.75 s |
| Ubuntu 24.04 x64 GCC Release | Pass | 242/242, 312.33 s, lifecycle 62.84 s |
| Windows 7 SP1 x64 | Tested x64 Release deployment | 239/239 backend, Qt offscreen and native probes, full lifecycle and packaged native startup pass |

| Package | SHA-256 |
| --- | --- |
| `afterimage-0.1.0-alpha.1-Windows-x64-Release-20261228-163226-440eeedf.zip` | `a0742484d6285399fdb8b7b7838cb7de2e1f008307c4cdb76c7cbc7702906ec6` |
| `afterimage-0.1.0-alpha.1-Windows-x86-Release-20261228-164849-a1090c97.zip` | `131de67362036c192bc64720268ff251f085a494517554519e43c92ca1310c51` |

| Windows artifact | SHA-256 |
| --- | --- |
| x64 `afterimage.exe` | `6f4c58521d418780fe33046140d4086186a7a7307b2530474a5dee476885b718` |
| x64 `afterimage-libraw.dll` | `a29ba545d996d652bb5f744e09c3c29614645c3bbf9c759823d7d57b2cc71ee6` |
| x86 `afterimage.exe` | `4db8c229e2be0b5969bda7ba745a63d8d1b03b74046b0640730db992b3f6246e` |
| x86 `afterimage-libraw.dll` | `e7149b71b14d31a33229c18cd4c304040352118dfd8fdf26bbc0402077620f43` |

All three archives are built from the candidate commit `10bf1fa`, using MSVC v142 and GCC 13 with the pinned QtBase 5.15.19, matching platform runtime and LibRaw 0.22.3. The packaging tools check dependency archives and required license contents, corresponding sources, plugins, application and runtime files, and reject test executable entries. Private and third-party photographic qualification fixtures are external to the packages. No change to rendering, recipe, cache or catalog schema was necessary for integration.

### Final artifact and source provenance verification

The exact source revision used for every archived application and LibRaw build is `10bf1fa5b2ac08a1b6d1284ebe885b9211c37321` (Prepare MVP Alpha packaging and integrated qualification). The packaging operation writes UTC timestamps and the first eight hexadecimal digits of a newly generated GUID into each outer ZIP filename. The suffixes therefore identify packaging operations, while the `VERSION` file identifies the product. Each package has the following provenance.

| Archive timestamp (UTC) and suffix | Qualified Release configuration | Compiler | Candidate revision |
| --- | --- | --- | --- |
| `20261228-163226-440eeedf` | Windows 11 x64, Ninja, QtBase 5.15.19 x64 Release SDK, v142 CRT | MSVC 19.29.30159.0 (v142) | `10bf1fa5b2ac08a1b6d1284ebe885b9211c37321` |
| `20261228-164849-a1090c97` | Windows 11 x86, Ninja, QtBase 5.15.19 x86 Release SDK, v142 CRT | MSVC 19.29.30159.0 (v142) | `10bf1fa5b2ac08a1b6d1284ebe885b9211c37321` |
| `20261228-161811-e58c113f` | Ubuntu 24.04.5 x64 VM, Ninja, shared QtBase 5.15.19 | GCC 13.3.0 (Ubuntu 13.3.0-6ubuntu2~24.04.2) | `10bf1fa5b2ac08a1b6d1284ebe885b9211c37321` |

The Windows compiler versions were verified using the existing Release CMake compiler records. The Linux compiler version was verified in both Release ELF binaries. The previous recorded integration run, artifact digests and existing build outputs establish the source-to-binary provenance. The candidate commit contains the complete product sources and dependency pins for reproduction using [DevTools](dev-tools.md) and the documented platform SDKs. The filenames' GUID suffixes and archive timestamps vary across packaging operations.

Final read-only verification recalculated all three ZIP SHA-256 digests against `afterimage-0.1.0-alpha.1-SHA256SUMS.txt`, checked every archive member CRC, checked the PE/ELF architecture, and compared the application and LibRaw payload SHA-256 digests with the existing qualified Release build outputs. All six payload identities matched. Each ZIP contained the expected native and offscreen Qt platform plugins, JPEG plugin, library runtimes, license notices, `VERSION` and quick-start guide. The three archives contained 34 (Windows x64), 33 (Windows x86) and 27 (Linux x64) files, with no photographic qualification fixtures or test executables.

All three packages contain the byte-identical `sources/Corresponding-source.zip`, SHA-256 `80bd8fbe8d03570f22400cf8ea3d8b72dae6112adced513585b93c685448cbfe`. Its CRCs and Qt/LibRaw source digests match the pinned downloads. Its `CMakeLists.txt`, `VERSION`, `LICENSE` and `THIRD_PARTY_NOTICES.md`, and the outer `QUICK-START.md`, match the candidate revision after normalizing line endings. The nested source archive contains dependency source submissions, license texts and those project build inputs. The full Afterimage source is available at the recorded Git revision. The distribution format does not embed a Git revision identifier in the executable; the recorded build and package evidence, verified payload hashes and candidate source files provide the revision trace. The proposed tag `v0.1.0-alpha.1` should identify this exact candidate revision, with the final qualification commit documenting the approved post-build watchdog change.

Since `10bf1fa`, only qualification documentation and the Windows Debug CTest lifecycle watchdog have changed. Release targets, compilation and link settings, runtime behavior and deadlines retain their qualified definitions. None of the three packages requires a rebuild, and the verified package names, contents and hashes are retained in the [release notes and manifest](alpha-release-notes.md).

## Acceptance evidence

| Approved milestone requirement | Integrated evidence |
| --- | --- |
| M3 native RAW development and non-destructive digital editing | Real Nikon D40 RAW with combined tonal, color and geometry recipe; exact histogram count, independent virtual copy, verified export and byte agreement across individual and batch export. The full regression suite exercises source orientation, reference operators, historical replay, crop, rotation, straightening, preview/export authorization and color management. |
| M3 persistent editing and original-file safety | Reopened recipes, unchanged originals and sidecar, rejection of changed bytes at an unchanged JPEG size and timestamp; source revision and stale proxy cases in the established suite. |
| M4 mature catalog and organization | Digital import, metadata discovery, collection scope, rating, keyword and descriptive search in the real harness; full regressions for catalog migration, import grouping/managed placement, sidecar association, pagination, filtering, collections, capture-date sorting and discovery. |
| M4 individual negative processing | Real B&W and color JPEGs on all three Release packages; real color and B&W RAWs on Windows x64 and Ubuntu x64. Manual base patch, endpoint controls and persisted conversion, with geometry and individual/batch export agreement. x86 large-RAW rejection remains explicitly qualified as a supported memory-admission boundary. |
| M4 film rolls and selective batch editing | Numbered 36-photo real roll, atomic committed assignments, ordinary tonal clipboard, independent negative endpoint transfer on the smaller negative set, reopen and frame ordering. Full lifecycle includes sequential numbering conflicts, overlap, cancellation, default-Variant targeting, clipboard snapshot semantics and rollback. |
| M4 batch JPEG export | Native real negative export, resized 36-frame roll export, selected reference byte comparisons and a partial batch with occupied destination, successful publication and cancellation. Existing synthetic lifecycle compares all 36 outputs and checks ICC, collision and stale-state protections. |
| Demonstrable MVP and distributable previews | Three versioned Alpha ZIPs, extracted startup/runtime and real integrated workflow checks, separate source/notice materials, quick-start guide and representative screenshots. The final Windows x64 Debug suite passed. The x86 lifecycle passed an isolated CTest retry within the approved watchdog, with its intermittent full-suite ICC-authority readiness failure retained for review. |

The scope is limited to the approved M3/M4 toolset. Large RAW x86 admission, noninteractive work during full-resolution rendering, preview UI layout, negative color approximation and extreme-adjustment clipping remain documented limitations. Both experimental RAW thumbnail renderers are qualification-only. No release tag has been created and no package has been published.

## Artifacts and disposition

The three versioned ZIPs and `afterimage-0.1.0-alpha.1-SHA256SUMS.txt` are in `out/packages/`. The archive inventories contain the quick start, license, third-party notices, applicable runtime and dependency-source distribution materials. They contain no JPEG/RAW/XMP fixtures or test executables. The standalone workflow executable was copied into the extracted directories solely for testing. The isolated Windows and Ubuntu qualification environments use the host/guest operating system libraries and the packaged project/Qt libraries. Fresh OS installs and unrelated Linux distributions were not tested. Windows 7's installed Universal CRT remains required.

Representative screenshots are in `out/mvp-alpha/linux-package/`: `digital-comparison.png`, `ektar-strip.jpg-dialog.png`, `double-x.jpg-dialog.png`, `film-positive.png` and `film-roll.png`. The Windows offscreen runs captured the photographic pixels but omitted some text glyphs because the offscreen font directory was not explicitly configured; the Ubuntu captures include the actual controls and labels. These images are evidence of the current development UI. Photographic fixture images and generated exports remain local.

**Recommendation:** the approved M3/M4 functionality and all three Alpha packages have passed integrated workflow and extracted-runtime checks. Both Windows Debug lifecycle registrations have now passed under the approved watchdog. The remaining open qualification evidence is the intermittent x86 ICC-authority readiness assertion in the complete suite, followed by a passing isolated CTest retry. Keep the verified packages prepared and hold formal M3/M4 closure and publication pending explicit review of that x86 result. The qualification decision should address ICC preview readiness while preserving all product assertions and the approved deadlines and CPU allocation. M5 remains deferred pending the milestone and release decision.
