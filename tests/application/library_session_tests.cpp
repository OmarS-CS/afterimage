#include <gtest/gtest.h>

#include "application/library_session.hpp"
#include "core/uuid.hpp"
#include "persistence/catalog_schema.hpp"

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>

using namespace darkroom;

namespace {

    class TemporaryLibraryDirectory final {
    public:
        TemporaryLibraryDirectory()
            : path { std::filesystem::temp_directory_path()
                  / ("darkroom-library-" + Uuid::generate().toString()) }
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
    const auto pageTwo = library->listPhotos(1, pageOne.front().photo.id());
    ASSERT_EQ(pageTwo.size(), 1u);
    EXPECT_LT(pageOne.front().photo.id().toString(), pageTwo.front().photo.id().toString());
    EXPECT_TRUE(library->listPhotos(1, pageTwo.front().photo.id()).empty());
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
            database.execute("DROP TABLE photo_edits;");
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
        EXPECT_EQ(library->photoRecipe(photoId), EditRecipe {});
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
        EXPECT_EQ(session->photoRecipe(id), EditRecipe {});
        (void)session->updatePhotoCulling(id, { 3, true, PickState::Picked });
        session->setPhotoRecipe(id, { ExposureAdjustment { -13 } });
        return id;
    }();
    {
        const auto session = LibrarySession::open(catalog);
        EXPECT_EQ(session->photoRecipe(id).exposure.tenths(), -13);
        EXPECT_EQ(session->photoRecipe(id).version, RecipeVersion::MasterPointCurve);
        const auto photo = session->listPhotos().at(0).photo;
        EXPECT_EQ(photo.rating(), 3);
        EXPECT_TRUE(photo.favourite());
        EXPECT_EQ(photo.pickState(), PickState::Picked);
        EXPECT_THROW((void)ExposureAdjustment { 51 }, std::invalid_argument);
        session->setPhotoRecipe(id, EditRecipe {});
    }
    EXPECT_EQ(LibrarySession::open(catalog)->photoRecipe(id), EditRecipe {});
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
        database.execute(R"sql(
            DROP TABLE photo_edits;
            CREATE TABLE photo_edits (
                photo_id TEXT PRIMARY KEY NOT NULL REFERENCES photos(id) ON DELETE CASCADE,
                exposure_tenths INTEGER NOT NULL CHECK(exposure_tenths BETWEEN -50 AND 50)
            ) STRICT;
            INSERT INTO photo_edits SELECT id, -13 FROM photos;
            PRAGMA user_version = 5;
        )sql");
    }
    auto session = LibrarySession::open(catalog);
    auto recipe = session->photoRecipe(id);
    EXPECT_EQ(recipe.version, RecipeVersion::Legacy);
    EXPECT_EQ(recipe.exposure.tenths(), -13);
    EXPECT_EQ(recipe.whiteBalance, RenderedRgbGains {});
    recipe.exposure = ExposureAdjustment { 10 };
    session->setPhotoRecipe(id, recipe);
    session.reset();
    EXPECT_EQ(LibrarySession::open(catalog)->photoRecipe(id), recipe);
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
        database.execute(R"sql(
            DROP TABLE photo_edits;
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
        EXPECT_EQ(session->photoRecipe(id), old);
        SqliteDatabase versionDb { catalog };
        EXPECT_EQ(catalogSchemaVersion(versionDb), CATALOG_SCHEMA_VERSION);
        session->setPhotoRecipe(id, corrected);
    }
    EXPECT_EQ(LibrarySession::open(catalog)->photoRecipe(id), corrected);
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
        database.execute(R"sql(
            DROP TABLE photo_edits;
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
        EXPECT_EQ(session->photoRecipe(id), old);
        session->setPhotoRecipe(id, curved);
    }
    EXPECT_EQ(LibrarySession::open(catalog)->photoRecipe(id), curved);
    {
        SqliteDatabase database { catalog };
        database.execute("UPDATE photo_edits SET master_curve_points = '0,0;0.5,0.4;0.5,0.6;1,1';");
    }
    EXPECT_THROW((void)LibrarySession::open(catalog)->photoRecipe(id), std::invalid_argument);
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
