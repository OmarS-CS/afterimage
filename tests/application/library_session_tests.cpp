#include <gtest/gtest.h>

#include "application/library_session.hpp"
#include "application/xmp_sidecar_discovery.hpp"
#include "core/uuid.hpp"
#include "persistence/catalog_schema.hpp"
#include "../persistence/catalog_schema_fixture.hpp"

#include <filesystem>
#include <chrono>
#include <iostream>
#include <fstream>
#include <stdexcept>
#include <string_view>

using namespace afterimage;

namespace {

    class TemporaryLibraryDirectory final {
    public:
        TemporaryLibraryDirectory()
            : path { std::filesystem::temp_directory_path()
                  / ("afterimage-library-" + Uuid::generate().toString()) }
        {
            std::filesystem::create_directory(path);
        }

        ~TemporaryLibraryDirectory()
        {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }

        const std::filesystem::path path;
    };

    void writeFile(const std::filesystem::path& path, std::string_view contents)
    {
        std::ofstream file { path, std::ios::binary };
        file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        if (!file) {
            throw std::runtime_error("Failed to write test file.");
        }
    }

} // namespace

TEST(SidecarIngestion, ReviewsAndCopiesConfirmedFilesUsingOneAllocatedStem)
{
    TemporaryLibraryDirectory root;
    const auto raw = root.path / "scene.NEF";
    const auto jpeg = root.path / "scene.JPG";
    const auto xmp = root.path / "scene.XMP";
    const auto jpegXmp = root.path / "scene.JPG.xmp";
    const auto managed = root.path / "managed";
    std::filesystem::create_directory(managed);
    writeFile(raw, "RAW source");
    writeFile(jpeg, "JPEG source");
    writeFile(xmp, "malformed XMP is still part of the approved import");
    writeFile(jpegXmp, "JPEG sidecar bytes");
    writeFile(managed / "scene.XMP", "occupied sidecar");
    const Sha256FileHasher hash;
    auto library = LibrarySession::create(root.path / "catalog.db");
    ImportStorageOptions storage { ImportStorageMode::CopyIntoLibrary, managed };
    const auto preview = library->previewImport({ raw, jpeg }, storage);
    ASSERT_EQ(preview.imports.size(), 1u);
    const auto& group = preview.imports.front();
    ASSERT_EQ(group.reviewedSources.size(), 2u);
    ASSERT_TRUE(group.placement);
    EXPECT_TRUE(group.reviewedSources[0].sidecarRevision);
    EXPECT_FALSE(group.reviewedSources[0].sidecar.extensionQualified);
    EXPECT_TRUE(group.reviewedSources[1].sidecar.extensionQualified);
    EXPECT_EQ(group.placement->destinations,
        (std::vector<std::filesystem::path> { managed / "scene-2.NEF", managed / "scene-2.JPG",
            managed / "scene-2.XMP", managed / "scene-2.JPG.xmp" }));
    const auto imported = library->importPlan(preview, storage);
    ASSERT_EQ(imported.imported.size(), 1u)
        << (imported.failures.empty() ? "" : imported.failures.front().message);
    EXPECT_EQ(hash.hashFile(group.placement->destinations[2]), hash.hashFile(xmp));
    EXPECT_EQ(hash.hashFile(group.placement->destinations[3]), hash.hashFile(jpegXmp));
    EXPECT_EQ(hash.hashFile(managed / "scene.XMP"),
        hashBytes("occupied sidecar", sizeof("occupied sidecar") - 1));
    const auto photo = imported.imported.front().result.photoId;
    const auto assets = library->assetsForPhoto(photo);
    ASSERT_EQ(assets.size(), 2u);
    EXPECT_EQ(library->variantsForPhoto(photo).size(), 1u);
    discoverXmpSidecar(*library, assets.front(), false);
    const auto discovered = library->sidecarMetadata(assets.front());
    ASSERT_TRUE(discovered);
    EXPECT_EQ(discovered->path.filename(), "scene-2.XMP");
    EXPECT_EQ(discovered->metadata.status, SidecarStatus::Malformed);
    const auto duplicate = library->importPlan(preview, storage);
    ASSERT_EQ(duplicate.duplicates.size(), 1u);
    EXPECT_TRUE(std::filesystem::exists(xmp));
    EXPECT_TRUE(std::filesystem::exists(jpegXmp));
}

TEST(SidecarIngestion, LeavesSidecarsInPlaceOrMovesOnlyConfirmedFiles)
{
    for (const auto mode :
        { ImportStorageMode::LeaveInPlace, ImportStorageMode::MoveIntoLibrary }) {
        TemporaryLibraryDirectory root;
        const auto raw = root.path / "scene.CR3";
        const auto stem = root.path / "scene.xmp";
        const auto exact = root.path / "scene.CR3.xmp";
        const auto other = root.path / "ambiguous.NEF";
        const auto competing = root.path / "ambiguous.CR2";
        const auto ambiguous = root.path / "ambiguous.xmp";
        writeFile(raw, "RAW source");
        writeFile(stem, "lower precedence");
        writeFile(exact, "selected XMP");
        writeFile(other, "other RAW");
        writeFile(competing, "competing RAW");
        writeFile(ambiguous, "unknown owner");
        const Sha256FileHasher hash;
        const auto rawHash = hash.hashFile(raw);
        const auto sidecarHash = hash.hashFile(exact);
        auto library = LibrarySession::create(root.path / "catalog.db");
        const auto managed = root.path / "managed";
        const ImportStorageOptions storage { mode, managed };
        const auto approved = library->previewImport({ raw, other }, storage);
        ASSERT_EQ(approved.imports.size(), 2u);
        EXPECT_EQ(approved.imports[0].reviewedSources[0].sidecar.status, SidecarStatus::Ambiguous);
        EXPECT_TRUE(approved.imports[1].reviewedSources[0].sidecar.extensionQualified);
        EXPECT_EQ(approved.imports[1].reviewedSources[0].sidecar.candidates.size(), 2u);
        const auto result = library->importPlan(approved, storage);
        ASSERT_EQ(result.imported.size(), 2u)
            << (result.failures.empty() ? "" : result.failures.front().message);
        EXPECT_TRUE(result.imported[1].result.sourceCleanupFailures.empty());
        EXPECT_TRUE(std::filesystem::exists(ambiguous));
        EXPECT_TRUE(std::filesystem::exists(stem));
        EXPECT_TRUE(std::filesystem::exists(competing));
        const auto moved = mode == ImportStorageMode::MoveIntoLibrary;
        EXPECT_EQ(std::filesystem::exists(raw), !moved);
        EXPECT_EQ(std::filesystem::exists(exact), !moved);
        EXPECT_EQ(hash.hashFile(moved ? managed / raw.filename() : raw), rawHash);
        EXPECT_EQ(hash.hashFile(moved ? managed / exact.filename() : exact), sidecarHash);
        EXPECT_FALSE(std::filesystem::exists(managed / ambiguous.filename()));
        EXPECT_FALSE(std::filesystem::exists(managed / stem.filename()));
    }
}

