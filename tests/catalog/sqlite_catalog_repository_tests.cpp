#include <gtest/gtest.h>

#include "core/uuid.hpp"
#include "core/edit_clipboard.hpp"
#include "persistence/sqlite_catalog_repository.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

using namespace afterimage;

namespace {

    FileFingerprint makeFingerprint(
        std::uint8_t firstByte = 0xAA, std::uint64_t size = 1024, std::int64_t modified = 123456789)
    {
        FileHash::Digest digest { };

        digest[0] = firstByte;

        return FileFingerprint { size, modified, FileHash { HashAlgorithm::Sha256, digest } };
    }

    Asset makePrimaryAsset(const PhotoId& photoId)
    {
        return Asset { AssetId::generate(), photoId, "photos/example.raw", AssetRole::Primary,
            makeFingerprint() };
    }

} // namespace

TEST(SqliteCatalogRepositoryTests, PhotoRoundTrips)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    Photo photo { PhotoId::generate() };

    photo.setRating(4);
    photo.setFavourite(true);

    photo.setPickState(PickState::Picked);

    const Asset asset = makePrimaryAsset(photo.id());

    repository.addPhotoWithAssets(photo, { asset });

    const auto loaded = repository.findPhoto(photo.id());

    ASSERT_TRUE(loaded.has_value());

    EXPECT_EQ(loaded->id(), photo.id());

    EXPECT_EQ(loaded->rating(), 4);

    EXPECT_TRUE(loaded->favourite());

    EXPECT_EQ(loaded->pickState(), PickState::Picked);
}

TEST(EditClipboardTests, SelectiveSnapshotAndAtomicStaleBatch)
{
    SqliteCatalogRepository repo { SqliteDatabase::inMemory() };
    const Photo source { PhotoId::generate() }, first { PhotoId::generate() }, second { PhotoId::generate() };
    for (const auto& photo : {source, first, second}) repo.addPhotoWithAssets(photo, {makePrimaryAsset(photo.id())});
    auto from = repo.findVariantsForPhoto(source.id()).front();
    from.recipe.exposure = ExposureAdjustment(12);
    from.recipe.highlightsShadows = HighlightsShadows(0, 30);
    from.recipe.sharpening = Sharpening(160, 19, 7);
    auto a = repo.findVariantsForPhoto(first.id()).front();
    auto b = repo.findVariantsForPhoto(second.id()).front();
    a.recipe.highlightsShadows = HighlightsShadows(40, 60);
    ASSERT_TRUE(repo.setVariantRecipe(a.key.id, a.recipe));
    const auto copy = repo.createVirtualCopy(a.key.id);
    ASSERT_TRUE(copy);
    const EditClipboard clipboard(from, {false, true, true, false, false, false, false, false, true});
    from.recipe.exposure = ExposureAdjustment(-20);
    auto pasted = clipboard.paste(a);
    EXPECT_EQ(pasted.exposure.tenths(), 12);
    EXPECT_EQ(pasted.sharpening, Sharpening(160, 19, 7));
    EXPECT_EQ(pasted.highlightsShadows.highlights(), 0);
    EXPECT_EQ(pasted.highlightsShadows.shadows(), 60);
    auto historical = b;
    historical.recipe.version = RecipeVersion::Legacy;
    EXPECT_THROW((void)clipboard.paste(historical), std::invalid_argument);
    const std::vector<VariantRecipeChange> plan {{a, pasted, {}}, {b, clipboard.paste(b), {}}};
    auto intervening = b.recipe;
    intervening.sharpening = Sharpening(0, 15, 8);
    ASSERT_TRUE(repo.setVariantRecipe(b.key.id, intervening));
    EXPECT_THROW(repo.applyVariantRecipes(plan), std::runtime_error);
    EXPECT_EQ(repo.findVariant(a.key.id)->recipe, a.recipe);
    EXPECT_EQ(repo.findVariant(b.key.id)->recipe, intervening);
    ASSERT_TRUE(repo.setVariantRecipe(b.key.id, b.recipe));
    EXPECT_THROW(repo.applyVariantRecipes(plan, [] { return false; }), std::runtime_error);
    EXPECT_EQ(repo.findVariant(a.key.id)->recipe, a.recipe);
    EXPECT_EQ(repo.findVariant(b.key.id)->recipe, b.recipe);
    repo.applyVariantRecipes(plan);
    EXPECT_EQ(repo.findVariant(a.key.id)->recipe, pasted);
    EXPECT_EQ(repo.findVariant(b.key.id)->recipe, clipboard.paste(b));
    EXPECT_EQ(repo.findVariant(copy->key.id)->recipe, copy->recipe);
}

