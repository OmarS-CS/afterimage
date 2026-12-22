# Read-only Asset metadata

Selecting a JPEG Asset row in Library Details shows that file's metadata. With no explicit Asset selected, Details uses the Photo resolver, including a supported primary and its representative JPEG where applicable. Missing fields are omitted. The view shows discovery in progress, a completed result with or without values, an unavailable source, or malformed metadata. It retains fields that were read successfully when another metadata block fails. Refresh metadata retries discovery even if the source fingerprint matches.

Discovery streams SHA-256 from the same read that retains up to 4 MiB of JPEG header. It checks file identity, size and modification time around the read and before publication. Only headers through the first scan or end marker are considered. Opening Details can write a rebuildable catalog snapshot. Source files are opened read-only, and import neither parses nor requires metadata. Orientation and dimensions come from the existing image path.

**Discover Selected Metadata** refreshes an explicit Photo selection with the same metadata readers, contributor policy, and revision validation. [Batch metadata discovery](metadata-batch.md)

## Discovery version 1

Afterimage records a winning origin with the embedded standard and tag or property identity. A differing valid recognized candidate marks a conflict. Other recognized origins are retained, including corroboration, while ordinary Details shows one normalized value per field. Equal fractional and decimal quantities compare numerically. Within one standard, the mappings below set the order. Repeated equal-priority candidates follow file and property order. For native IPTC records that the standard defines as single-valued, the adapter uses the SDK's last-record handling.

