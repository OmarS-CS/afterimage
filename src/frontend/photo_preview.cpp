#include "photo_preview.hpp"
#include "native_region.hpp"
#include "thumbnail_cache.hpp"

#include <QElapsedTimer>
#include "photo_edit.hpp"
#include "managed_render.hpp"
#include "monitor_profile_provider.hpp"
#include "qt_path.hpp"
#include "core/file_hasher.hpp"
#include "imaging/jpeg_icc.hpp"

#include <QBuffer>
#include <QFile>
#include <QGuiApplication>
#include <QImageIOHandler>
#include <QImageReader>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QRgba64>
#include <QScreen>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <memory>
#include <utility>

namespace afterimage::frontend {

    namespace {
        constexpr int maxPreviewEdge = 1024;

        void renderPreview(PhotoPreviewResult& result, bool measureHistogram = true)
        {
            imaging::RgbHistogram histogram;
            if (result.proxy) {
                result.image = result.raster;
                return;
            }
            result.incompatibleNegative = result.recipe.negative && !result.negativeMatches();
            if (result.incompatibleNegative) return;
            if (result.tonalDraft) {
                auto draft = renderTonalDraft(result);
                result.image = std::move(draft.image);
                result.canonical = std::move(draft.canonical);
                return;
            }
            result.incompatibleCrop = result.recipe.crop && result.hasRaster() && !result.cropMatches();
            if (result.incompatibleCrop)
                return;
            result.incompatibleStraightening = result.hasRaster() && result.recipe.straightening.centidegrees()
                && result.compositionSize().isEmpty();
            if (result.incompatibleStraightening) return;
            if ((!result.recipe.noiseReduction.neutral() || !result.recipe.sharpening.neutral())
                && !result.hasManagedRgb()) return;
            if (result.hasManagedRgb()) {
                static const imaging::ProfileInput noProfile;
                auto renderRecipe = result.recipe;
                if (result.straightenPreparation) {
                    renderRecipe.sharpening = Sharpening {};
                    renderRecipe.noiseReduction = NoiseReduction {};
                }
                auto managed = renderManagedPhoto(result.raster,
                    result.embeddedProfile ? *result.embeddedProfile : noProfile,
                    result.rawRaster.get(), renderRecipe, result.straightenPreparation ? 768 : maxPreviewEdge, true,
                    outputVersion(result.interpretation), measureHistogram && !result.cropDraft && !result.straightenPreparation);
                result.image = std::move(managed.image);
                result.canonical = std::move(managed.canonical);
                if (result.source) {
                    result.source->inputProfile = std::move(managed.input);
                }
                if (result.recipe.negative && result.source && result.recipe.negative->profileIdentity()
                        != negativeProfileKey(result.source->inputProfile,bool(result.rawRaster))) {
                    result.incompatibleNegative = true;
                    result.image = {};
                    result.canonical.reset();
                    return;
                }
                histogram = managed.histogram;
            }
            else if (result.recipe.straightening.centidegrees()) {
                auto managed = renderStraightenedCompatibilityPhoto(result.raster, result.linearInput,
                    result.recipe, maxPreviewEdge, true, measureHistogram && !result.cropDraft);
                result.image = std::move(managed.image);
                result.canonical = std::move(managed.canonical);
                histogram = managed.histogram;
            }
            else {
                result.image
                    = renderPhoto(result.raster, result.linearInput, result.recipe,
                        !measureHistogram || result.cropDraft || result.straightenPreparation ? nullptr : &histogram);
                if (result.fullGeometry
                    && std::max(result.image.width(), result.image.height()) > maxPreviewEdge) {
                    auto size = result.image.size().scaled(maxPreviewEdge, maxPreviewEdge, Qt::KeepAspectRatio);
                    result.image = result.image.scaled(size.expandedTo({ 1, 1 }),
                        Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                }
                if (result.straightenPreparation && !result.image.isNull()) {
                    auto reduced = renderManagedPhoto(result.image, {}, nullptr, {}, 768, true,
                        imaging::OutputTransformVersion::IccV1, false);
                    result.canonical = std::move(reduced.canonical);
                }
            }
            result.histogram = result.image.isNull() ? imaging::RgbHistogram {} : histogram;
        }

        constexpr int maxSourceEdge = 16'384;
        constexpr qint64 maxSourcePixels = 32'000'000;

        PreviewFileState probePath(const std::filesystem::path& path)
        {
            std::error_code error;
            const auto status = std::filesystem::status(path, error);
            if (status.type() == std::filesystem::file_type::not_found) {
                return PreviewFileState::Missing;
            }
            return !error && std::filesystem::is_regular_file(status)
                ? PreviewFileState::Available
                : PreviewFileState::Unavailable;
        }

        bool interrupted() { return QThread::currentThread()->isInterruptionRequested(); }

    } // namespace

    bool isJpegPreviewCandidate(
        PhotoFileType primaryType, AssetRole role, const std::filesystem::path& path)
    {
        return (primaryType == PhotoFileType::Jpeg && role == AssetRole::Primary)
            || (primaryType == PhotoFileType::Raw && role == AssetRole::Companion
                && classifyPhotoFile(path) == PhotoFileType::Jpeg);
    }

    namespace {
        QImage decodeJpegBytes(const QByteArray& encoded, int maxEdge, PreviewStatus& status,
            imaging::ProfileInput* profile = nullptr, bool* nativeSize = nullptr)
        {
            status = PreviewStatus::Unreadable;
            if (encoded.size() > maxEncodedJpegBytes) {
                status = PreviewStatus::TooLarge;
                return {};
            }
            imaging::JpegColorMetadata metadata;
            QByteArray pixelStream = encoded;
            if (profile) {
                metadata = imaging::inspectJpegColor(encoded.constData(), encoded.size());
                if (!metadata.iccSegments.empty()) {
                    // The JPEG plugin receives only the pixel stream and other metadata.
                    // LittleCMS owns validation and interpretation of source ICC bytes.
                    pixelStream.clear();
                    pixelStream.reserve(encoded.size());
                    std::size_t pos = 0;
                    for (const auto& span : metadata.iccSegments) {
                        pixelStream.append(
                            encoded.constData() + pos, static_cast<int>(span.first - pos));
                        pos = span.second;
                    }
                    pixelStream.append(
                        encoded.constData() + pos, encoded.size() - static_cast<int>(pos));
                }
            }
            QBuffer buffer;
            buffer.setData(pixelStream);
            buffer.open(QIODevice::ReadOnly);
            QImageReader reader { &buffer, "jpeg" };
            reader.setAutoDetectImageFormat(false);
            reader.setAutoTransform(true);
            const auto source = reader.size();
            if (!source.isValid() || source.isEmpty()) {
                return {};
            }
            if (source.width() > maxSourceEdge || source.height() > maxSourceEdge
                || static_cast<qint64>(source.width()) * source.height() > maxSourcePixels) {
                status = PreviewStatus::TooLarge;
                return {};
            }
            if (source.width() > maxEdge || source.height() > maxEdge) {
                if (!reader.supportsOption(QImageIOHandler::ScaledSize)) {
                    return {};
                }
                const auto scaled = source.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio);
                reader.setScaledSize({ std::max(1, scaled.width()), std::max(1, scaled.height()) });
            }
            auto image = interrupted() ? QImage {} : reader.read();
            if (nativeSize)
                *nativeSize = !image.isNull() && source.width() <= maxEdge && source.height() <= maxEdge;
            if (image.width() > maxEdge || image.height() > maxEdge) {
                return {};
            }
            if (profile && !image.isNull()) {
                if (metadata.components != 3) {
                    metadata.profile.bytes.clear();
                }
                *profile = std::move(metadata.profile);
            }
            return image;
        }

        QImage decodeJpeg(const std::filesystem::path& path, int maxEdge, PreviewStatus& status,
            std::optional<FileHash>* contentHash, imaging::ProfileInput* profile = nullptr,
            SourceThumbnailTiming* timing = nullptr, bool* nativeSize = nullptr)
        {
            QElapsedTimer timer;
            if (timing)
                timer.start();
            QFile file { displayPath(path) };
            status = PreviewStatus::Unreadable;
            if (!file.open(QIODevice::ReadOnly)) {
                return {};
            }
            if (file.size() > maxEncodedJpegBytes) {
                status = PreviewStatus::TooLarge;
                return {};
            }
            const auto encoded = file.read(maxEncodedJpegBytes + 1);
            if (file.error() != QFileDevice::NoError || interrupted()) {
                return {};
            }
            file.close();
            if (timing) {
                timing->jpegReadNs += timer.nsecsElapsed();
                timer.start();
            }
            auto image = decodeJpegBytes(encoded, maxEdge, status, profile, nativeSize);
            if (timing) {
                timing->decodeNs += timer.nsecsElapsed();
                timer.start();
            }
            if (contentHash && !image.isNull()) {
                *contentHash
                    = hashBytes(encoded.constData(), static_cast<std::size_t>(encoded.size()));
            }
            if (timing)
                timing->hashReadNs += timer.nsecsElapsed();
            return image;
        }

        void recordEncodedProfile(PhotoPreviewResult& result, imaging::ProfileInput profile)
        {
            result.embeddedProfile = std::make_shared<imaging::ProfileInput>(std::move(profile));
            if (result.source) {
                result.source->inputProfile
                    = imaging::sourceColorConversion(*result.embeddedProfile).identity;
            }
        }

