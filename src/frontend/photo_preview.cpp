#include "photo_preview.hpp"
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
#include <QPainter>
#include <QRgba64>
#include <QScreen>
#include <QThread>
#include <QTimer>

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
            if (result.hasManagedRgb()) {
                static const imaging::ProfileInput noProfile;
                auto managed = renderManagedPhoto(result.raster,
                    result.embeddedProfile ? *result.embeddedProfile : noProfile,
                    result.rawRaster.get(), result.recipe, maxPreviewEdge, true,
                    outputVersion(result.interpretation));
                result.image = std::move(managed.image);
                result.canonical = std::move(managed.canonical);
                if (result.source) {
                    result.source->inputProfile = std::move(managed.input);
                }
                histogram = managed.histogram;
            }
            else {
                result.image
                    = renderPhoto(result.raster, result.linearInput, result.recipe, &histogram);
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
            imaging::ProfileInput* profile = nullptr)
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
            SourceThumbnailTiming* timing = nullptr)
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
            auto image = decodeJpegBytes(encoded, maxEdge, status, profile);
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
                        manage ? &profile : nullptr);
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
                        manage ? &profile : nullptr);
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
                    result.status, &hash, manage ? &profile : nullptr);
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

    PhotoPreviewView::~PhotoPreviewView() = default;

    void PhotoPreviewView::showPreview(QImage image, const QString& placeholder,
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
            const auto profile = screen && display_->provider ? display_->provider->profile(*screen)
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
        }
        catch (const std::exception&) {
            display_->conversion.reset();
            display_->legacyConversion.reset();
            display_->queried = false;
        }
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
