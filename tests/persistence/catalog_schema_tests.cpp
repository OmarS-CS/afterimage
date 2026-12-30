#include <gtest/gtest.h>

#include "core/variant.hpp"
#include "persistence/catalog_schema.hpp"
#include "catalog_schema_fixture.hpp"

#include <cstdint>
#include <vector>

using namespace afterimage;

TEST(CatalogSchemaTests, NewDatabaseStartsAtVersionZero)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    EXPECT_EQ(catalogSchemaVersion(database), 0);
}

TEST(CatalogSchemaTests, InitializesCurrentSchema)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    initializeCatalogSchema(database);

    EXPECT_EQ(catalogSchemaVersion(database), CATALOG_SCHEMA_VERSION);
}

TEST(CatalogSchemaTests, InitializationIsIdempotent)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    initializeCatalogSchema(database);

    EXPECT_NO_THROW(initializeCatalogSchema(database));

    EXPECT_EQ(catalogSchemaVersion(database), CATALOG_SCHEMA_VERSION);
}

TEST(CatalogSchemaTests, CreatesPhotoAndAssetTables)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    initializeCatalogSchema(database);

    auto statement = database.prepare("SELECT COUNT(*) "
                                      "FROM sqlite_schema "
                                      "WHERE type = 'table' "
                                      "AND name IN ('photos', 'assets');");

    ASSERT_TRUE(statement.step());

    EXPECT_EQ(statement.columnInt(0), 2);
}

TEST(CatalogSchemaTests, RejectsInvalidRating)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    initializeCatalogSchema(database);

    EXPECT_THROW(database.execute("INSERT INTO photos("
                                  "id, rating"
                                  ") VALUES("
                                  "'550e8400-e29b-41d4-a716-446655440000',"
                                  "6"
                                  ");"),
        SqliteError);
}

TEST(CatalogSchemaTests, RejectsInvalidHashSize)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    initializeCatalogSchema(database);

    database.execute("INSERT INTO photos(id) VALUES("
                     "'550e8400-e29b-41d4-a716-446655440000'"
                     ");");

    const std::vector<std::uint8_t> invalidHash { 0x01, 0x02, 0x03 };

    auto statement = database.prepare("INSERT INTO assets("
                                      "id,"
                                      "photo_id,"
                                      "path,"
                                      "role,"
                                      "availability,"
                                      "size_bytes,"
                                      "modified_time_utc_ns,"
                                      "hash_algorithm,"
                                      "content_hash"
                                      ") VALUES("
                                      "?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9"
                                      ");");

    statement.bindText(1, "11111111-2222-3333-4444-555555555555");

    statement.bindText(2, "550e8400-e29b-41d4-a716-446655440000");

    statement.bindText(3, "photo.raw");

    statement.bindInt(4, 0);
    statement.bindInt(5, 0);
    statement.bindInt64(6, 100);
    statement.bindInt64(7, 123456);
    statement.bindInt(8, 1);

    statement.bindBlob(9, invalidHash.data(), invalidHash.size());

    EXPECT_THROW(static_cast<void>(statement.step()), SqliteError);
}