        bool isRawCompanion(const Asset& asset)
        {
            const auto type = classifyPhotoFile(asset.path());
            return asset.role() == AssetRole::Companion
                && (type == PhotoFileType::Jpeg || type == PhotoFileType::Thumbnail);
        }

        void loadNativeSource(const std::vector<Asset>& assets, const Asset& primary,
            PhotoPreviewResult& result, int maxEdge,
            const std::function<void(const PhotoPreviewResult&)>& publish,
            const SourceCacheProbe& cached)
        {
            const auto mode = result.interpretation.mode;
            const auto found = std::find_if(assets.begin(), assets.end(), isRawCompanion);
            result.companionAvailable = found != assets.end();
            const auto readCompanion = [&](PhotoPreviewResult& destination, bool authoritative) {
                for (auto it = found; it != assets.end() && !interrupted(); ++it) {
                    if (!isRawCompanion(*it)) continue;
                    if (authoritative && cached && cached(*it, PhotoFileType::Jpeg))
                        return;
                    std::optional<FileHash> hash;
                    imaging::ProfileInput profile;
                    const bool manage = authoritative && result.interpretation.managesEncodedRgb();
                    destination.raster = decodeJpeg(it->path(), manage ? maxSourceEdge : maxEdge,
                        destination.status, authoritative ? &hash : nullptr,
                        manage ? &profile : nullptr, nullptr, &destination.decodedAtNativeSize);
                    if (!destination.raster.isNull()) {
                        if (hash) {
                            destination.source.emplace(SourceRevision { it->id(), *hash,
                                PhotoFileType::Jpeg, result.interpretation });
                        }
                        if (manage) {
                            recordEncodedProfile(destination, std::move(profile));
                        }
                        return;
                    }
                }
            };

            if (mode == RawSourceMode::Companion) {
                readCompanion(result, true);
                return;
            }
            if (publish && mode == RawSourceMode::Canonical && result.companionAvailable) {
                auto proxy = result;
                readCompanion(proxy, false);
                if (!proxy.raster.isNull()) {
                    proxy.proxy = RawSourceMode::Companion;
                    publish(proxy);
                }
                else {
                    result.companionAvailable = false;
                }
            }

            const auto readEmbedded = [&] {
                auto embedded = imaging::processRawSource(primary.path(),
                    imaging::RawSourceRequest::Embedded, interrupted);
                if (embedded.metadata) {
                    result.rawMetadata = embedded.metadata->camera;
                }
                if (embedded.contentHash && !embedded.embeddedJpeg.empty()) {
                    imaging::ProfileInput profile;
                    const bool manage = mode == RawSourceMode::Embedded
                        && result.interpretation.managesEncodedRgb();
                    auto bitmap = decodeJpegBytes(
                        QByteArray::fromRawData(
                            reinterpret_cast<const char*>(embedded.embeddedJpeg.data()),
                            static_cast<int>(embedded.embeddedJpeg.size())),
                        manage ? maxSourceEdge : maxEdge, result.status,
                        manage ? &profile : nullptr, &result.decodedAtNativeSize);
                    result.embeddedAvailable = !bitmap.isNull();
                    if (result.embeddedAvailable && mode == RawSourceMode::Embedded) {
                        result.raster = std::move(bitmap);
                        result.source.emplace(SourceRevision { primary.id(), *embedded.contentHash,
                            PhotoFileType::Jpeg, result.interpretation });
                        if (manage) {
                            recordEncodedProfile(result, std::move(profile));
                        }
                    }
                    else if (result.embeddedAvailable && publish && !result.rawStatus) {
                        auto proxy = result;
                        proxy.raster = std::move(bitmap);
                        proxy.proxy = RawSourceMode::Embedded;
                        publish(proxy);
                    }
                }
                if (mode == RawSourceMode::Embedded && result.raster.isNull()) {
                    result.rawStatus = embedded.status == imaging::RawStatus::Ready
                        ? imaging::RawStatus::Unreadable : embedded.status;
                }
            };
            if (mode == RawSourceMode::Embedded) {
                if (cached && cached(primary, PhotoFileType::Jpeg))
                    return;
                readEmbedded();
                return;
            }
            if (publish && !result.companionAvailable && !interrupted()) {
                readEmbedded();
            }

            if (cached && cached(primary, PhotoFileType::Raw))
                return;
            auto raw = imaging::processRawSource(primary.path(), imaging::RawSourceRequest::Native,
                interrupted);
            result.rawStatus = raw.status;
            if (raw.metadata) {
                result.rawMetadata = raw.metadata->camera;
                if (publish && result.companionAvailable && !raw.metadata->previews.empty()
                    && raw.status != imaging::RawStatus::Ready
                    && raw.status != imaging::RawStatus::Cancelled) {
                    readEmbedded();
                }
            }
            if (raw.image && raw.contentHash) {
                result.rawRaster = std::make_shared<imaging::RawLinearImage>(std::move(*raw.image));
                result.source.emplace(SourceRevision { primary.id(), *raw.contentHash,
                    PhotoFileType::Raw, result.interpretation });
            }
        }
    } // namespace

    QImage readBoundedJpeg(const std::filesystem::path& path, int maxEdge, PreviewStatus& status,
        std::optional<FileHash>* hash, imaging::ProfileInput* profile, SourceThumbnailTiming* timing)
    {
        return decodeJpeg(path, maxEdge, status, hash, profile, timing);
    }

    QImage decodeBoundedJpeg(const QByteArray& encoded, int maxEdge, imaging::ProfileInput& profile)
    {
        PreviewStatus status { };
        return decodeJpegBytes(encoded, maxEdge, status, &profile);
    }

    QImage readEmbeddedRawThumbnail(const std::filesystem::path& path, int maxEdge,
        std::optional<FileHash>* hash, imaging::ProfileInput* profile)
    {
        const auto result = imaging::processRawSource(path, imaging::RawSourceRequest::Thumbnail,
            interrupted);
        if (result.embeddedJpeg.empty()) {
            return {};
        }
        PreviewStatus status {};
        if (hash) {
            *hash = result.contentHash;
        }
        return decodeJpegBytes(
            QByteArray::fromRawData(reinterpret_cast<const char*>(result.embeddedJpeg.data()),
                static_cast<int>(result.embeddedJpeg.size())),
            maxEdge, status, profile);
    }

    namespace {
        QImage toPhotoImage(const imaging::RawBitmap& bitmap, int maxEdge)
        {
            QImage image;
            if (bitmap.linearRgb.empty()) {
                image = QImage { bitmap.rgb.data(), bitmap.width, bitmap.height,
                    bitmap.bytesPerLine, QImage::Format_RGB888 };
            }
            else {
                image = QImage { bitmap.width, bitmap.height, QImage::Format_RGBX64 };
                if (image.isNull()) {
                    return {};
                }
                for (int y = 0; y < bitmap.height && !interrupted(); ++y) {
                    const auto* input = bitmap.linearRgb.data()
                        + static_cast<std::size_t>(y) * bitmap.bytesPerLine / sizeof(std::uint16_t);
                    auto* row = reinterpret_cast<QRgba64*>(image.scanLine(y));
                    for (int x = 0; x < bitmap.width; ++x, input += 3) {
                        row[x] = QRgba64::fromRgba64(input[0], input[1], input[2], 65535);
                    }
                }
                if (interrupted()) {
                    return {};
                }
            }
            if (image.width() <= maxEdge && image.height() <= maxEdge) {
                return bitmap.linearRgb.empty() ? image.copy() : image;
            }
            const auto scaled = image.size().scaled(maxEdge, maxEdge, Qt::KeepAspectRatio);
            auto result = image.scaled(std::max(1, scaled.width()), std::max(1, scaled.height()),
                Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            return bitmap.linearRgb.empty() ? result
                                            : result.convertToFormat(QImage::Format_RGBX64);
        }

        void loadPhoto(const std::vector<Asset>& assets, PhotoPreviewResult& result, int maxEdge,
            const std::function<void(const PhotoPreviewResult&)>& publish,
            const SourceCacheProbe& cached = { })
        {
            result.files.reserve(assets.size());
            for (const auto& asset : assets) {
                if (interrupted()) {
                    return;
                }
                result.files.push_back(probePath(asset.path()));
            }
            const auto primary = std::find_if(assets.begin(), assets.end(),
                [](const Asset& asset) { return asset.role() == AssetRole::Primary; });
            if (primary == assets.end()) {
                return;
            }
            const auto type = classifyPhotoFile(primary->path());
            if (type == PhotoFileType::Raw
                && result.interpretation.version == SourceInterpretationVersion::RawNativeV1) {
                loadNativeSource(assets, *primary, result, maxEdge, publish, cached);
                return;
            }
            for (std::size_t i = 0; i < assets.size() && !interrupted(); ++i) {
                const auto& candidate = assets[i];
                if ((candidate.role() == AssetRole::Primary && &candidate != &*primary)
                    || !isJpegPreviewCandidate(type, candidate.role(), candidate.path())) {
                    continue;
                }
                if (result.files[i] != PreviewFileState::Available) {
                    if (result.status == PreviewStatus::NoJpeg) {
                        result.status = PreviewStatus::Unavailable;
                    }
                    continue;
                }
                if (cached && cached(candidate, PhotoFileType::Jpeg))
                    return;
                std::optional<FileHash> hash;
                const bool manage = result.interpretation.managesEncodedRgb();
                imaging::ProfileInput profile;
                result.raster = decodeJpeg(candidate.path(), manage ? maxSourceEdge : maxEdge,
                    result.status, &hash, manage ? &profile : nullptr, nullptr,
                    &result.decodedAtNativeSize);
                if (hash) {
                    result.source.emplace(
                        SourceRevision { candidate.id(), *hash, PhotoFileType::Jpeg,
                            result.interpretation });
                    if (manage) {
                        recordEncodedProfile(result, std::move(profile));
                    }
                    break;
                }
            }
            if (type != PhotoFileType::Raw || interrupted()) {
                return;
            }
            const bool hasJpeg = !result.raster.isNull();
            // Export needs only the source raster. A preview may also inspect the RAW metadata.
            if (hasJpeg && !publish) {
                return;
            }
            const auto primaryIndex = static_cast<std::size_t>(primary - assets.begin());
            if (result.files[primaryIndex] != PreviewFileState::Available) {
                if (!hasJpeg) {
                    result.rawStatus = imaging::RawStatus::Unavailable;
                }
                return;
            }
            if (hasJpeg) {
                // Show the companion before reading the RAW for metadata.
                publish(result);
            }
            if (cached && cached(*primary, PhotoFileType::Raw))
                return;
            auto raw = imaging::inspectRaw(primary->path(),
                hasJpeg ? imaging::RawRequest::Metadata : imaging::RawRequest::Preview, interrupted,
                result.interpretation.version == SourceInterpretationVersion::LegacyEightBit
                    ? imaging::RawRendition::Legacy : imaging::RawRendition::LinearRgb);
            result.rawMetadata = std::move(raw.metadata);
            if (!hasJpeg) {
                result.rawStatus = raw.status;
                if (raw.image) {
                    result.linearInput = !raw.image->linearRgb.empty();
                    result.raster = toPhotoImage(*raw.image, maxEdge);
                    result.decodedAtNativeSize = !result.raster.isNull()
                        && raw.image->width <= maxEdge && raw.image->height <= maxEdge;
                    if (!result.raster.isNull() && raw.contentHash) {
                        result.source.emplace(
                            SourceRevision { primary->id(), *raw.contentHash, PhotoFileType::Raw,
                                result.interpretation });
                    }
                }
                if (raw.status == imaging::RawStatus::Ready && result.raster.isNull()) {
                    result.rawStatus = imaging::RawStatus::Unreadable;
                }
            }
        }
    } // namespace