TEST(EditHistoryTests, RepositoryRestorationRollsBackGeometryAndVersion)
{
    SqliteCatalogRepository repo { SqliteDatabase::inMemory() };
    const Photo first { PhotoId::generate() }, second { PhotoId::generate() };
    for (const auto& photo : {first, second}) repo.addPhotoWithAssets(photo, {makePrimaryAsset(photo.id())});
    const auto a = repo.findVariantsForPhoto(first.id()).front();
    const auto b = repo.findVariantsForPhoto(second.id()).front();
    auto rotated = a.recipe;
    rotated.rotation = UserRotation::Clockwise90;
    auto legacy = b.recipe;
    legacy.version = RecipeVersion::LinearRgb;
    const std::vector<VariantRecipeChange> plan {{a, rotated, {}}, {b, legacy, {}}};
    EXPECT_THROW(repo.applyVariantRecipes(plan), std::invalid_argument);
    EXPECT_THROW(repo.applyVariantRecipes(plan, [] { return false; }, RecipeChangePurpose::HistoryRestore), std::runtime_error);
    EXPECT_EQ(repo.findVariant(a.key.id)->recipe, a.recipe);
    EXPECT_EQ(repo.findVariant(b.key.id)->recipe, b.recipe);
    auto changed = b.recipe;
    changed.exposure = ExposureAdjustment(4);
    ASSERT_TRUE(repo.setVariantRecipe(b.key.id, changed));
    EXPECT_THROW(repo.applyVariantRecipes(plan, {}, RecipeChangePurpose::HistoryRestore), std::runtime_error);
    EXPECT_EQ(repo.findVariant(a.key.id)->recipe, a.recipe);
    EXPECT_EQ(repo.findVariant(b.key.id)->recipe, changed);
    ASSERT_TRUE(repo.setVariantRecipe(b.key.id, b.recipe));
    repo.applyVariantRecipes(plan, {}, RecipeChangePurpose::HistoryRestore);
    EXPECT_EQ(repo.findVariant(a.key.id)->recipe, rotated);
    EXPECT_EQ(repo.findVariant(b.key.id)->recipe, legacy);
}

TEST(EditClipboardTests, NoiseReductionPreservesExactSettingsAndRequiresManagedInput)
{
    EXPECT_THROW((void)NoiseReduction(-1, 0, 2), std::invalid_argument);
    EXPECT_THROW((void)NoiseReduction(101, 0, 2), std::invalid_argument);
    EXPECT_THROW((void)NoiseReduction(0, -1, 2), std::invalid_argument);
    EXPECT_THROW((void)NoiseReduction(0, 101, 2), std::invalid_argument);
    EXPECT_THROW((void)NoiseReduction(0, 0, 0), std::invalid_argument);
    EXPECT_THROW((void)NoiseReduction(0, 0, 5), std::invalid_argument);
    EXPECT_EQ(NoiseReduction {}, NoiseReduction(0, 0, 2));
    EXPECT_EQ(NoiseReduction(100, 0, 4).support(), 8);
    EXPECT_EQ(NoiseReduction(0, 100, 1).support(), 2);
    EXPECT_EQ(NoiseReduction(0, 0, 4).support(), 0);
    Variant source {{PhotoId::generate(), VariantId::generate()}, 0, {}, {}};
    auto historical = source;
    historical.source.encodedColor = EncodedColorVersion::Legacy;
    source.recipe.noiseReduction = NoiseReduction(0, 0, 4);
    EXPECT_NE(source.recipe, historical.recipe);
    EditComponents components {};
    components[static_cast<std::size_t>(EditComponent::NoiseReduction)] = true;
    const EditClipboard dormant(source, components);
    EXPECT_THROW((void)dormant.paste(historical), std::invalid_argument);
    EXPECT_THROW((void)EditClipboard(historical, components), std::invalid_argument);
    source.recipe.noiseReduction = NoiseReduction(100, 100, 1);
    EXPECT_EQ(dormant.paste(source).noiseReduction, NoiseReduction(0, 0, 4));
}

