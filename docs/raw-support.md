# RAW support

Extension lists control catalog grouping and retain uncommon formats such as Minolta `.MRW` with `.THM` companions. A recognized extension sends a RAW candidate to LibRaw. Successful probing identifies the actual contents and is required for native rendering. Decoder support, CFA layout, metadata, and resource limits then determine whether a sensor render can complete.

## Source versions

Schema 10 persists the interpretation independently of recipe and schema version. Source versions 1 and 2 replay the former JPEG-companion-first resolver with the respective 8-bit and 16-bit LibRaw renditions. Version 3 is RAW-native-v1. New RAW photos use the sensor by default. New JPEG photos use the existing JPEG path. Variants share photo-owned assets and can hold independent source modes.

A companion JPEG, a JPEG-formatted THM, or an embedded JPEG may appear as a temporary proxy during the native attempt. The mode label distinguishes the proxy type. Only an authoritative preview supplies an export revision. After a failed native attempt, a readable fallback can be selected explicitly. The selection is saved on the variant and has its own authoritative preview and export revision. Embedded candidates are tried in descending encoded length with LibRaw's order as the tie-breaker. A grid thumbnail can use a companion JPEG or a bounded embedded JPEG without developing sensor data.

## Pinned decoder and metadata

RAW-native-v1 uses the project-built shared LibRaw **0.22.3**, archive SHA-256 `789f3c33466210a1a0907f747a97c715d21bbf4af712f257fcbbd90111b227e4`. CMake builds the built-in decoder list with `LIBRAW_BUILDLIB` and `LIBRAW_CALLOC_RAWSTORE`, applies the two documented compatibility patches, and uses the Windows 7 API target for MSVC. The build disables RawSpeed, Adobe DNG SDK, optional external codec integrations, LittleCMS, and OpenMP. The native adapter checks the compiled and runtime version. A dependency or configuration change requires render qualification and review of whether to introduce another source version. [Pinned build](../CMakeLists.txt) · [Compatibility fixes](../THIRD_PARTY_NOTICES.md)

The Qt-free adapter exposes camera make and model, raw and visible dimensions, margins, LibRaw orientation flags, the visible CFA period and channel indices, reported sensor bits and ISO, black levels and repeat tile, saturation levels, as-shot and daylight coefficients, LibRaw's calibrated camera-to-linear-sRGB matrix, embedded profile presence, known preview dimensions and lengths, and LibRaw warning flags. The catalog stores the interpretation and selected fallback. Metadata and preview bytes are queried from the original and stay in memory. [LibRaw C++ API](https://www.libraw.org/docs/API-CXX.html)

## RAW-native-v1 processing

