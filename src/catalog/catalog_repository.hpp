#pragma once

#include "core/asset.hpp"
#include "core/asset_metadata.hpp"
#include "core/collection.hpp"
#include "core/film_roll.hpp"
#include "core/metadata_filter.hpp"
#include "core/photo.hpp"
#include "core/variant.hpp"

#include <optional>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <vector>

namespace afterimage {

    struct VariantRecipeChange final {
        Variant expected;
        EditRecipe replacement;
        std::optional<Asset> verifiedPrimary;
    };

    enum class RecipeChangePurpose { Paste, CommittedEdit, HistoryRestore };

    struct PhotoMetadataContributors final {
        std::optional<Asset> raw;
        std::optional<Asset> jpeg;

        [[nodiscard]] const std::optional<Asset>& sidecarOwner() const noexcept
        {
            return raw ? raw : jpeg;
        }
    };

    struct EmbeddedMetadataUpdate final {
        AssetId asset;
        bool unavailable;
        std::optional<AssetMetadataSnapshot> replacement;
    };

    struct CatalogDuplicate final {
        PhotoId photoId;
        AssetId assetId;
    };

    struct CatalogAssetPath final {
        AssetId id;
        std::filesystem::path path;
    };

    enum class LibraryPhotoOrder { ByPhotoId, CaptureOldestFirst, CaptureNewestFirst };

    struct CatalogPhotoCursor final {
        PhotoId photo;
        // Empty for the undated bucket (and unused in Photo ID order).
        std::string localCaptureKey { };
    };

    struct CatalogPhotoSummary final {
        Photo photo;
        std::optional<Asset> primaryAsset;
        std::vector<CatalogAssetPath> companions;
        std::string localCaptureKey { };
        std::optional<int> frameNumber;

        [[nodiscard]] CatalogPhotoCursor cursor() const { return { photo.id(), localCaptureKey }; }
    };

    struct CatalogPhotoFilter final {
        std::optional<int> rating;
        bool favouritesOnly { false };
        std::optional<PickState> pickState;
        MetadataFilter metadata;
        std::optional<CollectionId> collection { };
        LibraryPhotoOrder order { LibraryPhotoOrder::ByPhotoId };
        std::optional<RollId> roll;

        [[nodiscard]] bool matchesCulling(const Photo& photo) const noexcept
        {
            return (!rating || photo.rating() == *rating) && (!favouritesOnly || photo.favourite())
                && (!pickState || photo.pickState() == *pickState);
        }

        [[nodiscard]] bool active() const noexcept
        {
            return rating.has_value() || favouritesOnly || pickState.has_value()
                || metadata.active() || collection.has_value() || roll.has_value();
        }
    };

    struct PhotoCullingChange final {
        std::optional<int> rating;
        std::optional<bool> favourite;
        std::optional<PickState> pickState;
    };

    struct ManagedImportRecoveryFile final {
        std::filesystem::path source;
        std::filesystem::path destination;
        std::filesystem::path sourceRecovery;
        std::filesystem::path destinationRecovery;
    };

    struct ManagedImportRecoveryRecord final {
        PhotoId photoId;
        std::filesystem::path stagingFile;
        bool moveSources;
        bool catalogCommitted;
        std::vector<ManagedImportRecoveryFile> files;
    };

    class CatalogRepository {
    public:
        virtual ~CatalogRepository() = default;

        virtual void addPhotoWithAssets(const Photo& photo, const std::vector<Asset>& assets) = 0;

        // Atomically check the existing catalog and insert the group.
        // Returning a match means no photo or assets from this group were inserted.
        [[nodiscard]] virtual std::optional<CatalogDuplicate> addImportedPhotoWithAssets(
            const Photo& photo, const std::vector<Asset>& assets) = 0;

        [[nodiscard]] virtual std::optional<Photo> findPhoto(const PhotoId& id) = 0;

        // The first variant is the default. An absent photo has an empty list.
        [[nodiscard]] virtual std::vector<Variant> findVariantsForPhoto(const PhotoId&)
        {
            throw std::logic_error("This catalog does not support edit variants.");
        }

        [[nodiscard]] virtual std::optional<Variant> findVariant(const VariantId&)
        {
            throw std::logic_error("This catalog does not support edit variants.");
        }

        [[nodiscard]] virtual std::optional<Variant> createVirtualCopy(const VariantId&)
        {
            throw std::logic_error("This catalog does not support edit variants.");
        }

        [[nodiscard]] virtual bool setVariantRecipe(const VariantId&, const EditRecipe&)
        {
            throw std::logic_error("This catalog does not support edit variants.");
        }

        virtual void applyVariantRecipes(const std::vector<VariantRecipeChange>&,
            const std::function<bool()>& = {}, RecipeChangePurpose = RecipeChangePurpose::Paste)
        {
            throw std::logic_error("This catalog does not support batch editing.");
        }

        [[nodiscard]] virtual bool setVariantRawSourceMode(const VariantId&, RawSourceMode)
        {
            throw std::logic_error("This catalog does not support RAW source selection.");
        }

        [[nodiscard]] virtual std::optional<Photo> updatePhotoCulling(
            const PhotoId&, const PhotoCullingChange&)
        {
            throw std::logic_error("This catalog does not support photo culling.");
        }

        // Continue after a cursor from a page in the same order and scope.
        [[nodiscard]] virtual std::vector<CatalogPhotoSummary> listPhotoSummaries(
            std::uint32_t limit, const std::optional<CatalogPhotoCursor>& after,
            const CatalogPhotoFilter& filter = { }) = 0;