TEST(EditClipboardTests, NegativeEndpointsRetainTargetProvenance)
{
    const PhotoId photo = PhotoId::generate();
    const auto asset = AssetId::generate();
    const auto digest = makeFingerprint().contentHash;
    Variant source {{photo, VariantId::generate()}, 0, {}, {}};
    Variant target {{PhotoId::generate(), VariantId::generate()}, 0, {}, {}};
    source.recipe.negative = FilmNegative(NegativeMode::Color, {1., 2., 3.}, {0, 1000, 2000},
        {20000, 30000, 40000}, {0, 0, 2, 2}, 10, 10, asset, digest, source.source, "source");
    const auto targetAsset = AssetId::generate();
    target.recipe.negative = FilmNegative(NegativeMode::Color, {4., 5., 6.}, {0, 0, 0},
        {10000, 10000, 10000}, {3, 4, 5, 6}, 20, 20, targetAsset, digest, target.source, "target");
    target.recipe.noiseReduction = NoiseReduction(0, 80, 4);
    target.recipe.sharpening = Sharpening(100, 20, 3);
    target.recipe.rotation = UserRotation::Clockwise90;
    const auto before = comparisonBaseline(target.recipe);
    EXPECT_EQ(before.negative, target.recipe.negative);
    EXPECT_EQ(before.rotation, target.recipe.rotation);
    EXPECT_TRUE(before.sharpening.neutral());
    EXPECT_TRUE(before.noiseReduction.neutral());
    const EditClipboard clipboard(source, {false, false, false, false, false, false, false, true});
    const auto result = clipboard.paste(target);
    EXPECT_EQ(result.noiseReduction, target.recipe.noiseReduction);
    EXPECT_EQ(result.negative, target.recipe.negative->withEndpoints(source.recipe.negative->black(), source.recipe.negative->white()));
    target.recipe.negative.reset();
    EXPECT_THROW((void)clipboard.paste(target), std::invalid_argument);
}

TEST(EditClipboardTests, AllOrdinaryComponentsReplaceOnlySelectedValues)
{
    Variant source {{PhotoId::generate(), VariantId::generate()}, 0, {}, {}};
    Variant target {{PhotoId::generate(), VariantId::generate()}, 1, {}, {}};
    source.recipe.whiteBalance = RenderedRgbGains(1100, 900, 1300);
    source.recipe.exposure = ExposureAdjustment(8);
    source.recipe.highlightsShadows = HighlightsShadows(-20, 50);
    source.recipe.masterCurve = MasterToneCurve({{0,0}, {500,400}, {1000,1000}});
    source.recipe.saturationVibrance = SaturationVibrance(-30, 15);
    source.recipe.rotation = UserRotation::Clockwise90;
    target.recipe.saturationVibrance = SaturationVibrance(7, 25);
    target.recipe.highlightsShadows = HighlightsShadows(12, 17);
    const EditClipboard all(source, {true,true,true,true,true,true,true,false});
    auto expected = source.recipe;
    expected.rotation = target.recipe.rotation;
    EXPECT_EQ(all.paste(target), expected);
    const EditClipboard selective(source, {false,false,false,true,false,false,true,false});
    expected = target.recipe;
    expected.highlightsShadows = HighlightsShadows(12, 50);
    expected.saturationVibrance = SaturationVibrance(7, 15);
    EXPECT_EQ(selective.paste(target), expected);
    EXPECT_THROW((void)EditClipboard(source, {}), std::invalid_argument);
}

