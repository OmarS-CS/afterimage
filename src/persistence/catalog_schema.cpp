#include "catalog_schema.hpp"
#include "core/asset_metadata.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace afterimage {

    namespace {

        bool hasUserSchemaObjects(SqliteDatabase& database)
        {
            auto statement = database.prepare("SELECT 1 "
                                              "FROM sqlite_schema "
                                              "WHERE name NOT GLOB 'sqlite_*' "
                                              "  AND type IN ("
                                              "      'table', "
                                              "      'index', "
                                              "      'view', "
                                              "      'trigger'"
                                              "  ) "
                                              "LIMIT 1;");

            return statement.step();
        }

        void migrateVersion0To1(SqliteDatabase& database)
        {
            database.execute(
                R"sql(

        CREATE TABLE photos (
            id TEXT PRIMARY KEY NOT NULL
                CHECK(length(id) = 36),

            rating INTEGER NOT NULL DEFAULT 0
                CHECK(rating BETWEEN 0 AND 5),

            favourite INTEGER NOT NULL DEFAULT 0
                CHECK(favourite IN (0, 1)),

            pick_state INTEGER NOT NULL DEFAULT 0
                CHECK(pick_state IN (0, 1, 2))
        ) STRICT;


        CREATE TABLE assets (
            id TEXT PRIMARY KEY NOT NULL
                CHECK(length(id) = 36),

            photo_id TEXT NOT NULL
                CHECK(length(photo_id) = 36)
                REFERENCES photos(id)
                ON DELETE CASCADE,

            path TEXT NOT NULL
                CHECK(length(path) > 0),

            role INTEGER NOT NULL
                CHECK(role IN (0, 1)),

            availability INTEGER NOT NULL
                CHECK(availability IN (0, 1, 2, 3)),

            size_bytes INTEGER NOT NULL
                CHECK(size_bytes >= 0),

            modified_time_utc_ns INTEGER NOT NULL,

            hash_algorithm INTEGER NOT NULL
                CHECK(hash_algorithm = 1),

            content_hash BLOB NOT NULL
                CHECK(length(content_hash) = 32)
        ) STRICT;


        CREATE INDEX assets_photo_id_index
            ON assets(photo_id);

        )sql");

            database.execute("PRAGMA user_version = 1;");
        }

        void migrateVersion1To2(SqliteDatabase& database)
        {
            database.execute("CREATE INDEX assets_content_hash_index "
                             "ON assets("
                             "hash_algorithm, "
                             "content_hash"
                             ");");

            database.execute("PRAGMA user_version = 2;");
        }

        void migrateVersion2To3(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE TABLE managed_imports (
                    photo_id TEXT PRIMARY KEY NOT NULL CHECK(length(photo_id) = 36),
                    staging_file TEXT NOT NULL CHECK(length(staging_file) > 0),
                    move_sources INTEGER NOT NULL CHECK(move_sources IN (0, 1)),
                    catalog_committed INTEGER NOT NULL DEFAULT 0 CHECK(catalog_committed IN (0, 1))
                ) STRICT;

                CREATE TABLE managed_import_files (
                    photo_id TEXT NOT NULL REFERENCES managed_imports(photo_id) ON DELETE CASCADE,
                    ordinal INTEGER NOT NULL CHECK(ordinal >= 0),
                    source TEXT NOT NULL CHECK(length(source) > 0),
                    destination TEXT NOT NULL CHECK(length(destination) > 0),
                    source_recovery TEXT NOT NULL,
                    destination_recovery TEXT NOT NULL,
                    PRIMARY KEY (photo_id, ordinal)
                ) STRICT;

                PRAGMA user_version = 3;
            )sql");
        }

        void migrateVersion4To5(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE TABLE photo_edits (
                    photo_id TEXT PRIMARY KEY NOT NULL REFERENCES photos(id) ON DELETE CASCADE,
                    exposure_tenths INTEGER NOT NULL CHECK(exposure_tenths BETWEEN -50 AND 50)
                ) STRICT;

                PRAGMA user_version = 5;
            )sql");
        }

        void migrateVersion5To6(SqliteDatabase& database)
        {
            database.execute(R"sql(
                ALTER TABLE photo_edits ADD COLUMN recipe_version INTEGER NOT NULL DEFAULT 1
                    CHECK(recipe_version IN (1, 2));
                PRAGMA user_version = 6;
            )sql");
        }

        void migrateVersion6To7(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE TABLE photo_edits_new (
                    photo_id TEXT PRIMARY KEY NOT NULL REFERENCES photos(id) ON DELETE CASCADE,
                    exposure_tenths INTEGER NOT NULL CHECK(exposure_tenths BETWEEN -50 AND 50),
                    recipe_version INTEGER NOT NULL CHECK(recipe_version IN (1, 2, 3)),
                    rendered_red_thousandths INTEGER NOT NULL DEFAULT 1000
                        CHECK(rendered_red_thousandths BETWEEN 250 AND 4000),
                    rendered_green_thousandths INTEGER NOT NULL DEFAULT 1000
                        CHECK(rendered_green_thousandths BETWEEN 250 AND 4000),
                    rendered_blue_thousandths INTEGER NOT NULL DEFAULT 1000
                        CHECK(rendered_blue_thousandths BETWEEN 250 AND 4000),
                    CHECK(recipe_version = 3 OR (rendered_red_thousandths = 1000
                        AND rendered_green_thousandths = 1000 AND rendered_blue_thousandths = 1000))
                ) STRICT;

                INSERT INTO photo_edits_new(photo_id, exposure_tenths, recipe_version)
                    SELECT photo_id, exposure_tenths, recipe_version FROM photo_edits;
                DROP TABLE photo_edits;
                ALTER TABLE photo_edits_new RENAME TO photo_edits;
                PRAGMA user_version = 7;
            )sql");
        }

        void migrateVersion7To8(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE TABLE photo_edits_new (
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

                INSERT INTO photo_edits_new(photo_id, exposure_tenths, recipe_version,
                    rendered_red_thousandths, rendered_green_thousandths, rendered_blue_thousandths)
                    SELECT photo_id, exposure_tenths, recipe_version, rendered_red_thousandths,
                        rendered_green_thousandths, rendered_blue_thousandths FROM photo_edits;
                DROP TABLE photo_edits;
                ALTER TABLE photo_edits_new RENAME TO photo_edits;
                PRAGMA user_version = 8;
            )sql");
        }

        void migrateVersion8To9(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE TABLE photo_variants (
                    id TEXT PRIMARY KEY NOT NULL CHECK(length(id) = 36)
                        DEFAULT (lower(hex(randomblob(4)) || '-' || hex(randomblob(2)) ||
                            '-4' || substr(hex(randomblob(2)), 2) || '-' ||
                            substr('89ab', (random() & 3) + 1, 1) ||
                            substr(hex(randomblob(2)), 2) || '-' || hex(randomblob(6)))),
                    photo_id TEXT NOT NULL REFERENCES photos(id) ON DELETE CASCADE,
                    copy_number INTEGER NOT NULL CHECK(copy_number >= 0),
                    exposure_tenths INTEGER NOT NULL DEFAULT 0 CHECK(exposure_tenths BETWEEN -50 AND 50),
                    recipe_version INTEGER NOT NULL DEFAULT 4 CHECK(recipe_version IN (1, 2, 3, 4)),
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
                    CHECK(recipe_version = 4 OR master_curve_points = '0,0;1,1'),
                    UNIQUE(photo_id, copy_number)
                ) STRICT;

                INSERT INTO photo_variants(photo_id, copy_number, exposure_tenths, recipe_version,
                    rendered_red_thousandths, rendered_green_thousandths, rendered_blue_thousandths,
                    master_curve_points)
                    SELECT photo_id, 0, exposure_tenths, recipe_version, rendered_red_thousandths,
                        rendered_green_thousandths, rendered_blue_thousandths, master_curve_points
                    FROM photo_edits;
                INSERT INTO photo_variants(photo_id, copy_number)
                    SELECT id, 0 FROM photos WHERE id NOT IN (SELECT photo_id FROM photo_edits);
                DROP TABLE photo_edits;

                CREATE TRIGGER create_default_variant AFTER INSERT ON photos BEGIN
                    INSERT INTO photo_variants(photo_id, copy_number) VALUES (NEW.id, 0);
                    SELECT RAISE(ABORT, 'Missing default variant')
                        WHERE NOT EXISTS (
                            SELECT 1 FROM photo_variants WHERE photo_id = NEW.id AND copy_number = 0
                        );
                END;
                CREATE TRIGGER protect_default_variant_delete BEFORE DELETE ON photo_variants
                    WHEN OLD.copy_number = 0 AND EXISTS (SELECT 1 FROM photos WHERE id = OLD.photo_id)
                BEGIN
                    SELECT RAISE(ABORT, 'Cannot delete default variant');
                END;
                CREATE TRIGGER protect_default_variant_insert BEFORE INSERT ON photo_variants
                    WHEN EXISTS (SELECT 1 FROM photo_variants WHERE copy_number = 0 AND
                        (id = NEW.id OR (photo_id = NEW.photo_id AND NEW.copy_number = 0)))
                BEGIN
                    SELECT RAISE(ABORT, 'Cannot replace default variant');
                END;
                CREATE TRIGGER protect_default_variant_update
                    BEFORE UPDATE OF id, photo_id, copy_number ON photo_variants
                    WHEN (OLD.copy_number = 0 AND
                        (NEW.id <> OLD.id OR NEW.photo_id <> OLD.photo_id OR NEW.copy_number <> 0))
                        OR EXISTS (SELECT 1 FROM photo_variants WHERE copy_number = 0 AND id <> OLD.id
                            AND (id = NEW.id OR (photo_id = NEW.photo_id AND NEW.copy_number = 0)))
                BEGIN
                    SELECT RAISE(ABORT, 'Cannot change default variant identity');
                END;
                PRAGMA user_version = 9;
            )sql");
        }

        void migrateVersion9To10(SqliteDatabase& database)
        {
            database.execute(R"sql(
                ALTER TABLE photo_variants ADD COLUMN source_version INTEGER NOT NULL DEFAULT 3
                    CHECK(source_version IN (1, 2, 3));
                ALTER TABLE photo_variants ADD COLUMN raw_source_mode INTEGER NOT NULL DEFAULT 0
                    CHECK(raw_source_mode IN (0, 1, 2) AND (source_version = 3 OR raw_source_mode = 0));
                UPDATE photo_variants SET source_version = CASE recipe_version WHEN 1 THEN 1 ELSE 2 END;
                PRAGMA user_version = 10;
            )sql");
        }

        void migrateVersion10To11(SqliteDatabase& database)
        {
            database.execute(R"sql(
                ALTER TABLE photo_variants ADD COLUMN encoded_color_version INTEGER NOT NULL DEFAULT 1
                    CHECK(encoded_color_version IN (0, 1));
                UPDATE photo_variants SET encoded_color_version = 0;
                PRAGMA user_version = 11;
            )sql");
        }

        void migrateVersion11To12(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE TABLE asset_metadata (
                    asset_id TEXT PRIMARY KEY NOT NULL REFERENCES assets(id) ON DELETE CASCADE,
                    content_hash BLOB NOT NULL CHECK(length(content_hash) = 32),
                    discovery_version INTEGER NOT NULL CHECK(discovery_version > 0),
                    status INTEGER NOT NULL CHECK(status BETWEEN 0 AND 2)
                ) STRICT;
                CREATE TABLE asset_metadata_values (
                    asset_id TEXT NOT NULL REFERENCES asset_metadata(asset_id) ON DELETE CASCADE,
                    position INTEGER NOT NULL CHECK(position BETWEEN 0 AND 511),
                    field INTEGER NOT NULL CHECK(field BETWEEN 0 AND 21),
                    value TEXT NOT NULL CHECK(length(value) BETWEEN 1 AND 8192),
                    standard INTEGER NOT NULL CHECK(standard BETWEEN 0 AND 2),
                    location INTEGER NOT NULL CHECK(location BETWEEN 0 AND 1),
                    property TEXT NOT NULL CHECK(length(property) BETWEEN 1 AND 256),
                    conflict INTEGER NOT NULL CHECK(conflict IN (0, 1)),
                    PRIMARY KEY(asset_id, position)
                ) STRICT;
                CREATE TABLE asset_metadata_origins (
                    asset_id TEXT NOT NULL,
                    position INTEGER NOT NULL,
                    ordinal INTEGER NOT NULL CHECK(ordinal BETWEEN 0 AND 511),
                    standard INTEGER NOT NULL CHECK(standard BETWEEN 0 AND 2),
                    location INTEGER NOT NULL CHECK(location BETWEEN 0 AND 1),
                    property TEXT NOT NULL CHECK(length(property) BETWEEN 1 AND 256),
                    PRIMARY KEY(asset_id, position, ordinal),
                    FOREIGN KEY(asset_id, position) REFERENCES asset_metadata_values(asset_id, position)
                        ON DELETE CASCADE
                ) STRICT;
                PRAGMA user_version = 12;
            )sql");
        }

        void migrateVersion12To13(SqliteDatabase& database)
        {
            static_assert(static_cast<int>(MetadataField::Captured) == 0
                && static_cast<int>(MetadataField::CameraMake) == 1
                && static_cast<int>(MetadataField::CameraModel) == 2
                && static_cast<int>(MetadataField::Keyword) == 17);
            database.execute(R"sql(
                CREATE INDEX asset_metadata_key_v1 ON asset_metadata_values
                    (asset_id, field, darkroom_metadata_key_v1(field, value))
                    WHERE field IN (0, 1, 2, 17);
                CREATE TABLE asset_metadata_unavailable (
                    asset_id TEXT PRIMARY KEY NOT NULL REFERENCES assets(id) ON DELETE CASCADE
                ) STRICT;
                CREATE TRIGGER invalidate_metadata_on_asset_revision
                AFTER UPDATE OF content_hash ON assets
                WHEN NEW.content_hash <> OLD.content_hash BEGIN
                    DELETE FROM asset_metadata WHERE asset_id = OLD.id;
                    DELETE FROM asset_metadata_unavailable WHERE asset_id = OLD.id;
                END;
                CREATE VIEW photo_metadata_v1 AS
                    SELECT ph.id AS photo_id, representative.id AS asset_id,
                           representative.availability, snapshot.discovery_version,
                           snapshot.status, unavailable.asset_id IS NOT NULL AS unavailable
                    FROM photos ph
                    LEFT JOIN assets primary_asset ON primary_asset.id = (
                        SELECT a.id FROM assets a WHERE a.photo_id = ph.id AND a.role = 0
                        ORDER BY a.id LIMIT 1
                    )
                    LEFT JOIN assets representative ON representative.id = CASE
                        darkroom_metadata_source_v1(COALESCE(primary_asset.path, ''))
                        WHEN 2 THEN primary_asset.id
                        WHEN 1 THEN (
                            SELECT c.id FROM assets c WHERE c.photo_id = ph.id AND c.role = 1
                              AND darkroom_metadata_source_v1(c.path) = 2
                            ORDER BY c.id LIMIT 1
                        ) END
                    LEFT JOIN asset_metadata snapshot ON snapshot.asset_id = representative.id
                    LEFT JOIN asset_metadata_unavailable unavailable
                        ON unavailable.asset_id = representative.id;
                PRAGMA user_version = 13;
            )sql");
        }

        void migrateVersion13To14(SqliteDatabase& database)
        {
            database.execute(R"sql(
                ALTER TABLE asset_metadata ADD COLUMN container INTEGER NOT NULL DEFAULT 0
                    CHECK(container IN (0, 1));
                DROP INDEX asset_metadata_key_v1;
                ALTER TABLE asset_metadata_origins RENAME TO asset_metadata_origins_v13;
                ALTER TABLE asset_metadata_values RENAME TO asset_metadata_values_v13;
                CREATE TABLE asset_metadata_values (
                    asset_id TEXT NOT NULL REFERENCES asset_metadata(asset_id) ON DELETE CASCADE,
                    position INTEGER NOT NULL CHECK(position BETWEEN 0 AND 511),
                    field INTEGER NOT NULL CHECK(field BETWEEN 0 AND 21),
                    value TEXT NOT NULL CHECK(length(value) BETWEEN 1 AND 8192),
                    standard INTEGER NOT NULL CHECK(standard BETWEEN 0 AND 3),
                    location INTEGER NOT NULL CHECK(location BETWEEN 0 AND 1),
                    property TEXT NOT NULL CHECK(length(property) BETWEEN 1 AND 256),
                    conflict INTEGER NOT NULL CHECK(conflict IN (0, 1)),
                    PRIMARY KEY(asset_id, position)
                ) STRICT;
                CREATE TABLE asset_metadata_origins (
                    asset_id TEXT NOT NULL,
                    position INTEGER NOT NULL,
                    ordinal INTEGER NOT NULL CHECK(ordinal BETWEEN 0 AND 511),
                    standard INTEGER NOT NULL CHECK(standard BETWEEN 0 AND 3),
                    location INTEGER NOT NULL CHECK(location BETWEEN 0 AND 1),
                    property TEXT NOT NULL CHECK(length(property) BETWEEN 1 AND 256),
                    PRIMARY KEY(asset_id, position, ordinal),
                    FOREIGN KEY(asset_id, position) REFERENCES asset_metadata_values(asset_id, position)
                        ON DELETE CASCADE
                ) STRICT;
                INSERT INTO asset_metadata_values SELECT * FROM asset_metadata_values_v13;
                INSERT INTO asset_metadata_origins SELECT * FROM asset_metadata_origins_v13;
                DROP TABLE asset_metadata_origins_v13;
                DROP TABLE asset_metadata_values_v13;
                CREATE INDEX asset_metadata_key_v1 ON asset_metadata_values
                    (asset_id, field, darkroom_metadata_key_v1(field, value))
                    WHERE field IN (0, 1, 2, 17);

                CREATE VIEW photo_metadata_sources_v2 AS
                    SELECT jpeg.photo_id, jpeg.asset_id AS jpeg_id, primary_raw.id AS raw_id,
                           COALESCE(jpeg.availability = 0 AND NOT jpeg.unavailable
                               AND j.container = 0 AND jpeg.discovery_version = 1
                               AND jpeg.status IN (0, 1), 0) AS jpeg_ready,
                           COALESCE(primary_raw.availability = 0 AND ru.asset_id IS NULL
                               AND r.container = 1 AND r.discovery_version = 1, 0) AS raw_current,
                           COALESCE(r.status IN (0, 1), 0) AS raw_complete,
                           COALESCE(jpeg.unavailable OR jpeg.availability = 1, 0) AS jpeg_unavailable,
                           COALESCE(jpeg.availability = 0 AND jpeg.discovery_version = 1
                               AND jpeg.status = 2, 0) AS jpeg_malformed,
                           COALESCE(ru.asset_id IS NOT NULL OR primary_raw.availability = 1, 0)
                               AS raw_unavailable,
                           COALESCE(primary_raw.availability = 0 AND r.discovery_version = 1
                               AND r.status = 2, 0) AS raw_malformed
                    FROM photo_metadata_v1 jpeg
                    LEFT JOIN asset_metadata j ON j.asset_id = jpeg.asset_id
                    LEFT JOIN assets primary_raw ON primary_raw.id = (
                        SELECT a.id FROM assets a WHERE a.photo_id = jpeg.photo_id AND a.role = 0
                        ORDER BY a.id LIMIT 1
                    ) AND darkroom_metadata_source_v1(primary_raw.path) = 1
                    LEFT JOIN asset_metadata r ON r.asset_id = primary_raw.id
                    LEFT JOIN asset_metadata_unavailable ru ON ru.asset_id = primary_raw.id;

                CREATE VIEW photo_metadata_fields_v2 AS
                    WITH fields(field) AS (VALUES (0), (1), (2), (17)),
                    candidates AS (
                        SELECT s.*, fields.field,
                            s.raw_current AND fields.field <> 17 AND EXISTS (
                                SELECT 1 FROM asset_metadata_values v
                                WHERE v.asset_id = s.raw_id AND v.field = fields.field
                                  AND v.field IN (0, 1, 2, 17)
                                  AND darkroom_metadata_key_v1(v.field, v.value) IS NOT NULL
                            ) AS raw_has,
                            s.jpeg_ready AND EXISTS (
                                SELECT 1 FROM asset_metadata_values v
                                WHERE v.asset_id = s.jpeg_id AND v.field = fields.field
                                  AND v.field IN (0, 1, 2, 17)
                                  AND darkroom_metadata_key_v1(v.field, v.value) IS NOT NULL
                            ) AS jpeg_has
                        FROM photo_metadata_sources_v2 s CROSS JOIN fields
                    )
                    SELECT photo_id, field,
                        CASE WHEN raw_has THEN raw_id WHEN jpeg_has THEN jpeg_id END AS asset_id,
                        CASE WHEN raw_has AND jpeg_has THEN jpeg_id END AS companion_id,
                        CASE WHEN raw_has OR jpeg_has THEN 1
                             WHEN field = 17 OR raw_id IS NULL THEN jpeg_ready
                             ELSE raw_current AND raw_complete AND (jpeg_id IS NULL OR jpeg_ready)
                        END AS known
                    FROM candidates;
                PRAGMA user_version = 14;
            )sql");
        }

        void createMetadataSourcesV3(SqliteDatabase& database, bool lensDiscovery)
        {
            std::string sql = R"sql(
                CREATE VIEW photo_metadata_sources_v3 AS
                    SELECT s.photo_id, s.jpeg_id, s.raw_id, s.jpeg_ready, s.raw_complete,
                           s.jpeg_unavailable, s.jpeg_malformed, s.raw_unavailable,
                           COALESCE(r.capture_settings_malformed, 0) AS settings_malformed,
                           (s.raw_current OR COALESCE(a.availability = 0 AND NOT s.raw_unavailable
                               AND r.container = 1 AND r.discovery_version = 2, 0)) AS raw_current,
                           COALESCE(a.availability = 0 AND NOT s.raw_unavailable
                               AND r.container = 1 AND r.discovery_version = 2, 0) AS settings_current,
                           (s.raw_malformed OR COALESCE(a.availability = 0 AND r.container = 1
                               AND r.discovery_version = 2 AND r.status = 2, 0)) AS raw_malformed
                    FROM photo_metadata_sources_v2 s
                    LEFT JOIN assets a ON a.id = s.raw_id
                    LEFT JOIN asset_metadata r ON r.asset_id = s.raw_id;
            )sql";
            if (lensDiscovery) {
                constexpr std::string_view old = "r.discovery_version = 2";
                constexpr std::string_view current = "r.discovery_version IN (2, 3)";
                for (auto pos = sql.find(old); pos != std::string::npos; pos = sql.find(old, pos))
                    sql.replace(pos, old.size(), current);
            }
            database.execute(sql);
        }

        void migrateVersion14To15(SqliteDatabase& database)
        {
            database.execute(R"sql(
                ALTER TABLE asset_metadata ADD COLUMN capture_settings_malformed INTEGER NOT NULL
                    DEFAULT 0 CHECK(capture_settings_malformed IN (0, 1)
                        AND (container = 1 OR capture_settings_malformed = 0));

                ALTER TABLE asset_metadata_values ADD COLUMN sensitivity_kind INTEGER NOT NULL
                    DEFAULT 0 CHECK(sensitivity_kind BETWEEN 0 AND 7
                        AND (field = 7 OR sensitivity_kind = 0));

            )sql");
            createMetadataSourcesV3(database, false);
            database.execute(R"sql(

                CREATE VIEW photo_metadata_fields_v3 AS
                    WITH fields(field) AS (VALUES (0), (1), (2), (5), (6), (7), (8), (17)),
                    candidates AS (
                        SELECT s.*, fields.field,
                            (CASE WHEN fields.field BETWEEN 5 AND 8 THEN s.settings_current
                                  ELSE s.raw_current AND fields.field <> 17 END) AND EXISTS (
                                SELECT 1 FROM asset_metadata_values v
                                WHERE v.asset_id = s.raw_id AND v.field = fields.field
                                  AND (v.field BETWEEN 5 AND 8
                                    OR darkroom_metadata_key_v1(v.field, v.value) IS NOT NULL)
                            ) AS raw_has,
                            s.jpeg_ready AND EXISTS (
                                SELECT 1 FROM asset_metadata_values v
                                WHERE v.asset_id = s.jpeg_id AND v.field = fields.field
                                  AND (v.field BETWEEN 5 AND 8
                                    OR darkroom_metadata_key_v1(v.field, v.value) IS NOT NULL)
                            ) AS jpeg_has
                        FROM photo_metadata_sources_v3 s CROSS JOIN fields
                    )
                    SELECT photo_id, field,
                        CASE WHEN raw_has THEN raw_id WHEN jpeg_has THEN jpeg_id END AS asset_id,
                        CASE WHEN raw_has AND jpeg_has THEN jpeg_id END AS companion_id,
                        CASE WHEN raw_has OR jpeg_has THEN 1
                             WHEN field = 17 OR raw_id IS NULL THEN jpeg_ready
                             ELSE (CASE WHEN field BETWEEN 5 AND 8
                                        THEN settings_current AND NOT settings_malformed
                                    ELSE raw_current END)
                                  AND raw_complete AND (jpeg_id IS NULL OR jpeg_ready)
                        END AS known
                    FROM candidates;
                PRAGMA user_version = 15;
            )sql");
        }

        void migrateVersion15To16(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE TABLE asset_lens_evidence (
                    asset_id TEXT NOT NULL REFERENCES asset_metadata(asset_id) ON DELETE CASCADE,
                    key INTEGER NOT NULL CHECK(key BETWEEN 0 AND 18),
                    value TEXT NOT NULL CHECK(length(value) BETWEEN 1 AND 512
                        AND (key <> 0 OR value IN ('0', '1', '2', '3', '4', '5'))
                        AND (key <> 1 OR value = '1')),
                    PRIMARY KEY(asset_id, key)
                ) STRICT;
                DROP VIEW photo_metadata_sources_v3;
            )sql");
            createMetadataSourcesV3(database, true);
            database.execute("PRAGMA user_version = 16;");
        }

        void migrateVersion16To17(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE TABLE asset_xmp_sidecars (
                    asset_id TEXT PRIMARY KEY NOT NULL REFERENCES assets(id) ON DELETE CASCADE,
                    image_path TEXT NOT NULL CHECK(length(image_path) > 0),
                    path TEXT NOT NULL CHECK(length(path) > 0),
                    content_hash BLOB CHECK(content_hash IS NULL OR length(content_hash) = 32),
                    discovery_version INTEGER NOT NULL CHECK(discovery_version > 0),
                    status INTEGER NOT NULL CHECK(status BETWEEN 0 AND 4),
                    CHECK(status <> 0 OR content_hash IS NOT NULL)
                ) STRICT;
                CREATE UNIQUE INDEX asset_xmp_ready_path ON asset_xmp_sidecars(path)
                    WHERE status = 0;
                CREATE TABLE asset_xmp_values (
                    asset_id TEXT NOT NULL REFERENCES asset_xmp_sidecars(asset_id) ON DELETE CASCADE,
                    position INTEGER NOT NULL CHECK(position BETWEEN 0 AND 511),
                    field INTEGER NOT NULL CHECK(field BETWEEN 11 AND 17),
                    value TEXT NOT NULL CHECK(length(value) <= 8192),
                    property TEXT NOT NULL CHECK(length(property) > 0),
                    PRIMARY KEY(asset_id, position)
                ) STRICT;
                CREATE INDEX asset_xmp_keyword_v1 ON asset_xmp_values(
                    asset_id, darkroom_metadata_key_v1(field, value)) WHERE field = 17;
                CREATE VIEW photo_xmp_v1 AS
                    SELECT m.photo_id, s.asset_id,
                           EXISTS(SELECT 1 FROM asset_xmp_values v
                                  WHERE v.asset_id = s.asset_id AND v.field = 17) AS has_keywords
                    FROM photo_metadata_sources_v3 m
                    LEFT JOIN assets a ON a.id = COALESCE(m.raw_id, m.jpeg_id)
                    LEFT JOIN asset_xmp_sidecars s ON s.asset_id = a.id AND s.image_path = a.path
                        AND s.discovery_version = 1 AND s.status = 0;
                PRAGMA user_version = 17;
            )sql");
        }

        constexpr int descriptiveSearchVersion = 1;

        constexpr auto descriptiveDocumentSelect = R"sql(
            SELECT photo_id, min(known), max(unavailable), max(malformed),
                max(CASE WHEN field = 11 THEN value END),
                max(CASE WHEN field = 12 THEN value END),
                max(CASE WHEN field = 13 THEN value END),
                max(CASE WHEN field = 14 THEN value END)
            FROM photo_descriptive_fields_v1)sql";

        constexpr auto insertDescriptiveDocuments = R"sql(
            INSERT INTO descriptive_documents
                (photo_id, complete, unavailable, malformed, title, caption, creator, copyright)
        )sql";

        void createDescriptiveFts(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE VIRTUAL TABLE descriptive_fts USING fts5(title, caption, creator, copyright,
                    content='descriptive_documents', tokenize='darkroom_descriptive_v1');
                INSERT INTO descriptive_fts(descriptive_fts) VALUES ('rebuild');
            )sql");
        }

        void createDescriptiveDocumentTriggers(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE TRIGGER descriptive_document_insert AFTER INSERT ON descriptive_documents BEGIN
                    INSERT INTO descriptive_fts(rowid, title, caption, creator, copyright)
                        VALUES (NEW.rowid, NEW.title, NEW.caption, NEW.creator, NEW.copyright);
                END;
                CREATE TRIGGER descriptive_document_delete AFTER DELETE ON descriptive_documents BEGIN
                    INSERT INTO descriptive_fts(descriptive_fts, rowid, title, caption, creator, copyright)
                        VALUES ('delete', OLD.rowid, OLD.title, OLD.caption, OLD.creator, OLD.copyright);
                END;
            )sql");
        }

        void migrateVersion17To18(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE VIEW photo_descriptive_fields_v1 AS
                    WITH fields(field) AS (VALUES (11), (12), (13), (14)),
                    candidates AS (
                        SELECT m.photo_id, f.field, m.jpeg_ready,
                            m.jpeg_unavailable OR s.status = 3 AS unavailable,
                            m.jpeg_malformed OR s.status = 2 AS malformed,
                            s.asset_id IS NOT NULL AND
                                (s.discovery_version <> 1 OR s.status IN (2, 3, 4))
                                AS sidecar_uncertain,
                            (SELECT group_concat(v.value, char(10)) FROM (
                                SELECT value FROM asset_xmp_values WHERE asset_id = s.asset_id
                                    AND field = f.field AND s.status = 0
                                    AND s.discovery_version = 1 ORDER BY position
                            ) v) AS sidecar_value,
                            (SELECT group_concat(v.value, char(10)) FROM (
                                SELECT value FROM asset_metadata_values WHERE asset_id = m.jpeg_id
                                    AND field = f.field ORDER BY position
                            ) v) AS jpeg_value
                        FROM photo_metadata_sources_v3 m
                        LEFT JOIN assets a ON a.id = COALESCE(m.raw_id, m.jpeg_id)
                        LEFT JOIN asset_xmp_sidecars s ON s.asset_id = a.id AND s.image_path = a.path
                        CROSS JOIN fields f
                        WHERE m.jpeg_ready OR m.jpeg_unavailable OR m.jpeg_malformed OR s.asset_id IS NOT NULL
                    )
                    SELECT photo_id, field,
                        COALESCE(sidecar_value, CASE WHEN jpeg_ready THEN jpeg_value END) AS value,
                        sidecar_value IS NOT NULL OR (jpeg_ready AND NOT sidecar_uncertain) AS known,
                        COALESCE(unavailable, 0) AS unavailable, COALESCE(malformed, 0) AS malformed
                    FROM candidates;
                CREATE TABLE descriptive_documents (
                    rowid INTEGER PRIMARY KEY, photo_id TEXT NOT NULL UNIQUE
                        REFERENCES photos(id) ON DELETE CASCADE,
                    complete INTEGER NOT NULL, unavailable INTEGER NOT NULL, malformed INTEGER NOT NULL,
                    title TEXT, caption TEXT, creator TEXT, copyright TEXT
                ) STRICT;
                CREATE TABLE descriptive_search_version (version INTEGER PRIMARY KEY) STRICT;
            )sql");
            database.execute(std::string(insertDescriptiveDocuments) + descriptiveDocumentSelect
                + " GROUP BY photo_id;");
            createDescriptiveFts(database);
            createDescriptiveDocumentTriggers(database);
            database.execute(std::string(R"sql(
                CREATE VIEW refresh_descriptive_document AS SELECT id AS photo_id FROM photos;
                CREATE TRIGGER refresh_descriptive_document_insert
                    INSTEAD OF INSERT ON refresh_descriptive_document
                    WHEN EXISTS (SELECT 1 FROM photos WHERE id = NEW.photo_id) BEGIN
                    DELETE FROM descriptive_documents WHERE photo_id = NEW.photo_id;
            )sql")
                + insertDescriptiveDocuments + descriptiveDocumentSelect
                + " WHERE photo_id = NEW.photo_id GROUP BY photo_id; END;");
            const auto refreshTrigger
                = [&](std::string table, std::string event, bool old, bool fields, bool asset) {
                      const std::string row = old ? "OLD" : "NEW";
                      const auto photo = asset
                          ? row + ".photo_id"
                          : "(SELECT photo_id FROM assets WHERE id = " + row + ".asset_id)";
                      database.execute("CREATE TRIGGER descriptive_" + table + '_'
                          + event.substr(0, event.find(' ')) + " AFTER " + event + " ON " + table
                          + (fields ? " WHEN " + row + ".field BETWEEN 11 AND 14" : "")
                          + " BEGIN INSERT INTO refresh_descriptive_document VALUES (" + photo
                          + "); END;");
                  };
            for (const std::string table : { "asset_metadata", "asset_metadata_unavailable",
                     "asset_xmp_sidecars", "asset_metadata_values", "asset_xmp_values" }) {
                const bool fields = table == "asset_metadata_values" || table == "asset_xmp_values";
                refreshTrigger(table, "INSERT", false, fields, false);
                refreshTrigger(table, "DELETE", true, fields, false);
                if (table == "asset_metadata" || table == "asset_xmp_sidecars")
                    refreshTrigger(table, "UPDATE", false, false, false);
            }
            refreshTrigger("assets", "INSERT", false, false, true);
            refreshTrigger("assets", "DELETE", true, false, true);
            refreshTrigger(
                "assets", "UPDATE OF path, availability, content_hash", false, false, true);
            database.execute("INSERT INTO descriptive_search_version VALUES ("
                + std::to_string(descriptiveSearchVersion) + "); PRAGMA user_version = 18;");
        }

        void migrateVersion18To19(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE TABLE collections (
                    id TEXT PRIMARY KEY NOT NULL CHECK(darkroom_uuid_v1(id)),
                    display_name TEXT NOT NULL,
                    name_key TEXT NOT NULL UNIQUE
                        CHECK(name_key IS darkroom_collection_key_v1(display_name))
                ) STRICT;
                CREATE TABLE collection_memberships (
                    collection_id TEXT NOT NULL REFERENCES collections(id) ON DELETE CASCADE,
                    photo_id TEXT NOT NULL REFERENCES photos(id) ON DELETE CASCADE
                        CHECK(darkroom_uuid_v1(photo_id)),
                    PRIMARY KEY(collection_id, photo_id)
                ) STRICT, WITHOUT ROWID;
                CREATE INDEX collection_memberships_by_photo ON collection_memberships(photo_id);
                PRAGMA user_version = 19;
            )sql");
        }

        void migrateVersion19To20(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE VIEW resolved_capture_order_v1 AS
                    SELECT f.photo_id, COALESCE((
                        SELECT darkroom_capture_order_key_v1(v.value)
                        FROM asset_metadata_values v
                        WHERE v.asset_id = f.asset_id AND v.field = 0
                        ORDER BY v.position LIMIT 1
                    ), '') AS local_time
                    FROM photo_metadata_fields_v3 f WHERE f.field = 0;
                CREATE TABLE photo_capture_order_v1 (
                    photo_id TEXT PRIMARY KEY NOT NULL REFERENCES photos(id) ON DELETE CASCADE,
                    local_time TEXT NOT NULL,
                    undated INTEGER GENERATED ALWAYS AS (local_time = '') STORED
                ) STRICT, WITHOUT ROWID;
                INSERT INTO photo_capture_order_v1(photo_id, local_time)
                    SELECT photo_id, local_time FROM resolved_capture_order_v1;
                CREATE INDEX photo_capture_oldest_v1
                    ON photo_capture_order_v1(undated, local_time, photo_id);
                CREATE INDEX photo_capture_newest_v1
                    ON photo_capture_order_v1(undated, local_time DESC, photo_id);
                CREATE VIEW refresh_capture_order_v1 AS SELECT id AS photo_id FROM photos;
                CREATE TRIGGER capture_order_refresh_v1 INSTEAD OF INSERT ON refresh_capture_order_v1 BEGIN
                    INSERT INTO photo_capture_order_v1(photo_id, local_time)
                        SELECT photo_id, local_time FROM resolved_capture_order_v1
                        WHERE photo_id = NEW.photo_id
                    ON CONFLICT(photo_id) DO UPDATE SET local_time = excluded.local_time
                        WHERE local_time <> excluded.local_time;
                END;
                CREATE TRIGGER capture_order_photo_insert AFTER INSERT ON photos BEGIN
                    INSERT INTO photo_capture_order_v1(photo_id, local_time) VALUES (NEW.id, '');
                END;
            )sql");
            const auto refresh = [&](const char* table, const char* event, const char* row,
                                     const char* condition, bool asset) {
                const auto photo = asset
                    ? std::string(row) + ".photo_id"
                    : std::string("(SELECT photo_id FROM assets WHERE id = ") + row + ".asset_id)";
                database.execute(std::string("CREATE TRIGGER capture_order_") + table + '_'
                    + std::string(event).substr(0, std::string_view(event).find(' ')) + " AFTER "
                    + event + " ON " + table + condition
                    + " BEGIN INSERT INTO refresh_capture_order_v1 VALUES (" + photo + "); END;");
            };
            refresh("assets", "INSERT", "NEW", "", true);
            refresh("assets", "DELETE", "OLD", "", true);
            refresh("assets", "UPDATE OF path, role, availability, content_hash", "NEW", "", true);
            for (const auto* table : { "asset_metadata", "asset_metadata_unavailable" }) {
                refresh(table, "INSERT", "NEW", "", false);
                refresh(table, "DELETE", "OLD", "", false);
            }
            refresh("asset_metadata", "UPDATE", "NEW", "", false);
            refresh("asset_metadata_values", "INSERT", "NEW", " WHEN NEW.field = 0", false);
            refresh("asset_metadata_values", "DELETE", "OLD", " WHEN OLD.field = 0", false);
            refresh("asset_metadata_values", "UPDATE", "NEW",
                " WHEN NEW.field = 0 OR OLD.field = 0", false);
            database.execute("PRAGMA user_version = 20;");
        }

        void migrateVersion20To21(SqliteDatabase& database)
        {
            database.execute("ALTER TABLE photo_variants ADD COLUMN crop TEXT NOT NULL DEFAULT '' "
                             "CHECK(length(crop) <= 160); PRAGMA user_version = 21;");
        }

        void migrateVersion21To22(SqliteDatabase& database)
        {
            database.execute("ALTER TABLE photo_variants ADD COLUMN rotation_v1 INTEGER NOT NULL DEFAULT 0 "
                             "CHECK(rotation_v1 BETWEEN 0 AND 3); PRAGMA user_version = 22;");
        }

        void migrateVersion22To23(SqliteDatabase& database)
        {
            database.execute("ALTER TABLE photo_variants ADD COLUMN straightening_v1 INTEGER NOT NULL DEFAULT 0 "
                             "CHECK(straightening_v1 BETWEEN -4500 AND 4500); PRAGMA user_version = 23;");
        }

        void migrateVersion23To24(SqliteDatabase& database)
        {
            database.execute("ALTER TABLE photo_variants ADD COLUMN highlights_v1 INTEGER NOT NULL DEFAULT 0 "
                             "CHECK(highlights_v1 BETWEEN -100 AND 100);"
                             "ALTER TABLE photo_variants ADD COLUMN shadows_v1 INTEGER NOT NULL DEFAULT 0 "
                             "CHECK(shadows_v1 BETWEEN -100 AND 100); PRAGMA user_version = 24;");
        }

        void migrateVersion24To25(SqliteDatabase& database)
        {
            database.execute("ALTER TABLE photo_variants ADD COLUMN saturation_v1 INTEGER NOT NULL DEFAULT 0 "
                             "CHECK(saturation_v1 BETWEEN -100 AND 100);"
                             "ALTER TABLE photo_variants ADD COLUMN vibrance_v1 INTEGER NOT NULL DEFAULT 0 "
                             "CHECK(vibrance_v1 BETWEEN -100 AND 100); PRAGMA user_version = 25;");
        }

        void migrateVersion25To26(SqliteDatabase& database)
        {
            database.execute("ALTER TABLE photo_variants ADD COLUMN negative_v1 TEXT NOT NULL DEFAULT ''; PRAGMA user_version = 26;");
        }

        void migrateVersion27To28(SqliteDatabase& database)
        {
            database.execute("ALTER TABLE photo_variants ADD COLUMN sharpen_amount_v1 INTEGER NOT NULL DEFAULT 0 CHECK(sharpen_amount_v1 BETWEEN 0 AND 200);"
                "ALTER TABLE photo_variants ADD COLUMN sharpen_radius_v1 INTEGER NOT NULL DEFAULT 10 CHECK(sharpen_radius_v1 BETWEEN 5 AND 30);"
                "ALTER TABLE photo_variants ADD COLUMN sharpen_threshold_v1 INTEGER NOT NULL DEFAULT 3 CHECK(sharpen_threshold_v1 BETWEEN 0 AND 20);"
                "PRAGMA user_version = 28;");
        }

        void migrateVersion26To27(SqliteDatabase& database)
        {
            database.execute(R"sql(
                CREATE TABLE film_rolls (
                    id TEXT PRIMARY KEY NOT NULL CHECK(darkroom_uuid_v1(id)),
                    name TEXT NOT NULL CHECK(length(trim(name)) > 0 AND length(CAST(name AS BLOB)) <= 256),
                    stock TEXT NOT NULL CHECK(length(CAST(stock AS BLOB)) <= 256),
                    format TEXT NOT NULL CHECK(length(CAST(format AS BLOB)) <= 256),
                    nominal_iso INTEGER CHECK(nominal_iso BETWEEN 1 AND 2147483647),
                    notes TEXT NOT NULL CHECK(length(CAST(notes AS BLOB)) <= 4096)
                ) STRICT;
                CREATE TABLE film_roll_memberships (
                    photo_id TEXT PRIMARY KEY NOT NULL REFERENCES photos(id) ON DELETE CASCADE CHECK(darkroom_uuid_v1(photo_id)),
                    roll_id TEXT NOT NULL REFERENCES film_rolls(id) ON DELETE CASCADE,
                    frame_number INTEGER CHECK(frame_number BETWEEN 0 AND 2147483647),
                    UNIQUE(roll_id, frame_number)
                ) STRICT;
                CREATE INDEX film_roll_membership_order ON film_roll_memberships(roll_id, frame_number, photo_id);
                PRAGMA user_version = 27;
            )sql");
        }

        void migrateVersion28To29(SqliteDatabase& database)
        {
            database.execute(R"sql(
                ALTER TABLE photo_variants ADD COLUMN noise_luminance_v1 INTEGER NOT NULL DEFAULT 0
                    CHECK(noise_luminance_v1 BETWEEN 0 AND 100);
                ALTER TABLE photo_variants ADD COLUMN noise_chrominance_v1 INTEGER NOT NULL DEFAULT 0
                    CHECK(noise_chrominance_v1 BETWEEN 0 AND 100);
                ALTER TABLE photo_variants ADD COLUMN noise_radius_v1 INTEGER NOT NULL DEFAULT 2
                    CHECK(noise_radius_v1 BETWEEN 1 AND 4);
                PRAGMA user_version = 29;
            )sql");
        }

        struct SchemaObject final {
            std::string name;
            std::string sql;
        };

        bool isRepairableSearchObject(const SchemaObject& object)
        {
            constexpr std::array<std::string_view, 6> names { "descriptive_fts",
                "descriptive_fts_config", "descriptive_fts_data", "descriptive_fts_docsize",
                "descriptive_fts_idx", "descriptive_search_version" };
            return std::find(names.begin(), names.end(), object.name) != names.end();
        }

        bool descriptiveIndexCurrent(SqliteDatabase& database)
        {
            auto objects = database.prepare(R"sql(
                SELECT count(*) FROM main.sqlite_schema WHERE type = 'table' AND name IN (
                    'descriptive_fts', 'descriptive_fts_config', 'descriptive_fts_data',
                    'descriptive_fts_docsize', 'descriptive_fts_idx', 'descriptive_search_version')
            )sql");
            if (!objects.step() || objects.columnInt(0) != 6)
                return false;
            auto version = database.prepare("SELECT version FROM descriptive_search_version");
            return version.step() && version.columnInt(0) == descriptiveSearchVersion
                && !version.step();
        }

        std::vector<SchemaObject> readSchema(SqliteDatabase& database)
        {
            auto query = database.prepare("SELECT name, sql FROM main.sqlite_schema "
                                          "WHERE name NOT GLOB 'sqlite_*' ORDER BY name;");
            std::vector<SchemaObject> schema;
            while (query.step()) {
                auto sql = query.columnText(1);
                // Catalog definitions have no whitespace inside quoted SQL values.
                sql.erase(std::remove_if(sql.begin(), sql.end(),
                              [](char character) {
                                  return std::string_view { " \t\r\n\f\v" }.find(character)
                                      != std::string_view::npos;
                              }),
                    sql.end());
                schema.push_back({ query.columnText(0), std::move(sql) });
            }
            return schema;
        }

        void validateSchema(SqliteDatabase& database, int version)
        {
            // Use the historical migrations as the contract for keys, checks, and indexes.
            // Version 4 changes the SQLite header only and shares the version 3 schema.
            static const auto known = [] {
                auto reference = SqliteDatabase::inMemory();
                std::array<std::vector<SchemaObject>, CATALOG_SCHEMA_VERSION - 1> schemas;
                migrateVersion0To1(reference);
                schemas[0] = readSchema(reference);
                migrateVersion1To2(reference);
                schemas[1] = readSchema(reference);
                migrateVersion2To3(reference);
                schemas[2] = readSchema(reference);
                migrateVersion4To5(reference);
                schemas[3] = readSchema(reference);
                migrateVersion5To6(reference);
                schemas[4] = readSchema(reference);
                migrateVersion6To7(reference);
                schemas[5] = readSchema(reference);
                migrateVersion7To8(reference);
                schemas[6] = readSchema(reference);
                migrateVersion8To9(reference);
                schemas[7] = readSchema(reference);
                migrateVersion9To10(reference);
                schemas[8] = readSchema(reference);
                migrateVersion10To11(reference);
                schemas[9] = readSchema(reference);
                migrateVersion11To12(reference);
                schemas[10] = readSchema(reference);
                migrateVersion12To13(reference);
                schemas[11] = readSchema(reference);
                migrateVersion13To14(reference);
                schemas[12] = readSchema(reference);
                migrateVersion14To15(reference);
                schemas[13] = readSchema(reference);
                migrateVersion15To16(reference);
                schemas[14] = readSchema(reference);
                migrateVersion16To17(reference);
                schemas[15] = readSchema(reference);
                migrateVersion17To18(reference);
                schemas[16] = readSchema(reference);
                migrateVersion18To19(reference);
                schemas[17] = readSchema(reference);
                migrateVersion19To20(reference);
                schemas[18] = readSchema(reference);
                migrateVersion20To21(reference);
                schemas[19] = readSchema(reference);
                migrateVersion21To22(reference);
                schemas[20] = readSchema(reference);
                migrateVersion22To23(reference);
                schemas[21] = readSchema(reference);
                migrateVersion23To24(reference);
                schemas[22] = readSchema(reference);
                migrateVersion24To25(reference);
                schemas[23] = readSchema(reference);
                migrateVersion25To26(reference);
                schemas[24] = readSchema(reference);
                migrateVersion26To27(reference);
                schemas[25] = readSchema(reference);
                migrateVersion27To28(reference);
                schemas[26] = readSchema(reference);
                migrateVersion28To29(reference);
                schemas[27] = readSchema(reference);
                return schemas;
            }();
            auto expected
                = known[static_cast<std::size_t>(version < 4 ? version - 1 : version - 2)];
            auto actual = readSchema(database);
            if (version >= 18) {
                // Permit missing derived FTS objects. Present objects must still have their
                // expected definitions before repair is permitted to modify them.
                expected.erase(std::remove_if(expected.begin(), expected.end(),
                                   [&](const auto& object) {
                                       return isRepairableSearchObject(object)
                                           && std::none_of(actual.begin(), actual.end(),
                                               [&](const auto& existing) {
                                                   return existing.name == object.name;
                                               });
                                   }),
                    expected.end());
            }
            if (actual.size() != expected.size()) {
                throw std::runtime_error("The catalog schema has missing or unexpected tables, "
                                         "indexes, or other objects.");
            }
            for (std::size_t index = 0; index < expected.size(); ++index) {
                if (actual[index].name != expected[index].name
                    || actual[index].sql != expected[index].sql) {
                    throw std::runtime_error(
                        "The catalog schema does not match the expected definition of "
                        + expected[index].name + ".");
                }
            }
        }

        int readHeaderValue(SqliteDatabase& database, std::string_view pragma)
        {
            auto statement = database.prepare(pragma);
            if (!statement.step()) {
                throw std::runtime_error("SQLite did not return the catalog header value.");
            }
            return statement.columnInt(0);
        }

        int checkedCatalogVersion(SqliteDatabase& database, bool allowEmpty)
        {
            // Read both header fields in one statement so an upgrade cannot split the snapshot.
            auto header = database.prepare("SELECT application_id, user_version "
                                           "FROM pragma_application_id(), pragma_user_version();");
            if (!header.step()) {
                throw std::runtime_error("SQLite did not return the catalog header.");
            }
            const auto id = header.columnInt(0);
            if (id != 0 && id != CATALOG_APPLICATION_ID) {
                throw std::runtime_error(
                    "This database is identified as belonging to another application.");
            }
            const auto version = header.columnInt(1);
            if (version < 0 || (version == 0 && !allowEmpty)) {
                throw std::runtime_error(
                    "The selected file has no supported Afterimage catalog schema.");
            }
            if (version > CATALOG_SCHEMA_VERSION) {
                throw std::runtime_error("Catalog was created by a newer version of Afterimage.");
            }
            if (version >= 4 && id != CATALOG_APPLICATION_ID) {
                throw std::runtime_error(
                    "The catalog is missing its Afterimage application identifier.");
            }
            return version;
        }

        void prepareCatalog(SqliteDatabase& database, bool allowEmpty)
        {
            if (checkedCatalogVersion(database, allowEmpty) == CATALOG_SCHEMA_VERSION) {
                validateSchema(database, CATALOG_SCHEMA_VERSION);
                if (!descriptiveIndexCurrent(database)) {
                    SqliteTransaction transaction(database);
                    if (!descriptiveIndexCurrent(database))
                        rebuildDescriptiveSearchIndex(database);
                    transaction.commit();
                }
                return;
            }

            // Recheck the header under the write lock before validating or upgrading a legacy file.
            SqliteTransaction transaction { database };
            const int version = checkedCatalogVersion(database, allowEmpty);
            if (version == 0) {
                if (hasUserSchemaObjects(database)) {
                    throw std::runtime_error("Database is not an empty Afterimage catalog.");
                }
                migrateVersion0To1(database);
            }
            else {
                validateSchema(database, version);
            }
            if (version < 2) {
                migrateVersion1To2(database);
            }
            if (version < 3) {
                migrateVersion2To3(database);
            }
            if (version < 4) {
                database.execute("PRAGMA application_id = " + std::to_string(CATALOG_APPLICATION_ID)
                    + "; PRAGMA user_version = 4;");
            }
            if (version < 5) {
                migrateVersion4To5(database);
            }
            if (version < 6) {
                migrateVersion5To6(database);
            }
            if (version < 7) {
                migrateVersion6To7(database);
            }
            if (version < 8) {
                migrateVersion7To8(database);
            }
            if (version < 9) {
                migrateVersion8To9(database);
            }
            if (version < 10) {
                migrateVersion9To10(database);
            }
            if (version < 11) {
                migrateVersion10To11(database);
            }
            if (version < 12) {
                migrateVersion11To12(database);
            }
            if (version < 13) {
                migrateVersion12To13(database);
            }
            if (version < 14) {
                migrateVersion13To14(database);
            }
            if (version < 15) {
                migrateVersion14To15(database);
            }
            if (version < 16) {
                migrateVersion15To16(database);
            }
            if (version < 17) {
                migrateVersion16To17(database);
            }
            if (version < 18) {
                migrateVersion17To18(database);
            }
            if (version < 19) {
                migrateVersion18To19(database);
            }
            if (version < 20) {
                migrateVersion19To20(database);
            }
            if (version < 21) {
                migrateVersion20To21(database);
            }
            if (version < 22) {
                migrateVersion21To22(database);
            }
            if (version < 23) {
                migrateVersion22To23(database);
            }
            if (version < 24) {
                migrateVersion23To24(database);
            }
            if (version < 25) {
                migrateVersion24To25(database);
            }
            if (version < 26) {
                migrateVersion25To26(database);
            }
            if (version < 27) {
                migrateVersion26To27(database);
            }
            if (version < 28) {
                migrateVersion27To28(database);
            }
            if (version < 29) {
                migrateVersion28To29(database);
            }
            if (!descriptiveIndexCurrent(database))
                rebuildDescriptiveSearchIndex(database);
            transaction.commit();
        }
    } // namespace

    int catalogSchemaVersion(SqliteDatabase& database)
    {
        return readHeaderValue(database, "PRAGMA user_version;");
    }

    void initializeCatalogSchema(SqliteDatabase& database) { prepareCatalog(database, true); }

    void openExistingCatalogSchema(SqliteDatabase& database) { prepareCatalog(database, false); }

    void rebuildDescriptiveSearchIndex(SqliteDatabase& database)
    {
        // SAVEPOINT also allows repair during the transaction that rechecks missing objects.
        database.execute("SAVEPOINT rebuild_descriptive_search;");
        try {
            database.execute(R"sql(
                DROP TABLE IF EXISTS descriptive_fts;
                DROP TABLE IF EXISTS descriptive_fts_config;
                DROP TABLE IF EXISTS descriptive_fts_data;
                DROP TABLE IF EXISTS descriptive_fts_docsize;
                DROP TABLE IF EXISTS descriptive_fts_idx;
                DROP TRIGGER descriptive_document_insert;
                DROP TRIGGER descriptive_document_delete;
                DELETE FROM descriptive_documents;
                CREATE TABLE IF NOT EXISTS descriptive_search_version
                    (version INTEGER PRIMARY KEY) STRICT;
                DELETE FROM descriptive_search_version;
            )sql");
            database.execute(std::string(insertDescriptiveDocuments) + descriptiveDocumentSelect
                + " GROUP BY photo_id;");
            createDescriptiveFts(database);
            createDescriptiveDocumentTriggers(database);
            database.execute("INSERT INTO descriptive_search_version VALUES ("
                + std::to_string(descriptiveSearchVersion)
                + "); RELEASE rebuild_descriptive_search;");
        }
        catch (...) {
            database.execute(
                "ROLLBACK TO rebuild_descriptive_search; RELEASE rebuild_descriptive_search;");
            throw;
        }
    }

    void verifyDescriptiveSearchIndex(SqliteDatabase& database)
    {
        try {
            database.execute("INSERT INTO descriptive_fts(descriptive_fts, rank)"
                             " VALUES ('integrity-check', 1);");
        }
        catch (const SqliteError& error) {
            if (error.code() != SQLITE_CORRUPT_VTAB)
                throw;
            rebuildDescriptiveSearchIndex(database);
        }
    }

} // namespace afterimage