TEST(SidecarIngestion, RejectsChangedAssociationsAndOccupiedApprovedDestinations)
{
    for (const auto change : { 0, 1, 2, 3, 4, 5 }) {
        TemporaryLibraryDirectory root;
        const auto raw = root.path / "scene.NEF";
        const auto xmp = root.path / "scene.xmp";
        const auto managed = root.path / "managed";
        std::filesystem::create_directory(managed);
        writeFile(raw, "approved source");
        if (change != 3) {
            if (change == 5)
                std::filesystem::create_directory(xmp);
            else
                writeFile(xmp, "approved sidecar");
        }
        auto library = LibrarySession::create(root.path / "catalog.db");
        const ImportStorageOptions storage { ImportStorageMode::MoveIntoLibrary, managed };
        const auto plan = library->previewImport({ raw }, storage);
        ASSERT_EQ(plan.imports.size(), 1u);
        switch (change) {
        case 0:
            writeFile(xmp, "changed sidecar contents");
            break;
        case 1:
            std::filesystem::remove(xmp);
            break;
        case 2:
            writeFile(root.path / "scene.CR2", "competing RAW");
            break;
        case 3:
            writeFile(xmp, "unreviewed sidecar");
            break;
        case 4:
            writeFile(managed / xmp.filename(), "late collision");
            break;
        default:
            break;
        }
        const auto result = library->importPlan(plan, storage);
        EXPECT_EQ(result.failures.size(), 1u) << change;
        EXPECT_TRUE(result.imported.empty());
        EXPECT_TRUE(library->listPhotos().empty());
        EXPECT_TRUE(std::filesystem::exists(raw));
        EXPECT_FALSE(std::filesystem::exists(managed / raw.filename()));
        EXPECT_EQ(std::filesystem::exists(managed / xmp.filename()), change == 4);
    }
}

TEST(LibrarySessionTests, OpensCatalogAndBrowsesImportedPreviewWithPaging)
{
    TemporaryLibraryDirectory root;
    const auto catalog = root.path / std::filesystem::u8path(u8"catalog-\u00e9.db");
    const auto raw = root.path / "scene.CR2";
    const auto jpeg = root.path / "scene.JPG";
    const auto other = root.path / "other.JPG";
    const auto ignored = root.path / "unpaired.THM";
    const auto ambiguousRaw = root.path / "ambiguous.CR2";
    const auto ambiguousOther = root.path / "ambiguous.NEF";
    writeFile(raw, "RAW content");
    writeFile(jpeg, "JPEG companion");
    writeFile(other, "other photo");
    writeFile(ignored, "camera thumbnail");

    auto library = LibrarySession::create(catalog);
    EXPECT_EQ(library->catalogPath(), catalog);
    const auto preview
        = library->previewImport({ raw, jpeg, other, ignored, ambiguousRaw, ambiguousOther });
    ASSERT_EQ(preview.imports.size(), 2u);
    EXPECT_EQ(preview.ignoredPaths, std::vector<std::filesystem::path> { ignored });
    EXPECT_EQ(preview.ambiguousPaths.size(), 2u);
    EXPECT_TRUE(library->listPhotos().empty());
    ASSERT_TRUE(preview.imports.front().primaryPath.is_absolute());

    const auto result = library->importPlan(preview);
    ASSERT_EQ(result.imported.size(), 2u);
    EXPECT_TRUE(result.failures.empty());
    EXPECT_EQ(result.ignoredPaths, preview.ignoredPaths);
    EXPECT_EQ(result.ambiguousPaths, preview.ambiguousPaths);
    EXPECT_TRUE(std::filesystem::exists(raw));

    library = LibrarySession::open(catalog);
    const auto pageOne = library->listPhotos(1);
    ASSERT_EQ(pageOne.size(), 1u);
    const auto pageTwo = library->listPhotos(1, pageOne.front().cursor());
    ASSERT_EQ(pageTwo.size(), 1u);
    EXPECT_LT(pageOne.front().photo.id().toString(), pageTwo.front().photo.id().toString());
    EXPECT_TRUE(library->listPhotos(1, pageTwo.front().cursor()).empty());
    EXPECT_TRUE(library->listPhotos(0).empty());
    ASSERT_TRUE(pageOne.front().primaryAsset.has_value());
    ASSERT_TRUE(pageTwo.front().primaryAsset.has_value());
    const auto& scene
        = pageOne.front().primaryAsset->path() == raw ? pageOne.front() : pageTwo.front();
    EXPECT_EQ(scene.primaryAsset->path(), raw);
    EXPECT_EQ(scene.primaryAsset->photoId(), scene.photo.id());
    const auto assets = library->assetsForPhoto(scene.photo.id());
    ASSERT_EQ(assets.size(), 2u);
    EXPECT_EQ(assets[0].path(), raw);
    EXPECT_EQ(assets[1].path(), jpeg);

    const auto repeated = library->importPlan(preview);
    EXPECT_TRUE(repeated.imported.empty());
    EXPECT_EQ(repeated.duplicates.size(), 2u);
}

TEST(LibrarySessionTests, MissingAndUnrelatedPathsArePreserved)
{
    TemporaryLibraryDirectory root;
    const auto missing = root.path / "missing.db";
    EXPECT_THROW((void)LibrarySession::open(missing), SqliteError);
    EXPECT_FALSE(std::filesystem::exists(missing));

    const auto unrelated = root.path / "unrelated.db";
    {
        SqliteDatabase database { unrelated };
        database.execute("CREATE TABLE unrelated(value TEXT); PRAGMA user_version = 2;");
    }
    const auto originalHash = Sha256FileHasher { }.hashFile(unrelated);
    EXPECT_THROW((void)LibrarySession::open(unrelated), std::runtime_error);
    EXPECT_THROW((void)LibrarySession::create(unrelated), std::filesystem::filesystem_error);
    EXPECT_EQ(Sha256FileHasher { }.hashFile(unrelated), originalHash);
}

TEST(LibrarySessionTests, OpensUnstampedCatalogsAndPreservesPhotosAndAssets)
{
    TemporaryLibraryDirectory root;
    const auto catalog = root.path / "catalog.db";
    const auto jpeg = root.path / "scene.JPG";
    writeFile(jpeg, "photo contents");
    const auto photoId = [&] {
        const auto library = LibrarySession::create(catalog);
        return library->importPlan(library->previewImport({ jpeg })).imported.at(0).result.photoId;
    }();
    const auto priorAsset = LibrarySession::open(catalog)->assetsForPhoto(photoId).at(0);
    for (int version : { 4, 3, 2 }) {
        {
            SqliteDatabase database { catalog };
            test::removeVariantStorage(database);
            if (version == 2) {
                database.execute("DROP TABLE managed_import_files; DROP TABLE managed_imports;");
            }
            if (version < 4) {
                database.execute("PRAGMA application_id = 0;");
            }
            database.execute("PRAGMA user_version = " + std::to_string(version) + ";");
        }
        const auto library = LibrarySession::open(catalog);
        const auto photos = library->listPhotos();
        ASSERT_EQ(photos.size(), 1u);
        EXPECT_EQ(photos.front().photo.id(), photoId);
        ASSERT_TRUE(photos.front().primaryAsset.has_value());
        EXPECT_EQ(photos.front().primaryAsset->id(), priorAsset.id());
        EXPECT_EQ(photos.front().primaryAsset->fingerprint(), priorAsset.fingerprint());
        EXPECT_EQ(photos.front().primaryAsset->path(), jpeg);
        EXPECT_EQ(library->variantsForPhoto(photoId).at(0).recipe, EditRecipe {});
        SqliteDatabase reopened { catalog };
        EXPECT_EQ(catalogSchemaVersion(reopened), CATALOG_SCHEMA_VERSION);
    }
}