TEST(FilmRollTests, MembershipAndAtomicOverlappingNumbering)
{
    SqliteCatalogRepository repo{SqliteDatabase::inMemory()};
    const auto roll = repo.createFilmRoll({"Roll 1", "HP5", "35 mm", 400, "Developed"});
    const auto other = repo.createFilmRoll({"Roll 2", {}, {}, {}, {}});
    const auto empty = repo.createFilmRoll({"Empty", {}, {}, {}, {}});
    EXPECT_TRUE(repo.deleteFilmRoll(empty.id));
    EXPECT_FALSE(repo.deleteFilmRoll(empty.id));
    EXPECT_TRUE(repo.filmRollMembers(roll.id).empty());
    EXPECT_TRUE(repo.updateFilmRoll(roll.id, {"Renamed", "HP5", "35 mm", 800, "Notes"}));
    EXPECT_THROW((void)repo.createFilmRoll({"  ", {}, {}, {}, {}}), std::invalid_argument);
    const Photo a{PhotoId::generate()}, b{PhotoId::generate()}, c{PhotoId::generate()}, d{PhotoId::generate()};
    for (const auto& photo : {a,b,c,d}) repo.addPhotoWithAssets(photo, {makePrimaryAsset(photo.id())});
    const auto variant = repo.findVariantsForPhoto(a.id()).front();
    const auto copy = repo.createVirtualCopy(variant.key.id);
    repo.assignFilmRoll(roll.id, {a.id(),b.id(),c.id(),d.id()}, false);
    repo.setFilmRollFrames(roll.id, {{a.id(),{},1}, {b.id(),{},2}, {c.id(),{},5}});
    repo.setFilmRollFrames(roll.id, {{a.id(),1,2}, {b.id(),2,1}});
    EXPECT_EQ(repo.filmRollMember(a.id())->frame, 2);
    EXPECT_EQ(repo.filmRollMember(b.id())->frame, 1);
    EXPECT_EQ(repo.filmRollMember(c.id())->frame, 5);
    EXPECT_THROW(repo.setFilmRollFrames(roll.id, {{a.id(),2,4},{b.id(),1,5}}), std::invalid_argument);
    EXPECT_THROW(repo.setFilmRollFrames(roll.id, {{a.id(),1,8}}), std::invalid_argument);
    EXPECT_THROW(repo.setFilmRollFrames(roll.id, {{a.id(),2,-1}}), std::invalid_argument);
    EXPECT_THROW(repo.setFilmRollFrames(roll.id, {{a.id(),2,6},{b.id(),1,6}}), std::invalid_argument);
    EXPECT_EQ(repo.filmRollMember(a.id())->frame, 2);
    EXPECT_EQ(repo.filmRollMember(b.id())->frame, 1);
    CatalogPhotoFilter filter;
    filter.roll = roll.id;
    filter.order = LibraryPhotoOrder::CaptureNewestFirst;
    const auto page = repo.listPhotoSummaries(2, {}, filter);
    ASSERT_EQ(page.size(),2u);
    EXPECT_EQ(page[0].photo.id(),b.id()); EXPECT_EQ(page[1].photo.id(),a.id());
    EXPECT_EQ(page[0].frameNumber,1);
    const auto remaining = repo.listPhotoSummaries(2,page.back().cursor(),filter);
    ASSERT_EQ(remaining.size(),2u);
    EXPECT_EQ(remaining[0].photo.id(),c.id()); EXPECT_EQ(remaining[1].photo.id(),d.id());
    EXPECT_FALSE(remaining[1].frameNumber);
    EXPECT_EQ(repo.countPhotosThrough(c.id(),filter),3u);
    EXPECT_EQ(repo.countPhotosThrough(d.id(),filter),4u);
    (void)repo.updatePhotoCulling(a.id(),{4,{},{}});
    filter.rating=4;
    EXPECT_EQ(repo.listPhotoSummaries(10,{},filter).size(),1u);
    EXPECT_THROW(repo.assignFilmRoll(other.id,{d.id(), a.id()},false),std::invalid_argument);
    EXPECT_EQ(repo.filmRollMember(d.id())->roll,roll.id);
    EXPECT_THROW(repo.assignFilmRoll(other.id,{d.id(),PhotoId::generate()},true),std::exception);
    EXPECT_EQ(repo.filmRollMember(d.id())->roll,roll.id);
    repo.assignFilmRoll(other.id,{a.id(),d.id()},true);
    EXPECT_FALSE(repo.filmRollMember(a.id())->frame);
    EXPECT_EQ(repo.filmRollMember(b.id())->frame,1);
    repo.removeFilmRollPhotos(other.id,{d.id()});
    EXPECT_FALSE(repo.filmRollMember(d.id()));
    EXPECT_TRUE(repo.deleteFilmRoll(roll.id));
    EXPECT_FALSE(repo.filmRollMember(b.id()));
    EXPECT_EQ(repo.filmRollMember(a.id())->roll,other.id);
    EXPECT_TRUE(repo.findPhoto(b.id()));
    EXPECT_EQ(repo.findVariant(variant.key.id)->recipe,variant.recipe);
    EXPECT_EQ(repo.findVariant(copy->key.id)->recipe,copy->recipe);
    EXPECT_EQ(repo.findAssetsForPhoto(a.id()).size(),1u);
}


