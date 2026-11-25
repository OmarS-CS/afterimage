# Architecture

| Layer | Responsibility |
| --- | --- |
| [Core](../src/core) | Strong IDs, domain objects, file inspection, hashing, and no-replace publication |
| [Catalog](../src/catalog) | Storage interfaces and query contracts |
| [Application](../src/application) | Library sessions, import planning, placement, and recovery |
| [Persistence](../src/persistence) | SQLite connections, transactions, migrations, and repository queries |
| [Composition](../src/bootstrap) | Library session creation and SQLite wiring |
| [Imaging](../src/imaging) | Bounded, Qt-free LibRaw adapter |
| [Frontend](../src/frontend) | Qt Widgets UI, image presentation, and JPEG export |

The application owns catalog orchestration. A library session owns one SQLite connection and uses it from one thread at a time. The window disables catalog access while workers borrow that session for import or relinking.

Preview, thumbnail, and export workers use file and settings snapshots. They do not use the catalog connection. The preview loader keeps the newest pending selection and discards results that belong to older selections. The grid schedules visible rows and invalidates cached images when source stamps change.

A filesystem publication and a SQLite commit are separate operations. Managed import verifies and publishes files before committing the catalog, then disarms its destination rollback guard. Export publishes a completed staging file without replacing an occupied destination. See the [ingestion](ingestion.md) and [catalog](catalog-and-persistence.md) guides for failure boundaries.

[CMake](../CMakeLists.txt) links SHA-256 and SQLite into the Qt-free core. The desktop links that core, Qt Widgets, and the imaging adapter. Keep these dependency directions when adding new features.
