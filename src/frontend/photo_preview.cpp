#include "photo_preview.hpp"
#include "photo_edit.hpp"
#include "qt_path.hpp"
#include "core/file_hasher.hpp"

#include <QBuffer>
#include <QFile>
#include <QImageIOHandler>
#include <QImageReader>
#include <QPainter>
#include <QRgba64>
#include <QThread>

#include <algorithm>
#include <exception>
#include <memory>
#include <utility>

namespace darkroom::frontend {

    namespace {
        constexpr int maxPreviewEdge = 1024;

        void renderPreview(PhotoPreviewResult& result)
        {
            imaging::RgbHistogram histogram;
            if (result.proxy) {
                result.image = result.raster;
                return;
            }
            result.image = result.rawRaster ? renderRawPhoto(*result.rawRaster, result.recipe, &histogram)
                : renderPhoto(result.raster, result.linearInput, result.recipe, &histogram);
            if (result.rawRaster && std::max(result.image.width(), result.image.height()) > maxPreviewEdge) {
                const auto size = result.image.size().scaled(
                    maxPreviewEdge, maxPreviewEdge, Qt::KeepAspectRatio);
                result.image = result.image.scaled(std::max(1, size.width()),
                    std::max(1, size.height()), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            }
            result.histogram = result.image.isNull() ? imaging::RgbHistogram {} : histogram;
        }

        constexpr qint64 maxEncodedBytes = 32 * 1024 * 1024;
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
        QImage decodeJpegBytes(const QByteArray& encoded, int maxEdge, PreviewStatus& status)
        {
            status = PreviewStatus::Unreadable;
            if (encoded.size() > maxEncodedBytes) {
                status = PreviewStatus::TooLarge;
                return {};
            }
            QBuffer buffer;
            buffer.setData(encoded);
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
            if (image.width() > maxEdge || image.height() > maxEdge) {
                return {};
            }
            return image;
        }

        QImage decodeJpeg(const std::filesystem::path& path, int maxEdge, PreviewStatus& status,
            std::optional<FileHash>* contentHash)
        {
            QFile file { displayPath(path) };
            status = PreviewStatus::Unreadable;
            if (!file.open(QIODevice::ReadOnly)) {
                return {};
            }
            if (file.size() > maxEncodedBytes) {
                status = PreviewStatus::TooLarge;
                return {};
            }
            const auto encoded = file.read(maxEncodedBytes + 1);
            if (file.error() != QFileDevice::NoError || interrupted()) {
                return {};
            }
            file.close();
            auto image = decodeJpegBytes(encoded, maxEdge, status);
            if (contentHash && !image.isNull()) {
                *contentHash
                    = hashBytes(encoded.constData(), static_cast<std::size_t>(encoded.size()));
            }
            return image;
        }

        bool isRawCompanion(const Asset& asset)
        {
            const auto type = classifyPhotoFile(asset.path());
            return asset.role() == AssetRole::Companion
                && (type == PhotoFileType::Jpeg || type == PhotoFileType::Thumbnail);
        }

        void loadNativeSource(const std::vector<Asset>& assets, const Asset& primary,
            PhotoPreviewResult& result, int maxEdge,
            const std::function<void(const PhotoPreviewResult&)>& publish)
        {
            const auto mode = result.interpretation.mode;
            const auto found = std::find_if(assets.begin(), assets.end(), isRawCompanion);
            result.companionAvailable = found != assets.end();
            const auto readCompanion = [&](PhotoPreviewResult& destination, bool authoritative) {
                for (auto it = found; it != assets.end() && !interrupted(); ++it) {
                    if (!isRawCompanion(*it)) continue;
                    std::optional<FileHash> hash;
                    destination.raster = decodeJpeg(it->path(), maxEdge, destination.status,
                        authoritative ? &hash : nullptr);
                    if (!destination.raster.isNull()) {
                        if (hash) {
                            destination.source.emplace(SourceRevision { it->id(), *hash,
                                PhotoFileType::Jpeg, result.interpretation });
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
                    auto bitmap = decodeJpegBytes(QByteArray::fromRawData(
                        reinterpret_cast<const char*>(embedded.embeddedJpeg.data()),
                        static_cast<int>(embedded.embeddedJpeg.size())), maxEdge, result.status);
                    result.embeddedAvailable = !bitmap.isNull();
                    if (result.embeddedAvailable && mode == RawSourceMode::Embedded) {
                        result.raster = std::move(bitmap);
                        result.source.emplace(SourceRevision { primary.id(), *embedded.contentHash,
                            PhotoFileType::Jpeg, result.interpretation });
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
                readEmbedded();
                return;
            }
            if (publish && !result.companionAvailable && !interrupted()) {
                readEmbedded();
            }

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

    QImage readBoundedJpeg(const std::filesystem::path& path, int maxEdge, PreviewStatus& status)
    {
        return decodeJpeg(path, maxEdge, status, nullptr);
    }

    QImage readEmbeddedRawThumbnail(const std::filesystem::path& path, int maxEdge)
    {
        const auto result = imaging::processRawSource(path, imaging::RawSourceRequest::Thumbnail,
            interrupted);
        if (result.embeddedJpeg.empty()) {
            return {};
        }
        PreviewStatus status {};
        return decodeJpegBytes(QByteArray::fromRawData(
            reinterpret_cast<const char*>(result.embeddedJpeg.data()),
            static_cast<int>(result.embeddedJpeg.size())), maxEdge, status);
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
            const std::function<void(const PhotoPreviewResult&)>& publish)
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
                loadNativeSource(assets, *primary, result, maxEdge, publish);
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
                std::optional<FileHash> hash;
                result.raster = decodeJpeg(candidate.path(), maxEdge, result.status, &hash);
                if (hash) {
                    result.source.emplace(
                        SourceRevision { candidate.id(), *hash, PhotoFileType::Jpeg,
                            result.interpretation });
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

    PhotoPreviewLoader::PhotoPreviewLoader(Completion completion, QObject* parent)
        : QObject { parent }, completion_ { std::move(completion) }
    {
    }

    PhotoPreviewLoader::~PhotoPreviewLoader()
    {
        clear();
        if (active_) {
            active_->wait();
        }
    }

    void PhotoPreviewLoader::request(std::vector<Asset> assets, const Variant& variant)
    {
        clear();
        pending_.emplace(Request { std::move(assets), {} });
        pending_->decoded.variant = variant.key;
        pending_->decoded.recipe = variant.recipe;
        pending_->decoded.interpretation = variant.source;
        startPending();
    }

    void PhotoPreviewLoader::render(PhotoPreviewResult decoded, EditRecipe recipe)
    {
        clear();
        decoded.recipe = recipe;
        decoded.image = {};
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
        const auto result = std::make_shared<PhotoPreviewResult>(std::move(pending_->decoded));
        auto* worker = QThread::create([this, assets = std::move(pending_->assets), result] {
            try {
                auto* source = QThread::currentThread();
                if (!assets.empty()) {
                    loadPhoto(assets, *result, maxPreviewEdge,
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

    PhotoPreviewView::PhotoPreviewView(QWidget* parent) : QLabel { parent }
    {
        setAlignment(Qt::AlignCenter);
        setTextFormat(Qt::PlainText);
        setWordWrap(true);
        setFrameShape(QFrame::StyledPanel);
        setMinimumHeight(140);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    }

    void PhotoPreviewView::showPreview(QImage image, const QString& placeholder)
    {
        image_ = std::move(image);
        setText(image_.isNull() ? placeholder : QString { });
        update();
    }

    const QImage& PhotoPreviewView::image() const noexcept { return image_; }

    void PhotoPreviewView::paintEvent(QPaintEvent* event)
    {
        QLabel::paintEvent(event);
        if (!image_.isNull()) {
            const auto area = contentsRect();
            QRect target { QPoint { }, image_.size().scaled(area.size(), Qt::KeepAspectRatio) };
            target.moveCenter(area.center());
            QPainter painter { this };
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.drawImage(target, image_);
        }
    }

} // namespace darkroom::frontend