TEST(CatalogSchemaTests, DeletingPhotoDeletesItsAssetsAndVariants)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    initializeCatalogSchema(database);

    database.execute("INSERT INTO photos(id) VALUES("
                     "'550e8400-e29b-41d4-a716-446655440000'"
                     ");");

    std::vector<std::uint8_t> hash(32, 0xAA);

    auto insert = database.prepare("INSERT INTO assets("
                                   "id,"
                                   "photo_id,"
                                   "path,"
                                   "role,"
                                   "availability,"
                                   "size_bytes,"
                                   "modified_time_utc_ns,"
                                   "hash_algorithm,"
                                   "content_hash"
                                   ") VALUES("
                                   "?1, ?2, ?3, 0, 0, 100, 123456, 1, ?4"
                                   ");");

    insert.bindText(1, "11111111-2222-3333-4444-555555555555");

    insert.bindText(2, "550e8400-e29b-41d4-a716-446655440000");

    insert.bindText(3, "photo.raw");

    insert.bindBlob(4, hash.data(), hash.size());

    EXPECT_FALSE(insert.step());

    EXPECT_THROW(
        database.execute(
            "INSERT INTO photo_variants(photo_id, copy_number, exposure_tenths, recipe_version) "
            "VALUES ('550e8400-e29b-41d4-a716-446655440000', 1, 51, 2);"),
        SqliteError);
    EXPECT_THROW(
        database.execute(
            "INSERT INTO photo_variants(photo_id, copy_number, exposure_tenths, recipe_version) "
            "VALUES ('550e8400-e29b-41d4-a716-446655440000', 1, 0, 5);"),
        SqliteError);
    const std::string insertVariant =
        "INSERT INTO photo_variants(photo_id, copy_number, exposure_tenths, recipe_version, "
        "rendered_red_thousandths, rendered_green_thousandths, rendered_blue_thousandths, "
        "master_curve_points) VALUES ";
    EXPECT_THROW(database.execute(
        insertVariant + "('550e8400-e29b-41d4-a716-446655440000', 1, 0, 2, 1250, 1000, 1000, '0,0;1,1');"),
        SqliteError);
    EXPECT_THROW(database.execute(
        insertVariant + "('550e8400-e29b-41d4-a716-446655440000', 1, 0, 3, 249, 1000, 1000, '0,0;1,1');"),
        SqliteError);
    EXPECT_THROW(database.execute(
        insertVariant + "('550e8400-e29b-41d4-a716-446655440000', 1, 0, 3, 1000, 4001, 1000, '0,0;1,1');"),
        SqliteError);
    EXPECT_THROW(database.execute(
        insertVariant + "('550e8400-e29b-41d4-a716-446655440000', 1, 0, 3, 1000, 1000, 1000, '0,0;1,0.500');"),
        SqliteError);
    database.execute(
        insertVariant + "('550e8400-e29b-41d4-a716-446655440000', 1, 50, 4, 1000, 900, 1250, '0,0;1,0.500');");
    database.execute("DELETE FROM photos WHERE id = "
                     "'550e8400-e29b-41d4-a716-446655440000';");

    auto count = database.prepare("SELECT COUNT(*) FROM assets;");

    ASSERT_TRUE(count.step());

    EXPECT_EQ(count.columnInt(0), 0);
    auto edits = database.prepare("SELECT COUNT(*) FROM photo_variants;");
    ASSERT_TRUE(edits.step());
    EXPECT_EQ(edits.columnInt(0), 0);
}

TEST(CatalogSchemaTests, DefaultVariantIsRequiredUniqueAndStable)
{
    auto database = SqliteDatabase::inMemory();
    initializeCatalogSchema(database);
    database.execute("INSERT INTO photos(id) VALUES ('550e8400-e29b-41d4-a716-446655440000');");
    EXPECT_THROW(database.execute("DELETE FROM photo_variants WHERE copy_number = 0;"), SqliteError);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET copy_number = 5;"), SqliteError);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET id = "
                                  "'11111111-2222-3333-4444-555555555555';"), SqliteError);
    EXPECT_THROW(database.execute("INSERT INTO photo_variants(photo_id, copy_number) "
                                  "SELECT id, 0 FROM photos;"), SqliteError);
    EXPECT_THROW(database.execute("INSERT OR REPLACE INTO photo_variants(id, photo_id, copy_number) "
                                  "SELECT id, photo_id, 1 FROM photo_variants;"), SqliteError);
    database.execute("INSERT INTO photo_variants(photo_id, copy_number) SELECT id, 1 FROM photos;");
    EXPECT_THROW(database.execute("UPDATE OR REPLACE photo_variants SET copy_number = 0 "
                                  "WHERE copy_number = 1;"), SqliteError);
    auto variants = database.prepare(
        "SELECT id, copy_number, exposure_tenths, recipe_version, master_curve_points "
        "FROM photo_variants WHERE copy_number = 0;");
    ASSERT_TRUE(variants.step());
    EXPECT_TRUE(VariantId::parse(variants.columnText(0)));
    EXPECT_EQ(variants.columnInt(1), 0);
    EXPECT_EQ(variants.columnInt(2), 0);
    EXPECT_EQ(variants.columnInt(3), static_cast<int>(EditRecipe {}.version));
    EXPECT_EQ(variants.columnText(4), EditRecipe {}.masterCurve.toText());
    EXPECT_FALSE(variants.step());
}