TEST(SqliteCatalogRepositoryTests, CropGeometryAndVariantSnapshots)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };
    const Photo photo { PhotoId::generate() };
    const auto asset = makePrimaryAsset(photo.id());
    repository.addPhotoWithAssets(photo, { asset });
    const auto variant = repository.findVariantsForPhoto(photo.id()).front();
    const auto digest = asset.fingerprint().contentHash;
    EXPECT_FALSE(Crop::forSource({ 0, 0, 19, 11 }, 19, 11, asset.id(), digest, {}));
    EXPECT_THROW((Crop::forSource({ 0, 0, 20, 11 }, 19, 11, asset.id(), digest, {})),
        std::invalid_argument);
    EXPECT_THROW((Crop::forSource({ 3, 4, 3, 5 }, 19, 11, asset.id(), digest, {})),
        std::invalid_argument);
    EXPECT_THROW((Crop::fromText("2:")), std::invalid_argument);
    auto recipe = variant.recipe;
    recipe.exposure = ExposureAdjustment { 7 };
    recipe.crop = Crop::forSource({ 18, 10, 19, 11 }, 19, 11, asset.id(), digest, variant.source);
    ASSERT_TRUE(recipe.crop);
    EXPECT_EQ(Crop::fromText(recipe.crop->toText()), recipe.crop);
    ASSERT_TRUE(repository.setVariantRecipe(variant.key.id, recipe));
    const auto copy = repository.createVirtualCopy(variant.key.id);
    ASSERT_TRUE(copy);
    EXPECT_EQ(copy->recipe, recipe);
    auto reset = recipe;
    reset.crop.reset();
    ASSERT_TRUE(repository.setVariantRecipe(copy->key.id, reset));
    EXPECT_EQ(repository.findVariant(copy->key.id)->recipe, reset);
    EXPECT_EQ(repository.findVariant(variant.key.id)->recipe, recipe);
}

TEST(SqliteCatalogRepositoryTests, CullingUpdatesOnlyTheRequestedFields)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };
    const Photo photo { PhotoId::generate() };
    const auto asset = makePrimaryAsset(photo.id());
    repository.addPhotoWithAssets(photo, { asset });

    ASSERT_TRUE(repository.updatePhotoCulling(photo.id(), { 4, true, PickState::Picked }));
    const auto changed = repository.updatePhotoCulling(photo.id(), { { }, false, { } });
    ASSERT_TRUE(changed);
    EXPECT_EQ(changed->rating(), 4);
    EXPECT_FALSE(changed->favourite());
    EXPECT_EQ(changed->pickState(), PickState::Picked);
    EXPECT_THROW(
        (void)repository.updatePhotoCulling(photo.id(), { 6, { }, { } }), std::invalid_argument);
    ASSERT_TRUE(repository.updatePhotoCulling(photo.id(), { 0, { }, PickState::None }));
    ASSERT_TRUE(repository.findPhoto(photo.id()));
    EXPECT_EQ(repository.findPhoto(photo.id())->rating(), 0);
    EXPECT_EQ(repository.findPhoto(photo.id())->pickState(), PickState::None);
    EXPECT_EQ(repository.findAssetsForPhoto(photo.id()).at(0).id(), asset.id());
    EXPECT_FALSE(repository.updatePhotoCulling(PhotoId::generate(), { 1, { }, { } }));
}

TEST(SqliteCatalogRepositoryTests, FiltersBeforeApplyingPageLimits)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };
    std::vector<PhotoId> ids;
    for (int i = 1; i <= 6; ++i) {
        const auto id
            = PhotoId::parse("00000000-0000-0000-0000-00000000010" + std::to_string(i)).value();
        ids.push_back(id);
        Photo photo { id };
        photo.setRating(i == 6 ? 2 : 4);
        photo.setFavourite(i != 2);
        photo.setPickState(i == 3 ? PickState::Rejected : PickState::Picked);
        repository.addPhotoWithAssets(photo, { makePrimaryAsset(id) });
    }
    const CatalogPhotoFilter filter { 4, true, PickState::Picked };
    const auto first = repository.listPhotoSummaries(2, std::nullopt, filter);
    ASSERT_EQ(first.size(), 2u);
    EXPECT_EQ(first[0].photo.id(), ids[0]);
    EXPECT_EQ(first[1].photo.id(), ids[3]);
    const auto next = repository.listPhotoSummaries(2, first.back().cursor(), filter);
    ASSERT_EQ(next.size(), 1u);
    EXPECT_EQ(next[0].photo.id(), ids[4]);
    EXPECT_TRUE(repository.listPhotoSummaries(2, next.back().cursor(), filter).empty());
    EXPECT_EQ(repository.countPhotosThrough(ids[3], filter), 2u);
    EXPECT_EQ(repository.countPhotosThrough(ids[3], { }), 4u);
}

