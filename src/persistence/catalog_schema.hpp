#pragma once

#include "sqlite_database.hpp"

namespace darkroom {

    inline constexpr int CATALOG_SCHEMA_VERSION = 11;
    inline constexpr int CATALOG_APPLICATION_ID = 0x4444524d; // DDRM

    [[nodiscard]] int catalogSchemaVersion(SqliteDatabase& database);

    void initializeCatalogSchema(SqliteDatabase& database);

    void openExistingCatalogSchema(SqliteDatabase& database);

} // namespace darkroom
