# Native RAW metadata discovery

Read-only RAW metadata discovery v2 uses the pinned LibRaw 0.22.3 build. It opens the bounded encoded bytes for identification and reads camera make and model from `imgdata.idata.make` and `imgdata.idata.model`. These are the strings returned by LibRaw identification, which can already shorten some on-disk EXIF labels. Darkroom preserves those strings and leaves the separate `normalized_make` and `normalized_model` fields out of ordinary display and filtering. Empty and whitespace-only values are absent. Invalid UTF-8 is diagnosed. Valid text retains its spelling. [Pinned decoder and sample corpus](raw-support.md)

The adapter collects three ASCII tags from the LibRaw EXIF callback. It uses `DateTimeOriginal` (`0x9003`), `SubSecTimeOriginal` (`0x9291`), and `OffsetTimeOriginal` (`0x9011`). The Exif IFD is preferred. LibRaw also exposes these tags with a `0x100000` prefix from the first TIFF directory, which provides the Leica M9 sample's original timestamp. Candidates are grouped by TIFF base and directory kind. Companions for a timestamp never cross groups. Different valid groups have deterministic precedence by directory kind and then base offset. Conflicting duplicate values within a group make that group ambiguous. Callback capture is limited to eight groups and 64 bytes per tag, with type and stream bounds checked before reading.

The shared JPEG and RAW capture-time normalizer keeps the local date and clock, up to 18 fractional digits, and an explicit offset where present. An explicit zero offset uses `Z`. An absent or invalid offset leaves the local clock and an unknown offset. Malformed optional components are diagnosed without discarding a valid clock. Capture time remains missing when no usable original timestamp exists. LibRaw's `time_t`, the current timezone, filesystem times, and unrelated EXIF time tags do not supply missing components.

## Capture settings