        [[nodiscard]] virtual std::uint32_t countPhotosThrough(
            const PhotoId&, const CatalogPhotoFilter&)
        {
            throw std::logic_error("This catalog does not support counting filtered photos.");
        }
        [[nodiscard]] virtual MetadataFilterCounts metadataFilterCounts(const CatalogPhotoFilter&)
        {
            throw std::logic_error("This catalog does not support metadata filtering.");
        }
        [[nodiscard]] virtual std::vector<std::string> metadataFacetOptions(
            MetadataField, const std::optional<CollectionId>& = { }, const std::optional<RollId>& = {})
        {
            return { };
        }

        [[nodiscard]] virtual std::vector<Collection> listCollections() { return { }; }
        [[nodiscard]] virtual Collection createCollection(std::string_view)
        {
            throw std::logic_error("This catalog does not support collections.");
        }
        [[nodiscard]] virtual bool renameCollection(const CollectionId&, std::string_view)
        {
            throw std::logic_error("This catalog does not support collections.");
        }
        [[nodiscard]] virtual bool deleteCollection(const CollectionId&)
        {
            throw std::logic_error("This catalog does not support collections.");
        }
        virtual void addCollectionPhotos(const CollectionId&, const std::vector<PhotoId>&)
        {
            throw std::logic_error("This catalog does not support collections.");
        }
        virtual void removeCollectionPhotos(const CollectionId&, const std::vector<PhotoId>&)
        {
            throw std::logic_error("This catalog does not support collections.");
        }
        [[nodiscard]] virtual std::int64_t collectionPhotoCount(const CollectionId&)
        {
            throw std::logic_error("This catalog does not support collections.");
        }

        [[nodiscard]] virtual std::vector<FilmRoll> listFilmRolls() { return {}; }
        [[nodiscard]] virtual FilmRoll createFilmRoll(FilmRollMetadata) { throw std::logic_error("Film rolls are unsupported."); }
        virtual bool updateFilmRoll(const RollId&, FilmRollMetadata) { throw std::logic_error("Film rolls are unsupported."); }
        virtual bool deleteFilmRoll(const RollId&) { throw std::logic_error("Film rolls are unsupported."); }
        [[nodiscard]] virtual std::vector<FilmRollMember> filmRollMembers(const RollId&) { return {}; }
        [[nodiscard]] virtual std::optional<FilmRollMember> filmRollMember(const PhotoId&) { return {}; }
        virtual void assignFilmRoll(const RollId&, const std::vector<PhotoId>&, bool) { throw std::logic_error("Film rolls are unsupported."); }
        virtual void removeFilmRollPhotos(const RollId&, const std::vector<PhotoId>&) { throw std::logic_error("Film rolls are unsupported."); }
        virtual void setFilmRollFrames(const RollId&, const std::vector<FrameAssignment>&) { throw std::logic_error("Film rolls are unsupported."); }

        [[nodiscard]] virtual std::vector<Asset> findAssetsForPhoto(const PhotoId& photoId) = 0;
        [[nodiscard]] virtual std::optional<AssetMetadataSnapshot> findAssetMetadata(const AssetId&)
        {
            return { };
        }
        [[nodiscard]] virtual std::optional<AssetId> metadataJpeg(const PhotoId&, bool = false)
        {
            return { };
        }
        [[nodiscard]] virtual std::optional<PhotoMetadataContributors> metadataContributors(
            const PhotoId&)
        {
            throw std::logic_error("This catalog does not expose metadata contributors.");
        }
        [[nodiscard]] virtual bool commitPhotoMetadata(const PhotoId&,
            const PhotoMetadataContributors&, const std::vector<EmbeddedMetadataUpdate>&,
            const std::optional<SidecarSnapshot>&, const std::function<bool()>&)
        {
            throw std::logic_error("This catalog does not support batch metadata discovery.");
        }
        [[nodiscard]] virtual PhotoLensMetadata resolvedLensMetadata(const PhotoId&) { return { }; }
        [[nodiscard]] virtual std::vector<PhotoMetadataField> resolvedCaptureMetadata(
            const PhotoId&)
        {
            return { };
        }
        virtual void saveAssetMetadata(const Asset&, const AssetMetadataSnapshot&) { }
        [[nodiscard]] virtual std::optional<SidecarSnapshot> findSidecarMetadata(const Asset&)
        {
            return { };
        }
        virtual void saveSidecarMetadata(const Asset&, const SidecarSnapshot&) { }
        virtual void setAssetMetadataUnavailable(const Asset&, bool) { }
        [[nodiscard]] virtual bool isAssetMetadataUnavailable(const AssetId&) { return false; }

        // Update location and observed metadata only if the reviewed asset is still current.
        [[nodiscard]] virtual bool relinkAsset(const Asset&, const Asset&)
        {
            throw std::logic_error("This catalog does not support relinking assets.");
        }

        [[nodiscard]] virtual std::vector<Asset> findAssetsByContentHash(const FileHash& hash) = 0;

        // A preflight match can avoid filesystem work. Import still checks again at commit.
        [[nodiscard]] virtual std::optional<CatalogDuplicate> findDuplicateByContentHash(
            const FileHash& hash)
        {
            const auto matches = findAssetsByContentHash(hash);
            if (matches.empty()) {
                return std::nullopt;
            }
            return CatalogDuplicate { matches.front().photoId(), matches.front().id() };
        }

        // Transient catalog adapters may use the default no-op journal.
        virtual void beginManagedImport(const ManagedImportRecoveryRecord&) { }
        virtual void finishManagedImport(const PhotoId&) { }
        virtual void acknowledgeManagedImportRecovery(const PhotoId&) { }
        [[nodiscard]] virtual std::vector<ManagedImportRecoveryRecord> pendingManagedImports()
        {
            return { };
        }
        [[nodiscard]] virtual bool hasPendingManagedImports()
        {
            return !pendingManagedImports().empty();
        }
    };

} // namespace afterimage
