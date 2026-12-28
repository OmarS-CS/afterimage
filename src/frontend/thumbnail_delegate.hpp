#pragma once

#include "core/strong_id.hpp"

#include <QIcon>
#include <QStyledItemDelegate>

#include <memory>
#include <functional>

class QListView;

namespace afterimage::frontend {

    class CatalogPhotoModel;
    class MonitorProfileProvider;
    class ThumbnailCache;
    struct SourceThumbnailTiming;
    enum class SourceHashBackend;

    struct SourceQueueStudy final {
        int accepted {}, deduplicated {}, dropped {}, started {}, finished {}, delivered {};
        int obsolete {}, interrupted {}, peakPending {};
        qint64 serviceNs {}, obsoleteServiceNs {};
    };

    class ThumbnailDelegate final : public QStyledItemDelegate {
    public:
        ThumbnailDelegate(QListView& view, CatalogPhotoModel& model);
        ~ThumbnailDelegate() override;

        void setGridEnabled(bool enabled);
        void setCatalog(const QString& path);
        void setPersistentCache(ThumbnailCache cache);
        void setEditedPersistentCache(ThumbnailCache cache);
        void setEditedEnabled(bool enabled);
        void setExportPaused(bool paused);
        void invalidateEditedThumbnail(const PhotoId& photo);
        void setEditedRecipeSaving(const PhotoId& photo, bool saving);
        void setMonitorProfileProvider(std::unique_ptr<MonitorProfileProvider> provider);
        void refreshDisplayProfile();
        [[nodiscard]] QIcon cachedThumbnail(int row) const;
        using SourceTrace = std::function<void(int, const SourceThumbnailTiming&, qint64, qint64)>;
        void setSourceThumbnailTrace(SourceTrace trace);
        void configureSourceQueueStudy(bool cancelOffscreen, SourceHashBackend backend,
            bool earlyDelivery = true);
        using PublicationTrace = std::function<void(int, qint64, qint64, bool)>;
        void setSourcePublicationTrace(PublicationTrace trace);
        void setBeforeSourcePublication(std::function<void()> hook);
        [[nodiscard]] SourceQueueStudy sourceQueueStudy() const;
        [[nodiscard]] bool sourceThumbnailWorkActive() const;
        [[nodiscard]] bool hasSourceThumbnail(int row) const;
        [[nodiscard]] bool editedThumbnailWorkActive() const;

        void paint(QPainter* painter, const QStyleOptionViewItem& option,
            const QModelIndex& index) const override;
        [[nodiscard]] QSize sizeHint(
            const QStyleOptionViewItem& option, const QModelIndex& index) const override;

    private:
        struct State;
        void startPending();
        void reconcileSourceViewport();
        void dropPending();
        void clearRequests();
        void queueThumbnail(const QModelIndex& index) const;
        void queueEditedThumbnail(const QModelIndex& index) const;
        void startEditedPending();
        void clearEditedRequests();
        [[nodiscard]] bool visibleGridIndex(const QModelIndex& index) const;

        QListView& view_;
        CatalogPhotoModel& model_;
        std::unique_ptr<State> state_;
    };

} // namespace afterimage::frontend
