#pragma once

#include "persistence/sqlite_database.hpp"

#include <vector>

namespace afterimage::test {

    inline void dropNoiseReductionStorage(SqliteDatabase& database)
    {
        database.execute("ALTER TABLE photo_variants DROP COLUMN noise_luminance_v1;"
                         "ALTER TABLE photo_variants DROP COLUMN noise_chrominance_v1;"
                         "ALTER TABLE photo_variants DROP COLUMN noise_radius_v1;");
    }

    inline void dropSharpeningStorage(SqliteDatabase& database)
    {
        dropNoiseReductionStorage(database);
        database.execute("ALTER TABLE photo_variants DROP COLUMN sharpen_amount_v1;"
                         "ALTER TABLE photo_variants DROP COLUMN sharpen_radius_v1;"
                         "ALTER TABLE photo_variants DROP COLUMN sharpen_threshold_v1;");
    }

    inline void dropSaturationVibranceStorage(SqliteDatabase& database)
    {
        dropSharpeningStorage(database);
        database.execute("DROP TABLE film_roll_memberships; DROP TABLE film_rolls;"
                         "ALTER TABLE photo_variants DROP COLUMN negative_v1;"
                         "ALTER TABLE photo_variants DROP COLUMN saturation_v1;"
                         "ALTER TABLE photo_variants DROP COLUMN vibrance_v1;");
    }

    inline void dropCaptureOrderStorage(SqliteDatabase& database)
    {
        dropSaturationVibranceStorage(database);
        database.execute("ALTER TABLE photo_variants DROP COLUMN highlights_v1; ALTER TABLE photo_variants DROP COLUMN shadows_v1;"
                         "ALTER TABLE photo_variants DROP COLUMN straightening_v1;"
                         "ALTER TABLE photo_variants DROP COLUMN rotation_v1;"
                         "ALTER TABLE photo_variants DROP COLUMN crop;");
        std::vector<std::string> triggers;
        {
            auto query = database.prepare("SELECT name FROM sqlite_schema WHERE type = 'trigger'"
                                          " AND name GLOB 'capture_order_*'");
            while (query.step())
                triggers.push_back(query.columnText(0));
        }
        for (const auto& trigger : triggers)
            database.execute("DROP TRIGGER " + trigger);
        database.execute("DROP VIEW refresh_capture_order_v1; DROP VIEW resolved_capture_order_v1;"
                         " DROP TABLE photo_capture_order_v1;");
    }

    inline void dropCollectionStorage(SqliteDatabase& database)
    {
        dropCaptureOrderStorage(database);
        database.execute("DROP TABLE collection_memberships; DROP TABLE collections;");
    }

    inline void dropDescriptiveSearchStorage(SqliteDatabase& database)
    {
        dropCollectionStorage(database);
        std::vector<std::string> triggers;
        {
            auto query = database.prepare("SELECT name FROM sqlite_schema WHERE type = 'trigger'"
                                          " AND (name GLOB 'descriptive_*'"
                                          " OR name = 'refresh_descriptive_document_insert')");
            while (query.step())
                triggers.push_back(query.columnText(0));
        }
        for (const auto& trigger : triggers)
            database.execute("DROP TRIGGER " + trigger);
        database.execute(
            "DROP VIEW refresh_descriptive_document; DROP VIEW photo_descriptive_fields_v1;"
            "DROP TABLE descriptive_fts; DROP TABLE descriptive_documents;"
            "DROP TABLE descriptive_search_version;");
    }

    inline void dropSidecarStorage(SqliteDatabase& database)
    {
        dropDescriptiveSearchStorage(database);
        database.execute("DROP VIEW photo_xmp_v1; DROP TABLE asset_xmp_values;"
                         "DROP TABLE asset_xmp_sidecars;");
    }

    inline void dropLensEvidenceStorage(SqliteDatabase& database)
    {
        dropSidecarStorage(database);
        auto sql = [&] {
            auto query = database.prepare(
                "SELECT sql FROM sqlite_schema WHERE name = 'photo_metadata_sources_v3'");
            if (!query.step())
                throw std::runtime_error("Missing metadata sources view");
            return query.columnText(0);
        }();
        const std::string from = "r.discovery_version IN (2, 3)";
        for (auto pos = sql.find(from); pos != std::string::npos; pos = sql.find(from, pos))
            sql.replace(pos, from.size(), "r.discovery_version = 2");
        database.execute("DROP TABLE asset_lens_evidence; DROP VIEW photo_metadata_sources_v3;");
        database.execute(sql);
    }

    inline void dropCaptureSettingsStorage(SqliteDatabase& database)
    {
        dropSidecarStorage(database);
        database.execute("DROP TABLE asset_lens_evidence;"
                         "DROP VIEW photo_metadata_fields_v3;"
                         "DROP VIEW photo_metadata_sources_v3;"
                         "ALTER TABLE asset_metadata DROP COLUMN capture_settings_malformed;"
                         "ALTER TABLE asset_metadata_values DROP COLUMN sensitivity_kind;");
    }

    inline void dropMetadataFilterObjects(SqliteDatabase& database)
    {
        dropCaptureSettingsStorage(database);
        database.execute("DROP VIEW photo_metadata_fields_v2;"
                         "DROP VIEW photo_metadata_sources_v2;"
                         "DROP VIEW photo_metadata_v1;"
                         "DROP TRIGGER invalidate_metadata_on_asset_revision;"
                         "DROP TABLE asset_metadata_unavailable;"
                         "DROP INDEX asset_metadata_key_v1;");
    }

    inline void removeMetadataFilterStorage(SqliteDatabase& database)
    {
        dropMetadataFilterObjects(database);
        const auto schema12Definition = [&](const char* table) {
            auto query = database.prepare("SELECT sql FROM sqlite_schema WHERE name = ?1");
            query.bindText(1, table);
            if (!query.step())
                throw std::runtime_error("Missing metadata fixture table");
            auto sql = query.columnText(0);
            const std::string check = "standard BETWEEN 0 AND 3";
            sql.replace(sql.find(check), check.size(), "standard BETWEEN 0 AND 2");
            return sql;
        };
        const auto values = schema12Definition("asset_metadata_values");
        const auto origins = schema12Definition("asset_metadata_origins");
        database.execute("ALTER TABLE asset_metadata DROP COLUMN container;"
                         "ALTER TABLE asset_metadata_origins RENAME TO fixture_origins;"
                         "ALTER TABLE asset_metadata_values RENAME TO fixture_values;");
        database.execute(values);
        database.execute(origins);
        database.execute("INSERT INTO asset_metadata_values SELECT * FROM fixture_values;"
                         "INSERT INTO asset_metadata_origins SELECT * FROM fixture_origins;"
                         "DROP TABLE fixture_origins; DROP TABLE fixture_values;");
    }

    inline void removeAssetMetadataStorage(SqliteDatabase& database)
    {
        dropMetadataFilterObjects(database);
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

} // namespace afterimage::test