1. Read bounded original bytes and probe the format. Check raw and visible geometry and the platform peak budget before sensor unpacking. Use LibRaw to unpack and copy the visible mosaic, respecting its active-area margins and CFA indexing. The native path supports square-pixel three-color Bayer and X-Trans mosaics in unsigned 16-bit unpacked storage. Compressed Phase One data needs separate qualification because LibRaw applies an additional black correction when copying its mosaic.
2. For site `(y,x)` and CFA channel `c`, add LibRaw's common and channel black levels to the corresponding repeat-tile correction. Divide `sample − black` by `white[c] − black`. Use applicable DNG tag white levels and otherwise LibRaw's interpreted maximum. Use fractional DNG black values when they agree with the decoder's selected integer calibration and layout. Reject invalid repeat tiles, missing calibration matrices, and invalid black-to-white spans. This normalization leaves above-white sensor values available.
3. Multiply by the valid as-shot camera gains, relative to the first green. A missing or invalid second-green coefficient uses the first green. If the as-shot set is invalid, use LibRaw's daylight `pre_mul` set with the same normalization. Require finite positive relative gains between 1/32 and 32. RAW data whose decoder has already applied as-shot balance requires separate qualification. The source balance uses those coefficient sets exclusively. The panel identifies the chosen source balance.
4. The pinned demosaic kernels consume unsigned 16-bit samples. Clamp sub-black samples to zero at this boundary. Use `65535 / (1.25 × max(1, brightest balanced sample))` as the common intermediate scale and round to the nearest code. The 25% margin reserves interpolation headroom above the brightest measurement. Undo that scale after demosaic. Bayer uses LibRaw's AHD kernel after its full-size CFA preparation. X-Trans uses its separate three-pass kernel. Darkroom invokes the named stages directly. The older bounded rendition uses `dcraw_process()` for compatibility.
5. Apply LibRaw's calibrated camera matrix into linear D65 sRGB coordinates and convert to signed linear D50 ROMM RGB with a fixed Bradford adaptation and primary conversion. Apply the orientation flags to the full-resolution active image. The working buffer holds three `float` channels. The matrix stages retain negative and above-one values. The working transfer is identity. ROMM primaries are R `(0.7347, 0.2653)`, G `(0.1596, 0.8404)`, B `(0.0366, 0.0001)`, and the D50 white is `(0.3457, 0.3585)`. [ROMM primaries](https://www.color.org/ROMMRGB.pdf) · [Fixed conversion matrices](../src/imaging/romm_rgb.cpp)
6. Apply user rendered-RGB white balance, exposure, and master curve. Histogram v1 observes all edited working pixels. The edited float render supplies the selected display or export transform. The legacy sRGB fallback keeps the inverse fixed matrix and its historical resize order. New variants use the ICC output configuration. JPEG export uses the same interpreted float raster and evaluator at full size unless the user requests a resize. Sensor saturation can leave color at clipped highlights. Highlight reconstruction and camera profile selection are separate work. [Color management](color-management.md)

## Memory policy

The path accepts up to 128 MiB of encoded input, 16,384 pixels on either axis, and 48 million pixels each for the raw and visible surfaces. Native dimensions must allow the demosaic kernel's borders and fit the decoder's raw pitch and margins. The adapter checks decoded storage and dimensions again after unpacking. The native peak estimate is encoded bytes plus 16 bytes per raw pixel and 48 bytes per visible pixel, plus 96 MiB for overhead and bounded thumbnail activity. It reserves an additional 160 MiB on x86 and 704 MiB on x64 for an overlapping approved export and its float and output images. The limit is 768 MiB on x86 and 4 GiB on x64. LibRaw's unpacking limit is 256 MiB on x86 and 768 MiB on x64. These are conservative admission estimates. The 32-bit UI reports large-file failure and points to the 64-bit build or an available explicit fallback. Both architectures keep the same native resolution and demosaic semantics.

## Demosaic evidence

The qualification harness compares AHD, modified AHD, DCB with zero extra iterations, and DCB with two iterations plus enhancement. It uses known linear values in a synthetic target and 1:1 center crops from the real corpus. The target contains repeating lines, slanted and hard edges, a moiré-prone diagonal pattern, near-black steps, and above-white patches. The photographic comparisons include specular water and foliage, saturated red, deep shadows and clipped lights, wood grain, fine branches crossing a patterned roof, snow, and a noisy high-ISO capture.

| Bayer candidate | Synthetic RMSE by target band | Mean false chroma |
| --- | --- | --- |
| AHD | 0.00884 / 0.01733 / 0.00299 | 0.01518 |
| Modified AHD | 0.01138 / 0.02068 / 0.00329 | 0.02187 |
| DCB, zero iterations | 0.01832 / 0.03470 / 0.00701 | 0.03135 |
| DCB, two iterations and enhancement | 0.01055 / 0.02227 / 0.00668 | 0.01985 |

RMSE compares the pixel's mean linear RGB to the known neutral target in each horizontal band. False chroma measures mean channel spread on that target. AHD had the lowest error in each band and the lowest false chroma. The real-camera crops showed no consistent detail or artifact advantage for a different candidate. The Fuji X-T1 exercised the three-pass X-Trans path separately. These comparisons qualify the selected paths on the sample set. Other models and special mosaics may need more qualification.

## Reproducible camera corpus