    PhotoPreviewResult readPhotoForExport(const std::vector<Asset>& assets, EditRecipe recipe,
        SourceInterpretation interpretation)
    {
        PhotoPreviewResult source;
        source.recipe = recipe;
        source.interpretation = interpretation;
        loadPhoto(assets, source, maxSourceEdge, { });
        return source;
    }

    PhotoPreviewResult readThumbnailSource(
        const std::vector<Asset>& assets, const Variant& variant, const SourceCacheProbe& cached)
    {
        PhotoPreviewResult result;
        result.recipe = variant.recipe;
        result.interpretation = variant.source;
        loadPhoto(assets, result, maxSourceEdge, { }, cached);
        return result;
    }

    PhotoPreviewLoader::PhotoPreviewLoader(Completion completion, QObject* parent)
        : QObject { parent }, completion_ { std::move(completion) }
    {
        setObjectName(QStringLiteral("photoPreviewLoader"));
    }

    PhotoPreviewLoader::~PhotoPreviewLoader()
    {
        clear();
        if (active_) {
            active_->wait();
        }
    }

    void PhotoPreviewLoader::request(std::vector<Asset> assets, const Variant& variant, bool cropDraft,
        bool straightenPreparation)
    {
        clear();
        pending_.emplace(Request { std::move(assets), {} });
        pending_->decoded.variant = variant.key;
        pending_->decoded.recipe = variant.recipe;
        pending_->decoded.interpretation = variant.source;
        pending_->decoded.cropDraft = cropDraft;
        pending_->decoded.straightenPreparation = straightenPreparation;
        pending_->decoded.fullGeometry = variant.source.managesEncodedRgb()
            || cropDraft || straightenPreparation || variant.recipe.crop.has_value()
            || variant.recipe.straightening.centidegrees() || !variant.recipe.highlightsShadows.neutral()
            || !variant.recipe.saturationVibrance.neutral() || !variant.recipe.sharpening.neutral()
            || !variant.recipe.noiseReduction.neutral();
        startPending();
    }

    void PhotoPreviewLoader::render(PhotoPreviewResult decoded, EditRecipe recipe, bool cropDraft,
        bool straightenPreparation, bool tonalDraft)
    {
        clear();
        decoded.recipe = recipe;
        decoded.cropDraft = cropDraft;
        decoded.straightenPreparation = straightenPreparation;
        decoded.tonalDraft = tonalDraft;
        decoded.image = {};
        decoded.canonical.reset();
        pending_.emplace(Request { {}, std::move(decoded) });
        startPending();
    }

    void PhotoPreviewLoader::clear()
    {
        pending_.reset();
        if (active_) {
            discardActive_ = true;
            active_->requestInterruption();
        }
    }

    void PhotoPreviewLoader::startPending()
    {
        if (active_ || !pending_) {
            return;
        }
        if (!pending_->assets.empty())
            ++sourceLoadCount_;
        const auto result = std::make_shared<PhotoPreviewResult>(std::move(pending_->decoded));
        auto* worker = QThread::create([this, assets = std::move(pending_->assets), result] {
            try {
                const bool bounded = assets.empty() && result->interpretation.managesEncodedRgb();
                // Allow another 40 MiB for the worst guided + sharpening row
                // chain (under 38 MiB at the admitted 16,384-pixel edge).
                const auto reserve = (result->recipe.noiseReduction.neutral() ? 256 : 296) * memory::MiB;
                memory::EssentialWork essential(bounded ? memory::Reservations {reserve, reserve}
                                                        : memory::Reservations {});
                auto* source = QThread::currentThread();
                if (!assets.empty()) {
                    loadPhoto(assets, *result,
                        result->fullGeometry && !result->interpretation.managesEncodedRgb()
                            ? maxSourceEdge : maxPreviewEdge,
                        [this, source](PhotoPreviewResult partial) {
                            partial.complete = false;
                            renderPreview(partial);
                            QMetaObject::invokeMethod(
                                this,
                                [this, source, partial = std::move(partial)]() mutable {
                                    if (active_ == source && !discardActive_) {
                                        completion_(std::move(partial));
                                    }
                                },
                                Qt::QueuedConnection);
                        });
                }
                renderPreview(*result);
            }
            catch (const std::exception&) {
                result->status = PreviewStatus::Unreadable;
                result->image = {};
                result->histogram = {};
            }
        });
        pending_.reset();
        discardActive_ = false;
        active_ = worker;
        worker->setParent(this);
        connect(worker, &QThread::finished, this, [this, worker, result] {
            worker->wait();
            active_ = nullptr;
            worker->deleteLater();
            if (!discardActive_) {
                completion_(std::move(*result));
            }
            startPending();
        });
        worker->start();
    }

    struct PhotoPreviewView::DisplayState final {
        std::unique_ptr<MonitorProfileProvider> provider { systemMonitorProfiles() };
        QImage srgb;
        std::shared_ptr<const WorkingPreview> working;
        std::optional<imaging::InputProfileIdentity> input;
        bool queried { false };
        bool associated { false };
        std::optional<FileHash> candidate;
        std::optional<imaging::MonitorColorConversion> conversion;
        std::optional<imaging::IccTransform> legacyConversion;
        std::optional<FileHash> effectiveDestination;
        std::shared_ptr<const PhotoPreviewResult> inspectionSource;
        std::shared_ptr<const imaging::ProfileInput> monitor;
        std::function<void()> navigationChanged;
        QPointF centre { .5, .5 };
        struct DraftNavigation { QSize size; QPointF centre; bool zoomed; };
        std::optional<DraftNavigation> draftNavigation;
        QPointF panStart;
        QPointF panCentre;
        bool zoomed {};
        bool panning {};
        QRect region;
        QRect failedRegion;
        QImage nativePixels;
        std::shared_ptr<const PhotoPreviewResult> beforeSource;
        QImage beforeSrgb;
        std::shared_ptr<const WorkingPreview> beforeWorking;
        QImage beforeImage;
        QImage beforeNative;
        bool beforeFailed {}, preparingBefore {};
        NativeMode mode {NativeMode::Adaptive};
        std::unique_ptr<NativeDelivery> delivery;
        NativeDelivery::Sample sample;
        NativeDelivery::Allocate allocate;
        quint64 epoch {};
        QRegion coverage[2];
        QRect requested;
        qreal scale {};
        bool held {}, progressive {}, nativeEdit {}, upstreamPending {};
        QThread* worker {};
        std::uint64_t generation {};
        unsigned regionRenders {};
    };

    PhotoPreviewView::PhotoPreviewView(QWidget* parent)
        : QLabel { parent }, display_ { std::make_unique<DisplayState>() }
    {
        setAlignment(Qt::AlignCenter);
        setTextFormat(Qt::PlainText);
        setWordWrap(true);
        setFrameShape(QFrame::StyledPanel);
        setMinimumHeight(140);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
        auto* monitorCheck = new QTimer { this };
        monitorCheck->setInterval(1500);
        connect(monitorCheck, &QTimer::timeout, this, [this] {
            if (isVisible()) {
                refreshDisplayProfile();
            }
        });
        monitorCheck->start();
    }

