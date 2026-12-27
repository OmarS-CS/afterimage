#include "catalog_photo_model.hpp"
#include "application/batch_import_service.hpp"
#include "qt_path.hpp"

#include <QStringList>
#include <QVariant>

#include <algorithm>
#include <iterator>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace afterimage::frontend {

    int CatalogPhotoModel::rowCount(const QModelIndex& parent) const
    {
        return parent.isValid() ? 0 : static_cast<int>(photos_.size());
    }

    const CatalogPhotoModel::Row* CatalogPhotoModel::photoAt(const QModelIndex& index) const
    {
        if (!index.isValid() || index.model() != this || index.column() != 0
            || index.row() >= rowCount()) {
            return nullptr;
        }
        return &photos_[static_cast<std::size_t>(index.row())];
    }

    QVariant CatalogPhotoModel::data(const QModelIndex& index, int role) const
    {
        const auto* summary = photoAt(index);
        if (!summary) {
            return { };
        }
        if (role == Qt::ToolTipRole) {
            return summary->primary ? displayPath(summary->primary->path)
                                    : tr("No primary asset is recorded.");
        }
        if (role == Qt::DisplayRole) {
            auto name = summary->primary
                ? displayPath(summary->primary->path.filename())
                : tr("Photo %1").arg(QString::fromStdString(summary->photo.id().toString()));
            return summary->frameNumber ? tr("Frame %1 · %2").arg(*summary->frameNumber).arg(name) : name;
        }
        if (role == Qt::AccessibleDescriptionRole) {
            QStringList marks;
            if (summary->photo.rating() > 0) {
                marks << (summary->photo.rating() == 1
                        ? tr("1 star")
                        : tr("%1 stars").arg(summary->photo.rating()));
            }
            if (summary->photo.favourite()) {
                marks << tr("Favourite");
            }
            if (summary->photo.pickState() == PickState::Picked) {
                marks << tr("Picked");
            }
            else if (summary->photo.pickState() == PickState::Rejected) {
                marks << tr("Rejected");
            }
            return marks.join(QStringLiteral(", "));
        }
        return { };
    }

    std::vector<CatalogPhotoModel::Row> CatalogPhotoModel::rowsFrom(
        const std::vector<CatalogPhotoSummary>& photos)
    {
        std::vector<Row> rows;
        rows.reserve(photos.size());
        for (const auto& photo : photos) {
            rows.push_back({ photo.photo,
                photo.primaryAsset ? std::optional { CatalogAssetPath {
                                         photo.primaryAsset->id(), photo.primaryAsset->path() } }
                                   : std::nullopt,
                photo.companions, photo.localCaptureKey, photo.frameNumber });
        }
        return rows;
    }

    void CatalogPhotoModel::replace(const std::vector<CatalogPhotoSummary>& photos)
    {
        replaceRows(rowsFrom(photos));
    }

    void CatalogPhotoModel::showImported(const std::vector<BatchImportedPhoto>& imported)
    {
        std::vector<Row> rows;
        rows.reserve(imported.size());
        for (const auto& photo : imported) {
            const auto& result = photo.result;
            std::vector<std::size_t> order(result.companionPaths.size());
            std::iota(order.begin(), order.end(), std::size_t { 0 });
            // Match the repository's companion order in the import results view as well.
            std::sort(order.begin(), order.end(), [&](std::size_t left, std::size_t right) {
                return result.companionAssetIds[left].value().bytes()
                    < result.companionAssetIds[right].value().bytes();
            });
            Row row { Photo { result.photoId },
                CatalogAssetPath { result.primaryAssetId, result.primaryPath }, { } };
            row.companions.reserve(order.size());
            for (const auto index : order) {
                row.companions.push_back(
                    { result.companionAssetIds[index], result.companionPaths[index] });
            }
            rows.push_back(std::move(row));
        }
        replaceRows(std::move(rows));
    }

    void CatalogPhotoModel::replaceRows(std::vector<Row> rows)
    {
        beginResetModel();
        photos_ = std::move(rows);
        endResetModel();
    }

    void CatalogPhotoModel::updateAssetPath(
        const QModelIndex& selected, const Asset& previous, const Asset& asset)
    {
        const auto* row = photoAt(selected);
        if (!row || row->photo.id() != asset.photoId()) {
            return;
        }
        auto& updated = photos_[static_cast<std::size_t>(selected.row())];
        if (asset.role() == AssetRole::Primary) {
            updated.primary = CatalogAssetPath { asset.id(), asset.path() };
        }
        else {
            auto& paths = updated.companions;
            const auto path = std::find_if(paths.begin(), paths.end(),
                [&](const auto& candidate) { return candidate.id == previous.id(); });
            if (path != paths.end()) {
                path->path = asset.path();
            }
        }
        emit dataChanged(selected, selected, { Qt::DisplayRole, Qt::ToolTipRole });
    }

    void CatalogPhotoModel::updateCulling(const QModelIndex& selected, const Photo& photo)
    {
        const auto* row = photoAt(selected);
        if (row && row->photo.id() == photo.id()) {
            photos_[static_cast<std::size_t>(selected.row())].photo = photo;
            emit dataChanged(selected, selected, { Qt::AccessibleDescriptionRole });
        }
    }

    void CatalogPhotoModel::removePhoto(const QModelIndex& selected)
    {
        if (photoAt(selected)) {
            const auto row = selected.row();
            beginRemoveRows({ }, row, row);
            photos_.erase(photos_.begin() + row);
            endRemoveRows();
        }
    }

    void CatalogPhotoModel::append(const std::vector<CatalogPhotoSummary>& photos)
    {
        if (photos.empty()) {
            return;
        }
        auto rows = rowsFrom(photos);
        const auto first = rowCount();
        const auto maxRows = std::min(
            photos_.max_size(), static_cast<std::size_t>(std::numeric_limits<int>::max()));
        if (rows.size() > maxRows - photos_.size()) {
            throw std::length_error("The catalog photo model has reached its row limit.");
        }
        const auto required = photos_.size() + rows.size();
        if (required > photos_.capacity()) {
            // Allocate before notifying Qt, with room for future pages.
            const auto capacity = photos_.capacity();
            const auto growth = std::min(capacity / 2, maxRows - capacity);
            photos_.reserve(std::max(required, capacity + growth));
        }
        beginInsertRows({ }, first, first + static_cast<int>(rows.size()) - 1);
        photos_.insert(photos_.end(), std::make_move_iterator(rows.begin()),
            std::make_move_iterator(rows.end()));
        endInsertRows();
    }

} // namespace afterimage::frontend