TEST(CatalogSchemaTests, FailedVariantMigrationRollsBackRowsSchemaAndVersion)
{
    auto database = SqliteDatabase::inMemory();
    initializeCatalogSchema(database);
    test::restoreSchemaEightEdits(database);
    database.execute(
        "INSERT INTO photos(id) VALUES ('550e8400-e29b-41d4-a716-446655440000');"
        "INSERT INTO photo_edits(photo_id, exposure_tenths, recipe_version) SELECT id, -17, 1 FROM photos;"
        "PRAGMA foreign_keys = OFF;"
        "INSERT INTO photo_edits(photo_id, exposure_tenths, recipe_version) "
        "VALUES ('11111111-2222-3333-4444-555555555555', 12, 2);"
        "PRAGMA foreign_keys = ON;");
    EXPECT_THROW(openExistingCatalogSchema(database), SqliteError);
    EXPECT_EQ(catalogSchemaVersion(database), 8);
    auto old = database.prepare("SELECT exposure_tenths, recipe_version FROM photo_edits ORDER BY rowid;");
    ASSERT_TRUE(old.step());
    EXPECT_EQ(old.columnInt(0), -17);
    EXPECT_EQ(old.columnInt(1), 1);
    ASSERT_TRUE(old.step());
    EXPECT_EQ(old.columnInt(0), 12);
    EXPECT_FALSE(old.step());
    auto newObjects = database.prepare(
        "SELECT name FROM sqlite_schema WHERE name = 'photo_variants' OR type = 'trigger';");
    EXPECT_FALSE(newObjects.step());
    database.execute("DELETE FROM photo_edits WHERE photo_id NOT IN (SELECT id FROM photos);");
    openExistingCatalogSchema(database);
    EXPECT_EQ(catalogSchemaVersion(database), CATALOG_SCHEMA_VERSION);
    auto migrated = database.prepare("SELECT exposure_tenths, recipe_version FROM photo_variants;");
    ASSERT_TRUE(migrated.step());
    EXPECT_EQ(migrated.columnInt(0), -17);
    EXPECT_EQ(migrated.columnInt(1), 1);
    EXPECT_FALSE(migrated.step());
}

TEST(CatalogSchemaTests, RejectsCatalogFromNewerAfterimageVersion)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    database.execute("PRAGMA user_version = 999;");

    EXPECT_THROW(initializeCatalogSchema(database), std::runtime_error);
}

TEST(CatalogSchemaTests, DoesNotClaimUnrelatedDatabase)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    database.execute("CREATE TABLE sqliteExample("
                     "id INTEGER"
                     ");");

    EXPECT_THROW(initializeCatalogSchema(database), std::runtime_error);
}

TEST(CatalogSchemaTests, InvalidLegacySchemaIsLeftUnchanged)
{
    auto database = SqliteDatabase::inMemory();
    database.execute(
        "CREATE TABLE assets (hash_algorithm INTEGER NOT NULL, content_hash BLOB NOT NULL);"
        "INSERT INTO assets VALUES (1, X'0102');"
        "CREATE TABLE managed_imports (unexpected_column INTEGER);"
        "PRAGMA user_version = 1;");

    EXPECT_THROW(openExistingCatalogSchema(database), std::runtime_error);
    EXPECT_EQ(catalogSchemaVersion(database), 1);
    auto id = database.prepare("PRAGMA application_id;");
    ASSERT_TRUE(id.step());
    EXPECT_EQ(id.columnInt(0), 0);
    auto index
        = database.prepare("SELECT 1 FROM sqlite_schema WHERE name = 'assets_content_hash_index';");
    EXPECT_FALSE(index.step());
    auto existing = database.prepare("SELECT hex(content_hash) FROM assets;");
    ASSERT_TRUE(existing.step());
    EXPECT_EQ(existing.columnText(0), "0102");
}

TEST(CatalogSchemaTests, CreatesContentHashIndex)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    initializeCatalogSchema(database);

    auto statement = database.prepare("SELECT COUNT(*) "
                                      "FROM sqlite_schema "
                                      "WHERE type = 'index' "
                                      "AND name = "
                                      "'assets_content_hash_index';");

    ASSERT_TRUE(statement.step());

    EXPECT_EQ(statement.columnInt(0), 1);
}