TEST(LibrarySessionTests, SavesAndResetsExposureIndependentlyOfCulling)
{
    TemporaryLibraryDirectory root;
    const auto catalog = root.path / "catalog.db";
    const auto jpeg = root.path / "scene.jpg";
    writeFile(jpeg, "photo contents");
    const auto id = [&] {
        const auto session = LibrarySession::create(catalog);
        const auto id
            = session->importPlan(session->previewImport({ jpeg })).imported.at(0).result.photoId;
        const auto variant = session->variantsForPhoto(id).at(0);
        EXPECT_EQ(variant.recipe, EditRecipe {});
        (void)session->updatePhotoCulling(id, { 3, true, PickState::Picked });
        session->setVariantRecipe(variant.key.id, { ExposureAdjustment { -13 } });
        return id;
    }();
    {
        const auto session = LibrarySession::open(catalog);
        const auto variant = session->variantsForPhoto(id).at(0);
        EXPECT_EQ(variant.recipe.exposure.tenths(), -13);
        EXPECT_EQ(variant.recipe.version, RecipeVersion::MasterPointCurve);
        const auto photo = session->listPhotos().at(0).photo;
        EXPECT_EQ(photo.rating(), 3);
        EXPECT_TRUE(photo.favourite());
        EXPECT_EQ(photo.pickState(), PickState::Picked);
        EXPECT_THROW((void)ExposureAdjustment { 51 }, std::invalid_argument);
        session->setVariantRecipe(variant.key.id, EditRecipe {});
    }
    EXPECT_EQ(LibrarySession::open(catalog)->variantsForPhoto(id).at(0).recipe, EditRecipe {});
}

TEST(LibrarySessionTests, MigratesSavedRecipesFromSchemaFive)
{
    TemporaryLibraryDirectory root;
    const auto catalog = root.path / "catalog.db";
    const auto jpeg = root.path / "scene.jpg";
    writeFile(jpeg, "photo contents");
    const auto id = [&] {
        const auto session = LibrarySession::create(catalog);
        return session->importPlan(session->previewImport({ jpeg })).imported.at(0).result.photoId;
    }();
    {
        SqliteDatabase database { catalog };
        test::removeVariantStorage(database);
        database.execute(R"sql(
            CREATE TABLE photo_edits (
                photo_id TEXT PRIMARY KEY NOT NULL REFERENCES photos(id) ON DELETE CASCADE,
                exposure_tenths INTEGER NOT NULL CHECK(exposure_tenths BETWEEN -50 AND 50)
            ) STRICT;
            INSERT INTO photo_edits SELECT id, -13 FROM photos;
            PRAGMA user_version = 5;
        )sql");
    }
    auto session = LibrarySession::open(catalog);
    const auto migrated = session->variantsForPhoto(id);
    ASSERT_EQ(migrated.size(), 1u);
    EXPECT_TRUE(migrated.front().isDefault());
    auto recipe = migrated.front().recipe;
    EXPECT_EQ(recipe.version, RecipeVersion::Legacy);
    EXPECT_EQ(recipe.exposure.tenths(), -13);
    EXPECT_EQ(recipe.whiteBalance, RenderedRgbGains {});
    recipe.exposure = ExposureAdjustment { 10 };
    session->setVariantRecipe(migrated.front().key.id, recipe);
    session.reset();
    EXPECT_EQ(LibrarySession::open(catalog)->variantsForPhoto(id).at(0).recipe, recipe);
}

TEST(LibrarySessionTests, SchemaSixKeepsRecipeTwoAndWhiteBalancePersistsWithRecipeThree)
{
    TemporaryLibraryDirectory root;
    const auto catalog = root.path / "catalog.db";
    const auto jpeg = root.path / "scene.jpg";
    writeFile(jpeg, "photo contents");
    const auto id = [&] {
        const auto session = LibrarySession::create(catalog);
        return session->importPlan(session->previewImport({ jpeg })).imported.at(0).result.photoId;
    }();
    {
        SqliteDatabase database { catalog };
        test::removeVariantStorage(database);
        database.execute(R"sql(
            CREATE TABLE photo_edits (
                photo_id TEXT PRIMARY KEY NOT NULL REFERENCES photos(id) ON DELETE CASCADE,
                exposure_tenths INTEGER NOT NULL CHECK(exposure_tenths BETWEEN -50 AND 50)
            ) STRICT;
            ALTER TABLE photo_edits ADD COLUMN recipe_version INTEGER NOT NULL DEFAULT 1
                CHECK(recipe_version IN (1, 2));
            INSERT INTO photo_edits SELECT id, 17, 2 FROM photos;
            PRAGMA user_version = 6;
        )sql");
    }
    const EditRecipe old { ExposureAdjustment { 17 }, RecipeVersion::LinearRgb };
    const EditRecipe corrected { ExposureAdjustment { 17 }, RecipeVersion::RenderedRgbWhiteBalance,
        RenderedRgbGains { 1234, 875, 250 } };
    {
        const auto session = LibrarySession::open(catalog);
        const auto variant = session->variantsForPhoto(id).at(0);
        EXPECT_EQ(variant.recipe, old);
        SqliteDatabase versionDb { catalog };
        EXPECT_EQ(catalogSchemaVersion(versionDb), CATALOG_SCHEMA_VERSION);
        session->setVariantRecipe(variant.key.id, corrected);
    }
    EXPECT_EQ(LibrarySession::open(catalog)->variantsForPhoto(id).at(0).recipe, corrected);
}

