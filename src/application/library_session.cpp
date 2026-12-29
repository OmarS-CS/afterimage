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

    void LibrarySession::commitRecipeEdit(const VariantKey& key, SourceInterpretation source,
        const EditRecipe& before, const EditRecipe& after, std::string label) const
    {
        const auto expected = variant(key.id);
        if (expected.key != key || expected.source != source || expected.recipe != before)
            throw std::runtime_error("The committed edit changed before saving.");
        const std::vector<VariantRecipeChange> changes {{ expected, after, {} }};
        auto entry = history_.prepare(std::move(label), changes);
        repository_->applyVariantRecipes(changes, {}, RecipeChangePurpose::CommittedEdit);
        history_.record(std::move(entry));
    }

    Asset LibrarySession::verifyNegativeBinding(const Variant& target) const
    {
        if (target.recipe.negative) {
            for (const auto& asset : assetsForPhoto(target.key.photoId)) {
                if (asset.role() != AssetRole::Primary) continue;
                const auto resolved = std::filesystem::canonical(asset.path());
                const auto identity = readMoveSourceState(resolved);
                if (!identity) throw std::runtime_error("The negative source is unavailable.");
                const auto verified = inspector_.inspect(asset.path());
                if (std::filesystem::canonical(asset.path()) == resolved
                    && readMoveSourceState(resolved) == identity
                    && verified.contentHash == asset.fingerprint().contentHash
                    && verified.sizeBytes == asset.fingerprint().sizeBytes
                    && target.recipe.negative->matchesSource(asset.id(), verified.contentHash, target.source))
                    return asset;
            }
        }
        throw std::runtime_error("Film-base source binding is invalid. Resample the target before transferring endpoints.");
    }

    EditClipboard LibrarySession::copyEdits(const VariantId& id, const EditComponents& selected) const
    {
        const auto source = variant(id);
        const EditClipboard clipboard(source, selected);
        if (clipboard.hasNegativeEndpoints()) (void)verifyNegativeBinding(source);
        return clipboard;
    }

    VariantRecipeChange LibrarySession::reviewEditPaste(const EditClipboard& clipboard, const VariantId& id) const
    {
        const auto target = variant(id);
        auto replacement = clipboard.paste(target);
        std::optional<Asset> verified;
        if (clipboard.hasNegativeEndpoints()) verified = verifyNegativeBinding(target);
        return { target, std::move(replacement), std::move(verified) };
    }

    void LibrarySession::applyEditPaste(const std::vector<VariantRecipeChange>& changes) const
    {
        auto entry = history_.prepare("Paste edits", changes);
        // Full-file verification is deliberately outside the SQLite write transaction.
        struct Observation { std::filesystem::path path, resolved; MoveSourceState state; };
        std::vector<Observation> observed;
        for (const auto& change : changes) {
            if (change.verifiedPrimary) {
                const auto& expected = *change.verifiedPrimary;
                const auto resolved = std::filesystem::canonical(expected.path());
                const auto before = readMoveSourceState(resolved);
                const auto verified = verifyNegativeBinding(change.expected);
                if (!before || std::filesystem::canonical(expected.path()) != resolved
                    || !(readMoveSourceState(resolved) == before)
                    || verified.id() != expected.id() || verified.path() != expected.path()
                    || verified.fingerprint() != expected.fingerprint())
                    throw std::runtime_error("Batch source binding changed. Review the targets again.");
                observed.push_back({expected.path(), resolved, *before});
            }
        }
        repository_->applyVariantRecipes(changes, [&] {
            for (const auto& item : observed) {
                if (std::filesystem::canonical(item.path) != item.resolved
                    || !(readMoveSourceState(item.resolved) == std::optional<MoveSourceState>{item.state})) return false;
            }
            return true;
        });
        history_.record(std::move(entry));
    }

    const HistoryEntry& LibrarySession::restoreHistory(bool redo) const
    {
        const auto* entry = redo ? history_.nextRedo() : history_.nextUndo();
        if (!entry) throw std::runtime_error("No edit history action is available.");

        struct Observation { std::filesystem::path path, resolved; MoveSourceState state; };
        std::vector<Observation> observed;
        std::vector<VariantRecipeChange> changes;
        changes.reserve(entry->changes.size());
        for (const auto& item : entry->changes) {
            auto expected = item.before;
            if (!redo) expected.recipe = item.after;
            const auto& replacement = redo ? item.after : item.before.recipe;
            const auto current = variant(expected.key.id);
            if (current.key != expected.key || current.copyNumber != expected.copyNumber
                || current.source != expected.source || current.recipe != expected.recipe)
                throw std::runtime_error("History is stale: a committed target has changed.");

            std::optional<Asset> verified;
            if (hasSourceBoundRecipe(expected.recipe) || hasSourceBoundRecipe(replacement)) {
                for (const auto& asset : assetsForPhoto(expected.key.photoId)) {
                    if (!matchesRecipeSource(expected.recipe, asset.id(), asset.fingerprint().contentHash, expected.source)
                        || !matchesRecipeSource(replacement, asset.id(), asset.fingerprint().contentHash, expected.source)) continue;
                    const auto resolved = std::filesystem::canonical(asset.path());
                    const auto state = readMoveSourceState(resolved);
                    if (!state) throw std::runtime_error("The history source is unavailable.");
                    const auto fingerprint = inspector_.inspect(asset.path());
                    if (std::filesystem::canonical(asset.path()) != resolved
                        || !(readMoveSourceState(resolved) == state)
                        || fingerprint.contentHash != asset.fingerprint().contentHash
                        || fingerprint.sizeBytes != asset.fingerprint().sizeBytes)
                        throw std::runtime_error("The history source revision has changed.");
                    verified = asset;
                    observed.push_back({ asset.path(), resolved, *state });
                    break;
                }
                if (!verified) throw std::runtime_error("History source binding is incompatible.");
            }
            changes.push_back({ std::move(expected), replacement, std::move(verified) });
        }
        repository_->applyVariantRecipes(changes, [&] {
            for (const auto& item : observed) {
                if (std::filesystem::canonical(item.path) != item.resolved
                    || !(readMoveSourceState(item.resolved) == std::optional<MoveSourceState>{item.state})) return false;
            }
            return true;
        }, RecipeChangePurpose::HistoryRestore);
        if (redo) history_.didRedo(); else history_.didUndo();
        return *entry;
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