TEST(CatalogSchemaTests, MigratesSchema20CropAsIdentity)
{
    auto database = SqliteDatabase::inMemory();
    initializeCatalogSchema(database);
    test::dropSaturationVibranceStorage(database);
    database.execute("ALTER TABLE photo_variants DROP COLUMN highlights_v1; ALTER TABLE photo_variants DROP COLUMN shadows_v1;"
                     "ALTER TABLE photo_variants DROP COLUMN straightening_v1;"
                     "ALTER TABLE photo_variants DROP COLUMN rotation_v1;"
                     "ALTER TABLE photo_variants DROP COLUMN crop; PRAGMA user_version = 20;"
                     "INSERT INTO photos(id) VALUES ('550e8400-e29b-41d4-a716-446655440000');"
                     "UPDATE photo_variants SET exposure_tenths = -13;");
    const auto original = [&] {
        auto row = database.prepare("SELECT id FROM photo_variants;");
        EXPECT_TRUE(row.step());
        return row.columnText(0);
    }();
    openExistingCatalogSchema(database);
    auto row = database.prepare("SELECT id, exposure_tenths, recipe_version, crop FROM photo_variants;");
    ASSERT_TRUE(row.step());
    EXPECT_EQ(row.columnText(0), original);
    EXPECT_EQ(row.columnInt(1), -13);
    EXPECT_EQ(row.columnInt(2), 4);
    EXPECT_TRUE(row.columnText(3).empty());
    EXPECT_EQ(catalogSchemaVersion(database), CATALOG_SCHEMA_VERSION);
}

TEST(CatalogSchemaTests, MigratesSchema21RotationAsIdentity)
{
    auto database = SqliteDatabase::inMemory();
    initializeCatalogSchema(database);
    test::dropSaturationVibranceStorage(database);
    database.execute("ALTER TABLE photo_variants DROP COLUMN highlights_v1; ALTER TABLE photo_variants DROP COLUMN shadows_v1;"
                     "ALTER TABLE photo_variants DROP COLUMN straightening_v1;"
                     "ALTER TABLE photo_variants DROP COLUMN rotation_v1; PRAGMA user_version = 21;"
                     "INSERT INTO photos(id) VALUES ('550e8400-e29b-41d4-a716-446655440000');"
                     "UPDATE photo_variants SET exposure_tenths = -13;");
    openExistingCatalogSchema(database);
    auto row = database.prepare("SELECT exposure_tenths, recipe_version, rotation_v1 FROM photo_variants;");
    ASSERT_TRUE(row.step());
    EXPECT_EQ(row.columnInt(0), -13);
    EXPECT_EQ(row.columnInt(1), 4);
    EXPECT_EQ(row.columnInt(2), 0);
    EXPECT_EQ(catalogSchemaVersion(database), CATALOG_SCHEMA_VERSION);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET rotation_v1 = 4;"), std::exception);
}

TEST(CatalogSchemaTests, MigratesSchema22StraighteningAsIdentity)
{
    auto database = SqliteDatabase::inMemory();
    initializeCatalogSchema(database);
    test::dropSaturationVibranceStorage(database);
    database.execute("ALTER TABLE photo_variants DROP COLUMN highlights_v1; ALTER TABLE photo_variants DROP COLUMN shadows_v1;"
                     "ALTER TABLE photo_variants DROP COLUMN straightening_v1; PRAGMA user_version = 22;"
                     "INSERT INTO photos(id) VALUES ('550e8400-e29b-41d4-a716-446655440000');"
                     "UPDATE photo_variants SET exposure_tenths = -13, rotation_v1 = 3;");
    openExistingCatalogSchema(database);
    auto row = database.prepare("SELECT exposure_tenths, recipe_version, rotation_v1, straightening_v1 FROM photo_variants;");
    ASSERT_TRUE(row.step());
    EXPECT_EQ(row.columnInt(0), -13);
    EXPECT_EQ(row.columnInt(1), 4);
    EXPECT_EQ(row.columnInt(2), 3);
    EXPECT_EQ(row.columnInt(3), 0);
    EXPECT_EQ(catalogSchemaVersion(database), CATALOG_SCHEMA_VERSION);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET straightening_v1 = 4501;"), std::exception);
}

