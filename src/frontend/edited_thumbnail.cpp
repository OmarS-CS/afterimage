#include "edited_thumbnail.hpp"
#include "application/library_session.hpp"
#include "core/file_hasher.hpp"
#include "core/preview_memory.hpp"
#include "managed_render.hpp"
#include "photo_preview.hpp"

#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>

namespace afterimage::frontend {
    namespace {
        bool usesGains(const EditRecipe& recipe) noexcept
        {
            return recipe.version == RecipeVersion::RenderedRgbWhiteBalance
                || recipe.version == RecipeVersion::MasterPointCurve;
        }

        bool usesNonIdentityCurve(const EditRecipe& recipe) noexcept
        {
            const auto& points = recipe.masterCurve.points();
            return recipe.version == RecipeVersion::MasterPointCurve
                && std::any_of(
                    points.begin(), points.end(), [](auto point) { return point.x != point.y; });
        }

        bool sameVariant(const std::optional<Variant>& lhs, const std::optional<Variant>& rhs)
        {
            return lhs && rhs
                ? lhs->key == rhs->key && lhs->source == rhs->source && lhs->recipe == rhs->recipe
                : !lhs && !rhs;
        }

        std::optional<Variant> defaultVariant(const LibrarySession& session, const PhotoId& photo)
        {
            const auto variants = session.variantsForPhoto(photo);
            const auto found = std::find_if(variants.begin(), variants.end(),
                [](const Variant& variant) { return variant.isDefault(); });
            return found == variants.end() ? std::nullopt : std::optional<Variant>(*found);
        }

        auto sourceStamps(const std::vector<Asset>& assets)
        {
            std::vector<std::pair<AssetId, ThumbnailSourceStamp>> result;
            result.reserve(assets.size());
            for (const auto& asset : assets)
                result.emplace_back(asset.id(), stampThumbnailSource(asset.path()));
            return result;
        }

        bool interrupted() { return QThread::currentThread()->isInterruptionRequested(); }

        FileHash hashText(const std::string& value)
        {
            return hashBytes(value.data(), value.size());
        }
    }

    bool hasEffectiveEdit(const EditRecipe& recipe) noexcept
    {
        return recipe.crop || recipe.rotation != UserRotation::Identity || recipe.straightening.centidegrees() != 0 || recipe.exposure.tenths() != 0
            || (usesGains(recipe) && !(recipe.whiteBalance == RenderedRgbGains { }))
            || usesNonIdentityCurve(recipe) || !recipe.highlightsShadows.neutral()
            || !recipe.saturationVibrance.neutral() || recipe.negative.has_value()
            || !recipe.noiseReduction.neutral() || !recipe.sharpening.neutral();
    }

    FileHash thumbnailRecipeFingerprint(const EditRecipe& recipe)
    {
        auto serialized = std::string("recipe:1:")
            + std::to_string(static_cast<int>(recipe.version)) + ":"
            + std::to_string(recipe.exposure.tenths());
        if (usesGains(recipe)) {
            serialized += ":" + std::to_string(recipe.whiteBalance.red()) + ":"
                + std::to_string(recipe.whiteBalance.green()) + ":"
                + std::to_string(recipe.whiteBalance.blue());
        }
        if (recipe.version == RecipeVersion::MasterPointCurve) {
            serialized += ":";
            serialized += usesNonIdentityCurve(recipe) ? recipe.masterCurve.toText()
                                                       : std::string(MasterToneCurve::identityText);
        }
        if (recipe.crop)
            serialized += ":crop:" + recipe.crop->toText();
        if (recipe.rotation != UserRotation::Identity)
            serialized += ":rotation:1:" + std::to_string(static_cast<int>(recipe.rotation));
        if (recipe.straightening.centidegrees())
            serialized += ":straightening:1:" + std::to_string(recipe.straightening.centidegrees());
        if (!recipe.highlightsShadows.neutral())
            serialized += ":highlights-shadows:1:" + std::to_string(recipe.highlightsShadows.highlights())
                + ":" + std::to_string(recipe.highlightsShadows.shadows());
        if (!recipe.saturationVibrance.neutral())
            serialized += ":saturation-vibrance:1:" + std::to_string(recipe.saturationVibrance.saturation())
                + ":" + std::to_string(recipe.saturationVibrance.vibrance());
        if (recipe.negative)
            serialized += ":film-negative:" + recipe.negative->toText();
        if (!recipe.noiseReduction.neutral())
            serialized += ":noise-reduction:" + std::to_string(NoiseReduction::semanticVersion)
                + ":" + std::to_string(recipe.noiseReduction.luminance())
                + ":" + std::to_string(recipe.noiseReduction.chrominance())
                + ":" + std::to_string(recipe.noiseReduction.radius());
        if (!recipe.sharpening.neutral())
            serialized += ":sharpening:" + std::to_string(Sharpening::semanticVersion)
                + ":" + std::to_string(recipe.sharpening.amount())
                + ":" + std::to_string(recipe.sharpening.radiusTenths())
                + ":" + std::to_string(recipe.sharpening.thresholdThousandths());
        return hashText(serialized);
    }