TEST(SqliteCatalogRepositoryTests, AssetsRoundTrip)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    Photo photo { PhotoId::generate() };

    Asset primary { AssetId::generate(), photo.id(), "photos/example.raw", AssetRole::Primary,
        makeFingerprint(0x11, 40'000'000, 987654321) };

    primary.setAvailability(AssetAvailability::ModifiedExternally);

    Asset companion { AssetId::generate(), photo.id(), "photos/example.jpg", AssetRole::Companion,
        makeFingerprint(0x22, 8'000'000, 123456789) };

    repository.addPhotoWithAssets(photo, { primary, companion });

    const auto assets = repository.findAssetsForPhoto(photo.id());

    ASSERT_EQ(assets.size(), 2u);

    const Asset& loadedPrimary = assets[0];

    EXPECT_EQ(loadedPrimary.id(), primary.id());

    EXPECT_EQ(loadedPrimary.photoId(), photo.id());

    EXPECT_EQ(loadedPrimary.path(), primary.path());

    EXPECT_EQ(loadedPrimary.role(), AssetRole::Primary);

    EXPECT_EQ(loadedPrimary.availability(), AssetAvailability::ModifiedExternally);

    EXPECT_EQ(loadedPrimary.fingerprint(), primary.fingerprint());
}

TEST(SqliteCatalogRepositoryTests, MissingPhotoReturnsNullopt)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    EXPECT_FALSE(repository.findPhoto(PhotoId::generate()).has_value());
}

TEST(SqliteCatalogRepositoryTests, PhotoWithoutAssetsReturnsEmptyList)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    const auto assets = repository.findAssetsForPhoto(PhotoId::generate());

    EXPECT_TRUE(assets.empty());
}

TEST(SqliteCatalogRepositoryTests, RejectsPhotoWithoutAssets)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    Photo photo { PhotoId::generate() };

    EXPECT_THROW(repository.addPhotoWithAssets(photo, { }), std::invalid_argument);
}

TEST(SqliteCatalogRepositoryTests, RejectsAssetBelongingToDifferentPhoto)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    Photo photo { PhotoId::generate() };

    const Asset asset = makePrimaryAsset(PhotoId::generate());

    EXPECT_THROW(repository.addPhotoWithAssets(photo, { asset }), std::invalid_argument);
}

TEST(SqliteCatalogRepositoryTests, RejectsMultiplePrimaryAssets)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    Photo photo { PhotoId::generate() };

    const Asset first = makePrimaryAsset(photo.id());

    const Asset second = makePrimaryAsset(photo.id());

    EXPECT_THROW(repository.addPhotoWithAssets(photo, { first, second }), std::invalid_argument);
}

TEST(SqliteCatalogRepositoryTests, FailedAssetInsertRollsBackWholePhoto)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    Photo photo { PhotoId::generate() };

    const AssetId duplicatedId = AssetId::generate();

    repository.beginManagedImport({ photo.id(), "library/staging/copy", true, false,
        { { "photo.raw", "library/photo.raw", { }, { } },
            { "photo.jpg", "library/photo.jpg", { }, { } } } });

    Asset primary { duplicatedId, photo.id(), "photo.raw", AssetRole::Primary,
        makeFingerprint(0x11) };

    Asset companion { duplicatedId, photo.id(), "photo.jpg", AssetRole::Companion,
        makeFingerprint(0x22) };

    EXPECT_THROW(repository.addPhotoWithAssets(photo, { primary, companion }), SqliteError);

    EXPECT_FALSE(repository.findPhoto(photo.id()).has_value());

    EXPECT_TRUE(repository.findAssetsForPhoto(photo.id()).empty());

    const auto pending = repository.pendingManagedImports();
    ASSERT_EQ(pending.size(), 1u);
    EXPECT_EQ(pending.front().photoId, photo.id());
    EXPECT_FALSE(pending.front().catalogCommitted);
    ASSERT_EQ(pending.front().files.size(), 2u);
    EXPECT_EQ(pending.front().files[0].source, std::filesystem::path { "photo.raw" });
    EXPECT_EQ(pending.front().files[1].source, std::filesystem::path { "photo.jpg" });
}

