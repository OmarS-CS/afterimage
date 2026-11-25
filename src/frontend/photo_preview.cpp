#include "photo_preview.hpp"
#include "qt_path.hpp"

#include <QBuffer>
#include <QFile>
#include <QImageIOHandler>
#include <QImageReader>
#include <QPainter>
#include <QThread>

#include <algorithm>
#include <exception>
#include <memory>
#include <utility>

namespace darkroom::frontend {

    namespace {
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

    QImage readBoundedJpeg(const std::filesystem::path& path, int maxEdge, PreviewStatus& status)
    {
        QFile file { displayPath(path) };
        status = PreviewStatus::Unreadable;
        if (!file.open(QIODevice::ReadOnly)) {
            return { };
        }
        if (file.size() > maxEncodedBytes) {
            status = PreviewStatus::TooLarge;
            return { };
        }

        // Limit the actual read too, in case the file grows after the size check.
        const auto encoded = file.read(maxEncodedBytes + 1);
        if (encoded.size() > maxEncodedBytes) {
            status = PreviewStatus::TooLarge;
            return { };
        }
        if (file.error() != QFileDevice::NoError || interrupted()) {
            return { };
        }
        QBuffer buffer;
        buffer.setData(encoded);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader { &buffer, "jpeg" };
        reader.setAutoDetectImageFormat(false);
        reader.setAutoTransform(true);
        const auto source = reader.size();
        if (!source.isValid() || source.isEmpty()) {
            return { };
        }
        if (source.width() > maxSourceEdge || source.height() > maxSourceEdge
            || static_cast<qint64>(source.width()) * source.height() > maxSourcePixels) {
            status = PreviewStatus::TooLarge;
            return { };
        }
        if (source.width() > maxEdge || source.height() > maxEdge) {
            if (!reader.supportsOption(QImageIOHandler::ScaledSize)) {
                return { };
            }
            const auto scaled = source.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio);
            reader.setScaledSize({ std::max(1, scaled.width()), std::max(1, scaled.height()) });
        }
        auto image = interrupted() ? QImage { } : reader.read();
        return image.width() <= maxEdge && image.height() <= maxEdge ? image : QImage { };
    }

    namespace {
        QImage toPhotoImage(const imaging::RawBitmap& bitmap, int maxEdge)
        {
            const QImage image { bitmap.rgb.data(), bitmap.width, bitmap.height,
                bitmap.bytesPerLine, QImage::Format_RGB888 };
            // Own the final pixels before releasing the decoder's RGB buffer.
            if (image.width() <= maxEdge && image.height() <= maxEdge) {
                return image.copy();
            }
            const auto scaled = image.size().scaled(maxEdge, maxEdge, Qt::KeepAspectRatio);
            return image.scaled(std::max(1, scaled.width()), std::max(1, scaled.height()),
                Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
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
                result.image = readBoundedJpeg(candidate.path(), maxEdge, result.status);
                if (!result.image.isNull()) {
                    break;
                }
            }
            if (type != PhotoFileType::Raw || interrupted()) {
                return;
            }
            const bool hasJpeg = !result.image.isNull();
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
                hasJpeg ? imaging::RawRequest::Metadata : imaging::RawRequest::Preview,
                interrupted);
            result.rawMetadata = std::move(raw.metadata);
            if (!hasJpeg) {
                result.rawStatus = raw.status;
                if (raw.image) {
                    result.image = toPhotoImage(*raw.image, maxEdge);
                }
                if (raw.status == imaging::RawStatus::Ready && result.image.isNull()) {
                    result.rawStatus = imaging::RawStatus::Unreadable;
                }
            }
        }
    } // namespace

    QImage readPhotoForExport(const std::vector<Asset>& assets)
    {
        PhotoPreviewResult source;
        loadPhoto(assets, source, maxSourceEdge, { });
        return source.image;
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

    void PhotoPreviewLoader::request(std::vector<Asset> assets)
    {
        clear();
        pending_ = std::move(assets);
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
        const auto result = std::make_shared<PhotoPreviewResult>();
        auto* worker = QThread::create([this, assets = std::move(*pending_), result] {
            try {
                auto* source = QThread::currentThread();
                loadPhoto(assets, *result, maxPreviewEdge,
                    [this, source](const PhotoPreviewResult& partial) {
                        QMetaObject::invokeMethod(
                            this,
                            [this, source, partial]() mutable {
                                if (active_ == source && !discardActive_) {
                                    completion_(std::move(partial));
                                }
                            },
                            Qt::QueuedConnection);
                    });
            }
            catch (const std::exception&) {
                result->status = PreviewStatus::Unreadable;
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
