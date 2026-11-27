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
        void renderPreview(PhotoPreviewResult& result)
        {
            imaging::RgbHistogram histogram;
            result.image = renderPhoto(result.raster, result.linearInput, result.recipe, &histogram);
            result.histogram = result.image.isNull() ? imaging::RgbHistogram {} : histogram;
        }

        constexpr qint64 maxEncodedBytes = 32 * 1024 * 1024;
        constexpr int maxSourceEdge = 16'384;
        constexpr qint64 maxSourcePixels = 32'000'000;
        constexpr int maxPreviewEdge = 1024;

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

            // Limit the actual read too, in case the file grows after the size check.
            const auto encoded = file.read(maxEncodedBytes + 1);
            if (encoded.size() > maxEncodedBytes) {
                status = PreviewStatus::TooLarge;
                return {};
            }
            if (file.error() != QFileDevice::NoError || interrupted()) {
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
            if (contentHash && !image.isNull()) {
                *contentHash
                    = hashBytes(encoded.constData(), static_cast<std::size_t>(encoded.size()));
            }
            return image;
        }
    } // namespace

    QImage readBoundedJpeg(const std::filesystem::path& path, int maxEdge, PreviewStatus& status)
    {
        return decodeJpeg(path, maxEdge, status, nullptr);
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
                        SourceRevision { candidate.id(), *hash, PhotoFileType::Jpeg });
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
                result.recipe.version == RecipeVersion::Legacy ? imaging::RawRendition::Legacy
                                                               : imaging::RawRendition::LinearRgb);
            result.rawMetadata = std::move(raw.metadata);
            if (!hasJpeg) {
                result.rawStatus = raw.status;
                if (raw.image) {
                    result.linearInput = !raw.image->linearRgb.empty();
                    result.raster = toPhotoImage(*raw.image, maxEdge);
                    if (!result.raster.isNull() && raw.contentHash) {
                        result.source.emplace(
                            SourceRevision { primary->id(), *raw.contentHash, PhotoFileType::Raw });
                    }
                }
                if (raw.status == imaging::RawStatus::Ready && result.raster.isNull()) {
                    result.rawStatus = imaging::RawStatus::Unreadable;
                }
            }
        }
    } // namespace

    PhotoPreviewResult readPhotoForExport(const std::vector<Asset>& assets, EditRecipe recipe)
    {
        PhotoPreviewResult source;
        source.recipe = recipe;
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

    void PhotoPreviewLoader::request(std::vector<Asset> assets, VariantKey variant, EditRecipe recipe)
    {
        clear();
        pending_.emplace(Request { std::move(assets), {} });
        pending_->decoded.variant = variant;
        pending_->decoded.recipe = std::move(recipe);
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
