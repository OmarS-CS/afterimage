# Manual Film Roll Management v1

The Library's **Film Rolls** section opens a roll's members using frame-number order. Choose **All Photos / Collections** to return to the regular Library scope and its existing sort choice. Use the **Manage Rolls** menu to create an empty roll, edit its information, delete it, assign or move selected photographs, remove members, and edit frame numbers. A roll can be organized before negative conversion or any other development.

## Identity and membership

Each roll has a strong `RollId`, a required display name, optional film stock and format, nominal ISO and notes. Names and descriptive strings are UTF-8. The repository trims ordinary leading and trailing whitespace in names, rejects empty names and NUL, and bounds names, stock and format to 256 UTF-8 bytes and notes to 4096 bytes. Nominal ISO is a positive integer or absent. Duplicate display names are permissible and the controls disambiguate equal names using their stable identifiers. Renaming preserves identity.

Each Photo may have zero or one film roll membership. Empty rolls are supported. A RAW/JPEG group has one Photo-level membership, and all of its Variants share it. Assigning an existing member to the same roll is idempotent. Moving members from another roll requires explicit confirmation and clears their old frame numbers. Removing a member or deleting its roll removes only the association. Roll deletion requires UI confirmation. Photo deletion cascades to its membership.

An optional frame number ranges from 0 to 2,147,483,647. Numbered frames are unique within a roll and sort in ascending numeric order. Unnumbered frames follow in canonical PhotoId order. Gaps are valid. Renaming a roll, assigning or removing Photos, and deleting a roll never renumbers existing members.

## Sequential numbering

Select multiple Photos from the same roll and choose **Number Selected Frames…**. The starting frame defaults to 1 and accepts zero. Assignments advance by one in the current visible Library row order. The dialog captures the selected Photo IDs, displayed labels and previous frame numbers before prompting. The preview shows the previous and proposed number of every selected Photo and explicitly asks for confirmation when existing numbers will be replaced. Conflicts with an unselected numbered member abort the proposal. Cancel leaves the catalog untouched.

**Edit Frame Number…** uses the same assignment operation for one selected Photo. Enter −1 to clear the number. The preview and conflict checks are identical. Frame values and membership are rechecked in the catalog transaction against the preview, preventing stale edits. The transaction clears only the selected old numbers before assigning the proposed values, permitting overlapping exchanges without violating uniqueness. A failure restores the entire previous state. Unselected members remain untouched.

## Library and catalog integration

Roll views reuse the existing catalog scope, rating, culling, descriptive search and metadata facets. Membership is applied before evaluation. Facet suggestions and incomplete metadata counts are scoped to the chosen roll. The regular Library sort choice is retained while the roll view uses frame order. The query cursor encodes numbered frames as a zero-prefixed, ten-digit decimal string, followed by an unnumbered bucket and PhotoId as the stable tie-breaker. The Library selection and preview retention rules apply when membership or frame assignments change.

Schema 27 introduces STRICT `film_rolls` and `film_roll_memberships` tables. Membership uses a unique PhotoId primary key and foreign keys to the roll and Photo with cascading deletes. A unique `(roll_id, frame_number)` constraint allows multiple unnumbered members through SQL NULL semantics, and an index serves roll-scoped traversal. The migration creates empty tables in the usual schema transaction. Catalog roll writes touch only organization state and perform no source-file access, metadata discovery, recipe change or render invalidation. Changing visibility can select a different Photo through the established Library workflow. Negative conversion and thumbnail identity remain independent of roll membership.

Shared roll corrections, batch editing, contact sheets, frame detection and strip extraction are deferred. [Validation](testing.md#manual-film-roll-management-v1)

## Performance qualification

The existing 10,000-Photo fixture assigns 36 Photos to a new roll and numbers them in one transaction for each operation. It then retrieves the 36-member page, applies a descriptive search, retrieves the matching page and counts the results. These are measured Release catalog operations, with the reduced host CPU allocation and compiler concurrency in effect.

| Configuration | Assign and number 36 | Browse 36 | Search and count |
| --- | ---: | ---: | ---: |
| Windows x64 Release | 4.323 ms | 1.564 ms | 94.100 ms |
| Windows x86 Release | 1.714 ms | 2.021 ms | 46.435 ms |
| Ubuntu x64 Release | 1.509 ms | 0.983 ms | 22.852 ms |

The trial uses persisted catalog metadata and a realistic roll size. These observations are affected by test-environment contention. The shared query and roll membership index are sufficient for this phase.