TEST(CatalogSchemaTests, MigratesSchema23HighlightsShadowsAsIdentity)
{
    auto database = SqliteDatabase::inMemory();
    initializeCatalogSchema(database);
    test::dropSaturationVibranceStorage(database);
    database.execute("ALTER TABLE photo_variants DROP COLUMN highlights_v1;"
                     "ALTER TABLE photo_variants DROP COLUMN shadows_v1; PRAGMA user_version = 23;"
                     "INSERT INTO photos(id) VALUES ('550e8400-e29b-41d4-a716-446655440000');"
                     "UPDATE photo_variants SET exposure_tenths = -13, rotation_v1 = 3, straightening_v1 = 525;");
    openExistingCatalogSchema(database);
    auto row = database.prepare("SELECT exposure_tenths, rotation_v1, straightening_v1, highlights_v1, shadows_v1 FROM photo_variants;");
    ASSERT_TRUE(row.step());
    EXPECT_EQ(row.columnInt(0), -13);
    EXPECT_EQ(row.columnInt(1), 3);
    EXPECT_EQ(row.columnInt(2), 525);
    EXPECT_EQ(row.columnInt(3), 0);
    EXPECT_EQ(row.columnInt(4), 0);
    EXPECT_EQ(catalogSchemaVersion(database), CATALOG_SCHEMA_VERSION);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET highlights_v1 = 101;"), std::exception);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET shadows_v1 = -101;"), std::exception);
}

TEST(CatalogSchemaTests, MigratesSchema24SaturationVibranceAsIdentity)
{
    auto database = SqliteDatabase::inMemory();
    initializeCatalogSchema(database);
    test::dropSaturationVibranceStorage(database);
    database.execute("PRAGMA user_version = 24;"
                     "INSERT INTO photos(id) VALUES ('550e8400-e29b-41d4-a716-446655440000');"
                     "UPDATE photo_variants SET exposure_tenths = -13, highlights_v1 = -50, shadows_v1 = 22;");
    openExistingCatalogSchema(database);
    auto row = database.prepare("SELECT exposure_tenths, highlights_v1, shadows_v1, saturation_v1, vibrance_v1 FROM photo_variants;");
    ASSERT_TRUE(row.step());
    EXPECT_EQ(row.columnInt(0), -13);
    EXPECT_EQ(row.columnInt(1), -50);
    EXPECT_EQ(row.columnInt(2), 22);
    EXPECT_EQ(row.columnInt(3), 0);
    EXPECT_EQ(row.columnInt(4), 0);
    EXPECT_EQ(catalogSchemaVersion(database), CATALOG_SCHEMA_VERSION);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET saturation_v1 = 101;"), std::exception);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET vibrance_v1 = -101;"), std::exception);
}

TEST(CatalogSchemaTests, MigratesSchema25NegativeAsDisabled)
{
    auto database = SqliteDatabase::inMemory();
    initializeCatalogSchema(database);
    test::dropSharpeningStorage(database);
    database.execute("DROP TABLE film_roll_memberships; DROP TABLE film_rolls;"
                     "ALTER TABLE photo_variants DROP COLUMN negative_v1; PRAGMA user_version = 25;"
                     "INSERT INTO photos(id) VALUES ('550e8400-e29b-41d4-a716-446655440000');"
                     "UPDATE photo_variants SET saturation_v1 = 32, exposure_tenths = -13;");
    openExistingCatalogSchema(database);
    auto row = database.prepare("SELECT exposure_tenths, saturation_v1, negative_v1 FROM photo_variants;");
    ASSERT_TRUE(row.step());
    EXPECT_EQ(row.columnInt(0), -13);
    EXPECT_EQ(row.columnInt(1), 32);
    EXPECT_EQ(row.columnText(2), "");
    EXPECT_EQ(catalogSchemaVersion(database), CATALOG_SCHEMA_VERSION);
}

