# Read-only RAW lens identity

RAW discovery v3 opens the encoded source for identification with pinned LibRaw 0.22.3. Lens fields share the Asset snapshot and source SHA-256 with camera and capture metadata. Lens discovery has its own diagnostic state. The earlier RAW identity and capture settings remain valid from their previous qualified discovery versions.

## Evidence and precedence

The LibRaw EXIF callback reads `LensMake` (`0xA433`) and `LensModel` (`0xA434`). The adapter accepts ASCII and UTF-8 types and validates UTF-8, lengths, and control characters. It preserves spelling, punctuation, spacing, and case. The Exif IFD takes priority over IFD0. A selected standard model uses the make from its own directory where valid. Incompatible models at the same priority yield an ambiguous identity. Lower-priority observations can corroborate the selected model or flag a conflict.

The adapter also reads `LensSpecification` (`0xA432`) as four RATIONALs. It retains reduced fractions for minimum and maximum focal length, and the minimum f-number at each focal endpoint. Unknown components are omitted. A reversed focal range, invalid denominator, or malformed type is diagnosed. Capture focal length and shooting aperture remain independent fields. [CIPA Exif 3.1](https://www.cipa.jp/std/documents/download_e.html?CIPA_DC-008-2026-E=)

When standard LensModel is missing, the explicitly recorded Canon lens string from `imgdata.lens.makernotes.Lens` can supply a model with distinct LibRaw provenance. LibRaw may adjust spacing around a Canon prefix. No maker-note manufacturer was qualified. Other LibRaw lens strings, including `imgdata.lens.Lens`, are cross-checks or diagnostic evidence. This matters because LibRaw can populate lens fields from camera information in some format-specific paths.

The evidence records available LibRaw LensID, CamID, body and lens mounts and formats, plus separate IDs and names for teleconverters, adapters, and attachments. Identifier values use unsigned decimal text to preserve the full width. Zero and the LibRaw all-bits-set sentinel are omitted. Additional vendor sentinel meanings require vendor qualification. Accessory evidence prevents use of the Canon maker-note fallback while the standard identity remains eligible. Serial numbers are outside the discovery model.

There is no production vendor-ID table. A reported ID without a qualified name stays unknown, with the ID and context available for diagnosis. Qualification tests use synthetic entries to demonstrate a unique vendor-and-mount result, collisions, and ambiguity when mount or accessory information prevents qualification. A future production table needs review of its source, redistribution terms, and semantic data version.

## Photo resolution v4

For a RAW primary, the resolver reads the current RAW v3 snapshot and the first eligible JPEG companion by Asset ID. A valid RAW model wins. The resolver may fill a missing RAW make from the companion only when both model strings agree under the existing canonical Unicode normalization and full case folding. Both display strings retain their selected source spelling. Similar model names remain distinct. If the RAW model is missing, the companion may provide its own complete or model-only identity. A partial RAW make or unresolved RAW identity remains on the RAW record. When no model is available, the RAW make takes precedence if present.

The API retains both Asset snapshots and selected per-field origins. Differing comparable model or make values flag conflicts. Details identifies a JPEG model shown alongside an ambiguous or unknown RAW identity. JPEG-primary Details continues using its existing JPEG reader.

Schema 16 adds `asset_lens_evidence`, a cascading child of the rebuildable Asset snapshot. It persists identity state and bounded diagnostic observations. Standard and maker-note names use the existing metadata values and origins. Migration performs no source reads. Lens readiness uses RAW discovery v3, capture settings remain readable from v2 or v3, and camera identity/time remain readable from v1 through v3. The original four metadata filters still use their existing key semantics.

## Corpus

The eight established files have no separate JPEG companions. The comparison used the pinned LibRaw 0.22.3 probe and independent read-only ExifTool 13.64 output. The qualified x64 and x86 Windows Release runs produced identical results. Run the existing `darkroom-qt-shell-test -platform offscreen --verify-raw-metadata <corpus-directory>` mode to verify current stored output and original SHA-256. An em dash marks an absent field. Mount and format pairs are the pinned LibRaw body/lens ordinals. [RAW corpus hashes](raw-support.md#reproducible-camera-corpus)

| Camera | EXIF make | EXIF model | LibRaw maker-note string | ID / body ID (hex) | Mounts / formats | EXIF specification | Selected result |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Canon EOS 350D | — | — | — | FFFF / 80000189 | 5/5 · 1/0 | — | Unknown, unqualified reported ID |
| Canon EOS M50 | — | EF-M15-45mm f/3.5-6.3 IS STM | EF-M 15-45mm f/3.5-6.3 IS STM | 1039 / 412 | 3/3 · 1/1 | 15–45 mm, apertures unknown | Standard model |
| Canon PowerShot SX100 IS | — | — | — | — | 43/43 · 0/0 | — | Unknown |
| Fujifilm X-T1 | FUJIFILM | XF23mmF1.4 R | — | — / 1D2CF | 13/44 · 1/0 | 23–23 mm, f/1.4 and f/1.4 | Standard make and model |
| Leica M9 | — | — | — | 2003 / — | 17/17 · 2/2 | — | Unknown, unqualified reported ID |
| Minolta DiMAGE A2 | — | — | — | — / 7 | 43/43 · 0/0 | — | Unknown |
| Nikon D40 | — | — | — | 94402D532C3C9606 / — | 27/27 · 0/0 | — | Unknown, unqualified reported ID |
| Sony A6000 | — | E 18-55mm F3.5-5.6 OSS | — | 8011 / 138 | 40/40 · 1/1 | 18–55 mm, f/3.5 and f/5.6 | Standard model |

The observed numeric systems include Canon LensType, the Leica lens code with frame-selector bits, Nikon’s composite LensData/LensType identifier, and Sony’s E-mount LensType2. Their values are diagnostic and carry no production name mapping. LibRaw reported no teleconverter, adapter, or attachment observations in the corpus. The fixed-lens files provide no recorded model identity. [Validation](testing.md)

## Next phase for review

Proposed next is read-only XMP sidecar discovery. Review deterministic sidecar association and filename conventions, the first supported file types and field set, independent sidecar revision tracking, field-specific precedence for deliberate descriptive edits, and behavior for missing or conflicting sidecars.