TEST(SqliteCatalogRepositoryTests, ImportDuplicateCheckPreservesExistingRepeatedHashes)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };
    const auto fingerprint = makeFingerprint(0x2a);
    const Photo first { PhotoId::generate() };
    const Photo second { PhotoId::generate() };
    const Photo proposed { PhotoId::generate() };
    const Asset firstAsset { AssetId::generate(), first.id(), "first.jpg", AssetRole::Primary,
        fingerprint };
    const Asset secondAsset { AssetId::generate(), second.id(), "second.jpg", AssetRole::Primary,
        fingerprint };
    const Asset proposedAsset { AssetId::generate(), proposed.id(), "proposed.jpg",
        AssetRole::Primary, fingerprint };
    repository.addPhotoWithAssets(first, { firstAsset });
    repository.addPhotoWithAssets(second, { secondAsset });

    const auto match = repository.addImportedPhotoWithAssets(proposed, { proposedAsset });

    const auto legacy = repository.findAssetsByContentHash(fingerprint.contentHash);
    ASSERT_EQ(legacy.size(), 2u);
    const auto preflight = repository.findDuplicateByContentHash(fingerprint.contentHash);
    ASSERT_TRUE(preflight.has_value());
    EXPECT_EQ(preflight->photoId, legacy.front().photoId());
    EXPECT_EQ(preflight->assetId, legacy.front().id());
    ASSERT_TRUE(match.has_value());
    EXPECT_EQ(match->photoId, legacy.front().photoId());
    EXPECT_EQ(match->assetId, legacy.front().id());
    EXPECT_FALSE(repository.findPhoto(proposed.id()).has_value());
    EXPECT_TRUE(repository.findAssetsForPhoto(proposed.id()).empty());
}

TEST(SqliteCatalogRepositoryTests, CatalogSurvivesDatabaseReopen)
{
    const std::filesystem::path path = std::filesystem::temp_directory_path()
        / ("afterimage-catalog-" + Uuid::generate().toString() + ".db");

    const PhotoId photoId = PhotoId::generate();

    {
        SqliteCatalogRepository repository { SqliteDatabase { path } };

        Photo photo { photoId };

        photo.setRating(5);
        photo.setFavourite(true);

        const Asset asset = makePrimaryAsset(photo.id());

        repository.addPhotoWithAssets(photo, { asset });
    }

    {
        SqliteCatalogRepository repository { SqliteDatabase { path } };

        const auto loaded = repository.findPhoto(photoId);

        ASSERT_TRUE(loaded.has_value());

        EXPECT_EQ(loaded->rating(), 5);

        EXPECT_TRUE(loaded->favourite());

        EXPECT_EQ(repository.findAssetsForPhoto(photoId).size(), 1u);
    }

    std::error_code error;

    std::filesystem::remove(path, error);

    std::filesystem::remove(path.string() + "-journal", error);

    std::filesystem::remove(path.string() + "-wal", error);

    std::filesystem::remove(path.string() + "-shm", error);
}

TEST(SqliteCatalogRepositoryTests, FindsAssetByContentHash)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    Photo photo { PhotoId::generate() };

    const Asset asset = makePrimaryAsset(photo.id());

    repository.addPhotoWithAssets(photo, { asset });

    const auto matches = repository.findAssetsByContentHash(asset.fingerprint().contentHash);

    ASSERT_EQ(matches.size(), 1u);

    EXPECT_EQ(matches.front().id(), asset.id());

    EXPECT_EQ(matches.front().photoId(), photo.id());

    EXPECT_EQ(matches.front().fingerprint(), asset.fingerprint());
}

TEST(SqliteCatalogRepositoryTests, UnknownContentHashReturnsNoAssets)
{
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    FileHash::Digest digest { };

    digest[0] = 0xFF;

    const FileHash hash { HashAlgorithm::Sha256, digest };

    EXPECT_TRUE(repository.findAssetsByContentHash(hash).empty());
}