    PhotoPreviewView::~PhotoPreviewView()
    {
        discardInspection(true);
    }

    void PhotoPreviewView::showPreview(QImage image, const QString& placeholder,
        std::shared_ptr<const WorkingPreview> canonical,
        std::optional<imaging::InputProfileIdentity> input)
    {
        endComparison();
        discardInspection(false);
        ++display_->epoch;
        display_->nativeEdit = false;
        if (display_->delivery) display_->delivery->cancel(true);
        display_->inspectionSource.reset();
        display_->draftNavigation.reset();
        resetNavigation();
        setPreviewPixels(std::move(image), placeholder, std::move(canonical), std::move(input));
    }

    void PhotoPreviewView::showPreview(const PhotoPreviewResult& result)
    {
        display_->upstreamPending = false;
        // A matching settled Fit render restores authority independently of
        // the in-progress viewport. Keep the exact current display and Before.
        const auto& previous = display_->inspectionSource;
        if (previous && result.complete && !result.proxy && !result.image.isNull()
            && previous->variant == result.variant && previous->source == result.source
            && previous->interpretation == result.interpretation && previous->recipe == result.recipe
            && previous->rawRaster == result.rawRaster && previous->raster.cacheKey() == result.raster.cacheKey()
            && result.cropMatches() && result.negativeMatches() && !result.cropDraft && !crop_) {
            display_->nativeEdit = false;
            setPreviewPixels(result.image, {}, result.canonical, result.source->inputProfile);
            return;
        }
        endComparison();
        const auto oldSize = compositionSize();
        discardInspection(false);
        ++display_->epoch;
        display_->nativeEdit = false;
        if (display_->delivery) display_->delivery->cancel(true);
        display_->inspectionSource.reset();
        if (result.complete && !result.proxy && result.source && !result.image.isNull()
            && (result.rawRaster || result.decodedAtNativeSize) && result.cropMatches() && result.negativeMatches()) {
            auto source = std::make_shared<PhotoPreviewResult>();
            source->raster = result.raster;
            source->rawRaster = result.rawRaster;
            source->embeddedProfile = result.embeddedProfile;
            source->recipe = result.recipe;
            source->source = result.source;
            source->interpretation = result.interpretation;
            source->linearInput = result.linearInput;
            source->variant = result.variant;
            source->decodedAtNativeSize = result.decodedAtNativeSize;
            display_->inspectionSource = std::move(source);
        }
        if (display_->draftNavigation && canInspect()
            && display_->draftNavigation->size == compositionSize()) {
            display_->zoomed = display_->draftNavigation->zoomed;
            display_->centre = display_->draftNavigation->centre;
        } else if (!canInspect() || oldSize != compositionSize()) {
            display_->zoomed = false;
            display_->centre = { .5, .5 };
        }
        display_->draftNavigation.reset();
        display_->panning = false;
        if (display_->navigationChanged)
            display_->navigationChanged();
        setPreviewPixels(result.image, {}, result.canonical,
            result.source ? result.source->inputProfile : std::nullopt);
    }

    void PhotoPreviewView::showTonalDraft(const PhotoPreviewResult& result)
    {
        endComparison();
        if (!display_->draftNavigation)
            display_->draftNavigation = DisplayState::DraftNavigation { compositionSize(),
                display_->centre, display_->zoomed };
        discardInspection(false);
        if (display_->delivery) display_->delivery->cancel(true);
        display_->inspectionSource.reset();
        display_->zoomed = false;
        display_->panning = false;
        if (display_->navigationChanged)
            display_->navigationChanged();
        setPreviewPixels(result.image, {}, result.canonical,
            result.source ? result.source->inputProfile : std::nullopt);
    }

    bool PhotoPreviewView::comparing() const noexcept { return bool(display_->beforeSource); }

    const QImage& PhotoPreviewView::comparisonBeforeImage() const noexcept { return display_->beforeImage; }

    bool PhotoPreviewView::beginComparison(const PhotoPreviewResult& result)
    {
        if (comparing() || crop_ || straighteningGuides_ || display_->draftNavigation
            || !result.complete || result.proxy || result.cropDraft || result.tonalDraft
            || result.straightenPreparation || !result.source || !result.hasRaster()
            || result.image.isNull() || !result.cropMatches() || !result.negativeMatches() || image_.isNull()
            || result.image.cacheKey() != display_->srgb.cacheKey())
            return false;
        auto before = std::make_shared<PhotoPreviewResult>(result);
        before->recipe = comparisonBaseline(result.recipe);
        before->image = {};
        before->canonical.reset();
        before->histogram = {};
        discardInspection(false);
        display_->beforeSource = std::move(before);
        if (display_->beforeSource->recipe == result.recipe) {
            display_->beforeSrgb = display_->srgb;
            display_->beforeWorking = display_->working;
            display_->beforeImage = image_;
        }
        setAccessibleName(tr("Before (same framing) and After comparison"));
        update();
        return true;
    }

    void PhotoPreviewView::endComparison()
    {
        if (!comparing()) return;
        discardInspection(false);
        display_->beforeSource.reset();
        display_->beforeSrgb = {};
        display_->beforeWorking.reset();
        display_->beforeImage = {};
        display_->beforeFailed = false;
        display_->panning = false;
        unsetCursor();
        setAccessibleName(tr("Selected photo preview"));
        if (display_->navigationChanged) display_->navigationChanged();
        update();
    }

    void PhotoPreviewView::requestComparisonFit()
    {
        if (!comparing() || display_->worker || !display_->beforeSrgb.isNull() || display_->beforeFailed)
            return;
        const auto baseline = display_->beforeSource;
        auto result = std::make_shared<PhotoPreviewResult>(*baseline);
        display_->preparingBefore = true;
        auto* worker = QThread::create([result] {
            memory::EssentialWork essential;
            try { renderPreview(*result, false); }
            catch (const std::exception&) { result->image = {}; }
        });
        worker->setParent(this);
        display_->worker = worker;
        connect(worker, &QThread::finished, this, [this, worker, result, baseline] {
            worker->wait();
            worker->deleteLater();
            display_->worker = nullptr;
            display_->preparingBefore = false;
            if (baseline == display_->beforeSource && !worker->isInterruptionRequested()) {
                if (result->image.isNull() || result->source != display_->beforeSource->source
                    || result->image.size() != display_->srgb.size()) {
                    display_->beforeFailed = true;
                } else {
                    display_->beforeSrgb = std::move(result->image);
                    display_->beforeWorking = std::move(result->canonical);
                    updateComparisonDisplay();
                }
            }
            update();
        });
        worker->start();
    }

    void PhotoPreviewView::updateComparisonDisplay()
    {
        if (!comparing()) return;
        display_->beforeImage = display_->beforeSrgb;
        if (display_->beforeImage.isNull()) return;
        if (display_->effectiveDestination != imaging::canonicalSrgbFingerprint()) {
            display_->beforeImage = display_->beforeWorking && display_->conversion
                ? transformDisplay(*display_->beforeWorking, display_->conversion->transform)
                : display_->legacyConversion ? transformDisplay(display_->beforeSrgb, *display_->legacyConversion)
                                             : QImage {};
        }
    }

    void PhotoPreviewView::setPreviewPixels(QImage image, const QString& placeholder,
        std::shared_ptr<const WorkingPreview> canonical,
        std::optional<imaging::InputProfileIdentity> input)
    {
        display_->srgb = std::move(image);
        display_->working = std::move(canonical);
        display_->input = std::move(input);
        setText(display_->srgb.isNull() ? placeholder : QString { });
        if (!display_->queried && !display_->srgb.isNull()) {
            refreshDisplayProfile();
        }
        else {
            updateDisplay();
        }
    }

    void PhotoPreviewView::setMonitorProfileProvider(
        std::unique_ptr<MonitorProfileProvider> provider)
    {
        display_->provider = std::move(provider);
        display_->queried = false;
        refreshDisplayProfile();
    }

    void PhotoPreviewView::refreshDisplayProfile()
    {
        if (display_->srgb.isNull()) {
            return;
        }
        const auto* screen = QGuiApplication::screenAt(mapToGlobal(rect().center()));
        if (!screen) {
            screen = window()->screen();
        }
        try {
            auto profile = screen && display_->provider ? display_->provider->profile(*screen)
                                                              : imaging::ProfileInput { };
            const auto fingerprint = profile.bytes.empty()
                ? std::optional<FileHash> { }
                : std::optional<FileHash> { hashBytes(profile.bytes.data(), profile.bytes.size()) };
            if (display_->queried && profile.present == display_->associated
                && fingerprint == display_->candidate) {
                return;
            }
            auto converted = imaging::monitorColorConversion(profile);
            display_->legacyConversion.reset();
            if (converted.status == imaging::MonitorProfileStatus::AssociatedProfile
                && converted.destination != imaging::canonicalSrgbFingerprint()) {
                display_->legacyConversion = imaging::IccTransform::create(
                    imaging::canonicalSrgbProfile(), profile.bytes, true);
            }
            display_->conversion.emplace(std::move(converted));
            display_->queried = true;
            display_->associated = profile.present;
            display_->candidate = fingerprint;
            display_->monitor = std::make_shared<imaging::ProfileInput>(std::move(profile));
        }
        catch (const std::exception&) {
            display_->conversion.reset();
            display_->legacyConversion.reset();
            display_->queried = false;
            display_->monitor.reset();
        }
        discardInspection(false);
        updateDisplay();
    }