    FileHash editedThumbnailKey(
        const Variant& variant, const SourceRevision& source, const EditedThumbnailSpec& spec)
    {
        return hashText("edited-thumbnail:" + variant.key.photoId.toString() + ":"
            + variant.key.id.toString() + ":" + source.asset.toString() + ":"
            + source.contentHash.toHex() + ":" + std::to_string(static_cast<int>(source.decoder))
            + ":" + std::to_string(static_cast<int>(source.interpretation.version)) + ":"
            + std::to_string(static_cast<int>(source.interpretation.mode)) + ":"
            + std::to_string(static_cast<int>(source.interpretation.encodedColor)) + ":"
            + thumbnailRecipeFingerprint(variant.recipe).toHex() + ":" + std::to_string(spec.edge)
            + ":" + std::to_string(spec.renderVersion) + ":" + std::to_string(spec.colorVersion)
            + ":" + spec.outputProfile.toHex());
    }

    ThumbnailCache defaultEditedThumbnailCache()
    {
        const auto cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        return ThumbnailCache(cache.isEmpty()
                ? QString { }
                : QDir(cache).filePath(QStringLiteral("library-edited-thumbnails")),
            editedThumbnailBudget);
    }

    bool ThumbnailSourceStamp::operator==(const ThumbnailSourceStamp& other) const
    {
        return resolvedPath == other.resolvedPath && fingerprint == other.fingerprint;
    }

    ThumbnailSourceStamp stampThumbnailSource(const std::filesystem::path& path)
    {
        if (const auto fingerprint = readMoveSourceState(path))
            return { path, fingerprint };
        // A catalog path may refer to a JPEG through a symlink.
        std::error_code error;
        auto resolved = std::filesystem::canonical(path, error);
        if (!error && resolved != path) {
            auto fingerprint = readMoveSourceState(resolved);
            return { std::move(resolved), fingerprint };
        }
        return { path, std::nullopt };
    }

