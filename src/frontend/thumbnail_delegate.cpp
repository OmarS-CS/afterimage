#include "thumbnail_delegate.hpp"
#include "application/move_source_cleanup.hpp"
#include "catalog_photo_model.hpp"
#include "edited_thumbnail.hpp"
#include "managed_render.hpp"
#include "monitor_profile_provider.hpp"
#include "photo_preview.hpp"
#include "qt_path.hpp"
#include "thumbnail_cache.hpp"
#include "core/file_hasher.hpp"

#include <QCache>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QListView>
#include <QPixmap>
#include <QPersistentModelIndex>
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

namespace afterimage::frontend {

    namespace {
        constexpr int thumbnailEdge = sourceThumbnailEdge;
        constexpr int cellWidth = 156;
        constexpr int cellHeight = 160;
        constexpr int cacheEntries = 128;
        constexpr std::size_t pendingLimit = 32;
        constexpr int refreshMs = 1500;

        struct ThumbnailRequest final {
            int row;
            std::vector<CatalogAssetPath> sources;
            QString catalog;
            qint64 queuedNs { };
        };

        struct CachedThumbnail final {
            qint64 checkedAt;
            std::vector<ThumbnailSourceStamp> stamps;
            SourceThumbnail source;
            std::optional<FileHash> displayProfile;
            QIcon icon;
        };

        struct ThumbnailResult final {
            std::vector<ThumbnailSourceStamp> stamps;
            SourceThumbnail source;
            bool unchanged { false };
        };

        ThumbnailResult loadThumbnail(const ThumbnailRequest& request,
            const std::optional<std::vector<ThumbnailSourceStamp>>& previous,
            const std::optional<FileHash>& previousKey, const ThumbnailCache& cache,
            SourceThumbnailTiming* timing, SourceHashBackend backend)
        {
            ThumbnailResult result;
            result.stamps.reserve(request.sources.size());
            auto* thread = QThread::currentThread();
            QElapsedTimer timer;
            if (timing)
                timer.start();
            for (const auto& path : request.sources) {
                if (thread->isInterruptionRequested()) {
                    return { };
                }
                result.stamps.push_back(stampThumbnailSource(path.path));
            }
            if (timing)
                timing->verificationNs += timer.nsecsElapsed();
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
                auto thumbnail = prepareSourceThumbnail(cache, request.catalog, candidate.id,
                    source.resolvedPath, raw ? PhotoFileType::Raw : PhotoFileType::Jpeg, spec,
                    timing, backend);
                if (timing)
                    timer.start();
                const bool current = !thumbnail.image.isNull()
                    && stampThumbnailSource(candidate.path) == source;
                if (timing)
                    timing->verificationNs += timer.nsecsElapsed();
                if (current) {
                    result.source = std::move(thumbnail);
                    break;
                }
            }
            return result;
        }

        struct EditedRequest final {
            PhotoId photo;
            QString id;
            QPersistentModelIndex index;
        };

        struct CachedEditedThumbnail final {
            qint64 checkedAt;
            EditedThumbnailObservation thumbnail;
            std::optional<FileHash> displayProfile;
            QIcon icon;
        };

