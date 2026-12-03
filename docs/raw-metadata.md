# Native RAW metadata discovery

Read-only RAW metadata discovery v1 uses the pinned LibRaw 0.22.3 build. It opens the bounded encoded bytes for identification and reads camera make and model from `imgdata.idata.make` and `imgdata.idata.model`. These are the strings returned by LibRaw identification, which can already shorten some on-disk EXIF labels. Darkroom preserves those strings and leaves the separate `normalized_make` and `normalized_model` fields out of ordinary display and filtering. Empty and whitespace-only values are absent. Invalid UTF-8 is diagnosed. Valid text retains its spelling. [Pinned decoder and sample corpus](raw-support.md)

The adapter collects three ASCII tags from the LibRaw EXIF callback. It uses `DateTimeOriginal` (`0x9003`), `SubSecTimeOriginal` (`0x9291`), and `OffsetTimeOriginal` (`0x9011`). The Exif IFD is preferred. LibRaw also exposes these tags with a `0x100000` prefix from the first TIFF directory, which provides the Leica M9 sample's original timestamp. Candidates are grouped by TIFF base and directory kind. Companions for a timestamp never cross groups. Different valid groups have deterministic precedence by directory kind and then base offset. Conflicting duplicate values within a group make that group ambiguous. Callback capture is limited to eight groups and 64 bytes per tag, with type and stream bounds checked before reading.

The shared JPEG and RAW capture-time normalizer keeps the local date and clock, up to 18 fractional digits, and an explicit offset where present. An explicit zero offset uses `Z`. An absent or invalid offset leaves the local clock and an unknown offset. Malformed optional components are diagnosed without discarding a valid clock. Capture time remains missing when no usable original timestamp exists. LibRaw's `time_t`, the current timezone, filesystem times, and unrelated EXIF time tags do not supply missing components.

## Ownership and persistence

RAW and JPEG discoveries share `AssetMetadataSnapshot`. The snapshot records the Asset ID, observed SHA-256, container, discovery version, and normalized values and origins. RAW identity values use LibRaw provenance with the exact `idata` member. Capture time uses EXIF provenance with the callback directory kind and the three original capture-tag names. JPEG discovery keeps its existing independent v1 semantics.

Discovery uses the same encoded size limit as RAW source identification and performs no sensor unpack, demosaic, or rendered edit. It verifies the source around the read. Reopening and selecting an unchanged RAW checks its SHA-256 with a streamed read and uses the saved snapshot without opening the LibRaw decoder. Source-byte changes observed through discovery replace the snapshot, and a catalog-recorded change invalidates it. Variants share Asset metadata.

## Photo metadata resolver v2

A JPEG primary keeps its established behavior. For a RAW primary, each valid, current RAW make, model, or timestamp wins independently. A missing or unavailable field can use the first eligible JPEG companion in Asset ID order. This includes the period before RAW discovery. If both have a value, the resolved API retains the losing JPEG candidate, its Asset ID, container and origin. An exact normalized-value difference marks a conflict. Other valid fields remain usable when a RAW field was malformed. Flat keywords remain JPEG-based.

A field is known missing when the applicable current discoveries establish its absence. An unresolved field is Unknown where discovery is still incomplete. A definite non-match on an active facet is enough to reject an AND query. The SQL resolver reads the current Asset snapshots and their existing indexed comparison keys, so replacing a snapshot updates filter membership in the same transaction. Active filter queries do not launch discovery.

Library Details defaults to the resolved camera fields for a RAW primary. Explicitly selecting an Asset row shows that Asset's discovery. Default RAW discovery may verify the one representative JPEG so fallback and conflict data can be resolved. Filter-driven Details reads saved values and offers explicit refresh.

## Qualification and next phase

The corpus harness runs with `darkroom-qt-shell-test -platform offscreen --verify-raw-metadata <corpus-directory>`. It checks the original-file hashes, persisted RAW provenance, and Photo-level results in the presence of a conflicting synthetic companion. [Corpus SHA-256 manifest](raw-support.md#reproducible-camera-corpus) · [Test results](testing.md)

On Windows x64 and x86 Release, all three fields came from the RAW Asset in each of the eight samples. The two architectures produced identical output. Repeating the x64 corpus under `UTC0`, `PST8PDT`, and `JST-9` also produced identical output. Independent ExifTool 13.64 reads confirmed the capture tag values and directory sources. The Make and Model columns are the pinned LibRaw `idata` values. A timestamp with no suffix has an unknown offset. [ExifTool](https://github.com/exiftool/exiftool)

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

The proposed next increment is read-only RAW capture settings. Start with exposure time, aperture, ISO, and focal length where exact, qualified tags are available. Review which fields can be extracted reliably across the corpus, rational and unit normalization, and when each field should inherit the existing JPEG fallback policy. Lens aliases and XMP sidecars merit separate precedence and provenance decisions.
