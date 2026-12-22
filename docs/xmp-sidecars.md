# Read-only XMP sidecar discovery

Discovery v1 uses the pinned Adobe XMP Toolkit 2025.03 stack. The same bounded XML preflight as embedded JPEG metadata rejects DTDs and limits nesting to 32 and element count to 4,096. Sidecars must contain RDF and use UTF-8 or UTF-16. A sidecar must fit in 4 MiB. Discovery bounds normalized output to 512 values with up to 8,192 UTF-8 bytes each.

Validated UTF-8 packets are transcoded in memory to UTF-16 for Adobe. This bypasses the pinned SDK’s UTF-8 repair path, which can replace valid hexadecimal character references with spaces. The original bytes supply the SHA-256. JPEG embedded XMP continues through its existing parser path.

## Association

Discovery searches the image’s directory. It matches the prefix before the final XMP extension to the image filename exactly. The four-character extension accepts ASCII case variants, including `.XMP`. There is no locale-dependent stem matching.

- RAW and JPEG support `<image filename>.xmp`. This takes precedence when present, including when the selected packet is empty of approved fields or malformed.
- A RAW can fall back to `<stem>.xmp` when it is the only eligible RAW of that stem in the directory. A same-stem JPEG uses its own full-filename form. Another RAW with the same stem, or multiple spelling variants of the chosen sidecar extension on a case-sensitive filesystem, makes the association ambiguous.
- A spelling that explicitly names another supported image takes precedence over a coinciding RAW stem. An unavailable RAW retains an already observed stem association while there is no competing RAW. Extension-qualified association can be identified by its Asset path while the image is unavailable. The sidecar must be a regular file. Symlinks, directories, and unavailable file paths are diagnosed.

The stem association follows Adobe’s side-by-side Camera Raw convention. The extension-qualified form is Afterimage’s explicit association for RAW and JPEG. [Adobe Camera Raw settings](https://helpx.adobe.com/camera-raw/desktop/get-started/overview-and-setup/camera-raw-settings.html)

## Descriptive precedence

| Field | XMP property | Selection when present |
| --- | --- | --- |
| Title | `dc:title` | `x-default`, then the Toolkit’s localized-text fallback |
| Caption | `dc:description` | `x-default`, then the Toolkit’s localized-text fallback |
| Creator | `dc:creator` | First item |
| Copyright | `dc:rights` | `x-default`, then the Toolkit’s localized-text fallback |
| Rating | `xmp:Rating` | Embedded-metadata rating convention of −1 or 0 through 5 |
| Label | `xmp:Label` | Authored text |
| Flat keywords | `dc:subject` | Entire authored set, retaining first spelling for each canonical Unicode case-folded key |

For each supported property, a valid present value wins. An explicit empty scalar or array claims the field and clears its embedded value. An absent property inherits the existing embedded value. An explicit subject property replaces the embedded keyword set as a whole, including when its set is empty. Sidecar rating and label are independent of Afterimage culling and workflow ratings.

For a RAW Photo, the primary RAW sidecar overlays descriptive values from the existing representative JPEG, when available. The companion’s sidecar is visible when inspecting that companion Asset. JPEG-primary Details overlays the primary JPEG’s own embedded values. The resolver keeps embedded candidates with their original values and origins. Details displays one resolved value per field and identifies sidecar origin or conflict in its tooltip. Technical and Adobe development properties stay outside this overlay.

## Revision, availability, and filters

Schema 17 stores the associated Asset ID, observed image path, sidecar path, independent SHA-256, discovery version, status, and ordered values. A zero-length property value preserves explicit presence. The image path scopes the cached association so relinking triggers discovery for the new location. Sidecar bytes have no role in image source revision, Variant identity, or render keys.

The Details worker reads the selected packet once into a bounded buffer, checks file identity and association around the read, and reuses a saved result after a matching SHA-256 and version. The source files stay read-only. A missing previously observed sidecar, malformed packet, unreadable file, or ambiguous association disables the override and surfaces a diagnostic. No sidecar is a normal absence. A malformed supported property makes that packet unusable and restores the embedded layer.

The catalog replaces the sidecar snapshot and keyword index entries in one transaction. A case-folded sidecar subject index provides flat membership and facet options when the property is present. Otherwise those queries use the existing representative JPEG. Camera and date queries retain their technical metadata rules. Filtering reads saved snapshots. External file changes become visible on Details discovery or explicit refresh.

The same transaction refreshes the Photo's descriptive search document. Explicit empties remove embedded text from search, and a losing embedded candidate stays available as provenance. [Descriptive search](descriptive-search.md)

## Managed import

Preview Import uses the same association engine. Managed Copy and Move carry confirmed sidecars with their owner, preserving the stem or extension-qualified form when a group is renamed. Leave In Place uses the existing source association. Destination metadata is discovered on demand after verified publication. [Managed import and recovery](ingestion.md#managed-sidecar-units)
