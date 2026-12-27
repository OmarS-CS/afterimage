#include "library_session.hpp"
#include "move_source_cleanup.hpp"

#include <utility>

namespace afterimage {

    namespace {
        void requireMissingPath(const std::filesystem::path& path)
        {
            std::error_code error;
            const auto status = std::filesystem::status(path, error);
            if (status.type() == std::filesystem::file_type::not_found) {
                return;
            }
            if (error) {
                throw std::filesystem::filesystem_error(
                    "Could not check the original asset path", path, error);
            }
            throw std::runtime_error("The recorded asset path is still occupied.");
        }
    } // namespace

    LibrarySession::LibrarySession(
        std::filesystem::path path, std::unique_ptr<CatalogRepository> repository)
        : path_ { std::move(path) }, repository_ { std::move(repository) }, inspector_ { hasher_ },
          importer_ { inspector_, *repository_ }, batch_ { planner_, importer_ }
    {
    }

    const std::filesystem::path& LibrarySession::catalogPath() const noexcept { return path_; }

    std::vector<CatalogPhotoSummary> LibrarySession::listPhotos(std::uint32_t limit,
        const std::optional<CatalogPhotoCursor>& after, const CatalogPhotoFilter& filter) const
    {
        return repository_->listPhotoSummaries(limit, after, filter);
    }

    std::uint32_t LibrarySession::countPhotosThrough(
        const PhotoId& id, const CatalogPhotoFilter& filter) const
    {
        return repository_->countPhotosThrough(id, filter);
    }

    MetadataFilterCounts LibrarySession::metadataFilterCounts(
        const CatalogPhotoFilter& filter) const
    {
        return repository_->metadataFilterCounts(filter);
    }

    void LibrarySession::setAssetMetadataUnavailable(const Asset& asset, bool unavailable) const
    {
        repository_->setAssetMetadataUnavailable(asset, unavailable);
    }

    bool LibrarySession::isAssetMetadataUnavailable(const AssetId& id) const
    {
        return repository_->isAssetMetadataUnavailable(id);
    }

    std::vector<std::string> LibrarySession::metadataFacetOptions(
        MetadataField field, const std::optional<CollectionId>& collection, const std::optional<RollId>& roll) const
    {
        return repository_->metadataFacetOptions(field, collection, roll);
    }

    std::vector<Collection> LibrarySession::listCollections() const
    {
        return repository_->listCollections();
    }

    Collection LibrarySession::createCollection(std::string_view name) const
    {
        return repository_->createCollection(name);
    }

    bool LibrarySession::renameCollection(const CollectionId& id, std::string_view name) const
    {
        return repository_->renameCollection(id, name);
    }

    bool LibrarySession::deleteCollection(const CollectionId& id) const
    {
        return repository_->deleteCollection(id);
    }

    void LibrarySession::addCollectionPhotos(
        const CollectionId& id, const std::vector<PhotoId>& photos) const
    {
        repository_->addCollectionPhotos(id, photos);
    }

    void LibrarySession::removeCollectionPhotos(
        const CollectionId& id, const std::vector<PhotoId>& photos) const
    {
        repository_->removeCollectionPhotos(id, photos);
    }

    std::int64_t LibrarySession::collectionPhotoCount(const CollectionId& id) const
    {
        return repository_->collectionPhotoCount(id);
    }

    std::vector<FilmRoll> LibrarySession::listFilmRolls() const { return repository_->listFilmRolls(); }
    FilmRoll LibrarySession::createFilmRoll(FilmRollMetadata metadata) const { return repository_->createFilmRoll(std::move(metadata)); }
    bool LibrarySession::updateFilmRoll(const RollId& id, FilmRollMetadata metadata) const { return repository_->updateFilmRoll(id, std::move(metadata)); }
    bool LibrarySession::deleteFilmRoll(const RollId& id) const { return repository_->deleteFilmRoll(id); }
    std::vector<FilmRollMember> LibrarySession::filmRollMembers(const RollId& id) const { return repository_->filmRollMembers(id); }
    std::optional<FilmRollMember> LibrarySession::filmRollMember(const PhotoId& id) const { return repository_->filmRollMember(id); }
    void LibrarySession::assignFilmRoll(const RollId& id, const std::vector<PhotoId>& photos, bool allowMove) const { repository_->assignFilmRoll(id, photos, allowMove); }
    void LibrarySession::removeFilmRollPhotos(const RollId& id, const std::vector<PhotoId>& photos) const { repository_->removeFilmRollPhotos(id, photos); }
    void LibrarySession::setFilmRollFrames(const RollId& id, const std::vector<FrameAssignment>& frames) const { repository_->setFilmRollFrames(id, frames); }

    Photo LibrarySession::updatePhotoCulling(
        const PhotoId& id, const PhotoCullingChange& change) const
    {
        const auto updated = repository_->updatePhotoCulling(id, change);
        if (!updated) {
            throw std::runtime_error("The selected photo is no longer in the catalog.");
        }
        return *updated;
    }

    std::vector<Variant> LibrarySession::variantsForPhoto(const PhotoId& id) const
    {
        auto variants = repository_->findVariantsForPhoto(id);
        if (variants.empty()) {
            throw std::runtime_error("The selected photo is no longer in the catalog.");
        }
        return variants;
    }

    Variant LibrarySession::variant(const VariantId& id) const
    {
        auto variant = repository_->findVariant(id);
        if (!variant) {
            throw std::runtime_error("The selected variant is no longer in the catalog.");
        }
        return std::move(*variant);
    }

