# Afterimage 0.1.0-alpha.1 — MVP Preview

Afterimage's first functional MVP is a non-destructive photographic editor and catalog for digital photographs and film scans. This Alpha prerelease is intended for evaluation and demonstration. A production-ready stable release remains future work. The development-stage UI, performance and broader photographic toolset continue to mature. Keep independent backups of your catalogs and originals.

## What's included

- Digital workflow. Import JPEG and supported native RAW sources, organize Photos with metadata discovery, ratings, keywords, collections, filters and search, and maintain independent edit Variants. Develop photographs with exposure, white balance, Highlights/Shadows, master point curve, saturation and vibrance, crop, rotation and straightening. Inspect the aligned before-and-after comparison, histogram and native-pixel preview, then export color-managed JPEGs.
- Film workflow. Manually sample the base of an admitted color or monochrome JPEG or RAW negative, adjust density endpoints and save the positive conversion. Organize Photos in film rolls, assign and number frames, selectively copy and paste committed edits, and preserve independent film-base samples when transferring compatible negative endpoints.
- Reviewed batch editing and sequential JPEG export. Choose destination names, size, quality and roll-frame numbering. Original sources and occupied export destinations are protected. Managed import moves require explicit selection and verified copies.

## Packages and requirements

| Package | Qualified environment | Start |
| --- | --- | --- |
| Windows x64 | Windows 11 x64 and Windows 7 SP1 x64 with its installed Universal CRT and applicable OS updates | Extract the ZIP and run `afterimage.exe` |
| Windows x86 | Windows 11, x86 application and matching runtime | Extract the ZIP and run `afterimage.exe` |
| Linux x64 | Ubuntu 24.04 x64 with host X11/XCB and standard system runtime libraries | Extract on Linux, retain file permissions and run `./afterimage` |

Each archive contains the matching QtBase 5.15.19 and LibRaw 0.22.3 libraries, applicable runtime files, quick-start instructions, license texts and dependency source materials. The Windows archives contain the matching MSVC v142 Release redistributable files.

## Alpha limitations

- Large native RAW sources can exceed proactive memory-admission limits, particularly in the x86 build. Source status and explicit fallback options identify available render paths. Reduced Library proxies cannot authorize native-resolution RAW export.
- Full-resolution rendering and batch work can temporarily limit responsiveness. Interactive negative draft paints can miss the 100 ms target, especially on x86. Batch export pauses other catalog editing and large preview work.
- Manual negative conversion approximates film behavior in working RGB. Residual color casts, shadow chroma noise and clipping can occur, particularly with extreme adjustments.
- The UI, interaction design and feedback remain development-stage. Presets, undo/history, sharpening, noise reduction, TIFF input, automatic film-base estimation, metadata writeback, GPU acceleration and further UI polish are outside this Alpha scope.

See the [Alpha quick-start](alpha-quick-start.md), [qualification report](mvp-alpha-qualification.md), [compatibility requirements](compatibility.md) and [documentation index](index.md).

## Release manifest

Prerelease tag `v0.1.0-alpha.1`, identifying the exact packaged candidate source revision `10bf1fa5b2ac08a1b6d1284ebe885b9211c37321` (QtBase 5.15.19 and LibRaw 0.22.3). Detailed build provenance and binary identities are in the qualification report.

| Artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| `afterimage-0.1.0-alpha.1-Windows-x64-Release-20261228-163226-440eeedf.zip` | 65,811,930 | `a0742484d6285399fdb8b7b7838cb7de2e1f008307c4cdb76c7cbc7702906ec6` |
| `afterimage-0.1.0-alpha.1-Windows-x86-Release-20261228-164849-a1090c97.zip` | 63,847,311 | `131de67362036c192bc64720268ff251f085a494517554519e43c92ca1310c51` |
| `afterimage-0.1.0-alpha.1-Linux-x64-Release-20261228-161811-e58c113f.zip` | 66,362,143 | `b8b40f3488f6a51c9b5a0bc2ca468d4944c8e3cc53887c0aafbd6e41165ddc5c` |
| `afterimage-0.1.0-alpha.1-SHA256SUMS.txt` | 421 | `2326b76ccfe990db59376681f27c6969e7f2b22f9fa959133e8eb2e33f22e9ec` |

The full compatibility qualification is complete. The three verified ZIPs and the companion `afterimage-0.1.0-alpha.1-SHA256SUMS.txt` are the approved distribution artifacts. M3 and M4 are formally closed at the agreed MVP scope. [The prerelease is published on GitHub](https://github.com/OmarS-CS/afterimage/releases/tag/v0.1.0-alpha.1). GitHub reports matching SHA-256 digests and byte sizes for all four assets.
