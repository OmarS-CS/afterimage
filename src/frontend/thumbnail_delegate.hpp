#pragma once

#include "core/strong_id.hpp"

#include <QIcon>
#include <QStyledItemDelegate>

#include <memory>

class QListView;

namespace darkroom::frontend {

    class CatalogPhotoModel;
    class MonitorProfileProvider;
    class ThumbnailCache;

    class ThumbnailDelegate final : public QStyledItemDelegate {
    public:
        ThumbnailDelegate(QListView& view, CatalogPhotoModel& model);
        ~ThumbnailDelegate() override;

        void setGridEnabled(bool enabled);
        void setCatalog(const QString& path);
        void setPersistentCache(ThumbnailCache cache);
        void setEditedPersistentCache(ThumbnailCache cache);
        void setEditedEnabled(bool enabled);
        void invalidateEditedThumbnail(const PhotoId& photo);
        void setEditedRecipeSaving(const PhotoId& photo, bool saving);
        void setMonitorProfileProvider(std::unique_ptr<MonitorProfileProvider> provider);
        void refreshDisplayProfile();
        [[nodiscard]] QIcon cachedThumbnail(int row) const;

        void paint(QPainter* painter, const QStyleOptionViewItem& option,
            const QModelIndex& index) const override;
        [[nodiscard]] QSize sizeHint(
            const QStyleOptionViewItem& option, const QModelIndex& index) const override;

    private:
        struct State;
        void startPending();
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

} // namespace darkroom::frontend