| Fields | Candidates in precedence order |
| --- | --- |
| Capture time | EXIF `DateTimeOriginal` with `SubSecTimeOriginal` and `OffsetTimeOriginal` → XMP `exif:DateTimeOriginal` → XMP `photoshop:DateCreated` → IPTC `2:55` with `2:60` |
| Camera make and model | EXIF `Make` and `Model` → XMP `tiff:Make` and `tiff:Model` respectively |
| Lens make | EXIF `LensMake` → XMP `exifEX:LensMake` |
| Lens model | EXIF `LensModel` → XMP `exifEX:LensModel` → XMP `aux:Lens` |
| Exposure time, aperture, focal length, exposure compensation | EXIF `ExposureTime`, `FNumber`, `FocalLength`, `ExposureBiasValue` → the matching `exif:` XMP properties |
| ISO | EXIF `PhotographicSensitivity` except its 65535 sentinel → EXIF `ISOSpeed` → first item of XMP `exif:ISOSpeedRatings` |
| Flash | EXIF `Flash` fired bit → XMP `exif:Flash/exif:Fired` |
| Title | XMP `dc:title` → IPTC `2:5` |
| Caption | XMP `dc:description` → IPTC `2:120` → EXIF `ImageDescription` |
| Creator | First XMP `dc:creator` item → first IPTC `2:80` → EXIF `Artist` |
| Copyright | XMP `dc:rights` → IPTC `2:116` → EXIF `Copyright` |
| Embedded rating and label | XMP `xmp:Rating` and `xmp:Label` respectively. Rating accepts −1 or a real value from 0 through 5. [XMP Basic namespace](https://developer.adobe.com/xmp/docs/xmp-namespaces/xmp/) |
| Flat and hierarchical keywords | Flat union of XMP `dc:subject` and IPTC `2:25`. XMP `lr:hierarchicalSubject` is a distinct field. |
| GPS latitude and longitude | EXIF `GPSLatitude` and `GPSLongitude` with their reference tags → XMP `exif:GPSLatitude` and `exif:GPSLongitude` including hemisphere |
| GPS altitude | EXIF `GPSAltitude` with `GPSAltitudeRef` → XMP `exif:GPSAltitude` with `exif:GPSAltitudeRef`. An absent reference uses the positive convention. |

Localized XMP text uses `x-default` when present, then the SDK's first-language fallback. The keyword union keeps XMP order followed by new IPTC values. It deduplicates identical UTF-8 byte strings and preserves case, punctuation, meaningful whitespace, and matching origins. Hierarchical paths retain their original delimiters.

Capture time stores calendar and wall-clock components in ISO form, with up to 18 authored fractional digits. A valid offset is retained, and an explicit zero offset uses `Z`. A timestamp without a zone suffix has an unknown offset. A malformed offset is reported and leaves a valid wall-clock value with unknown offset. A date-only candidate keeps its date. An offset, time, or fraction comes only from the corresponding original-capture property or its standards-defined companion. Host timezone, GPS, filesystem timestamps, import time, metadata modification, and digitization are never used to fill gaps.

Text uses UTF-8. EXIF ASCII fields accept valid UTF-8 bytes and remove terminal NULs. IPTC declared UTF-8 is validated. Undeclared IPTC uses valid UTF-8 first and falls back deterministically to ISO-8859-1. Empty and whitespace-only candidates are absent. Normalized numeric values are reduced ratios or decimal ASCII. GPS is signed decimal degrees and meters, with up to eight fractional digits. XMP rating and label have no effect on Afterimage's culling state.

## Parser and limits

The Qt-free `MetadataReader` exposes only Afterimage types. Adobe's JPEG reconciliation can merge legacy fields into XMP and conceal independent candidates. The adapter instead reads APP1 EXIF TIFF and APP13 Photoshop IPTC through the SDK's memory readers and parses XMP independently in XMPCore. It supports bounded Extended XMP referenced by the standard packet and validates the chunk lengths, contiguous offsets, and packet digest before Adobe merges the XMP packets.

The adapter reads at most 4,096 JPEG segments. It checks TIFF offsets and limits each TIFF block to eight linked directories with up to 512 entries each. IPTC resource and record lengths are checked, with up to 4,096 records per block. XMP XML is limited to 32 levels and 4,096 elements per packet. XML with a DTD is rejected before XMPCore runs. It retains at most 512 normalized candidates and 8,192 UTF-8 bytes per value. No locale conversion or XML external entity processing is enabled. Malformed files can be retried or refreshed without editing the original or affecting import, recipes, preview authorization, or export.

| Static dependency | Source pin | SHA-256 |
| --- | --- | --- |
| Adobe XMP Toolkit | [2025.03](https://github.com/adobe/XMP-Toolkit-SDK/releases/tag/v2025.03), commit `581c41213ddcee1fbc72cbb532531102a6617a25` | `17d641cb1d8b9aba810b229024ec3b181f551f301200264aa1a5c35e4eac9d6e` |
| Expat | [2.11.0](https://github.com/libexpat/libexpat/releases/tag/R_2_11_0) | `e4fad0deffe151dbb4ba23226211a4c607765bebfbe02772db3644a928482777` |
| zlib | [1.4](https://github.com/madler/zlib/releases/tag/v1.4) | `02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584` |

The build uses XMPCore and XMPFiles with the optional C++ DOM and prebuilt plug-ins excluded. CMake supplies the pinned Expat and zlib libraries instead of Adobe's bundled C sources. Expat is static with DTD and general-entity support disabled. zlib is static. The adapter disables SDK locale-based legacy decoding. The Windows build sets the Windows 7 API target. The upstream Windows tooling requirements exceed Afterimage's target, and Expat warns that v142 is outside its official support. See [build and runtime validation](testing.md) and the [dependency notices](../THIRD_PARTY_NOTICES.md).

Exiv2 covers the format set but is GPL-licensed and was not linked. libexif was evaluated as an EXIF-only component and does not cover IPTC or XMP. Adobe's static libraries give direct access to all three standards at a boundary where Afterimage can preserve provenance. Dependency changes require parser qualification and review of the discovery version.

## Using discoveries in the Library

The read-only XMP sidecar overlay resolves approved descriptive fields by explicit property presence and retains embedded candidates. [XMP sidecars](xmp-sidecars.md)

The Library filters camera make and model, inclusive local capture dates, and flat keywords using persisted JPEG discoveries. [Photo-level resolver and filter rules](metadata-filtering.md)

RAW Asset discovery shares the normalized capture-time rules and supplies make, model, capture time, exposure time, aperture, photographic sensitivity, focal length, and lens identity to the RAW-primary resolver. [RAW lens identity](raw-lens-metadata.md) [Native RAW metadata](raw-metadata.md)
