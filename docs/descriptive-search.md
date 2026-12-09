# Library descriptive metadata search

Enter plain text in the Library search field and press Enter or select **Search**. Clearing the field removes the search constraint. Search uses the Photo's resolved title, caption, creator, and copyright. A query can match across fields. For example, `Ansel Yosemite` can find Ansel in Creator and Yosemite in Caption. Search combines with camera, date, flat keyword, and culling filters. Results retain the catalog's Photo ID order and paging.

## Tokens and queries

Search v1 uses the same utf8proc 2.12.0 Unicode transformation as metadata facets. Stable canonical decomposition is followed by full locale-independent case folding and stable canonical composition. `Straße` and `STRASSE` match. Composed and decomposed accents match, and `Café` and `Cafe` are distinct. Display strings and provenance stay in their original form. [Unicode pin and comparison policy](metadata-filtering.md#comparison-keys-v1)

Letters are utf8proc categories Lu through Lo, and numbers are Nd through No. Marks Mn through Me join a letter or an already attached mark. An isolated mark or a mark immediately following a number acts as a separator. All other categories separate tokens. Thus `Jean-Luc` yields `jean luc`, `O'Connor` yields `o connor`, and `f/2.8` yields `f 2 8`. Spaces, punctuation, and line breaks delimit tokens. Adjacent letters in a script without spaces remain one token under this policy.

Every distinct query token must be present in at least one indexed field. Matching requires whole tokens. Words such as AND, OR, NOT, and NEAR are ordinary search terms. Quotes, asterisks, and parentheses are separators. The repository constructs quoted terms from the validated tokens and binds the resulting AND expression as a SQLite parameter. An empty or separator-only query is inactive. Invalid UTF-8, embedded NUL, more than 4,096 input bytes, and more than 64 tokens before deduplication produce a query error. The Library keeps its last applied query when that happens.

## Resolution and incomplete discovery

The projection uses the same representative JPEG selection and primary-Asset sidecar rules as Photo Details. A current, ready sidecar property claims that field, including explicit empties. A missing property uses the current representative JPEG value, when known. Only winning values are indexed. Losing embedded values remain in the metadata snapshot for provenance. Keyword and technical metadata use the existing facets.

Indexed tokens can establish a Match from a partial document. A miss is KnownNonMatch when all four fields could be evaluated. A ready or absent representative JPEG resolves absent values. An explicit sidecar property resolves its field independently. An observed malformed, unavailable, ambiguous, or version-stale sidecar leaves unclaimed fields uncertain. Ready embedded fallback text can still establish a match in that case. A missing, unavailable, malformed, or stale representative snapshot leaves unclaimed fields unevaluated. A sidecar recorded as missing falls back to the representative JPEG.

Any KnownNonMatch criterion excludes the Photo. Otherwise, every active criterion must match for the Photo to be returned. Remaining Photos are Unknown. The Library reports their count and existing unavailable/malformed subtotals. Query execution does not discover metadata or read image or sidecar files. External changes appear after existing discovery or catalog observations record them. A surviving selection retains its preview and export authorization.

## Catalog index

Schema 18 uses SQLite 3.54.1, the existing pinned amalgamation, with `SQLITE_ENABLE_FTS5` enabled. The SQLite adapter registers `darkroom_descriptive_v1` on each connection. The custom tokenizer uses the Qt-free metadata normalization function and Darkroom token boundaries. FTS5 supplies inverted-index membership and column identity. V1 does not use source offsets or rank results.

`descriptive_documents` is a derived Photo projection and the external content table for `descriptive_fts`. The projection includes a completion flag and failure diagnostics. Schema 17 migration derives it from stored snapshots without source reads. Metadata, availability, and Asset changes refresh the affected Photo inside the same SQLite transaction. Queries retrieve FTS posting matches and combine them with existing indexed facets. Exact counts evaluate the culling-qualified Photo set in SQLite.

The index semantics are version 1. They include the four fields, winner selection, Unicode policy, token boundaries, and query matching. Reopening replaces missing FTS storage or a stale version using the resolved snapshots. A normal Library open verifies FTS consistency against its external content and rebuilds on FTS-specific corruption. The scoped rebuild replaces only derived search data. Background discovery connections reuse healthy storage without repeating the full consistency check. The original metadata is stored separately and remains the recovery source. [Validation and performance](testing.md#descriptive-metadata-search-validation)

## Next phase for review

Propose manual Library collections with catalog-owned membership by Photo ID. Review collection naming and identity, add/remove and deletion behavior, and interaction with existing search, facets, and ordering. Saved queries and automatic membership are separate decisions.