TEST(CatalogSchemaTests, MigratesSchema26FilmRollsEmpty)
{
    auto database = SqliteDatabase::inMemory();
    initializeCatalogSchema(database);
    test::dropSharpeningStorage(database);
    database.execute("DROP TABLE film_roll_memberships; DROP TABLE film_rolls; PRAGMA user_version=26;"
                     "INSERT INTO photos(id,rating) VALUES ('550e8400-e29b-41d4-a716-446655440000',4);");
    openExistingCatalogSchema(database);
    auto row = database.prepare("SELECT rating,(SELECT count(*) FROM film_rolls),(SELECT count(*) FROM film_roll_memberships) FROM photos");
    ASSERT_TRUE(row.step());
    EXPECT_EQ(row.columnInt(0),4); EXPECT_EQ(row.columnInt(1),0); EXPECT_EQ(row.columnInt(2),0);
    EXPECT_EQ(catalogSchemaVersion(database),CATALOG_SCHEMA_VERSION);
    (void)row.step();
    EXPECT_THROW(database.execute("INSERT INTO film_rolls VALUES ('zzzzzzzz-zzzz-zzzz-zzzz-zzzzzzzzzzzz','Roll','','',NULL,'');"),SqliteError);
    database.execute("INSERT INTO film_rolls VALUES ('550e8400-e29b-41d4-a716-446655440001','Roll','','',NULL,'');"
                     "INSERT INTO film_roll_memberships VALUES ('550e8400-e29b-41d4-a716-446655440000','550e8400-e29b-41d4-a716-446655440001',0);");
    EXPECT_THROW(database.execute("UPDATE film_roll_memberships SET frame_number=-1;"),SqliteError);
    EXPECT_THROW(database.execute("INSERT INTO film_roll_memberships VALUES ('550e8400-e29b-41d4-a716-446655440002','550e8400-e29b-41d4-a716-446655440001',1);"),SqliteError);
    database.execute("DELETE FROM photos WHERE id='550e8400-e29b-41d4-a716-446655440000';");
    auto memberships = database.prepare("SELECT count(*) FROM film_roll_memberships");
    ASSERT_TRUE(memberships.step());
    EXPECT_EQ(memberships.columnInt(0),0);
}

TEST(CatalogSchemaTests, MigratesVersionOneThroughCurrentSchema)
{
    SqliteDatabase database = SqliteDatabase::inMemory();

    initializeCatalogSchema(database);
    test::removeVariantStorage(database);
    database.execute(
        "DROP TABLE managed_import_files; DROP TABLE managed_imports;"
        "DROP INDEX assets_content_hash_index;"
        "PRAGMA application_id = 0; PRAGMA user_version = 1;"
        "INSERT INTO photos(id, rating) VALUES ('550e8400-e29b-41d4-a716-446655440000', 4);");

    openExistingCatalogSchema(database);

    EXPECT_EQ(catalogSchemaVersion(database), CATALOG_SCHEMA_VERSION);

    auto statement = database.prepare("SELECT COUNT(*) "
                                      "FROM sqlite_schema "
                                      "WHERE type = 'index' "
                                      "AND name = "
                                      "'assets_content_hash_index';");

    ASSERT_TRUE(statement.step());

    EXPECT_EQ(statement.columnInt(0), 1);
    auto existing = database.prepare("SELECT rating FROM photos;");
    ASSERT_TRUE(existing.step());
    EXPECT_EQ(existing.columnInt(0), 4);
}

TEST(CatalogSchemaTests, ChecksTheIdentifierEvenWhenTablesMatch)
{
    auto database = SqliteDatabase::inMemory();
    initializeCatalogSchema(database);
    auto header = database.prepare("PRAGMA application_id;");
    ASSERT_TRUE(header.step());
    EXPECT_EQ(header.columnInt(0), CATALOG_APPLICATION_ID);
    EXPECT_FALSE(header.step());

    database.execute("PRAGMA application_id = 17;");
    EXPECT_THROW(openExistingCatalogSchema(database), std::runtime_error);
    database.execute("PRAGMA application_id = 0;");
    EXPECT_THROW(openExistingCatalogSchema(database), std::runtime_error);
    test::removeVariantStorage(database);
    database.execute("PRAGMA user_version = 4;");
    EXPECT_THROW(openExistingCatalogSchema(database), std::runtime_error);
    EXPECT_EQ(catalogSchemaVersion(database), 4);
}