        QString photoKey(const PhotoId& photo) { return QString::fromStdString(photo.toString()); }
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
        bool editedEnabled { true };
        bool exportPaused { false };
        std::filesystem::path catalogFile;
        QCache<QString, CachedEditedThumbnail> editedCache { editedThumbnailMemoryEntries };
        ThumbnailCache editedPersistent { defaultEditedThumbnailCache() };
        std::deque<EditedRequest> editedPending;
        QTimer editedDispatch;
        QThread* activeEdited { nullptr };
        QString activeEditedId;
        QString savingEditedId;
        bool discardEdited { false };
        SourceTrace sourceTrace;
        PublicationTrace publicationTrace;
        std::function<void()> beforePublication;
        SourceQueueStudy sourceStudy;
        std::uint64_t sourceRequestId {};
        bool sourcePresented {};
        bool earlyDelivery { true };
        qint64 obsoleteSinceNs {};
#ifdef _WIN32
        SourceHashBackend sourceBackend { SourceHashBackend::Windows };
#else
        SourceHashBackend sourceBackend { SourceHashBackend::Portable };
#endif
        bool cancelOffscreenSource { true };
    };

    void ThumbnailDelegate::setSourceThumbnailTrace(SourceTrace trace)
    {
        state_->sourceTrace = std::move(trace);
    }

    void ThumbnailDelegate::configureSourceQueueStudy(bool cancelOffscreen, SourceHashBackend backend,
        bool earlyDelivery)
    {
        state_->sourceStudy = {};
        state_->cancelOffscreenSource = cancelOffscreen;
        state_->sourceBackend = backend;
        state_->earlyDelivery = earlyDelivery;
    }

    void ThumbnailDelegate::setSourcePublicationTrace(PublicationTrace trace)
    {
        state_->publicationTrace = std::move(trace);
    }

    void ThumbnailDelegate::setBeforeSourcePublication(std::function<void()> hook)
    {
        state_->beforePublication = std::move(hook);
    }

    SourceQueueStudy ThumbnailDelegate::sourceQueueStudy() const { return state_->sourceStudy; }
    bool ThumbnailDelegate::sourceThumbnailWorkActive() const { return state_->active != nullptr; }

    bool ThumbnailDelegate::editedThumbnailWorkActive() const
    {
        return state_->activeEdited && state_->activeEdited->isRunning();
    }

    bool ThumbnailDelegate::hasSourceThumbnail(int row) const
    {
        const auto* cached = state_->cache.object(row);
        return cached && !cached->source.image.isNull();
    }

    ThumbnailDelegate::ThumbnailDelegate(QListView& view, CatalogPhotoModel& model)
        : QStyledItemDelegate { &view }, view_ { view }, model_ { model },
          state_ { std::make_unique<State>() }
    {
        state_->clock.start();
        state_->placeholder = view_.style()->standardIcon(QStyle::SP_FileIcon);
        state_->refresh.setInterval(refreshMs);
        state_->dispatch.setSingleShot(true);
        state_->editedDispatch.setSingleShot(true);
        connect(&state_->refresh, &QTimer::timeout, this, [this] {
            if (view_.isVisible()) {
                refreshDisplayProfile();
            }
            view_.viewport()->update();
        });
        connect(&state_->dispatch, &QTimer::timeout, this, [this] {
            reconcileSourceViewport();
            startPending();
        });
        connect(&state_->editedDispatch, &QTimer::timeout, this,
            &ThumbnailDelegate::startEditedPending);
        const auto scrolled = [this] {
            if (state_->grid) {
                dropPending();
                if (state_->active && (state_->sourceTrace || state_->cancelOffscreenSource))
                    state_->dispatch.start(0);
                state_->editedPending.clear();
                view_.viewport()->update();
            }
        };
        connect(view_.verticalScrollBar(), &QScrollBar::valueChanged, this, scrolled);
        connect(view_.horizontalScrollBar(), &QScrollBar::valueChanged, this, scrolled);
        const auto resetCache = [this] {
            clearRequests();
            clearEditedRequests();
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
                    if (const auto* item = model_.photoAt(model_.index(row, 0)))
                        invalidateEditedThumbnail(item->photo.id());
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
        clearEditedRequests();
        if (state_->activeEdited) {
            state_->activeEdited->requestInterruption();
            state_->activeEdited->wait();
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
            clearEditedRequests();
        }
        view_.viewport()->update();
    }

    void ThumbnailDelegate::setCatalog(const QString& path)
    {
        clearRequests();
        state_->cache.clear();
        state_->catalog = ThumbnailCache::catalogNamespace(path);
        clearEditedRequests();
        if (state_->activeEdited)
            state_->activeEdited->requestInterruption();
        state_->editedCache.clear();
        state_->catalogFile = nativePath(path);
    }

    void ThumbnailDelegate::setEditedPersistentCache(ThumbnailCache cache)
    {
        clearEditedRequests();
        state_->editedCache.clear();
        state_->editedPersistent = std::move(cache);
        view_.viewport()->update();
    }

    void ThumbnailDelegate::setEditedEnabled(bool enabled)
    {
        state_->editedEnabled = enabled;
        if (!enabled)
            clearEditedRequests();
        view_.viewport()->update();
    }

    void ThumbnailDelegate::setExportPaused(bool paused)
    {
        state_->exportPaused = paused;
        if (paused) {
            clearRequests();
            clearEditedRequests();
            if (state_->activeEdited) state_->activeEdited->requestInterruption();
        }
        view_.viewport()->update();
    }

    void ThumbnailDelegate::invalidateEditedThumbnail(const PhotoId& photo)
    {
        const auto id = photoKey(photo);
        state_->editedCache.remove(id);
        if (state_->activeEditedId == id)
            state_->discardEdited = true;
        view_.viewport()->update();
    }

    void ThumbnailDelegate::setEditedRecipeSaving(const PhotoId& photo, bool saving)
    {
        state_->savingEditedId = saving ? photoKey(photo) : QString { };
        invalidateEditedThumbnail(photo);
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
        dropPending();
        state_->dispatch.stop();
        if (state_->active) {
            state_->discardActive = true;
            state_->active->requestInterruption();
        }
    }

    void ThumbnailDelegate::dropPending()
    {
        if (state_->sourceTrace)
            state_->sourceStudy.dropped += static_cast<int>(state_->pending.size());
        state_->pending.clear();
    }

    void ThumbnailDelegate::reconcileSourceViewport()
    {
        if (!state_->active || state_->discardActive || state_->obsoleteSinceNs)
            return;
        const auto* worker = state_->active;
        const auto index = model_.index(state_->activeRow, 0);
        if (index.isValid() && view_.visualRect(index).intersects(view_.viewport()->rect()))
            return;
        if (state_->active != worker || state_->discardActive)
            return;
        state_->obsoleteSinceNs = state_->clock.nsecsElapsed();
        if (state_->cancelOffscreenSource) {
            state_->discardActive = true;
            state_->active->requestInterruption();
        }
    }

    QIcon ThumbnailDelegate::cachedThumbnail(int row) const
    {
        const auto iconFor = [&](auto& cached, const QImage& pixels) {
            if (cached.icon.isNull() || cached.displayProfile != state_->displayProfile) {
                const auto remapped = state_->displayTransform
                    ? transformDisplay(pixels, *state_->displayTransform)
                    : QImage { };
                cached.icon = QIcon { QPixmap::fromImage(remapped.isNull() ? pixels : remapped) };
                cached.displayProfile = state_->displayProfile;
            }
            return cached.icon;
        };
        if (state_->grid && state_->editedEnabled) {
            if (const auto* photo = model_.photoAt(model_.index(row, 0))) {
                if (auto* edited = state_->editedCache.object(photoKey(photo->photo.id()));
                    edited && !edited->thumbnail.image.isNull())
                    return iconFor(*edited, edited->thumbnail.image);
            }
        }
        auto* cached = state_->cache.object(row);
        return cached && !cached->source.image.isNull() ? iconFor(*cached, cached->source.image)
                                                        : QIcon { };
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
            if (option.rect.intersects(view_.viewport()->rect()))
                queueEditedThumbnail(index);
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
        if (state_->exportPaused) return;
        const int row = index.row();
        if (const auto* cached = state_->cache.object(row);
            cached && state_->clock.elapsed() - cached->checkedAt < refreshMs) {
            return;
        }
        auto& pending = state_->pending;
        if ((row == state_->activeRow && !state_->discardActive)
            || std::any_of(pending.begin(), pending.end(),
                [row](const auto& job) { return job.row == row; })) {
            if (state_->sourceTrace)
                ++state_->sourceStudy.deduplicated;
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
            if (state_->sourceTrace)
                ++state_->sourceStudy.dropped;
            pending.pop_front();
        }
        if (state_->sourceTrace)
            request.queuedNs = state_->clock.nsecsElapsed();
        pending.push_back(std::move(request));
        if (state_->sourceTrace) {
            ++state_->sourceStudy.accepted;
            state_->sourceStudy.peakPending
                = std::max(state_->sourceStudy.peakPending, static_cast<int>(pending.size()));
        }
        if (!state_->active && !state_->dispatch.isActive()) {
            state_->dispatch.start(0);
        }
    }

    void ThumbnailDelegate::startPending()
    {
        if (state_->exportPaused || state_->active || state_->pending.empty()) {
            return;
        }
        auto request = std::move(state_->pending.front());
        state_->pending.pop_front();
        const auto row = request.row;
        std::optional<std::vector<ThumbnailSourceStamp>> previous;
        std::optional<FileHash> previousKey;
        if (const auto* cached = state_->cache.object(row)) {
            previous = cached->stamps;
            previousKey = cached->source.key;
        }
        const auto result = std::make_shared<ThumbnailResult>();
        const auto requestId = ++state_->sourceRequestId;
        state_->sourcePresented = false;
        const auto present = [this, row, requestId, result](
                                 const SourceThumbnailTiming* stages, qint64 queue, qint64 readyNs) {
            if (!state_->active || state_->sourceRequestId != requestId || state_->discardActive
                || state_->sourcePresented)
                return;
            state_->sourcePresented = true;
            const auto now = state_->clock.elapsed();
            if (result->unchanged) {
                if (auto* cached = state_->cache.object(row))
                    cached->checkedAt = now;
                return;
            }
            if (stages && state_->sourceTrace && !result->source.image.isNull()) {
                ++state_->sourceStudy.delivered;
                state_->sourceTrace(row, *stages, queue, state_->clock.nsecsElapsed() - readyNs);
            }
            state_->cache.insert(row,
                new CachedThumbnail { now, result->stamps, result->source, { }, { } });
            view_.viewport()->update();
        };
        struct TraceSample final {
            SourceThumbnailTiming stages;
            qint64 queueNs { };
            qint64 workerFinishedNs { };
            qint64 workerStartedNs { };
            qint64 publicationDoneNs {};
            bool published {};
        };
        const auto trace = state_->sourceTrace && request.queuedNs
            ? std::make_shared<TraceSample>() : nullptr;
        if (trace)
            ++state_->sourceStudy.started;
        const auto queuedNs = request.queuedNs;
        auto* worker
            = QThread::create([this, present, request = std::move(request), previous = std::move(previous),
                                  previousKey, cache = state_->persistent, result, trace,
                                  clock = state_->clock, backend = state_->sourceBackend,
                                  early = state_->earlyDelivery, before = state_->beforePublication] {
                  if (trace) {
                      trace->workerStartedNs = clock.nsecsElapsed();
                      trace->queueNs = trace->workerStartedNs - request.queuedNs;
                  }
                  try {
                      *result = loadThumbnail(request, previous, previousKey, cache,
                          trace ? &trace->stages : nullptr, backend);
                      if (result->source.key && !result->source.diskHit
                          && !QThread::currentThread()->isInterruptionRequested()) {
                          if (early) {
                              const auto ready = clock.nsecsElapsed();
                              auto stages = trace ? trace->stages : SourceThumbnailTiming {};
                              if (trace)
                                  stages.serviceNs = ready - trace->workerStartedNs;
                              const auto queue = trace ? trace->queueNs : 0;
                              const bool measured = static_cast<bool>(trace);
                              QMetaObject::invokeMethod(this, [present, stages, queue, ready, measured] {
                                  present(measured ? &stages : nullptr, queue, ready);
                              }, Qt::QueuedConnection);
                          }
                          if (before)
                              before();
                          const bool stored = publishSourceThumbnail(cache, request.catalog,
                              result->source, thumbnailEdge, trace ? &trace->stages : nullptr);
                          if (trace) {
                              trace->publicationDoneNs = clock.nsecsElapsed();
                              trace->published = stored;
                          }
                      }
                  }
                  catch (const std::exception&) {
                      // Leave a placeholder if a source cannot be inspected or decoded.
                  }
                  if (trace)
                      trace->workerFinishedNs = clock.nsecsElapsed();
              });
        worker->setParent(this);
        state_->active = worker;
        state_->activeRow = row;
        state_->discardActive = false;
        state_->obsoleteSinceNs = 0;
        connect(worker, &QThread::finished, this, [this, worker, row, queuedNs, present, trace] {
            worker->wait();
            worker->deleteLater();
            if (trace && state_->sourceTrace) {
                auto& stats = state_->sourceStudy;
                const auto service = trace->workerFinishedNs - trace->workerStartedNs;
                trace->stages.serviceNs = service;
                ++stats.finished;
                stats.serviceNs += service;
                if (state_->obsoleteSinceNs) {
                    ++stats.obsolete;
                    stats.obsoleteServiceNs +=
                        std::max(qint64(0), trace->workerFinishedNs
                            - std::max(state_->obsoleteSinceNs, trace->workerStartedNs));
                }
                stats.interrupted += state_->discardActive;
            }
            present(trace ? &trace->stages : nullptr, trace ? trace->queueNs : 0,
                trace ? trace->workerFinishedNs : 0);
            if (trace && trace->publicationDoneNs && state_->publicationTrace)
                state_->publicationTrace(row, trace->publicationDoneNs - queuedNs,
                    trace->stages.storeNs, trace->published);
            state_->active = nullptr;
            state_->activeRow = -1;
            startPending();
        });
        worker->start();
    }

    bool ThumbnailDelegate::visibleGridIndex(const QModelIndex& index) const
    {
        return state_->grid && state_->editedEnabled && view_.isVisible() && index.isValid()
            && view_.visualRect(index).intersects(view_.viewport()->rect());
    }

    void ThumbnailDelegate::clearEditedRequests()
    {
        state_->editedPending.clear();
        state_->editedDispatch.stop();
        state_->discardEdited = true;
    }

    void ThumbnailDelegate::queueEditedThumbnail(const QModelIndex& index) const
    {
        if (state_->exportPaused || !state_->editedEnabled || !view_.isVisible() || state_->catalogFile.empty()
            || !state_->cache.contains(index.row()))
            return;
        const auto* row = model_.photoAt(index);
        if (!row)
            return;
        const auto id = photoKey(row->photo.id());
        if (id == state_->savingEditedId)
            return;
        if (const auto* cached = state_->editedCache.object(id);
            cached && state_->clock.elapsed() - cached->checkedAt < refreshMs)
            return;
        auto& pending = state_->editedPending;
        if ((id == state_->activeEditedId && !state_->discardEdited)
            || std::any_of(
                pending.begin(), pending.end(), [&](const auto& job) { return job.id == id; }))
            return;
        if (pending.size() == pendingLimit)
            pending.pop_back();
        pending.push_back({ row->photo.id(), id, QPersistentModelIndex(index) });
        if (!state_->activeEdited && !state_->editedDispatch.isActive())
            state_->editedDispatch.start(0);
    }

    void ThumbnailDelegate::startEditedPending()
    {
        if (state_->exportPaused || state_->activeEdited)
            return;
        auto& pending = state_->editedPending;
        std::optional<EditedRequest> visible;
        while (!pending.empty()) {
            // Querying the rectangle can run Qt layout and emit scrollbar changes,
            // which clear the pending queue.
            auto candidate = std::move(pending.front());
            pending.pop_front();
            if (visibleGridIndex(candidate.index) && candidate.id != state_->savingEditedId) {
                visible.emplace(std::move(candidate));
                break;
            }
        }
        if (!visible)
            return;
        auto request = std::move(*visible);
        std::optional<EditedThumbnailObservation> previous;
        if (const auto* item = state_->editedCache.object(request.id))
            previous = item->thumbnail;
        const auto result = std::make_shared<EditedThumbnailObservation>();
        auto* worker = QThread::create(
            [this, photo = request.photo, id = request.id, previous = std::move(previous), result,
                catalog = state_->catalogFile, nameSpace = state_->catalog,
                cache = state_->editedPersistent] {
                *result = loadEditedThumbnail(
                    catalog, photo, nameSpace, cache, previous ? &*previous : nullptr, [this, id] {
                        QMetaObject::invokeMethod(
                            this,
                            [this, id] {
                                if (state_->activeEditedId == id && !state_->discardEdited) {
                                    state_->editedCache.remove(id);
                                    view_.viewport()->update();
                                }
                            },
                            Qt::QueuedConnection);
                    });
            });
        worker->setParent(this);
        state_->activeEdited = worker;
        state_->activeEditedId = request.id;
        state_->discardEdited = false;
        connect(worker, &QThread::finished, this, [this, worker, request, result] {
            worker->wait();
            worker->deleteLater();
            state_->activeEdited = nullptr;
            state_->activeEditedId.clear();
            if (!state_->discardEdited && visibleGridIndex(request.index)) {
                if (result->outcome == EditedThumbnailOutcome::Stale) {
                    state_->editedCache.remove(request.id);
                }
                else {
                    auto* item = state_->editedCache.object(request.id);
                    if (item && result->outcome == EditedThumbnailOutcome::Memory)
                        item->checkedAt = state_->clock.elapsed();
                    else
                        state_->editedCache.insert(request.id,
                            new CachedEditedThumbnail {
                                state_->clock.elapsed(), std::move(*result), { }, { } });
                }
                view_.viewport()->update(view_.visualRect(request.index));
            }
            startEditedPending();
        });
        worker->start();
    }

} // namespace afterimage::frontend
