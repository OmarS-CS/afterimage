#pragma once

#include "application/batch_import_service.hpp"
#include "application/edit_history.hpp"
#include "core/edit_clipboard.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

namespace afterimage {

    // Owns one catalog connection and its Qt-free application services.
    // Use the session on one thread at a time.
    class LibrarySession final {
    public:
        [[nodiscard]] static std::unique_ptr<LibrarySession> open(
            const std::filesystem::path& path, bool verifySearchIndex = true);
        [[nodiscard]] static std::unique_ptr<LibrarySession> create(
            const std::filesystem::path& path);

        LibrarySession(const LibrarySession&) = delete;
        LibrarySession& operator=(const LibrarySession&) = delete;

        [[nodiscard]] const std::filesystem::path& catalogPath() const noexcept;
        [[nodiscard]] std::vector<CatalogPhotoSummary> listPhotos(std::uint32_t limit = 100,
            const std::optional<CatalogPhotoCursor>& after = std::nullopt,
            const CatalogPhotoFilter& filter = { }) const;
        [[nodiscard]] std::uint32_t countPhotosThrough(
            const PhotoId& id, const CatalogPhotoFilter& filter) const;
        [[nodiscard]] MetadataFilterCounts metadataFilterCounts(
            const CatalogPhotoFilter& filter) const;
        [[nodiscard]] std::vector<std::string> metadataFacetOptions(
            MetadataField field, const std::optional<CollectionId>& collection = { }, const std::optional<RollId>& roll = {}) const;
        [[nodiscard]] std::vector<Collection> listCollections() const;
        [[nodiscard]] Collection createCollection(std::string_view name) const;
        [[nodiscard]] bool renameCollection(const CollectionId& id, std::string_view name) const;
        [[nodiscard]] bool deleteCollection(const CollectionId& id) const;
        void addCollectionPhotos(const CollectionId& id, const std::vector<PhotoId>& photos) const;
        void removeCollectionPhotos(
            const CollectionId& id, const std::vector<PhotoId>& photos) const;
        [[nodiscard]] std::int64_t collectionPhotoCount(const CollectionId& id) const;
        [[nodiscard]] std::vector<FilmRoll> listFilmRolls() const;
        [[nodiscard]] FilmRoll createFilmRoll(FilmRollMetadata) const;
        bool updateFilmRoll(const RollId&, FilmRollMetadata) const;
        bool deleteFilmRoll(const RollId&) const;
        [[nodiscard]] std::vector<FilmRollMember> filmRollMembers(const RollId&) const;
        [[nodiscard]] std::optional<FilmRollMember> filmRollMember(const PhotoId&) const;
        void assignFilmRoll(const RollId&, const std::vector<PhotoId>&, bool allowMove) const;
        void removeFilmRollPhotos(const RollId&, const std::vector<PhotoId>&) const;
        void setFilmRollFrames(const RollId&, const std::vector<FrameAssignment>&) const;
        void setAssetMetadataUnavailable(const Asset& asset, bool unavailable) const;
        [[nodiscard]] bool isAssetMetadataUnavailable(const AssetId& id) const;
        [[nodiscard]] Photo updatePhotoCulling(
            const PhotoId& id, const PhotoCullingChange& change) const;
        [[nodiscard]] std::vector<Variant> variantsForPhoto(const PhotoId& id) const;
        [[nodiscard]] Variant variant(const VariantId& id) const;
        [[nodiscard]] Variant createVirtualCopy(const VariantId& id) const;
        void setVariantRecipe(const VariantId& id, const EditRecipe& recipe) const;
        void commitRecipeEdit(const VariantKey& key, SourceInterpretation source,
            const EditRecipe& before, const EditRecipe& after, std::string label) const;
        [[nodiscard]] const EditHistory& editHistory() const noexcept { return history_; }
        [[nodiscard]] const HistoryEntry& restoreHistory(bool redo) const;
        [[nodiscard]] EditClipboard copyEdits(const VariantId& id, const EditComponents& selected) const;
        [[nodiscard]] VariantRecipeChange reviewEditPaste(const EditClipboard& clipboard, const VariantId& id) const;
        void applyEditPaste(const std::vector<VariantRecipeChange>& changes) const;
        void setVariantRawSourceMode(const VariantId& id, RawSourceMode mode) const;
        [[nodiscard]] std::vector<Asset> assetsForPhoto(const PhotoId& id) const;
        [[nodiscard]] std::optional<AssetMetadataSnapshot> assetMetadata(const AssetId& id) const;
        [[nodiscard]] std::optional<AssetId> metadataJpeg(
            const PhotoId& id, bool ready = false) const;
        [[nodiscard]] std::optional<PhotoMetadataContributors> metadataContributors(
            const PhotoId& id) const;
        [[nodiscard]] bool commitPhotoMetadata(const PhotoId& id,
            const PhotoMetadataContributors& expected,
            const std::vector<EmbeddedMetadataUpdate>& embedded,
            const std::optional<SidecarSnapshot>& sidecar,
            const std::function<bool()>& stillCurrent) const;
        [[nodiscard]] PhotoLensMetadata resolvedLensMetadata(const PhotoId& id) const;
        [[nodiscard]] std::vector<PhotoMetadataField> resolvedCaptureMetadata(
            const PhotoId& id) const;
        void saveAssetMetadata(const Asset& asset, const AssetMetadataSnapshot& snapshot) const;
        [[nodiscard]] std::optional<SidecarSnapshot> sidecarMetadata(const Asset& asset) const;
        void saveSidecarMetadata(const Asset& asset, const SidecarSnapshot& snapshot) const;
        [[nodiscard]] Asset relinkMissingAsset(
            const Asset& expected, const std::filesystem::path& replacement) const;

        // Preview groups by filename. Execution rechecks the files and catalog.
        [[nodiscard]] ImportBatchPlan previewImport(const std::vector<std::filesystem::path>& paths,
            const ImportStorageOptions& options = { }) const;
        [[nodiscard]] ImportBatchPlan refreshImportPlan(ImportBatchPlan plan) const;
        [[nodiscard]] BatchImportResult importPlan(const ImportBatchPlan& plan,
            const ImportStorageOptions& options = { },
            const BatchImportControl& control = { }) const;

        [[nodiscard]] bool hasPendingImportRecovery() const;
        [[nodiscard]] std::vector<ManagedImportRecoveryStatus> inspectImportRecovery() const;
        void acknowledgeImportRecovery(const PhotoId& id) const;

    private:
        [[nodiscard]] Asset verifyNegativeBinding(const Variant& variant) const;
        LibrarySession(std::filesystem::path path, std::unique_ptr<CatalogRepository> repository);

        const std::filesystem::path path_;
        std::unique_ptr<CatalogRepository> repository_;
        Sha256FileHasher hasher_;
        FileInspector inspector_;
        ImportBatchPlanner planner_;
        ImportService importer_;
        BatchImportService batch_;
        mutable EditHistory history_;
    };

} // namespace afterimage
