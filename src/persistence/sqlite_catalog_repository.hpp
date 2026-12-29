#pragma once

#include "catalog/catalog_repository.hpp"
#include "sqlite_database.hpp"

namespace afterimage {

    class SqliteCatalogRepository final : public CatalogRepository {

    public:
        explicit SqliteCatalogRepository(SqliteDatabase database);
        explicit SqliteCatalogRepository(
            const std::filesystem::path& existingCatalog, bool verifySearchIndex = true);

        void addPhotoWithAssets(const Photo& photo, const std::vector<Asset>& assets) override;

        [[nodiscard]] std::optional<CatalogDuplicate> addImportedPhotoWithAssets(
            const Photo& photo, const std::vector<Asset>& assets) override;

        [[nodiscard]] std::optional<Photo> findPhoto(const PhotoId& id) override;
        [[nodiscard]] std::vector<Variant> findVariantsForPhoto(const PhotoId& id) override;
        [[nodiscard]] std::optional<Variant> findVariant(const VariantId& id) override;
        [[nodiscard]] std::optional<Variant> createVirtualCopy(const VariantId& id) override;
        [[nodiscard]] bool setVariantRecipe(const VariantId& id, const EditRecipe& recipe) override;
        void applyVariantRecipes(const std::vector<VariantRecipeChange>& changes,
            const std::function<bool()>& stillCurrent = {},
            RecipeChangePurpose purpose = RecipeChangePurpose::Paste) override;
        [[nodiscard]] bool setVariantRawSourceMode(const VariantId& id, RawSourceMode mode) override;
        [[nodiscard]] std::optional<Photo> updatePhotoCulling(
            const PhotoId& id, const PhotoCullingChange& change) override;

        [[nodiscard]] std::vector<CatalogPhotoSummary> listPhotoSummaries(std::uint32_t limit,
            const std::optional<CatalogPhotoCursor>& after,
            const CatalogPhotoFilter& filter = { }) override;
        [[nodiscard]] std::uint32_t countPhotosThrough(
            const PhotoId& id, const CatalogPhotoFilter& filter) override;
        [[nodiscard]] MetadataFilterCounts metadataFilterCounts(
            const CatalogPhotoFilter& filter) override;
        [[nodiscard]] std::vector<std::string> metadataFacetOptions(
            MetadataField field, const std::optional<CollectionId>& collection = { }, const std::optional<RollId>& roll = {}) override;
        [[nodiscard]] std::vector<Collection> listCollections() override;
        [[nodiscard]] Collection createCollection(std::string_view name) override;
        [[nodiscard]] bool renameCollection(const CollectionId& id, std::string_view name) override;
        [[nodiscard]] bool deleteCollection(const CollectionId& id) override;
        void addCollectionPhotos(
            const CollectionId& id, const std::vector<PhotoId>& photos) override;
        void removeCollectionPhotos(
            const CollectionId& id, const std::vector<PhotoId>& photos) override;
        [[nodiscard]] std::int64_t collectionPhotoCount(const CollectionId& id) override;
        std::vector<FilmRoll> listFilmRolls() override;
        FilmRoll createFilmRoll(FilmRollMetadata) override;
        bool updateFilmRoll(const RollId&, FilmRollMetadata) override;
        bool deleteFilmRoll(const RollId&) override;
        std::vector<FilmRollMember> filmRollMembers(const RollId&) override;
        std::optional<FilmRollMember> filmRollMember(const PhotoId&) override;
        void assignFilmRoll(const RollId&, const std::vector<PhotoId>&, bool) override;
        void removeFilmRollPhotos(const RollId&, const std::vector<PhotoId>&) override;
        void setFilmRollFrames(const RollId&, const std::vector<FrameAssignment>&) override;
        void setAssetMetadataUnavailable(const Asset& asset, bool unavailable) override;
        [[nodiscard]] bool isAssetMetadataUnavailable(const AssetId& id) override;

        [[nodiscard]] std::vector<Asset> findAssetsForPhoto(const PhotoId& photoId) override;
        [[nodiscard]] std::optional<AssetMetadataSnapshot> findAssetMetadata(
            const AssetId& id) override;
        [[nodiscard]] std::optional<AssetId> metadataJpeg(
            const PhotoId& id, bool ready = false) override;
        [[nodiscard]] std::optional<PhotoMetadataContributors> metadataContributors(
            const PhotoId& id) override;
        [[nodiscard]] bool commitPhotoMetadata(const PhotoId& id,
            const PhotoMetadataContributors& expected,
            const std::vector<EmbeddedMetadataUpdate>& embedded,
            const std::optional<SidecarSnapshot>& sidecar,
            const std::function<bool()>& stillCurrent) override;
        [[nodiscard]] PhotoLensMetadata resolvedLensMetadata(const PhotoId& id) override;
        [[nodiscard]] std::vector<PhotoMetadataField> resolvedCaptureMetadata(
            const PhotoId& id) override;
        void saveAssetMetadata(const Asset& asset, const AssetMetadataSnapshot& snapshot) override;
        [[nodiscard]] std::optional<SidecarSnapshot> findSidecarMetadata(
            const Asset& asset) override;
        void saveSidecarMetadata(const Asset& asset, const SidecarSnapshot& snapshot) override;
        [[nodiscard]] bool relinkAsset(const Asset& expected, const Asset& replacement) override;

        [[nodiscard]] std::vector<Asset> findAssetsByContentHash(const FileHash& hash) override;
        [[nodiscard]] std::optional<CatalogDuplicate> findDuplicateByContentHash(
            const FileHash& hash) override;

        void beginManagedImport(const ManagedImportRecoveryRecord& record) override;
        void finishManagedImport(const PhotoId& photoId) override;
        void acknowledgeManagedImportRecovery(const PhotoId& photoId) override;
        [[nodiscard]] std::vector<ManagedImportRecoveryRecord> pendingManagedImports() override;
        [[nodiscard]] bool hasPendingManagedImports() override;

    private:
        SqliteCatalogRepository(SqliteDatabase database, bool requireExisting);

        std::optional<CatalogDuplicate> writePhotoWithAssets(
            const Photo& photo, const std::vector<Asset>& assets, bool rejectExistingContent);
        void writeSidecarMetadata(const Asset& asset, const SidecarSnapshot& snapshot);
        void writeAssetMetadata(const Asset& asset, const AssetMetadataSnapshot& snapshot);

        SqliteDatabase database_;
    };

} // namespace afterimage
