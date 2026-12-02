#include "thumbnail_delegate.hpp"
#include "application/move_source_cleanup.hpp"
#include "catalog_photo_model.hpp"
#include "managed_render.hpp"
#include "monitor_profile_provider.hpp"
#include "photo_preview.hpp"
#include "thumbnail_cache.hpp"
#include "core/file_hasher.hpp"

#include <QCache>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QListView>
#include <QPixmap>
#include <QScrollBar>
#include <QScreen>
#include <QStyle>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <deque>
#include <exception>
#include <optional>
#include <utility>
#include <vector>

namespace darkroom::frontend {

    namespace {
        constexpr int thumbnailEdge = sourceThumbnailEdge;
        constexpr int cellWidth = 156;
        constexpr int cellHeight = 160;
        constexpr int cacheEntries = 128;
        constexpr std::size_t pendingLimit = 32;
        constexpr int refreshMs = 1500;

        struct SourceStamp final {
            std::filesystem::path resolvedPath;
            std::optional<MoveSourceState> fingerprint;

            bool operator==(const SourceStamp& other) const
            {
                return resolvedPath == other.resolvedPath && fingerprint == other.fingerprint;
            }
        };

        SourceStamp stampSource(const std::filesystem::path& path)
        {
            auto fingerprint = readMoveSourceState(path);
            if (fingerprint) {
                return { path, fingerprint };
            }
            // A catalog path may refer to a JPEG through a symlink.
            std::error_code error;
            auto resolved = std::filesystem::canonical(path, error);
            if (!error && resolved != path) {
                fingerprint = readMoveSourceState(resolved);
                return { std::move(resolved), fingerprint };
            }
            return { path, std::nullopt };
        }

        struct ThumbnailRequest final {
            int row;
            std::vector<CatalogAssetPath> sources;
            QString catalog;
        };

        struct CachedThumbnail final {
            qint64 checkedAt;
            std::vector<SourceStamp> stamps;
            SourceThumbnail source;
            std::optional<FileHash> displayProfile;
            QIcon icon;
        };

        struct ThumbnailResult final {
            std::vector<SourceStamp> stamps;
            SourceThumbnail source;
            bool unchanged { false };
        };

        ThumbnailResult loadThumbnail(const ThumbnailRequest& request,
            const std::optional<std::vector<SourceStamp>>& previous,
            const std::optional<FileHash>& previousKey, const ThumbnailCache& cache)
        {
            ThumbnailResult result;
            result.stamps.reserve(request.sources.size());
            auto* thread = QThread::currentThread();
            for (const auto& path : request.sources) {
                if (thread->isInterruptionRequested()) {
                    return { };
                }
                result.stamps.push_back(stampSource(path.path));
            }
            if (previous && *previous == result.stamps) {
                if (previousKey) {
                    cache.touch(request.catalog, *previousKey);
                }
                result.unchanged = true;
                return result;
            }
            for (std::size_t index = 0; index < result.stamps.size(); ++index) {
                if (thread->isInterruptionRequested()) {
                    return { };
                }
                const auto& source = result.stamps[index];
                if (!source.fingerprint) {
                    continue;
                }
                const auto& candidate = request.sources[index];
                const bool raw = classifyPhotoFile(candidate.path) == PhotoFileType::Raw;
                const auto mode = raw             ? RawSourceMode::Embedded
                    : request.sources.size() == 1 ? RawSourceMode::Canonical
                                                  : RawSourceMode::Companion;
                const SourceThumbnailSpec spec { { SourceInterpretationVersion::RawNativeV1, mode,
                    EncodedColorVersion::IccV1 } };
                auto thumbnail = loadSourceThumbnail(cache, request.catalog, candidate.id,
                    source.resolvedPath, raw ? PhotoFileType::Raw : PhotoFileType::Jpeg, spec);
                if (!thumbnail.image.isNull() && stampSource(candidate.path) == source) {
                    result.source = std::move(thumbnail);
                    break;
                }
            }
            return result;
        }
    } // namespace

    struct ThumbnailDelegate::State final {
        QCache<int, CachedThumbnail> cache { cacheEntries };
        QElapsedTimer clock;
        QTimer refresh;
        QTimer dispatch;
        QIcon placeholder;
        ThumbnailCache persistent { ThumbnailCache::defaultRoot() };
        QString catalog;
        std::unique_ptr<MonitorProfileProvider> monitor { systemMonitorProfiles() };
        std::optional<FileHash> monitorCandidate;
        std::optional<FileHash> displayProfile;
        std::optional<imaging::IccTransform> displayTransform;
        std::deque<ThumbnailRequest> pending;
        QThread* active { nullptr };
        int activeRow { -1 };
        bool discardActive { false };
        bool grid { false };
    };

