#pragma once

#include "persistence/sqlite_database.hpp"

namespace darkroom::test {

    inline void removeMetadataFilterStorage(SqliteDatabase& database)
    {
        database.execute("DROP VIEW photo_metadata_v1;"
                         "DROP TRIGGER invalidate_metadata_on_asset_revision;"
                         "DROP TABLE asset_metadata_unavailable;"
                         "DROP INDEX asset_metadata_key_v1;");
    }

    inline void removeAssetMetadataStorage(SqliteDatabase& database)
    {
        removeMetadataFilterStorage(database);
        database.execute("DROP TABLE asset_metadata_origins;"
                         "DROP TABLE asset_metadata_values;"
                         "DROP TABLE asset_metadata;");
    }

    inline void removeVariantStorage(SqliteDatabase& database)
    {
        removeAssetMetadataStorage(database);
        database.execute("DROP TRIGGER create_default_variant;"
                         "DROP TRIGGER protect_default_variant_delete;"
                         "DROP TRIGGER protect_default_variant_insert;"
                         "DROP TRIGGER protect_default_variant_update;"
                         "DROP TABLE photo_variants;");
    }

    inline void restoreSchemaEightEdits(SqliteDatabase& database)
    {
        removeVariantStorage(database);
        database.execute(R"sql(
            CREATE TABLE "photo_edits" (
                photo_id TEXT PRIMARY KEY NOT NULL REFERENCES photos(id) ON DELETE CASCADE,
                exposure_tenths INTEGER NOT NULL CHECK(exposure_tenths BETWEEN -50 AND 50),
                recipe_version INTEGER NOT NULL CHECK(recipe_version IN (1, 2, 3, 4)),
                rendered_red_thousandths INTEGER NOT NULL DEFAULT 1000
                    CHECK(rendered_red_thousandths BETWEEN 250 AND 4000),
                rendered_green_thousandths INTEGER NOT NULL DEFAULT 1000
                    CHECK(rendered_green_thousandths BETWEEN 250 AND 4000),
                rendered_blue_thousandths INTEGER NOT NULL DEFAULT 1000
                    CHECK(rendered_blue_thousandths BETWEEN 250 AND 4000),
                master_curve_points TEXT NOT NULL DEFAULT '0,0;1,1'
                    CHECK(length(master_curve_points) BETWEEN 7 AND 191),
                CHECK(recipe_version >= 3 OR (rendered_red_thousandths = 1000
                    AND rendered_green_thousandths = 1000 AND rendered_blue_thousandths = 1000)),
                CHECK(recipe_version = 4 OR master_curve_points = '0,0;1,1')
            ) STRICT;
            PRAGMA user_version = 8;
        )sql");
    }

} // namespace darkroom::test