TEST(LibrarySessionTests, SchemaSevenPreservesRecipeThreeAndValidatesSavedCurves)
{
    TemporaryLibraryDirectory root;
    const auto catalog = root.path / "catalog.db";
    const auto jpeg = root.path / "scene.jpg";
    writeFile(jpeg, "photo contents");
    const auto id = [&] {
        const auto session = LibrarySession::create(catalog);
        return session->importPlan(session->previewImport({ jpeg })).imported.at(0).result.photoId;
    }();
    {
        SqliteDatabase database { catalog };
        test::removeVariantStorage(database);
        database.execute(R"sql(
            CREATE TABLE "photo_edits" (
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
            INSERT INTO photo_edits SELECT id, 17, 3, 1250, 1000, 750 FROM photos;
            PRAGMA user_version = 7;
        )sql");
    }
    const EditRecipe old { ExposureAdjustment { 17 }, RecipeVersion::RenderedRgbWhiteBalance,
        RenderedRgbGains { 1250, 1000, 750 } };
    auto curved = old;
    curved.version = RecipeVersion::MasterPointCurve;
    curved.masterCurve = MasterToneCurve::fromText("0,0;0.5,0.25;1,1");
    {
        const auto session = LibrarySession::open(catalog);
        const auto variant = session->variantsForPhoto(id).at(0);
        EXPECT_EQ(variant.recipe, old);
        session->setVariantRecipe(variant.key.id, curved);
    }
    EXPECT_EQ(LibrarySession::open(catalog)->variantsForPhoto(id).at(0).recipe, curved);
    {
        SqliteDatabase database { catalog };
        database.execute("UPDATE photo_variants SET master_curve_points = '0,0;0.5,0.4;0.5,0.6;1,1';");
    }
    EXPECT_THROW((void)LibrarySession::open(catalog)->variantsForPhoto(id), std::invalid_argument);
}

TEST(LibrarySessionTests, SchemaEightMigratesExactlyOneDefaultAndPreservesSavedRecipeValues)
{
    TemporaryLibraryDirectory root;
    const auto catalog = root.path / "catalog.db";
    const auto legacy = root.path / "legacy.jpg";
    const auto modern = root.path / "curve.jpg";
    const auto unedited = root.path / "unedited.jpg";
    writeFile(legacy, "legacy");
    writeFile(modern, "curve");
    writeFile(unedited, "unedited");
    const auto import = [&] {
        const auto library = LibrarySession::create(catalog);
        return library->importPlan(library->previewImport({ legacy, modern, unedited }));
    }();
    ASSERT_EQ(import.imported.size(), 3u);
    const auto photoFor = [&](const auto& path) {
        for (const auto& group : import.imported) {
            if (group.result.primaryPath == path) {
                return group.result.photoId;
            }
        }
        throw std::runtime_error("Expected imported path is missing.");
    };
    const auto legacyId = photoFor(legacy);
    const auto modernId = photoFor(modern);
    const auto uneditedId = photoFor(unedited);
    constexpr auto curveText = "0,0; 0.5,0.30; 1,1";
    {
        SqliteDatabase database { catalog };
        test::restoreSchemaEightEdits(database);
        auto old = database.prepare(
            "INSERT INTO photo_edits(photo_id, exposure_tenths, recipe_version) VALUES (?1, 0, 1);");
        old.bindText(1, legacyId.toString());
        (void)old.step();
        auto newer = database.prepare(
            "INSERT INTO photo_edits VALUES (?1, 19, 4, 1234, 875, 2050, ?2);");
        newer.bindText(1, modernId.toString());
        newer.bindText(2, curveText);
        (void)newer.step();
    }
    const auto library = LibrarySession::open(catalog);
    const auto old = library->variantsForPhoto(legacyId);
    const auto newer = library->variantsForPhoto(modernId);
    const auto untouched = library->variantsForPhoto(uneditedId);
    ASSERT_EQ(old.size(), 1u);
    ASSERT_EQ(newer.size(), 1u);
    ASSERT_EQ(untouched.size(), 1u);
    EXPECT_TRUE(old.front().isDefault() && newer.front().isDefault() && untouched.front().isDefault());
    const EditRecipe savedIdentity { ExposureAdjustment {}, RecipeVersion::Legacy };
    const EditRecipe savedCurve { ExposureAdjustment { 19 }, RecipeVersion::MasterPointCurve,
        RenderedRgbGains { 1234, 875, 2050 }, MasterToneCurve::fromText(curveText) };
    EXPECT_EQ(old.front().recipe, savedIdentity);
    EXPECT_EQ(newer.front().recipe, savedCurve);
    EXPECT_EQ(untouched.front().recipe, EditRecipe {});
    EXPECT_EQ(old.front().source.version, SourceInterpretationVersion::LegacyEightBit);
    EXPECT_EQ(newer.front().source.version, SourceInterpretationVersion::LegacyLinearRgb);
    EXPECT_EQ(untouched.front().source.version, SourceInterpretationVersion::LegacyLinearRgb);
    auto incompatible = old.front().recipe;
    incompatible.noiseReduction = NoiseReduction(1, 0, 2);
    EXPECT_THROW(library->setVariantRecipe(old.front().key.id, incompatible), std::invalid_argument);
    EXPECT_THROW(library->setVariantRawSourceMode(old.front().key.id, RawSourceMode::Embedded),
        std::runtime_error);
    {
        SqliteDatabase database { catalog };
        auto stored = database.prepare("SELECT master_curve_points FROM photo_variants WHERE id = ?1;");
        stored.bindText(1, newer.front().key.id.toString());
        ASSERT_TRUE(stored.step());
        EXPECT_EQ(stored.columnText(0), curveText);
    }
    const auto reopened = LibrarySession::open(catalog);
    for (const auto* expected : { &old.front(), &newer.front(), &untouched.front() }) {
        const auto found = reopened->variantsForPhoto(expected->key.photoId);
        ASSERT_EQ(found.size(), 1u);
        EXPECT_EQ(found.front().key, expected->key);
        EXPECT_EQ(found.front().recipe, expected->recipe);
        EXPECT_EQ(found.front().source, expected->source);
    }
}

TEST(LibrarySessionTests, FailedDefaultVariantCreationRollsBackImport)
{
    TemporaryLibraryDirectory root;
    const auto catalog = root.path / "catalog.db";
    const auto jpeg = root.path / "scene.jpg";
    writeFile(jpeg, "photo contents");
    const auto original = Sha256FileHasher {}.hashFile(jpeg);
    auto session = LibrarySession::create(catalog);
    {
        SqliteDatabase database { catalog };
        database.execute("CREATE TRIGGER skip_default BEFORE INSERT ON photo_variants "
                         "BEGIN SELECT RAISE(IGNORE); END;");
    }
    const auto plan = session->previewImport({ jpeg });
    const auto failed = session->importPlan(plan);
    EXPECT_TRUE(failed.imported.empty());
    ASSERT_EQ(failed.failures.size(), 1u);
    EXPECT_TRUE(session->listPhotos().empty());
    {
        SqliteDatabase database { catalog };
        auto counts = database.prepare(
            "SELECT (SELECT count(*) FROM assets), (SELECT count(*) FROM photo_variants);");
        ASSERT_TRUE(counts.step());
        EXPECT_EQ(counts.columnInt(0), 0);
        EXPECT_EQ(counts.columnInt(1), 0);
        EXPECT_FALSE(counts.step());
        database.execute("DROP TRIGGER skip_default;");
    }
    EXPECT_EQ(Sha256FileHasher {}.hashFile(jpeg), original);
    const auto retried = session->importPlan(plan);
    ASSERT_EQ(retried.imported.size(), 1u);
    const auto variants = session->variantsForPhoto(retried.imported.front().result.photoId);
    ASSERT_EQ(variants.size(), 1u);
    EXPECT_TRUE(variants.front().isDefault());
    EXPECT_EQ(variants.front().recipe, EditRecipe {});
}

TEST(LibrarySessionTests, VirtualCopiesShareAssetsAndRetainIndependentRecipesOnReopen)
{
    TemporaryLibraryDirectory root;
    const auto catalog = root.path / "catalog.db";
    const auto raw = root.path / "scene.dng";
    const auto jpeg = root.path / "scene.jpg";
    writeFile(raw, "RAW source");
    writeFile(jpeg, "JPEG companion");
    auto session = LibrarySession::create(catalog);
    const auto imported = session->importPlan(session->previewImport({ raw, jpeg }));
    ASSERT_EQ(imported.imported.size(), 1u);
    const auto id = imported.imported.front().result.photoId;
    const auto variants = session->variantsForPhoto(id);
    ASSERT_EQ(variants.size(), 1u);
    const auto original = variants.front();
    EXPECT_TRUE(original.isDefault());
    EXPECT_EQ(original.recipe, EditRecipe {});
    EXPECT_EQ(original.source, SourceInterpretation {});
    const auto assets = session->assetsForPhoto(id);
    ASSERT_EQ(assets.size(), 2u);
    const auto fileCount = [&] {
        return std::distance(std::filesystem::directory_iterator(root.path),
            std::filesystem::directory_iterator {});
    };
    const auto files = fileCount();
    EditRecipe legacy { ExposureAdjustment { 7 }, RecipeVersion::Legacy };
    legacy.rotation = UserRotation::Clockwise90;
    legacy.straightening = StraighteningAngle(-153);
    legacy.highlightsShadows = HighlightsShadows(-42, 68);
    legacy.saturationVibrance = SaturationVibrance(-25, 38);
    session->setVariantRecipe(original.key.id, legacy);
    session->setVariantRawSourceMode(original.key.id, RawSourceMode::Companion);
    const auto copy = session->createVirtualCopy(original.key.id);
    EXPECT_NE(copy.key.id, original.key.id);
    EXPECT_EQ(copy.key.photoId, id);
    EXPECT_EQ(copy.copyNumber, 1);
    EXPECT_EQ(copy.recipe, legacy);
    EXPECT_EQ(copy.source.mode, RawSourceMode::Companion);
    session->setVariantRawSourceMode(copy.key.id, RawSourceMode::Embedded);
    EXPECT_EQ(session->variant(original.key.id).source.mode, RawSourceMode::Companion);
    EditRecipe curve { ExposureAdjustment { 13 }, RecipeVersion::MasterPointCurve,
        RenderedRgbGains { 1250, 1000, 875 }, MasterToneCurve::fromText("0,0;0.5,0.3;1,1") };
    curve.rotation = UserRotation::Clockwise270;
    curve.straightening = StraighteningAngle(4500);
    session->setVariantRecipe(copy.key.id, curve);
    EXPECT_EQ(session->variant(original.key.id).recipe, legacy);
    const auto second = session->createVirtualCopy(copy.key.id);
    EXPECT_EQ(second.copyNumber, 2);
    EXPECT_EQ(second.recipe, curve);
    EXPECT_NE(second.key.id, copy.key.id);
    session->setVariantRecipe(original.key.id, { ExposureAdjustment { -25 }, RecipeVersion::Legacy });
    EXPECT_EQ(session->variant(copy.key.id).recipe, curve);
    session->setVariantRecipe(copy.key.id, legacy);
    EXPECT_EQ(session->variant(second.key.id).recipe, curve);
    EXPECT_EQ(fileCount(), files);

    session = LibrarySession::open(catalog);
    const auto reopened = session->variantsForPhoto(id);
    ASSERT_EQ(reopened.size(), 3u);
    EXPECT_TRUE(reopened[0].isDefault() && !reopened[1].isDefault() && !reopened[2].isDefault());
    EXPECT_EQ(reopened[0].key, original.key);
    EXPECT_EQ(reopened[0].recipe.exposure.tenths(), -25);
    EXPECT_EQ(reopened[1].key, copy.key);
    EXPECT_EQ(reopened[1].recipe, legacy);
    EXPECT_EQ(reopened[1].source.mode, RawSourceMode::Embedded);
    EXPECT_EQ(reopened[2].key, second.key);
    EXPECT_EQ(reopened[2].recipe, curve);
    const auto shared = session->assetsForPhoto(id);
    ASSERT_EQ(shared.size(), assets.size());
    for (std::size_t i = 0; i < assets.size(); ++i) {
        EXPECT_EQ(shared[i].id(), assets[i].id());
        EXPECT_EQ(shared[i].path(), assets[i].path());
        EXPECT_EQ(shared[i].fingerprint(), assets[i].fingerprint());
        EXPECT_EQ(Sha256FileHasher {}.hashFile(shared[i].path()), shared[i].fingerprint().contentHash);
    }
}

TEST(LibrarySessionTests, NegativeConversionPersistsAndCopiesIndependently)
{
    TemporaryLibraryDirectory root;
    const auto file=root.path/"negative.jpg", catalog=root.path/"catalog.db";
    writeFile(file,"negative fixture");
    auto library=LibrarySession::create(catalog);
    const auto imported=library->importPlan(library->previewImport({file}));
    const auto photo=imported.imported.at(0).result.photoId;
    const auto asset=library->assetsForPhoto(photo).at(0);
    const auto variant=library->variantsForPhoto(photo).at(0);
    auto recipe=variant.recipe;
    recipe.negative.emplace(NegativeMode::Color,FilmNegative::Base{.8,.4,.2},
        FilmNegative::Stops{0,1000,2000},FilmNegative::Stops{40000,50000,60000},
        CropEdges{2,3,8,9},16,16,asset.id(),asset.fingerprint().contentHash,variant.source,"raw");
    recipe.exposure=ExposureAdjustment(5);
    library->setVariantRecipe(variant.key.id,recipe);
    const auto copy=library->createVirtualCopy(variant.key.id);
    EXPECT_EQ(copy.recipe,recipe);
    auto reset=recipe; reset.negative.reset();
    library->setVariantRecipe(copy.key.id,reset);
    library=LibrarySession::open(catalog);
    EXPECT_EQ(library->variant(variant.key.id).recipe,recipe);
    EXPECT_EQ(library->variant(copy.key.id).recipe,reset);
    EXPECT_EQ(comparisonBaseline(recipe).negative,recipe.negative);
    EXPECT_EQ(Sha256FileHasher{}.hashFile(file),asset.fingerprint().contentHash);
}

TEST(EditClipboardTests, NegativePasteChecksRevisionAndPersistsAtomicResult)
{
    TemporaryLibraryDirectory root;
    const auto sourcePath = root.path / "one.jpg", targetPath = root.path / "two.jpg";
    const auto catalog = root.path / "catalog.db";
    writeFile(sourcePath, "negative one");
    writeFile(targetPath, "negative two");
    auto library = LibrarySession::create(catalog);
    const auto imported = library->importPlan(library->previewImport({sourcePath, targetPath}));
    ASSERT_EQ(imported.imported.size(), 2u);
    std::vector<Variant> variants;
    for (const auto& entry : imported.imported) {
        const auto photo = entry.result.photoId;
        const auto asset = library->assetsForPhoto(photo).front();
        auto variant = library->variantsForPhoto(photo).front();
        const int black = variants.empty() ? 1000 : 2000;
        variant.recipe.negative.emplace(NegativeMode::Monochrome, FilmNegative::Base{.8,.4,.2},
            FilmNegative::Stops{black,black,black}, FilmNegative::Stops{40000,40000,40000},
            CropEdges{2,3,8,9},16,16,asset.id(),asset.fingerprint().contentHash,variant.source,"raw");
        library->setVariantRecipe(variant.key.id, variant.recipe);
        variants.push_back(variant);
    }
    const auto clipboard = library->copyEdits(variants[0].key.id, {false,false,false,false,false,false,false,true});
    const auto plan = library->reviewEditPaste(clipboard, variants[1].key.id);
    ASSERT_TRUE(plan.verifiedPrimary);
    const auto path = plan.verifiedPrimary->path();
    const auto stamp = std::filesystem::last_write_time(path);
    const auto original = path == sourcePath ? "negative one" : "negative two";
    writeFile(path, "negative bad");
    std::filesystem::last_write_time(path, stamp);
    EXPECT_THROW(library->applyEditPaste({plan}), std::runtime_error);
    EXPECT_EQ(library->variant(variants[1].key.id).recipe, variants[1].recipe);
    writeFile(path, original);
    std::filesystem::last_write_time(path, stamp);
    library->applyEditPaste({plan});
    library = LibrarySession::open(catalog);
    EXPECT_EQ(library->variant(variants[1].key.id).recipe, plan.replacement);
    EXPECT_EQ(library->variant(variants[0].key.id).recipe, variants[0].recipe);
    EXPECT_EQ(Sha256FileHasher{}.hashFile(path), plan.verifiedPrimary->fingerprint().contentHash);
}

TEST(EditHistoryTests, IndividualBranchAndSessionIsolation)
{
    TemporaryLibraryDirectory root;
    const auto file = root.path / "history.jpg", catalog = root.path / "catalog.db";
    writeFile(file, "original bytes");
    auto library = LibrarySession::create(catalog);
    const auto photo = library->importPlan(library->previewImport({file})).imported.front().result.photoId;
    const auto original = library->variantsForPhoto(photo).front();
    const auto copy = library->createVirtualCopy(original.key.id);
    auto first = original.recipe;
    first.exposure = ExposureAdjustment(7);
    auto second = first;
    second.rotation = UserRotation::Clockwise90;
    library->commitRecipeEdit(original.key, original.source, original.recipe, first, "Exposure");
    library->commitRecipeEdit(original.key, original.source, first, second, "Rotate");
    EXPECT_EQ(library->editHistory().size(), 2u);
    EXPECT_EQ(library->editHistory().nextUndo()->label, "Rotate");
    (void)library->restoreHistory(false);
    EXPECT_EQ(library->variant(original.key.id).recipe, first);
    EXPECT_EQ(library->variant(copy.key.id).recipe, copy.recipe);
    (void)library->restoreHistory(true);
    EXPECT_EQ(library->variant(original.key.id).recipe, second);
    (void)library->restoreHistory(false);
    library->commitRecipeEdit(original.key, original.source, first, first, "No change");
    ASSERT_TRUE(library->editHistory().nextRedo());
    EXPECT_THROW(library->commitRecipeEdit(original.key, original.source, first, second,
        std::string(EditHistory::maximumBytes, 'X')), std::runtime_error);
    EXPECT_EQ(library->variant(original.key.id).recipe, first);
    EXPECT_THROW(library->commitRecipeEdit(original.key, original.source, second, original.recipe, "Stale"), std::runtime_error);
    ASSERT_TRUE(library->editHistory().nextRedo());
    auto branch = first;
    branch.highlightsShadows = HighlightsShadows(-40, 25);
    library->commitRecipeEdit(original.key, original.source, first, branch, "Highlights and shadows");
    EXPECT_FALSE(library->editHistory().nextRedo());
    (void)library->restoreHistory(false);
    EXPECT_EQ(library->variant(original.key.id).recipe, first);
    (void)library->restoreHistory(false);
    EXPECT_EQ(library->variant(original.key.id).recipe, original.recipe);
    EXPECT_FALSE(library->editHistory().nextUndo());
    (void)library->restoreHistory(true);
    library = LibrarySession::open(catalog);
    EXPECT_EQ(library->variant(original.key.id).recipe, first);
    EXPECT_FALSE(library->editHistory().nextUndo());
    EXPECT_FALSE(library->editHistory().nextRedo());
}

TEST(EditHistoryTests, RestoresBoundGeometryNegativeAndRejectsChangedSource)
{
    TemporaryLibraryDirectory root;
    const auto file = root.path / "negative.jpg";
    writeFile(file, "negative bytes");
    auto library = LibrarySession::create(root.path / "catalog.db");
    const auto photo = library->importPlan(library->previewImport({file})).imported.front().result.photoId;
    const auto original = library->variantsForPhoto(photo).front();
    const auto asset = library->assetsForPhoto(photo).front();
    auto edited = original.recipe;
    edited.crop = Crop::forSource({1,2,14,15},16,16,asset.id(),asset.fingerprint().contentHash,original.source);
    edited.straightening = StraighteningAngle(200);
    edited.rotation = UserRotation::Clockwise90;
    edited.negative.emplace(NegativeMode::Color, FilmNegative::Base{.8,.4,.2},
        FilmNegative::Stops{0,1000,2000}, FilmNegative::Stops{40000,50000,60000},
        CropEdges{2,3,8,9},16,16,asset.id(),asset.fingerprint().contentHash,original.source,"raw");
    edited.noiseReduction = NoiseReduction(40, 65, 2);
    library->commitRecipeEdit(original.key, original.source, original.recipe, edited, "Geometry and conversion");
    (void)library->restoreHistory(false);
    EXPECT_EQ(library->variant(original.key.id).recipe, original.recipe);
    const auto stamp = std::filesystem::last_write_time(file);
    writeFile(file, "modified bytes");
    std::filesystem::last_write_time(file, stamp);
    EXPECT_THROW((void)library->restoreHistory(true), std::runtime_error);
    ASSERT_TRUE(library->editHistory().nextRedo());
    EXPECT_FALSE(library->editHistory().nextUndo());
    EXPECT_EQ(library->variant(original.key.id).recipe, original.recipe);
    writeFile(file, "negative bytes");
    std::filesystem::last_write_time(file, stamp);
    (void)library->restoreHistory(true);
    EXPECT_EQ(library->variant(original.key.id).recipe, edited);
    EXPECT_EQ(Sha256FileHasher{}.hashFile(file), asset.fingerprint().contentHash);
}

TEST(EditHistoryTests, AtomicBatchAndStaleTarget)
{
    TemporaryLibraryDirectory root;
    std::vector<std::filesystem::path> paths;
    for (int i = 0; i < 37; ++i) {
        paths.push_back(root.path / (std::to_string(i) + ".jpg"));
        writeFile(paths.back(), std::to_string(i));
    }
    auto library = LibrarySession::create(root.path / "catalog.db");
    const auto imported = library->importPlan(library->previewImport(paths));
    ASSERT_EQ(imported.imported.size(), 37u);
    auto donor = library->variantsForPhoto(imported.imported.front().result.photoId).front();
    donor.recipe.exposure = ExposureAdjustment(10);
    library->setVariantRecipe(donor.key.id, donor.recipe);
    const auto clipboard = library->copyEdits(donor.key.id, {false,true,false,false,false,false,false,false});
    std::vector<VariantRecipeChange> changes;
    for (std::size_t i = 1; i < imported.imported.size(); ++i) {
        const auto target = library->variantsForPhoto(imported.imported[i].result.photoId).front();
        changes.push_back(library->reviewEditPaste(clipboard, target.key.id));
    }
    const auto begin = std::chrono::steady_clock::now();
    library->applyEditPaste(changes);
    const auto pasted = std::chrono::steady_clock::now();
    ASSERT_TRUE(library->editHistory().nextUndo());
    EXPECT_EQ(library->editHistory().nextUndo()->changes.size(), 36u);
    EXPECT_EQ(library->editHistory().size(), 1u);
    (void)library->restoreHistory(false);
    const auto undone = std::chrono::steady_clock::now();
    for (const auto& change : changes) EXPECT_EQ(library->variant(change.expected.key.id).recipe, change.expected.recipe);
    (void)library->restoreHistory(true);
    const auto redone = std::chrono::steady_clock::now();
    for (const auto& change : changes) EXPECT_EQ(library->variant(change.expected.key.id).recipe, change.replacement);
    const auto elapsed = [](auto start, auto end) { return std::chrono::duration<double, std::milli>(end-start).count(); };
    std::cout << "Undo history 36 targets: paste " << elapsed(begin,pasted) << " ms, undo "
              << elapsed(pasted,undone) << " ms, redo " << elapsed(undone,redone)
              << " ms, retained " << library->editHistory().retainedBytes() << " bytes\n";
    auto changed = changes.back().replacement;
    changed.exposure = ExposureAdjustment(-3);
    library->setVariantRecipe(changes.back().expected.key.id, changed);
    EXPECT_THROW((void)library->restoreHistory(false), std::runtime_error);
    ASSERT_TRUE(library->editHistory().nextUndo());
    EXPECT_FALSE(library->editHistory().nextRedo());
    EXPECT_EQ(library->variant(changes.front().expected.key.id).recipe, changes.front().replacement);
    EXPECT_EQ(library->variant(changes.back().expected.key.id).recipe, changed);
}

TEST(EditHistoryTests, EntryAndByteBudgetsPreserveRedoOnRejectedOperation)
{
    EditHistory history;
    Variant source {{PhotoId::generate(), VariantId::generate()}, 0, {}, {}};
    auto replacement = source.recipe;
    replacement.exposure = ExposureAdjustment(1);
    const std::vector<VariantRecipeChange> changes {{source, replacement, {}}};
    for (std::size_t i = 0; i < EditHistory::maximumEntries + 5; ++i)
        history.record(history.prepare("Exposure", changes));
    EXPECT_EQ(history.size(), EditHistory::maximumEntries);
    for (int i = 0; i < 40; ++i)
        history.record(history.prepare(std::string(1024 * 1024, 'L'), changes));
    EXPECT_LT(history.size(), EditHistory::maximumEntries);
    EXPECT_LE(history.retainedBytes(), EditHistory::maximumBytes);
    history.didUndo();
    EXPECT_THROW((void)history.prepare(std::string(EditHistory::maximumBytes, 'X'), changes), std::runtime_error);
    EXPECT_TRUE(history.nextRedo());
    EXPECT_LE(history.retainedBytes(), EditHistory::maximumBytes);
}

TEST(LibrarySessionTests, FilmRollPersistsWithCompanionAndIndependentVariant)
{
    TemporaryLibraryDirectory root;
    const auto raw=root.path/"frame.nef", jpeg=root.path/"frame.jpg", catalog=root.path/"roll.db";
    writeFile(raw,"RAW film scan"); writeFile(jpeg,"JPEG companion");
    auto library=LibrarySession::create(catalog);
    const auto imported=library->importPlan(library->previewImport({raw,jpeg}));
    ASSERT_EQ(imported.imported.size(),1u);
    const auto photo=imported.imported.front().result.photoId;
    const auto assets=library->assetsForPhoto(photo);
    ASSERT_EQ(assets.size(),2u);
    const auto variant=library->variantsForPhoto(photo).front();
    const auto copy=library->createVirtualCopy(variant.key.id);
    auto converted=variant.recipe;
    const auto primary=std::find_if(assets.begin(),assets.end(),[](const Asset& asset){return asset.role()==AssetRole::Primary;});
    ASSERT_NE(primary,assets.end());
    converted.negative.emplace(NegativeMode::Monochrome,FilmNegative::Base{.5,.5,.5},
        FilmNegative::Stops{0,0,0},FilmNegative::Stops{60000,60000,60000},
        CropEdges{0,0,4,4},8,8,primary->id(),primary->fingerprint().contentHash,variant.source,"raw");
    library->setVariantRecipe(variant.key.id,converted);
    const auto roll=library->createFilmRoll({"Roll 1","Ektar","35 mm",100,"First roll"});
    library->assignFilmRoll(roll.id,{photo},false);
    library->setFilmRollFrames(roll.id,{{photo,{},12}});
    {
        SqliteDatabase database(catalog);
        database.execute("CREATE TRIGGER fixture_frame_failure BEFORE UPDATE OF frame_number ON film_roll_memberships"
                         " WHEN NEW.frame_number = 13 BEGIN SELECT RAISE(ABORT, 'fixture frame failure'); END;");
        EXPECT_THROW(library->setFilmRollFrames(roll.id,{{photo,12,13}}),SqliteError);
        EXPECT_EQ(library->filmRollMember(photo)->frame,12);
        database.execute("DROP TRIGGER fixture_frame_failure;");
    }
    library=LibrarySession::open(catalog);
    ASSERT_EQ(library->listFilmRolls().size(),1u);
    EXPECT_EQ(library->listFilmRolls().front().id,roll.id);
    EXPECT_EQ(library->listFilmRolls().front().metadata.stock,"Ektar");
    EXPECT_EQ(library->filmRollMember(photo)->frame,12);
    EXPECT_EQ(library->variant(variant.key.id).recipe,converted);
    EXPECT_EQ(library->variant(copy.key.id).recipe,copy.recipe);
    EXPECT_TRUE(library->deleteFilmRoll(roll.id));
    EXPECT_FALSE(library->filmRollMember(photo));
    EXPECT_EQ(library->assetsForPhoto(photo).size(),2u);
    EXPECT_EQ(library->variantsForPhoto(photo).size(),2u);
    for(const auto& asset:assets) EXPECT_EQ(Sha256FileHasher{}.hashFile(asset.path()),asset.fingerprint().contentHash);
}

TEST(LibrarySessionTests, RelinkChecksContentsAndPreservesIdentity)
{
    TemporaryLibraryDirectory root;
    const auto original = root.path / "original.jpg";
    const auto wrong = root.path / "wrong.jpg";
    const auto replacement = root.path / std::filesystem::u8path(u8"restored-\u00e9.jpg");
    const auto alternate = root.path / "alternate.jpg";
    const auto catalog = root.path / "catalog.db";
    writeFile(original, "original");
    writeFile(wrong, "mismatch");
    writeFile(alternate, "original");
    auto library = LibrarySession::create(catalog);
    const auto imported = library->importPlan(library->previewImport({ original }));
    const auto id = imported.imported.at(0).result.photoId;
    const auto expected = library->assetsForPhoto(id).at(0);
    EXPECT_THROW((void)library->relinkMissingAsset(expected, alternate), std::runtime_error);
    std::filesystem::rename(original, replacement);

    EXPECT_THROW((void)library->relinkMissingAsset(expected, wrong), std::runtime_error);
    EXPECT_EQ(library->assetsForPhoto(id).at(0).path(), original);
    const auto updated = library->relinkMissingAsset(expected, replacement);
    EXPECT_EQ(updated.id(), expected.id());
    EXPECT_EQ(updated.photoId(), id);
    EXPECT_EQ(updated.path(), replacement);
    EXPECT_EQ(updated.role(), expected.role());
    EXPECT_EQ(updated.availability(), AssetAvailability::Available);
    EXPECT_THROW((void)library->relinkMissingAsset(expected, alternate), std::runtime_error);

    library = LibrarySession::open(catalog);
    const auto stored = library->assetsForPhoto(id).at(0);
    EXPECT_EQ(stored.id(), expected.id());
    EXPECT_EQ(stored.path(), replacement);
    EXPECT_EQ(stored.fingerprint(), updated.fingerprint());
    EXPECT_FALSE(std::filesystem::exists(original));
    EXPECT_TRUE(std::filesystem::exists(alternate));
    EXPECT_EQ(Sha256FileHasher { }.hashFile(replacement), expected.fingerprint().contentHash);
}

TEST(LibrarySessionTests, ManagedCopyFailureCanBeReviewedWithoutChangingFiles)
{
    TemporaryLibraryDirectory root;
    const auto source = root.path / "scene.JPG";
    const auto managed = root.path / "managed";
    const auto collision = managed / source.filename();
    std::filesystem::create_directory(managed);
    writeFile(source, "source photo");
    writeFile(collision, "unrelated file");
    const auto collisionHash = Sha256FileHasher { }.hashFile(collision);
    const auto library = LibrarySession::create(root.path / "catalog.db");
    const auto plan = library->previewImport({ source });
    const auto result = library->importPlan(plan, { ImportStorageMode::CopyIntoLibrary, managed });
    ASSERT_EQ(result.failures.size(), 1u);
    EXPECT_TRUE(library->listPhotos().empty());

    const auto pending = library->inspectImportRecovery();
    ASSERT_EQ(pending.size(), 1u);
    EXPECT_FALSE(pending.front().record.catalogCommitted);
    ASSERT_EQ(pending.front().record.files.size(), 1u);
    EXPECT_EQ(pending.front().record.files.front().destination, collision);
    library->acknowledgeImportRecovery(pending.front().record.photoId);
    EXPECT_TRUE(library->inspectImportRecovery().empty());
    EXPECT_TRUE(std::filesystem::exists(source));
    EXPECT_EQ(Sha256FileHasher { }.hashFile(collision), collisionHash);
}

TEST(LibrarySessionTests, ManagedCopyStopsBetweenGroupsAndCanResume)
{
    TemporaryLibraryDirectory root;
    const auto first = root.path / "a.jpg";
    const auto second = root.path / "b.jpg";
    const auto destination = root.path / "copies";
    writeFile(first, "first photo");
    writeFile(second, "second photo");
    const auto library = LibrarySession::create(root.path / "catalog.db");
    auto plan = library->previewImport({ second, first });
    const ImportStorageOptions options { ImportStorageMode::CopyIntoLibrary, destination };
    std::size_t completed = 0;

    auto partial = library->importPlan(plan, options,
        { [&] { return completed == 1; }, [&](std::size_t count) { completed = count; } });

    ASSERT_EQ(partial.imported.size(), 1u);
    ASSERT_EQ(partial.unprocessed.size(), 1u);
    const auto firstCopy = destination / first.filename();
    const auto secondCopy = destination / second.filename();
    EXPECT_EQ(partial.imported.front().result.primaryPath, firstCopy);
    EXPECT_EQ(partial.unprocessed.front().primaryPath, second);
    EXPECT_EQ(library->listPhotos().size(), 1u);
    EXPECT_TRUE(std::filesystem::exists(firstCopy));
    EXPECT_FALSE(std::filesystem::exists(secondCopy));

    plan.imports = std::move(partial.unprocessed);
    const auto resumed = library->importPlan(plan, options);
    ASSERT_EQ(resumed.imported.size(), 1u);
    EXPECT_EQ(resumed.imported.front().result.primaryPath, secondCopy);
    EXPECT_EQ(library->listPhotos().size(), 2u);
    const Sha256FileHasher hasher;
    EXPECT_EQ(hasher.hashFile(firstCopy), hasher.hashFile(first));
    EXPECT_EQ(hasher.hashFile(secondCopy), hasher.hashFile(second));
}

TEST(EditHistoryTests, SharpeningClipboardHistoryAndDormantParameters)
{
    TemporaryLibraryDirectory root;
    const auto file = root.path / "sharpen.jpg", catalog = root.path / "catalog.db";
    writeFile(file, "original sharpening bytes");
    const auto digest = Sha256FileHasher{}.hashFile(file);
    auto library = LibrarySession::create(catalog);
    const auto photo = library->importPlan(library->previewImport({file})).imported.front().result.photoId;
    const auto original = library->variantsForPhoto(photo).front();
    auto active = original.recipe;
    active.sharpening = Sharpening(175, 23, 7);
    library->commitRecipeEdit(original.key, original.source, original.recipe, active, "Sharpening");
    const auto copy = library->createVirtualCopy(original.key.id);
    ASSERT_EQ(copy.recipe, active);
    auto dormant = active;
    dormant.sharpening = Sharpening(0, 23, 7);
    library->commitRecipeEdit(original.key, original.source, active, dormant, "Sharpening amount");
    EXPECT_NE(original.recipe, dormant);
    EXPECT_EQ(library->variant(original.key.id).recipe,dormant);
    (void)library->restoreHistory(false);
    EXPECT_EQ(library->variant(original.key.id).recipe,active);
    (void)library->restoreHistory(true);
    EXPECT_EQ(library->variant(original.key.id).recipe,dormant);
    const EditClipboard clipboard(copy, {false,false,false,false,false,false,false,false,true});
    EXPECT_EQ(clipboard.paste(library->variant(original.key.id)),active);
    library=LibrarySession::open(catalog);
    EXPECT_EQ(library->variant(original.key.id).recipe,dormant);
    EXPECT_EQ(library->variant(copy.key.id).recipe,active);
    EXPECT_EQ(Sha256FileHasher{}.hashFile(file),digest);
}

TEST(EditHistoryTests, NoiseReductionSnapshotAtomicPasteAndIndependentCopies)
{
    TemporaryLibraryDirectory root;
    const auto catalog = root.path / "catalog.db";
    auto library = LibrarySession::create(catalog);
    std::vector<Variant> variants;
    std::vector<Asset> originals;
    for (const auto* name : { "donor.jpg", "first.jpg", "last.jpg" }) {
        const auto path = root.path / name;
        writeFile(path, name);
        const auto photo = library->importPlan(library->previewImport({ path })).imported.at(0).result.photoId;
        variants.push_back(library->variantsForPhoto(photo).front());
        originals.push_back(library->assetsForPhoto(photo).front());
    }
    auto& donor = variants[0];
    auto& first = variants[1];
    auto& last = variants[2];
    donor.recipe.noiseReduction = NoiseReduction(37, 88, 4);
    donor.recipe.sharpening = Sharpening(115, 21, 8);
    first.recipe.noiseReduction = NoiseReduction(0, 100, 1);
    first.recipe.sharpening = Sharpening(75, 10, 0);
    last.recipe.noiseReduction = NoiseReduction(0, 0, 3);
    for (const auto& variant : variants)
        library->setVariantRecipe(variant.key.id, variant.recipe);

    const auto copy = library->createVirtualCopy(donor.key.id);
    ASSERT_EQ(copy.recipe, donor.recipe);
    EditComponents components {};
    components[static_cast<std::size_t>(EditComponent::NoiseReduction)] = true;
    const auto clip = library->copyEdits(donor.key.id, components);
    EXPECT_EQ(clip.components(), components);
    auto reset = donor.recipe;
    reset.noiseReduction = NoiseReduction {};
    library->commitRecipeEdit(donor.key, donor.source, donor.recipe, reset, "Reset Noise Reduction");
    ASSERT_EQ(library->variant(donor.key.id).recipe, reset);
    EXPECT_EQ(library->variant(copy.key.id).recipe, donor.recipe);
    EXPECT_EQ(library->copyEdits(donor.key.id, components).paste(copy), reset);
    (void)library->restoreHistory(false);
    EXPECT_EQ(library->variant(donor.key.id).recipe, donor.recipe);
    (void)library->restoreHistory(true);

    const std::vector<VariantRecipeChange> changes {
        library->reviewEditPaste(clip, first.key.id), library->reviewEditPaste(clip, last.key.id)
    };
    for (const auto& change : changes) {
        auto expected = change.expected.recipe;
        expected.noiseReduction = donor.recipe.noiseReduction;
        EXPECT_EQ(change.replacement, expected);
    }
    // The second target changed after review. Even a dormant radius is part
    // of exact recipe identity, so the earlier write must roll back.
    auto intervening = last.recipe;
    intervening.noiseReduction = NoiseReduction(0, 0, 4);
    library->setVariantRecipe(last.key.id, intervening);
    EXPECT_THROW(library->applyEditPaste(changes), std::runtime_error);
    EXPECT_EQ(library->variant(first.key.id).recipe, first.recipe);
    EXPECT_EQ(library->variant(last.key.id).recipe, intervening);
    EXPECT_EQ(library->editHistory().size(), 1u);
    library->setVariantRecipe(last.key.id, last.recipe);
    library->applyEditPaste(changes);
    ASSERT_TRUE(library->editHistory().nextUndo());
    EXPECT_EQ(library->editHistory().nextUndo()->changes.size(), 2u);
    (void)library->restoreHistory(false);
    for (const auto& change : changes)
        EXPECT_EQ(library->variant(change.expected.key.id).recipe, change.expected.recipe);
    (void)library->restoreHistory(true);
    library = LibrarySession::open(catalog);
    for (const auto& change : changes)
        EXPECT_EQ(library->variant(change.expected.key.id).recipe, change.replacement);
    EXPECT_EQ(library->variant(donor.key.id).recipe, reset);
    EXPECT_EQ(library->variant(copy.key.id).recipe, donor.recipe);
    for (const auto& asset : originals)
        EXPECT_EQ(Sha256FileHasher {}.hashFile(asset.path()), asset.fingerprint().contentHash);
}