Discovery v2 resolves four settings during LibRaw identification. Direct EXIF tagged values take priority across eligible callback directories. A derived value records the APEX tag and conversion in its EXIF origin. Standard tags are interpreted against [CIPA Exif 3.1, §4.6.6.7 and Annex G](https://www.cipa.jp/std/documents/download_e.html?CIPA_DC-008-2026-E=).

| Setting | Candidate order | Normalized value |
| --- | --- | --- |
| Exposure time | `ExposureTime` (`0x829A`, RATIONAL), then `ShutterSpeedValue` (`0x9201`, SRATIONAL) | Seconds. APEX uses `exp2(-Tv)` and accepts 1 ns through seven days. Negative Tv denotes a long exposure. |
| Aperture at capture | `FNumber` (`0x829D`, RATIONAL), then `ApertureValue` (`0x9202`, RATIONAL) | f-number. APEX uses `exp2(Av / 2)` and checks the resulting f-number against 0.1 through 1024. Lens limits are separate. |
| Photographic sensitivity | `PhotographicSensitivity` (`0x8827`, SHORT), with `SensitivityType` (`0x8830`, SHORT). Extended values are `StandardOutputSensitivity` (`0x8831`), `RecommendedExposureIndex` (`0x8832`), and `ISOSpeed` (`0x8833`), all LONG. | Positive dimensionless value with an explicit ISO 12232 kind or legacy/unknown. |
| Actual focal length | `FocalLength` (`0x920A`, RATIONAL) | Millimetres at capture. 35 mm equivalent and lens focal limits are separate. |

Direct positive rationals use widened integer arithmetic and are reduced to exact ASCII numerator/denominator pairs. Whole values omit the denominator. Zero denominators, wrong types or counts, and invalid signs are rejected before normalization. Both TIFF byte orders are supported. Bounded APEX conversions use double precision and store round-trip decimal text. Details displays the source’s fractional exposure and uses seconds for long exposures. Formatting leaves snapshot values intact.

A valid SHORT from 1 through 65534 wins. Type codes 1, 2, and 3 identify SOS, REI, and ISO Speed. Codes 4–7 identify the specified combinations. Missing or unknown types leave a usable SHORT with legacy/unknown kind. Up to 32 repeated SHORT values are accepted only when identical. A SHORT of 65535 requires a declared kind and a corresponding LONG value at least 65535. If the SHORT is absent or unusable, explicitly named positive LONG values can supply their named kind, restricted to the declared kinds when available. When several LONG values are eligible, ISO Speed precedes REI, then SOS. Additional recognized origins are retained, including a corresponding LONG that corroborates or disagrees with the winning SHORT. JPEG discovery v1 remains unchanged and its existing sensitivity entries carry legacy/unknown kind.

The qualification compared `imgdata.other.shutter`, `aperture`, `iso_speed`, and `focal_len` against independent ExifTool readings. Darkroom uses no LibRaw convenience fallback for these fields in v2. Seven cameras supplied each setting directly and Leica supplied three. Leica’s sole convenience-only value, f/2, is reported by ExifTool as `ApproximateFNumber`. Its standard maximum-aperture tag is a separate lens specification. Neither establishes the exact shooting aperture. The other convenience values agree numerically within float precision where direct EXIF was present.

## Ownership and persistence

RAW and JPEG discoveries share `AssetMetadataSnapshot`. The snapshot records the Asset ID, observed SHA-256, container, discovery version, and normalized values and origins. RAW identity values use LibRaw provenance with the exact `idata` member. Capture time uses EXIF provenance with the callback directory kind and the three original capture-tag names. JPEG discovery keeps its existing independent v1 semantics. RAW capture-setting errors have their own persisted diagnostic, so a damaged aperture or sensitivity tag leaves camera and date filter completeness unchanged.

Discovery uses the same encoded size limit as RAW source identification and performs no sensor unpack, demosaic, or rendered edit. It verifies the source around the read. Reopening and selecting an unchanged RAW checks its SHA-256 with a streamed read and uses the saved snapshot without opening the LibRaw decoder. Source-byte changes observed through discovery replace the snapshot, and a catalog-recorded change invalidates it. Variants share Asset metadata.

## Photo metadata resolver v3

A JPEG primary keeps its established behavior. For a RAW primary, each valid RAW make, model, timestamp, exposure time, aperture, sensitivity, and focal length wins independently. A missing or unavailable field can use the first eligible JPEG companion in Asset ID order. This includes the period before RAW discovery. If both have a value, the resolved API retains the losing JPEG candidate, its Asset ID, container and origin. Camera identity and timestamp conflicts compare normalized text. Setting conflicts compare reduced fractions exactly, with relative tolerance of 1e-8 when an APEX-derived value participates. Sensitivity kinds also participate in conflict comparison. A schema-14 v1 RAW snapshot continues to supply make, model, and time from the unchanged identity algorithm. RAW settings require v2 discovery. Other valid fields remain usable when a RAW field was malformed. Flat keywords remain JPEG-based.

A field is known missing when the applicable current discoveries establish its absence. An unresolved field is Unknown where discovery is still incomplete. A definite non-match on an active facet is enough to reject an AND query. The SQL resolver reads the current Asset snapshots and their existing indexed comparison keys, so replacing a snapshot updates filter membership in the same transaction. Active filter queries do not launch discovery.

Library Details defaults to the resolved capture fields for a RAW primary. Explicitly selecting an Asset row shows that Asset's discovery. Default RAW discovery may verify the one representative JPEG so fallback and conflict data can be resolved. Filter-driven Details reads saved values and offers explicit refresh.

## Qualification and next phase

The corpus harness runs with `darkroom-qt-shell-test -platform offscreen --verify-raw-metadata <corpus-directory>`. It checks the original-file hashes, persisted RAW provenance, and Photo-level results in the presence of a conflicting synthetic companion. The corpus has no separate paired JPEGs. A deterministic companion supplies Leica’s missing aperture in the resolver test. [Corpus SHA-256 manifest](raw-support.md#reproducible-camera-corpus) · [Test results](testing.md)

In the previous identity qualification on Windows x64 and x86 Release, all three fields came from the RAW Asset in each of the eight samples. The two architectures produced identical output. Repeating the x64 corpus under `UTC0`, `PST8PDT`, and `JST-9` also produced identical output. Independent ExifTool 13.64 reads confirmed the capture tag values and directory sources. The Make and Model columns are the pinned LibRaw `idata` values. A timestamp with no suffix has an unknown offset. [ExifTool](https://github.com/exiftool/exiftool)

| Encoding | Make | Model | Local capture time | Callback directory |
| --- | --- | --- | --- | --- |
| CR2 | Canon | EOS 350D | `2008-05-23T14:51:02` | Exif IFD |
| CR3 | Canon | EOS M50 | `2018-07-01T11:07:39.46+02:00` | Exif IFD |
| CHDK DNG | Canon | PowerShot SX100 IS | `1980-01-01T00:04:45.04` | Exif IFD |
| RAF | Fujifilm | X-T1 | `2017-12-29T11:09:16` | Exif IFD |
| DNG | Leica | M9 | `2017-01-03T16:47:22` | IFD0 |
| MRW | Minolta | DiMAGE A2 | `2021-03-09T12:14:27` | Exif IFD |
| NEF | Nikon | D40 | `2019-12-25T11:50:21.50` | Exif IFD |
| ARW | Sony | ILCE-6000 | `2017-10-14T12:47:29` | Exif IFD |

### Capture-setting corpus

| Camera | Exposure (s) | Aperture | Sensitivity | Actual focal length (mm) |
| --- | --- | --- | --- | --- |
| Canon EOS 350D | 1/30 | 9/2 | 100, legacy | 160 |
| Canon EOS M50 | 1/60 | 4 | 1000, REI | 15 |
| Canon PowerShot SX100 IS | 59419/1000000 | 7/2 | 800, legacy | 72/5 |
| Fujifilm X-T1 | 1/750 | 28/5 | 200, SOS | 23 |
| Leica M9 | 1/45 | Missing | 640, legacy | 50 |
| Minolta DiMAGE A2 | 1/125 | 28/5 | 64, legacy | 2681/256 |
| Nikon D40 | 1/80 | 63/10 | 200, legacy | 30 |
| Sony A6000 | 1/160 | 5 | 100, REI | 39 |

Every populated cell in the table comes from direct EXIF. The harness checks the selected Asset, exact normalized value, and provenance. Windows v142 x86 and x64 Release produced identical corpus output. The x64 results also matched under `UTC0`, `PST8PDT`, and `JST-9`.

### Next phase for review

Proposed next is read-only RAW lens identity. Review standard LensMake, LensModel, and LensSpecification where available, whether a qualified vendor lens identifier may supply a fallback, and how to retain ambiguity from shared lens IDs, adapters, and manual lenses. Keep existing JPEG fallback per field and keep actual capture settings separate from lens specifications. XMP sidecar discovery and lens correction are separate phases.