    Variant LibrarySession::createVirtualCopy(const VariantId& id) const
    {
        auto variant = repository_->createVirtualCopy(id);
        if (!variant) {
            throw std::runtime_error("The source variant is no longer in the catalog.");
        }
        return std::move(*variant);
    }

    void LibrarySession::setVariantRecipe(const VariantId& id, const EditRecipe& recipe) const
    {
        if (!repository_->setVariantRecipe(id, recipe)) {
            throw std::runtime_error("The selected variant is no longer in the catalog.");
        }
    }

    void LibrarySession::setVariantRawSourceMode(const VariantId& id, RawSourceMode mode) const
    {
        if (!repository_->setVariantRawSourceMode(id, mode)) {
            throw std::runtime_error("This variant does not support RAW source selection.");
        }
    }

    std::vector<Asset> LibrarySession::assetsForPhoto(const PhotoId& id) const
    {
        return repository_->findAssetsForPhoto(id);
    }

    std::optional<AssetMetadataSnapshot> LibrarySession::assetMetadata(const AssetId& id) const
    {
        return repository_->findAssetMetadata(id);
    }

    std::optional<AssetId> LibrarySession::metadataJpeg(const PhotoId& id, bool ready) const
    {
        return repository_->metadataJpeg(id, ready);
    }

    std::optional<PhotoMetadataContributors> LibrarySession::metadataContributors(
        const PhotoId& id) const
    {
        return repository_->metadataContributors(id);
    }

    bool LibrarySession::commitPhotoMetadata(const PhotoId& id,
        const PhotoMetadataContributors& expected,
        const std::vector<EmbeddedMetadataUpdate>& embedded,
        const std::optional<SidecarSnapshot>& sidecar,
        const std::function<bool()>& stillCurrent) const
    {
        return repository_->commitPhotoMetadata(id, expected, embedded, sidecar, stillCurrent);
    }

    std::vector<PhotoMetadataField> LibrarySession::resolvedCaptureMetadata(const PhotoId& id) const
    {
        return repository_->resolvedCaptureMetadata(id);
    }

    PhotoLensMetadata LibrarySession::resolvedLensMetadata(const PhotoId& id) const
    {
        return repository_->resolvedLensMetadata(id);
    }

    std::optional<SidecarSnapshot> LibrarySession::sidecarMetadata(const Asset& asset) const
    {
        return repository_->findSidecarMetadata(asset);
    }

    void LibrarySession::saveSidecarMetadata(
        const Asset& asset, const SidecarSnapshot& snapshot) const
    {
        repository_->saveSidecarMetadata(asset, snapshot);
    }

    void LibrarySession::saveAssetMetadata(
        const Asset& asset, const AssetMetadataSnapshot& snapshot) const
    {
        repository_->saveAssetMetadata(asset, snapshot);
    }

    Asset LibrarySession::relinkMissingAsset(
        const Asset& expected, const std::filesystem::path& replacement) const
    {
        if (replacement.empty()) {
            throw std::invalid_argument("Choose a replacement file to relink this asset.");
        }
        requireMissingPath(expected.path());
        auto path = std::filesystem::absolute(replacement).lexically_normal();
        const auto identity = readMoveSourceState(path);
        if (!identity) {
            throw std::runtime_error("Choose an accessible regular file as the replacement.");
        }
        const auto& original = expected.fingerprint();
        if (identity->size != original.sizeBytes) {
            throw std::runtime_error("The replacement does not match the original file's size.");
        }
        const auto verified = inspector_.inspect(path);
        if (!(readMoveSourceState(path) == identity) || original.sizeBytes != verified.sizeBytes
            || original.contentHash != verified.contentHash) {
            throw std::runtime_error(
                "The replacement changed or does not match the original file's SHA-256 hash.");
        }
        requireMissingPath(expected.path());

        auto updated = expected;
        updated.setPath(std::move(path));
        updated.setFingerprint(verified);
        updated.setAvailability(AssetAvailability::Available);
        if (!repository_->relinkAsset(expected, updated)) {
            throw std::runtime_error(
                "The catalog entry changed during verification. Select the asset again.");
        }
        return updated;
    }

    ImportBatchPlan LibrarySession::previewImport(
        const std::vector<std::filesystem::path>& paths, const ImportStorageOptions& options) const
    {
        // Keep a reviewed plan stable if the process working directory changes before execution.
        std::vector<std::filesystem::path> absolutePaths;
        absolutePaths.reserve(paths.size());
        for (const auto& path : paths) {
            if (!path.empty()) {
                absolutePaths.push_back(std::filesystem::absolute(path).lexically_normal());
            }
        }
        return batch_.reviewPlan(planner_.plan(absolutePaths), options);
    }

    ImportBatchPlan LibrarySession::refreshImportPlan(ImportBatchPlan plan) const
    {
        return batch_.reviewPlan(std::move(plan));
    }

    BatchImportResult LibrarySession::importPlan(const ImportBatchPlan& plan,
        const ImportStorageOptions& options, const BatchImportControl& control) const
    {
        return batch_.importPlan(plan, options, control);
    }

    bool LibrarySession::hasPendingImportRecovery() const
    {
        return repository_->hasPendingManagedImports();
    }

    std::vector<ManagedImportRecoveryStatus> LibrarySession::inspectImportRecovery() const
    {
        return importer_.inspectManagedImportRecovery();
    }

    void LibrarySession::acknowledgeImportRecovery(const PhotoId& id) const
    {
        importer_.acknowledgeManagedImportRecovery(id);
    }

} // namespace afterimage