    ThumbnailDelegate::ThumbnailDelegate(QListView& view, CatalogPhotoModel& model)
        : QStyledItemDelegate { &view }, view_ { view }, model_ { model },
          state_ { std::make_unique<State>() }
    {
        state_->clock.start();
        state_->placeholder = view_.style()->standardIcon(QStyle::SP_FileIcon);
        state_->refresh.setInterval(refreshMs);
        state_->dispatch.setSingleShot(true);
        connect(&state_->refresh, &QTimer::timeout, this, [this] {
            if (view_.isVisible()) {
                refreshDisplayProfile();
            }
            view_.viewport()->update();
        });
        connect(&state_->dispatch, &QTimer::timeout, this, &ThumbnailDelegate::startPending);
        connect(view_.verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
            if (state_->grid) {
                state_->pending.clear();
                view_.viewport()->update();
            }
        });
        const auto resetCache = [this] {
            clearRequests();
            state_->cache.clear();
        };
        connect(&model_, &QAbstractItemModel::modelAboutToBeReset, this, resetCache);
        connect(&model_, &QAbstractItemModel::rowsAboutToBeRemoved, this, resetCache);
        connect(&model_, &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex& first, const QModelIndex& last, const QVector<int>& roles) {
                if (!roles.isEmpty() && !roles.contains(Qt::ToolTipRole)) {
                    return;
                }
                for (int row = first.row(); row <= last.row(); ++row) {
                    state_->cache.remove(row);
                }
                auto& pending = state_->pending;
                pending.erase(std::remove_if(pending.begin(), pending.end(),
                                  [&](const auto& request) {
                                      return first.row() <= request.row
                                          && request.row <= last.row();
                                  }),
                    pending.end());
                if (state_->active && first.row() <= state_->activeRow
                    && state_->activeRow <= last.row()) {
                    state_->discardActive = true;
                    state_->active->requestInterruption();
                }
            });
    }

    ThumbnailDelegate::~ThumbnailDelegate()
    {
        clearRequests();
        if (state_->active) {
            state_->active->wait();
        }
    }

    void ThumbnailDelegate::setGridEnabled(bool enabled)
    {
        state_->grid = enabled;
        view_.setViewMode(enabled ? QListView::IconMode : QListView::ListMode);
        view_.setMovement(QListView::Static);
        view_.setWrapping(enabled);
        view_.setResizeMode(QListView::Adjust);
        view_.setLayoutMode(QListView::Batched);
        view_.setGridSize(enabled ? QSize { cellWidth, cellHeight } : QSize { });
        view_.setIconSize(enabled ? QSize { thumbnailEdge, thumbnailEdge } : QSize { });
        if (enabled) {
            refreshDisplayProfile();
            state_->refresh.start();
        }
        else {
            state_->refresh.stop();
            clearRequests();
        }
        view_.viewport()->update();
    }

    void ThumbnailDelegate::setCatalog(const QString& path)
    {
        clearRequests();
        state_->cache.clear();
        state_->catalog = ThumbnailCache::catalogNamespace(path);
    }

    void ThumbnailDelegate::setPersistentCache(ThumbnailCache cache)
    {
        clearRequests();
        state_->cache.clear();
        state_->persistent = std::move(cache);
        view_.viewport()->update();
    }

    void ThumbnailDelegate::setMonitorProfileProvider(
        std::unique_ptr<MonitorProfileProvider> provider)
    {
        state_->monitor = std::move(provider);
        refreshDisplayProfile();
    }

    void ThumbnailDelegate::refreshDisplayProfile()
    {
        const auto* screen = QGuiApplication::screenAt(
            view_.viewport()->mapToGlobal(view_.viewport()->rect().center()));
        if (!screen) {
            screen = view_.window()->screen();
        }
        try {
            const auto profile = screen && state_->monitor ? state_->monitor->profile(*screen)
                                                           : imaging::ProfileInput { };
            const auto hash = profile.bytes.empty()
                ? std::optional<FileHash> { }
                : std::optional<FileHash> { hashBytes(profile.bytes.data(), profile.bytes.size()) };
            if (hash == state_->monitorCandidate) {
                return;
            }
            state_->monitorCandidate = hash;
            state_->displayTransform.reset();
            if (hash && *hash != imaging::canonicalSrgbFingerprint()) {
                state_->displayTransform = imaging::IccTransform::create(
                    imaging::canonicalSrgbProfile(), profile.bytes, true);
            }
            state_->displayProfile = state_->displayTransform ? hash : std::nullopt;
        }
        catch (const std::exception&) {
            state_->monitorCandidate.reset();
            state_->displayTransform.reset();
            state_->displayProfile.reset();
        }
        view_.viewport()->update();
    }

    void ThumbnailDelegate::clearRequests()
    {
        state_->pending.clear();
        state_->dispatch.stop();
        if (state_->active) {
            state_->discardActive = true;
            state_->active->requestInterruption();
        }
    }

    QIcon ThumbnailDelegate::cachedThumbnail(int row) const
    {
        auto* cached = state_->cache.object(row);
        if (!cached || cached->source.image.isNull()) {
            return { };
        }
        if (cached->icon.isNull() || cached->displayProfile != state_->displayProfile) {
            auto image = state_->displayTransform
                ? transformDisplay(cached->source.image, *state_->displayTransform)
                : QImage { };
            cached->icon
                = QIcon { QPixmap::fromImage(image.isNull() ? cached->source.image : image) };
            cached->displayProfile = state_->displayProfile;
        }
        return cached->icon;
    }

    void ThumbnailDelegate::paint(
        QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const
    {
        const auto marks = index.data(Qt::AccessibleDescriptionRole).toString();
        if (!state_->grid && marks.isEmpty()) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        if (state_->grid) {
            queueThumbnail(index);
        }
        QStyleOptionViewItem cell { option };
        initStyleOption(&cell, index);
        if (!marks.isEmpty()) {
            cell.text += QStringLiteral("  (%1)").arg(marks);
        }
        if (!state_->grid) {
            view_.style()->drawControl(QStyle::CE_ItemViewItem, &cell, painter, &view_);
            return;
        }
        const auto icon = cachedThumbnail(index.row());
        cell.icon = icon.isNull() ? state_->placeholder : icon;
        cell.features |= QStyleOptionViewItem::HasDecoration;
        cell.decorationSize = { thumbnailEdge, thumbnailEdge };
        cell.decorationPosition = QStyleOptionViewItem::Top;
        cell.decorationAlignment = Qt::AlignCenter;
        cell.displayAlignment = Qt::AlignHCenter;
        view_.style()->drawControl(QStyle::CE_ItemViewItem, &cell, painter, &view_);
    }

    QSize ThumbnailDelegate::sizeHint(
        const QStyleOptionViewItem& option, const QModelIndex& index) const
    {
        return state_->grid ? QSize { cellWidth, cellHeight }
                            : QStyledItemDelegate::sizeHint(option, index);
    }

    void ThumbnailDelegate::queueThumbnail(const QModelIndex& index) const
    {
        const int row = index.row();
        if (const auto* cached = state_->cache.object(row);
            cached && state_->clock.elapsed() - cached->checkedAt < refreshMs) {
            return;
        }
        auto& pending = state_->pending;
        if ((row == state_->activeRow && !state_->discardActive)
            || std::any_of(pending.begin(), pending.end(),
                [row](const auto& job) { return job.row == row; })) {
            return;
        }
        const auto* photo = model_.photoAt(index);
        if (!photo || !photo->primary) {
            return;
        }
        ThumbnailRequest request { row, { }, state_->catalog };
        const auto type = classifyPhotoFile(photo->primary->path);
        if (type == PhotoFileType::Jpeg) {
            request.sources.push_back(*photo->primary);
        }
        else if (type == PhotoFileType::Raw) {
            for (const auto& asset : photo->companions) {
                if (isJpegPreviewCandidate(type, AssetRole::Companion, asset.path)) {
                    request.sources.push_back(asset);
                }
            }
            request.sources.push_back(*photo->primary);
        }
        if (request.sources.empty()) {
            return;
        }
        if (pending.size() == pendingLimit) {
            pending.pop_front();
        }
        pending.push_back(std::move(request));
        if (!state_->active && !state_->dispatch.isActive()) {
            state_->dispatch.start(0);
        }
    }

    void ThumbnailDelegate::startPending()
    {
        if (state_->active || state_->pending.empty()) {
            return;
        }
        auto request = std::move(state_->pending.front());
        state_->pending.pop_front();
        const auto row = request.row;
        std::optional<std::vector<SourceStamp>> previous;
        std::optional<FileHash> previousKey;
        if (const auto* cached = state_->cache.object(row)) {
            previous = cached->stamps;
            previousKey = cached->source.key;
        }
        const auto result = std::make_shared<ThumbnailResult>();
        auto* worker
            = QThread::create([request = std::move(request), previous = std::move(previous),
                                  previousKey, cache = state_->persistent, result] {
                  try {
                      *result = loadThumbnail(request, previous, previousKey, cache);
                  }
                  catch (const std::exception&) {
                      // Leave a placeholder if a source cannot be inspected or decoded.
                  }
              });
        worker->setParent(this);
        state_->active = worker;
        state_->activeRow = row;
        state_->discardActive = false;
        connect(worker, &QThread::finished, this, [this, worker, row, result] {
            worker->wait();
            worker->deleteLater();
            state_->active = nullptr;
            state_->activeRow = -1;
            if (!state_->discardActive) {
                const auto now = state_->clock.elapsed();
                if (result->unchanged) {
                    if (auto* cached = state_->cache.object(row)) {
                        cached->checkedAt = now;
                    }
                }
                else {
                    state_->cache.insert(row,
                        new CachedThumbnail {
                            now, std::move(result->stamps), std::move(result->source), { }, { } });
                    view_.viewport()->update();
                }
            }
            startPending();
        });
        worker->start();
    }

} // namespace darkroom::frontend
