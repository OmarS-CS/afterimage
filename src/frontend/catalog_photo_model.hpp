#pragma once

#include "catalog/catalog_repository.hpp"

#include <QAbstractListModel>

namespace afterimage {
    struct BatchImportedPhoto;
}

namespace afterimage::frontend {

    class CatalogPhotoModel final : public QAbstractListModel {
    public:
        using QAbstractListModel::QAbstractListModel;

        int rowCount(const QModelIndex& parent = { }) const override;
        QVariant data(const QModelIndex& index, int role) const override;
        struct Row final {
            Photo photo;
            std::optional<CatalogAssetPath> primary;
            std::vector<CatalogAssetPath> companions;
            std::string localCaptureKey { };
            std::optional<int> frameNumber;

            [[nodiscard]] CatalogPhotoCursor cursor() const
            {
                return { photo.id(), localCaptureKey };
            }
        };

        [[nodiscard]] const Row* photoAt(const QModelIndex& index) const;

        void replace(const std::vector<CatalogPhotoSummary>& photos);
        void showImported(const std::vector<BatchImportedPhoto>& imported);
        void append(const std::vector<CatalogPhotoSummary>& photos);
        void updateAssetPath(
            const QModelIndex& selected, const Asset& previous, const Asset& asset);
        void updateCulling(const QModelIndex& selected, const Photo& photo);
        void removePhoto(const QModelIndex& selected);

    private:
        void replaceRows(std::vector<Row> rows);
        static std::vector<Row> rowsFrom(const std::vector<CatalogPhotoSummary>& photos);
        std::vector<Row> photos_;
    };

} // namespace afterimage::frontend