    EditedThumbnailObservation loadEditedThumbnail(const std::filesystem::path& catalog,
        const PhotoId& photo, const QString& nameSpace, const ThumbnailCache& cache,
        const EditedThumbnailObservation* previous, const std::function<void()>& sourceChanged,
        bool measure)
    {
        EditedThumbnailObservation result;
        try {
            auto session = LibrarySession::open(catalog, false);
            result.variant = defaultVariant(*session, photo);
            if (!result.variant || !hasEffectiveEdit(result.variant->recipe))
                return result;
            const auto assets = session->assetsForPhoto(photo);
            result.stamps = sourceStamps(assets);
            if (previous && sameVariant(result.variant, previous->variant)
                && result.stamps == previous->stamps
                && (previous->outcome == EditedThumbnailOutcome::Failed
                    || !previous->image.isNull())) {
                result = *previous;
                if (!result.image.isNull()) {
                    result.outcome = EditedThumbnailOutcome::Memory;
                    if (result.key)
                        cache.touch(nameSpace, *result.key);
                }
                return result;
            }
            if (previous && !previous->image.isNull() && sourceChanged)
                sourceChanged();

            EditedThumbnailSpec spec { sourceThumbnailEdge, 1, 1,
                imaging::canonicalSrgbFingerprint() };
            const auto& variant = *result.variant;
            QElapsedTimer timer;
            timer.start();
            const auto probe = [&](const Asset& asset, PhotoFileType decoder) {
                    memory::EssentialWork lookup({ 32 * memory::MiB, 32 * memory::MiB });
                    if (interrupted() || nameSpace.isEmpty())
                        return false;
                    const auto stamp = stampThumbnailSource(asset.path());
                    const auto limit = classifyPhotoFile(asset.path()) == PhotoFileType::Raw
                        ? imaging::maxRawFileBytes
                        : static_cast<std::uint64_t>(maxEncodedJpegBytes);
                    if (!stamp.fingerprint || stamp.fingerprint->size > limit)
                        return false;
                    std::vector<char> unused;
                    std::optional<FileHash> digest;
                    try {
                        digest = Sha256FileHasher { }.hashFileWithPrefix(
                            stamp.resolvedPath, 0, unused, interrupted);
                    }
                    catch (const std::exception&) {
                        return false;
                    }
                    if (!digest || (variant.recipe.crop
                            && !variant.recipe.crop->matchesSource(asset.id(), *digest, variant.source)))
                        return false;
                    const auto key = editedThumbnailKey(
                        variant, { asset.id(), *digest, decoder, variant.source }, spec);
                    result.image = cache.load(nameSpace, key, spec.edge);
                    if (result.image.isNull())
                        return false;
                    result.key = key;
                    result.outcome = EditedThumbnailOutcome::Disk;
                    return true;
                };
            // loadPhoto probes before each eligible development. Only a miss
            // can require the full native source. Keep that gate through render.
            std::optional<memory::EssentialWork> development;
            const auto source = readThumbnailSource(
                assets, variant, [&](const Asset& asset, PhotoFileType decoder) {
                    if (probe(asset, decoder))
                        return true;
                    if (!development)
                        development.emplace();
                    return false;
                });
            result.decodeNs = timer.nsecsElapsed();
            timer.restart();
            const auto observed = source.source
                && std::any_of(result.stamps.begin(), result.stamps.end(), [&](const auto& stamp) {
                    return stamp.first == source.source->asset && stamp.second.fingerprint.has_value();
                });
            if (observed && result.image.isNull()) {
                result.image = renderEditedThumbnail(
                    source, spec.edge, measure ? &result.areaAndOutputNs : nullptr);
                result.renderNs = timer.nsecsElapsed();
                if (!result.image.isNull()) {
                    result.image.setColorSpace({ });
                    result.image.setColorSpace(sourceThumbnailColorSpace());
                    result.key = editedThumbnailKey(variant, *source.source, spec);
                    result.outcome = EditedThumbnailOutcome::Rendered;
                }
            }
            const auto currentAssets = session->assetsForPhoto(photo);
            if (interrupted() || !sameVariant(result.variant, defaultVariant(*session, photo))
                || currentAssets.size() != assets.size()
                || !std::equal(assets.begin(), assets.end(), currentAssets.begin(),
                    [](const Asset& a, const Asset& b) {
                        return a.id() == b.id() && a.path() == b.path() && a.role() == b.role();
                    })
                || sourceStamps(currentAssets) != result.stamps) {
                result.image = { };
                result.outcome = EditedThumbnailOutcome::Stale;
                return result;
            }
            if (result.image.isNull()) {
                result.outcome = EditedThumbnailOutcome::Failed;
                qWarning() << "Could not render edited Library thumbnail for"
                           << QString::fromStdString(photo.toString()) << "RAW status"
                           << (source.rawStatus ? static_cast<int>(*source.rawStatus) : -1)
                           << "source status" << static_cast<int>(source.status);
            }
            else if (result.outcome == EditedThumbnailOutcome::Rendered) {
                QElapsedTimer publication;
                publication.start();
                try {
                    cache.store(nameSpace, *result.key, spec.edge, result.image);
                }
                catch (const std::exception& error) {
                    qWarning() << "Could not store edited Library thumbnail:" << error.what();
                }
                result.publishNs = publication.nsecsElapsed();
            }
            result.finishNs = timer.nsecsElapsed();
        }
        catch (const std::exception& error) {
            qWarning() << "Edited Library thumbnail unavailable:" << error.what();
            result.image = { };
            result.outcome = EditedThumbnailOutcome::Failed;
        }
        return result;
    }
}
