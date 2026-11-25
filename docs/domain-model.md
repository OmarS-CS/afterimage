# Domain model

- `PhotoId` and `AssetId` are distinct strong UUID types. IDs have canonical lowercase string forms and parse UUID strings. Generation uses `CoCreateGuid` on Windows and `uuid_generate_random` on Linux/Unix. Path or file-state changes preserve asset identity.
- `Photo` represents one catalog entry. Rating is an integer from 0 through 5 with default 0. Favourite defaults to false. Pick state begins at `None` and supports `Picked` and `Rejected`.
- `Asset` associates a physical path and fingerprint with a photo. Roles are `Primary` and `Companion`. Availability begins at `Available` and can be set to `Missing`, `ModifiedExternally`, or `Unknown`. The presence of these states does not establish an automatic filesystem monitor.
- `FileFingerprint` combines byte size, modification time normalized to UTC Unix-epoch nanoseconds, and content hash. Inspection checks file metadata before and after incremental hashing and rejects a detected change. `Sha256FileHasher` reads in 1 MiB chunks. `FileHash` represents the algorithm and digest, with a 32-byte SHA-256 digest and 64-digit hex conversion.
- Photo identity, asset identity, content equivalence, and filesystem location have separate meanings. Import duplicate detection compares content hashes across catalog assets. Relinking a missing asset preserves its ID and checks size and content hash. The replacement's observed modification time may differ. Full fingerprint equality also includes metadata.

See [the catalog mapping](catalog-and-persistence.md) for the stored representations and [ingestion](ingestion.md) for the grouping rules.
