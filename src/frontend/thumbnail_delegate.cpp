#include "thumbnail_delegate.hpp"
#include "application/move_source_cleanup.hpp"
#include "catalog_photo_model.hpp"
#include "photo_preview.hpp"

#include <QCache>
#include <QElapsedTimer>
#include <QListView>
#include <QPixmap>
#include <QScrollBar>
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
        constexpr int thumbnailEdge = 128;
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
            std::vector<std::filesystem::path> sources;
        };

        struct CachedThumbnail final {
            qint64 checkedAt;
            std::vector<SourceStamp> stamps;
            QIcon icon;
        };

        struct ThumbnailResult final {
            std::vector<SourceStamp> stamps;
            QImage image;
            bool unchanged { false };
        };

        ThumbnailResult loadThumbnail(const ThumbnailRequest& request,
            const std::optional<std::vector<SourceStamp>>& previous)
        {
            ThumbnailResult result;
            result.stamps.reserve(request.sources.size());
            auto* thread = QThread::currentThread();
            for (const auto& path : request.sources) {
                if (thread->isInterruptionRequested()) {
                    return { };
                }
                result.stamps.push_back(stampSource(path));
            }
            if (previous && *previous == result.stamps) {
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
                PreviewStatus status { };
                auto image = classifyPhotoFile(request.sources[index]) == PhotoFileType::Raw
                    ? readEmbeddedRawThumbnail(source.resolvedPath, thumbnailEdge)
                    : readBoundedJpeg(source.resolvedPath, thumbnailEdge, status);
                if (!image.isNull() && stampSource(request.sources[index]) == source) {
                    result.image = std::move(image);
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
        connect(&state_->refresh, &QTimer::timeout, this, [this] { view_.viewport()->update(); });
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
            state_->refresh.start();
        }
        else {
            state_->refresh.stop();
            clearRequests();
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
        const auto* cached = state_->cache.object(row);
        return cached ? cached->icon : QIcon { };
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
        if (!photo || !photo->primaryPath) {
            return;
        }
        ThumbnailRequest request { row, { } };
        const auto type = classifyPhotoFile(*photo->primaryPath);
        if (type == PhotoFileType::Jpeg) {
            request.sources.push_back(*photo->primaryPath);
        }
        else if (type == PhotoFileType::Raw) {
            for (const auto& path : photo->companionPaths) {
                if (isJpegPreviewCandidate(type, AssetRole::Companion, path)) {
                    request.sources.push_back(path);
                }
            }
            request.sources.push_back(*photo->primaryPath);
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
        if (const auto* cached = state_->cache.object(row)) {
            previous = cached->stamps;
        }
        const auto result = std::make_shared<ThumbnailResult>();
        auto* worker = QThread::create(
            [request = std::move(request), previous = std::move(previous), result] {
                try {
                    *result = loadThumbnail(request, previous);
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
                    const auto icon = result->image.isNull()
                        ? QIcon { }
                        : QIcon { QPixmap::fromImage(result->image) };
                    state_->cache.insert(
                        row, new CachedThumbnail { now, std::move(result->stamps), icon });
                    view_.viewport()->update();
                }
            }
            startPending();
        });
        worker->start();
    }

} // namespace darkroom::frontend