    void PhotoPreviewView::updateDisplay()
    {
        image_ = display_->srgb;
        if (image_.isNull()) {
            display_->effectiveDestination.reset();
            setToolTip({ });
            update();
            return;
        }
        const auto* conversion = display_->conversion ? &*display_->conversion : nullptr;
        display_->effectiveDestination = imaging::canonicalSrgbFingerprint();
        QString label = tr("Display profile %1").arg(tr("sRGB fallback"));
        if (conversion && conversion->status == imaging::MonitorProfileStatus::AssociatedProfile) {
            const bool srgb = conversion->destination == imaging::canonicalSrgbFingerprint();
            auto display = srgb     ? image_
                : display_->working ? transformDisplay(*display_->working, conversion->transform)
                : display_->legacyConversion ? transformDisplay(image_, *display_->legacyConversion)
                                             : QImage { };
            if (!display.isNull()) {
                image_ = std::move(display);
                display_->effectiveDestination = conversion->destination;
                label = tr("Display profile %1")
                            .arg(conversion->name.empty()
                                    ? tr("Associated ICC profile")
                                    : QString::fromUtf8(conversion->name.c_str()));
            }
        }
        if (display_->input) {
            switch (display_->input->status) {
            case imaging::InputProfileStatus::EmbeddedProfile:
                label += tr("\nSource profile Embedded ICC");
                break;
            case imaging::InputProfileStatus::AssumedSRGB:
                label += tr("\nSource profile Assumed sRGB");
                break;
            case imaging::InputProfileStatus::InvalidProfileFallbackSRGB:
                label += tr("\nSource profile Invalid ICC, using sRGB");
                break;
            }
        }
        setToolTip(label.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
        updateComparisonDisplay();
        update();
    }

    const QImage& PhotoPreviewView::image() const noexcept { return image_; }

    const std::shared_ptr<const WorkingPreview>& PhotoPreviewView::workingPreview() const noexcept
    {
        return display_->working;
    }

    std::optional<FileHash> PhotoPreviewView::displayProfileFingerprint() const
    {
        return display_->effectiveDestination;
    }

    QSize PhotoPreviewView::compositionSize() const
    {
        if (straighteningGuides_ && !straighteningDraftSize_.isEmpty())
            return straighteningDraftSize_;
        if (const auto& source = display_->inspectionSource)
            return source->compositionSize();
        if (display_->draftNavigation)
            return display_->draftNavigation->size;
        return crop_ ? cropSource_ : image_.size();
    }

    QRectF PhotoPreviewView::alignedPane() const
    {
        const auto dpr = devicePixelRatioF();
        const auto offset = mapTo(window(), QPoint {});
        const QRectF area = QRectF(contentsRect()).translated(offset);
        const QPointF first(std::ceil(area.left() * dpr), std::ceil(area.top() * dpr));
        const QPointF end(std::floor(area.right() * dpr), std::floor(area.bottom() * dpr));
        return { first / dpr - QPointF(offset), end / dpr - QPointF(offset) };
    }

    QRectF PhotoPreviewView::comparisonPane(bool before) const
    {
        const auto area = alignedPane();
        const auto dpr = devicePixelRatioF();
        const auto gap = std::ceil(8 * dpr) / dpr;
        const auto title = std::ceil((fontMetrics().height() + 8) * dpr) / dpr;
        const auto availablePixels = qRound(area.width() * dpr) - qRound(gap * dpr);
        const auto width = std::max(0, availablePixels / 2) / dpr;
        const auto height = std::max(0.0, area.height() - title);
        return { before ? area.left() : area.right() - width, area.top() + title, width, height };
    }

    QRectF PhotoPreviewView::inspectionPane() const
    {
        return comparing() ? comparisonPane(false) : alignedPane();
    }

    QRectF PhotoPreviewView::imageBounds() const
    {
        const auto size = compositionSize();
        const QRectF area = contentsRect();
        if (size.isEmpty() || area.isEmpty())
            return {};
        const auto dpr = devicePixelRatioF();
        const auto aligned = inspectionPane();
        if (aligned.isEmpty()) return {};
        const auto nativeScale = 1.0 / dpr;
        if (!nativeZoom()) {
            const auto scale = std::min(aligned.width() / size.width(), aligned.height() / size.height());
            if (scale < nativeScale) {
                const QSizeF fitted(size.width() * scale, size.height() * scale);
                return { aligned.center() - QPointF(fitted.width() / 2, fitted.height() / 2), fitted };
            }
        }
        // The Qt backing store uses window-relative physical pixels.
        const auto offset = mapTo(window(), QPoint {});
        const auto pane = aligned.translated(offset);
        const auto origin = [dpr](qreal start, qreal end, int image, qreal centre, int offset) {
            const auto first = std::round(start * dpr);
            const auto last = std::round(end * dpr);
            const auto middle = (first + last) / 2;
            const auto edge = image <= last - first ? std::floor(middle - image / 2.0)
                : std::clamp(std::round(middle - centre * image), last - image, first);
            return edge / dpr - offset;
        };
        const auto centre = nativeZoom() ? display_->centre : QPointF(.5, .5);
        return { origin(pane.left(), pane.right(), size.width(), centre.x(), offset.x()),
            origin(pane.top(), pane.bottom(), size.height(), centre.y(), offset.y()),
            size.width() / dpr, size.height() / dpr };
    }

    bool PhotoPreviewView::canInspect() const noexcept { return bool(display_->inspectionSource); }
    bool PhotoPreviewView::nativeZoom() const noexcept { return display_->zoomed; }
    unsigned PhotoPreviewView::inspectionRenderCount() const noexcept { return display_->regionRenders; }

    void PhotoPreviewView::setNavigationChanged(std::function<void()> callback)
    {
        display_->navigationChanged = std::move(callback);
    }

    void PhotoPreviewView::setNativeZoom(bool enabled)
    {
        if (enabled == nativeZoom() || (enabled && !canInspect()))
            return;
        display_->zoomed = enabled;
        display_->panning = false;
        cropDrag_.reset();
        if (!enabled) {
            if (display_->progressive) {
                discardInspection(false);
            } else {
                // The ordinary inspector can reuse its completed monitor
                // region on a Fit round-trip. Only retire unfinished work.
                ++display_->generation;
                if (display_->worker && !display_->preparingBefore)
                    display_->worker->requestInterruption();
                display_->failedRegion = {};
            }
            if (display_->delivery) display_->delivery->cancel(true);
            if (crop_)
                setCursor(Qt::CrossCursor);
            else
                unsetCursor();
        }
        if (display_->navigationChanged)
            display_->navigationChanged();
        update();
    }

    void PhotoPreviewView::resetNavigation()
    {
        display_->centre = { .5, .5 };
        setNativeZoom(false);
        if (display_->navigationChanged)
            display_->navigationChanged();
    }

    QRect PhotoPreviewView::inspectionRect() const
    {
        const auto bounds = imageBounds();
        const QRectF visible = bounds.intersected(inspectionPane());
        if (visible.isEmpty())
            return {};
        const auto dpr = devicePixelRatioF();
        const auto start = (visible.topLeft() - bounds.topLeft()) * dpr;
        const auto end = (visible.bottomRight() - bounds.topLeft()) * dpr;
        return QRect(QPoint(qRound(start.x()), qRound(start.y())),
                   QSize(qRound(end.x()) - qRound(start.x()), qRound(end.y()) - qRound(start.y())))
            .intersected(QRect(QPoint {}, compositionSize()));
    }

    const PhotoPreviewResult* PhotoPreviewView::nativeInput(bool before) const
    {
        return (before ? display_->beforeSource : display_->inspectionSource).get();
    }

    imaging::ProfileInput PhotoPreviewView::nativeMonitor() const
    {
        return display_->monitor && display_->effectiveDestination != imaging::canonicalSrgbFingerprint()
            ? *display_->monitor : imaging::ProfileInput {};
    }

    bool PhotoPreviewView::canAdjustNativeSpatial() const
    {
        return nativeZoom() && !crop_ && !straighteningGuides_ && canInspect()
            && verifiedPreSpatialIdentity(*display_->inspectionSource, display_->epoch).has_value();
    }

    void PhotoPreviewView::invalidateNativeEdit()
    {
        discardInspection(false);
        display_->upstreamPending = true;
        if (display_->delivery) display_->delivery->cancel(true);
        update();
    }

    bool PhotoPreviewView::showNativeSpatialDraft(const EditRecipe& recipe)
    {
        if (!canAdjustNativeSpatial()) return false;
        const auto& input = *display_->inspectionSource;
        auto changed = input.recipe;
        changed.sharpening = recipe.sharpening;
        changed.noiseReduction = recipe.noiseReduction;
        if (changed != recipe) return false;
        display_->upstreamPending = false;
        if (input.recipe == recipe) return true;
        auto source = std::make_shared<PhotoPreviewResult>(input);
        source->recipe = recipe;
        display_->inspectionSource = std::move(source);
        display_->nativeEdit = true;
        if (display_->mode == NativeMode::Legacy) {
            discardInspection(false);
        } else {
            // Only the After pixels changed. Before continues to use the
            // established comparison baseline and may finish progressively.
            if (display_->delivery) display_->delivery->cancel(false);
            if (display_->worker && !display_->preparingBefore) display_->worker->requestInterruption();
            ++display_->generation;
            display_->requested = {};
            display_->failedRegion = {};
            display_->coverage[0] = {};
            display_->nativePixels = {};
            if (!display_->progressive && !display_->beforeNative.isNull())
                display_->coverage[1] = QRegion(display_->region);
            display_->progressive = true;
        }
        update();
        return true;
    }

    void PhotoPreviewView::setNativeMode(NativeMode mode)
    {
        discardInspection(false);
        display_->mode = mode;
        if (display_->delivery) display_->delivery->cancel(true);
        update();
    }

    void PhotoPreviewView::setNativeProbes(NativeDelivery::Sample sample, NativeDelivery::Allocate allocate)
    {
        discardInspection(false);
        display_->delivery.reset();
        display_->sample = std::move(sample);
        display_->allocate = std::move(allocate);
        update();
    }

    PhotoPreviewView::NativeStats PhotoPreviewView::nativeStats() const
    {
        return display_->delivery ? display_->delivery->stats() : NativeStats {};
    }

    PhotoPreviewView::NativeSnapshot PhotoPreviewView::nativeSnapshot(bool before) const
    {
        const auto& image = before ? display_->beforeNative : display_->nativePixels;
        const auto visible = inspectionRect();
        QRegion shown;
        if (nativeZoom() && !image.isNull())
            shown = (display_->progressive ? display_->coverage[before] : QRegion(display_->region)) & visible;
        return {shown, visible, display_->region, image, display_->generation};
    }

    void PhotoPreviewView::holdNativeDelivery(bool hold)
    {
        display_->held = hold;
        if (!hold) consumeNative();
    }

    namespace {
        void copyRgb(QImage& to, QPoint position, const QImage& from, QRect rect)
        {
            for (int y = 0; y < rect.height(); ++y)
                std::copy_n(from.constScanLine(rect.y() + y) + 3 * rect.x(), 3 * rect.width(),
                    to.scanLine(position.y() + y) + 3 * position.x());
        }
    }

    void PhotoPreviewView::consumeNative()
    {
        if (!display_->delivery || display_->held) return;
        while (auto patch = display_->delivery->take()) {
            if (patch->generation != display_->generation || !nativeZoom()
                || !display_->progressive || (patch->before && !comparing())
                || !display_->region.contains(patch->region)) continue;
            if (display_->scale != devicePixelRatioF() || display_->requested != inspectionRect()) {
                // The mapping changed before Qt issued the next paint. Force
                // resubmission even when navigation reverses before that paint.
                display_->requested = {};
                continue;
            }
            auto& destination = patch->before ? display_->beforeNative : display_->nativePixels;
            if (patch->pixels.isNull() || patch->pixels.size() != patch->region.size()
                || patch->pixels.format() != QImage::Format_RGB888 || destination.isNull()) {
                display_->failedRegion = display_->requested;
                continue;
            }
            copyRgb(destination, patch->region.topLeft() - display_->region.topLeft(),
                patch->pixels, patch->pixels.rect());
            display_->coverage[patch->before] += patch->region;
        }
        update();
    }

    void PhotoPreviewView::requestProgressive(QRect visible)
    {
        if (display_->requested == visible && display_->scale == devicePixelRatioF()) return;
        if (!display_->delivery)
            display_->delivery = std::make_unique<NativeDelivery>(this, [this] { consumeNative(); },
                display_->sample, display_->allocate);
        display_->progressive = true;
        display_->requested = visible;
        display_->scale = devicePixelRatioF();
        display_->failedRegion = {};
        ++display_->generation;
        // As in the monolithic inspector, allow a 96 px pan margin within
        // the existing display cap. Preserve known pixels there for a reverse
        // drag, but never schedule speculative offscreen work.
        auto backing = visible;
        if (!display_->region.isEmpty()) {
            const auto expanded = visible.adjusted(-96, -96, 96, 96)
                .intersected(QRect(QPoint {}, compositionSize()));
            const auto limit = 4'194'304 / (comparing() ? 2 : 1);
            if (display_->region.contains(visible) && expanded.contains(display_->region))
                backing = display_->region;
            else if (qint64(expanded.width()) * expanded.height() <= limit)
                backing = expanded;
        }
        for (int pane = 0; pane < (comparing() ? 2 : 1); ++pane) {
            auto& image = pane ? display_->beforeNative : display_->nativePixels;
            auto& kept = display_->coverage[pane];
            kept &= backing;
            if (image.isNull() || display_->region != backing) {
                QImage next(backing.size(), QImage::Format_RGB888);
                if (next.isNull()) {
                    discardInspection(false);
                    display_->failedRegion = visible;
                    return;
                }
                // Never read uninitialised areas, including in a paint device
                // that internally converts the whole image to another format.
                next.fill(0);
                if (!image.isNull() && image.format() == QImage::Format_RGB888) {
                    for (auto rect : kept)
                        copyRgb(next, rect.topLeft() - backing.topLeft(), image,
                            rect.translated(-display_->region.topLeft()));
                } else kept = {};
                image = std::move(next);
            }
        }
        display_->region = backing;
        ++display_->regionRenders;
        display_->delivery->submit({display_->generation, display_->epoch,
            display_->inspectionSource, display_->beforeSource,
            display_->effectiveDestination == imaging::canonicalSrgbFingerprint() ? nullptr : display_->monitor,
            visible, {display_->coverage[0], display_->coverage[1]}, display_->mode == NativeMode::Adaptive});
    }

    void PhotoPreviewView::paintProgressive(QPainter& painter, QRectF target, bool before)
    {
        const auto dpr = devicePixelRatioF();
        const auto visible = inspectionRect();
        const auto& pixels = before ? display_->beforeNative : display_->nativePixels;
        const auto shown = display_->coverage[before] & visible;
        // Never stretch a prior viewport. A retained overlap is valid only at
        // its native coordinates under the current content and monitor epoch.
        if (!pixels.isNull()) {
            for (const auto rect : shown)
                painter.drawImage(QRectF(target.topLeft() + QPointF(rect.topLeft()) / dpr,
                    QSizeF(rect.size()) / dpr), pixels, QRectF(rect.translated(-display_->region.topLeft())));
        }
        if ((QRegion(visible) - shown).isEmpty()) return;
        const auto missing = QRegion(visible) - shown;
        const auto label = visible == display_->failedRegion ? tr("100% unavailable. Try Fit.") : tr("Preparing 100%…");
        painter.save();
        painter.setPen(Qt::white);
        QRectF largest;
        for (const auto rect : missing) {
            const QRectF gap(target.topLeft() + QPointF(rect.topLeft()) / dpr, QSizeF(rect.size()) / dpr);
            painter.fillRect(gap, QColor(40, 40, 40));
            if (gap.width() * gap.height() > largest.width() * largest.height()) largest = gap;
        }
        painter.setClipRect(largest, Qt::IntersectClip);
        painter.drawText(largest, Qt::AlignCenter | Qt::TextWordWrap, label);
        painter.restore();
    }

    bool PhotoPreviewView::inspectionReady() const
    {
        if (display_->progressive) {
            const QRegion visible(inspectionRect());
            return nativeZoom() && !visible.isEmpty() && (visible - display_->coverage[0]).isEmpty()
                && (!comparing() || (visible - display_->coverage[1]).isEmpty());
        }
        return nativeZoom() && !display_->nativePixels.isNull()
            && (!comparing() || !display_->beforeNative.isNull())
            && display_->region.contains(inspectionRect());
    }

    double PhotoPreviewView::inspectionCoverage() const
    {
        const auto visible = inspectionRect();
        if (!nativeZoom() || display_->nativePixels.isNull() || visible.isEmpty()
            || (comparing() && display_->beforeNative.isNull()))
            return 0;
        if (display_->progressive) {
            const auto coverage = [&](int pane) {
                double pixels = 0;
                const auto shown = display_->coverage[pane] & visible;
                for (auto r : shown) pixels += double(r.width()) * r.height();
                return pixels / (double(visible.width()) * visible.height());
            };
            return comparing() ? std::min(coverage(0), coverage(1)) : coverage(0);
        }
        const auto shown = visible.intersected(display_->region);
        return double(shown.width()) * shown.height() / (double(visible.width()) * visible.height());
    }

    void PhotoPreviewView::discardInspection(bool wait)
    {
        if (display_->delivery) display_->delivery->cancel(false);
        display_->progressive = false;
        display_->requested = {};
        display_->coverage[0] = {};
        display_->coverage[1] = {};
        display_->nativePixels = {};
        display_->beforeNative = {};
        display_->region = {};
        display_->failedRegion = {};
        ++display_->generation;
        if (auto* worker = display_->worker) {
            worker->requestInterruption();
            if (wait)
                worker->wait();
        }
    }

    void PhotoPreviewView::requestInspection()
    {
        if (display_->upstreamPending || !nativeZoom() || !canInspect()
            || (display_->worker && !display_->preparingBefore)) return;
        const auto visible = inspectionRect();
        const bool remap = display_->progressive
            && (display_->requested != visible || display_->scale != devicePixelRatioF());
        if (remap && visible.isEmpty()) {
            discardInspection(false);
            if (display_->delivery) display_->delivery->cancel(true);
        }
        if (!remap && inspectionReady()) return;
        if (visible.isEmpty() || visible == display_->failedRegion)
            return;
        const bool progressive = display_->mode != NativeMode::Legacy
            && (display_->nativeEdit || display_->progressive || !display_->inspectionSource->recipe.sharpening.neutral()
                || !display_->inspectionSource->recipe.noiseReduction.neutral())
            && canAdjustNativeSpatial();
        if (!progressive && (display_->worker || (comparing() && display_->beforeImage.isNull()))) return;
        if (!progressive && !display_->nativeEdit && image_.size() == compositionSize()
            && (!comparing() || display_->beforeImage.size() == compositionSize())) {
            display_->nativePixels = image_;
            display_->beforeNative = display_->beforeImage;
            display_->region = QRect(QPoint {}, image_.size());
            return;
        }
        // RGB888 plus one in-flight result. The limit is independent of sensor size.
        const qint64 pixelLimit = (sizeof(void*) == 4 ? 2'097'152 : 4'194'304) / (comparing() ? 2 : 1);
        const auto area = [](QRect r) { return qint64(r.width()) * r.height(); };
        if (area(visible) > pixelLimit) {
            discardInspection(false);
            if (display_->delivery) display_->delivery->cancel(true);
            display_->failedRegion = visible;
            return;
        }
        if (progressive) {
            requestProgressive(visible);
            return;
        }
        // First paint only needs the visible pixels. A pan keeps a small margin
        // and reuses the monitor-correct pixels that are already in the buffer.
        const auto previous = display_->region;
        const auto priorPixels = display_->nativePixels;
        const auto priorBefore = display_->beforeNative;
        const auto expanded = previous.isEmpty() ? visible
            : visible.adjusted(-96, -96, 96, 96).intersected(QRect(QPoint {}, compositionSize()));
        const auto region = area(expanded) <= pixelLimit ? expanded : visible;
        auto pixels = std::make_shared<QImage>();
        auto beforePixels = std::make_shared<QImage>();
        const auto generation = display_->generation;
        auto* worker = QThread::create([source = display_->inspectionSource,
                                           before = display_->beforeSource, beforePixels,
                                           profile = comparing() && display_->effectiveDestination == imaging::canonicalSrgbFingerprint()
                                               ? std::shared_ptr<const imaging::ProfileInput>{} : display_->monitor, region, pixels,
                                           previous, priorPixels, priorBefore]() mutable {
            try {
                const auto reserve = (source->recipe.noiseReduction.neutral() ? 64 : 104) * memory::MiB;
                memory::EssentialWork essential({ reserve, reserve });
                const imaging::ProfileInput fallback;
                const auto& monitor = profile ? *profile : fallback;
                const auto prepare = [&](const PhotoPreviewResult& input, const QImage& prior) -> QImage {
                    const auto retained = prior.isNull() ? QRect {} : previous.intersected(region);
                    if (retained.isEmpty())
                        return renderPreviewRegion(input, region, monitor);
                    QImage combined(region.size(), QImage::Format_RGB888);
                    if (!combined.isNull()) {
                        const auto copy = [&combined](const QImage& from, QRect rect, QPoint dest) {
                            for (int row = 0; row < rect.height(); ++row) {
                                std::copy_n(from.constScanLine(rect.y() + row) + 3 * rect.x(),
                                    3 * rect.width(), combined.scanLine(dest.y() + row) + 3 * dest.x());
                            }
                        };
                        copy(prior, retained.translated(-previous.topLeft()),
                            retained.topLeft() - region.topLeft());
                        const auto right = region.right() + 1;
                        const auto bottom = region.bottom() + 1;
                        const std::array<QRect, 4> strips {
                            QRect(region.left(), region.top(), region.width(), retained.top() - region.top()),
                            QRect(region.left(), retained.bottom() + 1, region.width(), bottom - retained.bottom() - 1),
                            QRect(region.left(), retained.top(), retained.left() - region.left(), retained.height()),
                            QRect(retained.right() + 1, retained.top(), right - retained.right() - 1, retained.height())
                        };
                        bool complete = true;
                        for (const auto& strip : strips) {
                            if (strip.isEmpty())
                                continue;
                            if (interrupted()) return {};
                            auto part = renderPreviewRegion(input, strip, monitor);
                            if (part.isNull()) {
                                complete = false;
                                break;
                            }
                            copy(part, part.rect(), strip.topLeft() - region.topLeft());
                        }
                        if (complete)
                            return combined;
                    }
                    return {};
                };
                *pixels = prepare(*source, priorPixels);
                if (before && !pixels->isNull() && !interrupted()) {
                    *beforePixels = before->recipe == source->recipe ? *pixels
                        : prepare(*before, priorBefore);
                }
            }
            catch (const std::exception&) {
                // The existing Fit render remains usable.
            }
            source.reset();
        });
        worker->setParent(this);
        display_->worker = worker;
        ++display_->regionRenders;
        connect(worker, &QThread::finished, this, [this, worker, visible, region, generation, pixels, beforePixels] {
            worker->wait();
            worker->deleteLater();
            display_->worker = nullptr;
            if (generation == display_->generation && nativeZoom()) {
                if (pixels->isNull() || (comparing() && beforePixels->isNull()))
                    display_->failedRegion = visible;
                else if (region.intersects(inspectionRect())) {
                    display_->nativePixels = std::move(*pixels);
                    display_->beforeNative = std::move(*beforePixels);
                    display_->region = region;
                }
            }
            update();
        });
        worker->start();
    }

    void PhotoPreviewView::showCrop(QSize source, CropEdges edges, StraighteningAngle angle, bool swapped)
    {
        endComparison();
        resetNavigation();
        cropSource_ = source;
        cropStraightening_ = angle;
        cropSwapped_ = swapped;
        crop_ = edges;
        cropDrag_.reset();
        setCursor(Qt::CrossCursor);
        update();
        if (cropChanged_)
            cropChanged_();
    }

    void PhotoPreviewView::clearCrop()
    {
        const bool hadCrop = crop_.has_value();
        if (crop_)
            resetNavigation();
        crop_.reset();
        cropSource_ = {};
        cropStraightening_ = StraighteningAngle {};
        cropDrag_.reset();
        unsetCursor();
        update();
        if (hadCrop && cropChanged_)
            cropChanged_();
    }

    void PhotoPreviewView::setCropChanged(std::function<void()> callback)
    {
        cropChanged_ = std::move(callback);
    }

    void PhotoPreviewView::setDraftCrop(CropEdges edges)
    {
        // A numerical adjustment starts from the current draft, even if a
        // mouse drag had previously captured different starting coordinates.
        cropDrag_.reset();
        changeDraftCrop(edges);
    }

    void PhotoPreviewView::changeDraftCrop(CropEdges edges)
    {
        if (!crop_ || *crop_ == edges || !edges.fits(cropSource_.width(), cropSource_.height()))
            return;
        auto size = QSize(edges.right-edges.left, edges.bottom-edges.top);
        if (cropSwapped_) size.transpose();
        if (cropStraightening_.centidegrees() && !straighteningGeometry(size.width(), size.height(), cropStraightening_)) {
            if (cropChanged_) cropChanged_();
            return;
        }
        crop_ = edges;
        update();
        if (cropChanged_)
            cropChanged_();
    }

    QRectF PhotoPreviewView::cropBounds() const
    {
        const QRectF image = imageBounds();
        const auto x = image.width() / cropSource_.width();
        const auto y = image.height() / cropSource_.height();
        return { image.x() + crop_->left * x, image.y() + crop_->top * y,
            (crop_->right - crop_->left) * x, (crop_->bottom - crop_->top) * y };
    }

    void PhotoPreviewView::setStraighteningGuides(bool enabled, QSize composition)
    {
        if (enabled) endComparison();
        straighteningGuides_ = enabled;
        straighteningDraftSize_ = enabled ? composition : QSize {};
        update();
    }

    QPoint PhotoPreviewView::sourceEdge(QPointF point) const
    {
        const QRectF image = imageBounds();
        return { std::clamp(qRound((point.x() - image.x()) * cropSource_.width() / image.width()),
                     0, cropSource_.width()),
            std::clamp(qRound((point.y() - image.y()) * cropSource_.height() / image.height()),
                0, cropSource_.height()) };
    }

    void PhotoPreviewView::mousePressEvent(QMouseEvent* event)
    {
        if (nativeZoom() && !cropDrag_ && event->button() == Qt::MiddleButton) {
            display_->panning = true;
            display_->panStart = event->localPos();
            const auto bounds = imageBounds();
            const auto mid = inspectionPane().center() - bounds.topLeft();
            if (bounds.isEmpty()) {
                display_->panning = false;
                return;
            }
            display_->panCentre = { mid.x() / bounds.width(), mid.y() / bounds.height() };
            setCursor(Qt::ClosedHandCursor);
            event->accept();
            return;
        }
        if (!crop_ || display_->panning || event->button() != Qt::LeftButton
            || !imageBounds().contains(event->localPos())
            || (nativeZoom() && !inspectionReady())) {
            QLabel::mousePressEvent(event);
            return;
        }
        const auto bounds = cropBounds();
        const auto hit = [](qreal point, qreal first, qreal last) {
            const auto near = std::abs(point - first);
            const auto far = std::abs(point - last);
            return std::min(near, far) > 8 ? 0 : (near <= far ? -1 : 1);
        };
        const auto inside = bounds.adjusted(-8, -8, 8, 8).contains(event->localPos());
        const auto horizontal = inside ? hit(event->localPos().x(), bounds.left(), bounds.right()) : 0;
        const auto vertical = inside ? hit(event->localPos().y(), bounds.top(), bounds.bottom()) : 0;
        const auto create = !inside || (!horizontal && !vertical
            && crop_->fullFrame(cropSource_.width(), cropSource_.height()));
        cropDrag_ = CropDrag { sourceEdge(event->localPos()), *crop_, horizontal, vertical, create };
        event->accept();
    }

    void PhotoPreviewView::mouseMoveEvent(QMouseEvent* event)
    {
        if (display_->panning) {
            const auto size = imageBounds().size();
            const auto area = inspectionPane().size();
            const auto delta = event->localPos() - display_->panStart;
            const auto centre = [](qreal current, qreal delta, qreal visible, qreal full) {
                if (full <= visible)
                    return qreal(.5);
                const auto half = visible / (2 * full);
                return std::clamp(current - delta / full, half, 1 - half);
            };
            display_->centre = { centre(display_->panCentre.x(), delta.x(), area.width(), size.width()),
                centre(display_->panCentre.y(), delta.y(), area.height(), size.height()) };
            update();
            event->accept();
            return;
        }
        if (!cropDrag_ || imageBounds().isEmpty()) {
            QLabel::mouseMoveEvent(event);
            return;
        }
        const auto& drag = *cropDrag_;
        const auto point = sourceEdge(event->localPos());
        auto next = drag.initial;
        if (drag.create) {
            next = { std::min(point.x(), drag.start.x()), std::min(point.y(), drag.start.y()),
                std::max(point.x(), drag.start.x()), std::max(point.y(), drag.start.y()) };
        }
        else if (!drag.horizontal && !drag.vertical) {
            const auto dx = std::clamp(point.x() - drag.start.x(), -next.left,
                cropSource_.width() - next.right);
            const auto dy = std::clamp(point.y() - drag.start.y(), -next.top,
                cropSource_.height() - next.bottom);
            next = { next.left + dx, next.top + dy, next.right + dx, next.bottom + dy };
        }
        else {
            if (drag.horizontal < 0)
                next.left = std::min(point.x(), next.right - 1);
            if (drag.horizontal > 0)
                next.right = std::max(point.x(), next.left + 1);
            if (drag.vertical < 0)
                next.top = std::min(point.y(), next.bottom - 1);
            if (drag.vertical > 0)
                next.bottom = std::max(point.y(), next.top + 1);
        }
        changeDraftCrop(next);
        event->accept();
    }

    void PhotoPreviewView::mouseReleaseEvent(QMouseEvent* event)
    {
        if (display_->panning && event->button() == Qt::MiddleButton) {
            mouseMoveEvent(event);
            display_->panning = false;
            if (crop_)
                setCursor(Qt::CrossCursor);
            else
                unsetCursor();
            return;
        }
        if (cropDrag_ && event->button() == Qt::LeftButton) {
            mouseMoveEvent(event);
            cropDrag_.reset();
            return;
        }
        QLabel::mouseReleaseEvent(event);
    }

    void PhotoPreviewView::resizeEvent(QResizeEvent* event)
    {
        QLabel::resizeEvent(event);
        update();
    }

    void PhotoPreviewView::paintComparison(QPainter& painter)
    {
        if (display_->mode == NativeMode::Legacy || !canAdjustNativeSpatial()
            || (!display_->nativeEdit && display_->inspectionSource->recipe.sharpening.neutral()
                && display_->inspectionSource->recipe.noiseReduction.neutral()))
            requestComparisonFit();
        if (nativeZoom()) requestInspection();
        const auto afterPane = comparisonPane(false);
        for (bool before : { true, false }) {
            const auto pane = comparisonPane(before);
            const auto target = imageBounds().translated(pane.topLeft() - afterPane.topLeft());
            painter.setPen(palette().color(QPalette::WindowText));
            painter.drawText(QRectF(pane.left(), alignedPane().top(), pane.width(),
                pane.top() - alignedPane().top()), Qt::AlignCenter,
                before ? (display_->beforeSource->recipe.negative ? tr("Before (converted, same framing)") : tr("Before (same framing)")) : tr("After"));
            painter.save();
            painter.setClipRect(pane);
            const auto& fit = before ? display_->beforeImage : image_;
            const auto& native = before ? display_->beforeNative : display_->nativePixels;
            if (nativeZoom() && display_->progressive) {
                paintProgressive(painter, target, before);
                painter.restore();
                continue;
            }
            if (!nativeZoom() && !fit.isNull()) {
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                painter.drawImage(target, fit);
            } else if (nativeZoom() && !native.isNull()) {
                const auto dpr = devicePixelRatioF();
                painter.drawImage(QRectF(target.topLeft() + QPointF(display_->region.topLeft()) / dpr,
                    QSizeF(native.size()) / dpr), native);
            }
            if (fit.isNull() || (nativeZoom() && !inspectionReady())) {
                const auto label = fit.isNull() ? (display_->beforeFailed || !display_->beforeSrgb.isNull()
                    ? tr("Before unavailable") : tr("Preparing Before…"))
                    : display_->failedRegion == inspectionRect() ? tr("100% unavailable. Try Fit.")
                    : tr("Preparing 100% comparison…");
                const QRectF status(pane.left(), pane.top(), pane.width(), fontMetrics().height() * 2 + 8);
                painter.fillRect(status, QColor(0, 0, 0, 200));
                painter.setPen(Qt::white);
                painter.drawText(status, Qt::AlignCenter | Qt::TextWordWrap, label);
            }
            painter.restore();
        }
    }

    void PhotoPreviewView::paintEvent(QPaintEvent* event)
    {
        QLabel::paintEvent(event);
        if (comparing()) {
            QPainter painter(this);
            paintComparison(painter);
            return;
        }
        if (!image_.isNull()) {
            const auto target = imageBounds();
            QPainter painter { this };
            painter.setClipRect(contentsRect());
            if (nativeZoom()) {
                painter.setClipRect(inspectionPane());
                requestInspection();
                if (display_->progressive) {
                    paintProgressive(painter, target, false);
                    return;
                }
                if (!display_->nativePixels.isNull()) {
                    const qreal dpr = devicePixelRatioF();
                    const auto origin = target.topLeft() + QPointF(display_->region.topLeft()) / dpr;
                    painter.drawImage(QRectF(origin, QSizeF(display_->nativePixels.size()) / dpr),
                        display_->nativePixels);
                }
                if (!inspectionReady()) {
                    auto status = contentsRect().adjusted(8, 8, -8, -8);
                    const auto label = display_->failedRegion == inspectionRect()
                        ? tr("100% view unavailable here. Try Fit or a smaller pane.")
                        : tr("Preparing 100% view…");
                    status.setWidth(QFontMetrics(font()).horizontalAdvance(label) + 12);
                    status.setHeight(QFontMetrics(font()).height() + 8);
                    painter.fillRect(status, QColor(0, 0, 0, 200));
                    painter.setPen(Qt::white);
                    painter.drawText(status, Qt::AlignCenter, label);
                }
            }
            else {
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                painter.drawImage(target, image_);
            }
            if (crop_) {
                const auto bounds = cropBounds();
                QPainterPath shade;
                shade.addRect(QRectF(target));
                shade.addRect(bounds);
                painter.fillPath(shade, QColor(0, 0, 0, 145));
                painter.setPen(QPen(Qt::black, 3));
                painter.drawRect(bounds);
                painter.setPen(QPen(Qt::white, 1));
                painter.drawRect(bounds);
                if (cropStraightening_.centidegrees()) {
                    const QSize displayed(crop_->right-crop_->left, crop_->bottom-crop_->top);
                    const auto input = cropSwapped_ ? displayed.transposed() : displayed;
                    const auto geometry = straighteningGeometry(input.width(), input.height(), cropStraightening_);
                    if (geometry) {
                        const QSize output = cropSwapped_ ? QSize(geometry->height, geometry->width)
                                                          : QSize(geometry->width, geometry->height);
                        QPolygonF retained;
                        for (const auto corner : { QPointF(-output.width()/2.0,-output.height()/2.0),
                                 QPointF(output.width()/2.0,-output.height()/2.0), QPointF(output.width()/2.0,output.height()/2.0),
                                 QPointF(-output.width()/2.0,output.height()/2.0) }) {
                            const auto x = geometry->cosine*corner.x()+geometry->sine*corner.y();
                            const auto y = -geometry->sine*corner.x()+geometry->cosine*corner.y();
                            retained << bounds.center()+QPointF(x*bounds.width()/displayed.width(),y*bounds.height()/displayed.height());
                        }
                        painter.setPen(QPen(QColor(255, 210, 80), 2, Qt::DashLine));
                        painter.drawPolygon(retained);
                    }
                }
                for (const auto& corner : { bounds.topLeft(), bounds.topRight(),
                         bounds.bottomLeft(), bounds.bottomRight() }) {
                    painter.fillRect(QRectF(corner - QPointF(3, 3), QSizeF(6, 6)), Qt::white);
                }
            }
            if (straighteningGuides_) {
                painter.setPen(QPen(QColor(255,255,255,190),1,Qt::DashLine));
                for (int i = 1; i < 4; ++i) {
                    const auto x = target.left()+target.width()*i/4;
                    const auto y = target.top()+target.height()*i/4;
                    painter.drawLine(QPointF(x,target.top()),QPointF(x,target.bottom()));
                    painter.drawLine(QPointF(target.left(),y),QPointF(target.right(),y));
                }
            }
        }
    }

} // namespace afterimage::frontend