Store the following CC0 files outside the source tree, such as `out/raw-corpus`. Download by the linked repository ID and verify the SHA-256 against the published entry before processing. The native tests also generate Bayer DNGs with alternate CFA patterns, scene references, distinct black levels, camera WB, rotation, malformed calibration, and an embedded JPEG. Existing ingestion tests exercise MRW plus THM grouping. [RAW sample repository](https://raw.pixls.us/)

| Camera and encoding | Sample ID | SHA-256 |
| --- | --- | --- |
| Canon EOS 350D CR2 | [758](https://raw.pixls.us/getfile.php/758/nice/Canon%20-%20EOS%20350D%20-%20RAW%20%283%3A2%29.CR2) | `8cbb84e04d93b005fe082da9c954122a612b5281af00aa088d767850f343fd38` |
| Canon EOS M50 compressed CR3 | [2663](https://raw.pixls.us/getfile.php/2663/nice/Canon%20-%20EOS%20M50%20-%20CRAW%20%283%3A2%29.CR3) | `15384b775867ec4c42b11882837f1e368cedc0561832ffab271221e6bb80be4c` |
| Canon PowerShot SX100 IS CHDK DNG, high ISO | [3823](https://raw.pixls.us/getfile.php/3823/nice/Canon%20-%20PowerShot%20SX100%20IS%20-%2010bit%2010bit%20CHDK%20ver.%201.4.1%20%284%3A3%29.DNG) | `5c5e2d15b81778d1b48b44c53f4f0b454e4bdde5d683532828328a7842508400` |
| Fujifilm X-T1 uncompressed X-Trans RAF | [2421](https://raw.pixls.us/getfile.php/2421/nice/Fujifilm%20-%20X-T1%20-%2014bit%2014bit%20uncompressed%20%283%3A2%29.RAF) | `e994a1fd6e87e392432fe146a35b0b88584dc2bd50bee2c8c7e886ac2b59fcde` |
| Leica M9 compressed DNG | [753](https://raw.pixls.us/getfile.php/753/nice/Leica%20-%20M9%20-%208bit%208bit%20compressed%20%283%3A2%29.DNG) | `d1d162fce62210b8951c862189a6098329b5163b7f7492dc397c6e53bba04239` |
| Minolta DiMAGE A2 MRW | [4419](https://raw.pixls.us/getfile.php/4419/nice/Minolta%20-%20DiMAGE%20A2%20-%204%3A3.MRW) | `8655e3428461377dd7c6b28ae98a0b23d659314997ed16333985278f99c9a4b4` |
| Nikon D40 12-bit lossy NEF | [3618](https://raw.pixls.us/getfile.php/3618/nice/Nikon%20-%20D40%20-%2012bit%2012bit%20compressed%20%28Lossy%20%28type%201%29%29%20%283%3A2%29.NEF) | `44e88bc77b7a531b22647bcd07b9393c4568062e8f0906d3bbdecb42fbe29e03` |
| Sony ILCE-6000 compressed ARW | [1971](https://raw.pixls.us/getfile.php/1971/nice/Sony%20-%20ILCE-6000%20-%2012bit%2012bit%20compressed%20%283%3A2%29.ARW) | `ce8b4957281a817d52a07a691e2468567b6c78223bd0b514ffc1c65b002b8d89` |

Use the configured Qt runtime and `darkroom-qt-shell-test -platform offscreen --qualify-raw <corpus-directory> <existing-output-directory>` to reproduce the candidate comparisons. Use `--verify-raw` with the same arguments for the selected algorithms only. The harness reports metadata, dimensions, WB mode, headroom, and non-finite counts and writes comparison PNGs to the output directory. The ordinary CTest suite runs the synthetic and catalog lifecycle cases without external samples.

The Windows x64 Release corpus run rendered all eight camera files at full active size, from 3039 × 2014 for the D40 to 6024 × 4024 for the A6000. All eight had finite working values. The ISO 800 CHDK sample and the ISO 1000 EOS M50 sample exercised noisy shadows and saturated color. The x86 Release run rendered the 350D, SX100 IS, DiMAGE A2, and D40 at the identical dimensions and with the same over-white counts. The M50, X-T1, M9, and A6000 returned the size-limit status before full-resolution processing. LibRaw still identified their metadata and extracted a JPEG where the original held one.