TEST(CatalogSchemaTests, RejectsSameColumnNamesWithoutCatalogConstraints)
{
    auto database = SqliteDatabase::inMemory();
    initializeCatalogSchema(database);
    const auto triggerSql = [&] {
        auto trigger = database.prepare(
            "SELECT sql FROM sqlite_schema WHERE name = 'invalidate_metadata_on_asset_revision'");
        if (!trigger.step())
            throw std::runtime_error("Could not find the asset revision trigger");
        return trigger.columnText(0);
    }();
    database.execute(
        "PRAGMA legacy_alter_table = ON;"
        "CREATE TABLE replacement AS SELECT * FROM assets;"
        "DROP TABLE assets; ALTER TABLE replacement RENAME TO assets;"
        "CREATE INDEX assets_photo_id_index ON assets(photo_id);"
        "CREATE INDEX assets_content_hash_index ON assets(hash_algorithm, content_hash);");
    database.execute(triggerSql);
    EXPECT_THROW(openExistingCatalogSchema(database), std::runtime_error);
}

TEST(CatalogSchemaTests, MigratesSchema27SharpeningAsIdentity)
{
    auto database = SqliteDatabase::inMemory();
    initializeCatalogSchema(database);
    test::dropSharpeningStorage(database);
    database.execute("PRAGMA user_version=27; INSERT INTO photos(id) VALUES ('550e8400-e29b-41d4-a716-446655440000');"
                     "UPDATE photo_variants SET exposure_tenths=13;");
    openExistingCatalogSchema(database);
    auto row=database.prepare("SELECT exposure_tenths,sharpen_amount_v1,sharpen_radius_v1,sharpen_threshold_v1 FROM photo_variants;");
    ASSERT_TRUE(row.step());
    EXPECT_EQ(row.columnInt(0),13);
    EXPECT_EQ(row.columnInt(1),0);
    EXPECT_EQ(row.columnInt(2),10);
    EXPECT_EQ(row.columnInt(3),3);
    EXPECT_EQ(catalogSchemaVersion(database), CATALOG_SCHEMA_VERSION);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET sharpen_amount_v1=201;"), SqliteError);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET sharpen_radius_v1=4;"), SqliteError);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET sharpen_threshold_v1=21;"), SqliteError);
}

TEST(CatalogSchemaTests, MigratesSchema28NoiseReductionAsIdentity)
{
    auto database = SqliteDatabase::inMemory();
    initializeCatalogSchema(database);
    test::dropNoiseReductionStorage(database);
    database.execute("PRAGMA user_version=28;"
                     "INSERT INTO photos(id) VALUES ('550e8400-e29b-41d4-a716-446655440000');"
                     "UPDATE photo_variants SET exposure_tenths=-8, sharpen_amount_v1=145;"
                     "INSERT INTO photo_variants(photo_id, copy_number, recipe_version, source_version, "
                     "encoded_color_version) SELECT id, 1, 1, 1, 0 FROM photos;");
    openExistingCatalogSchema(database);
    EXPECT_EQ(catalogSchemaVersion(database), CATALOG_SCHEMA_VERSION);
    auto row = database.prepare("SELECT noise_luminance_v1, noise_chrominance_v1, noise_radius_v1, "
                                "exposure_tenths, sharpen_amount_v1, recipe_version, source_version, "
                                "encoded_color_version FROM photo_variants ORDER BY copy_number;");
    for (int copy = 0; copy < 2; ++copy) {
        ASSERT_TRUE(row.step());
        EXPECT_EQ(row.columnInt(0), 0);
        EXPECT_EQ(row.columnInt(1), 0);
        EXPECT_EQ(row.columnInt(2), 2);
        EXPECT_EQ(row.columnInt(3), copy ? 0 : -8);
        EXPECT_EQ(row.columnInt(4), copy ? 0 : 145);
        EXPECT_EQ(row.columnInt(5), copy ? 1 : 4);
        EXPECT_EQ(row.columnInt(6), copy ? 1 : 3);
        EXPECT_EQ(row.columnInt(7), copy ? 0 : 1);
    }
    EXPECT_FALSE(row.step());
    EXPECT_THROW(database.execute("UPDATE photo_variants SET noise_luminance_v1=-1;"), SqliteError);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET noise_chrominance_v1=101;"), SqliteError);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET noise_radius_v1=0;"), SqliteError);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET noise_radius_v1=5;"), SqliteError);
    EXPECT_THROW(database.execute("UPDATE photo_variants SET noise_radius_v1=1.5;"), SqliteError);
}
