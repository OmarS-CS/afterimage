#pragma once

#include "core/asset.hpp"
#include "core/asset_metadata.hpp"

#include <QWidget>
#include <functional>

class QLabel;
class QPushButton;
class QThread;
class QTreeWidget;

namespace darkroom::frontend {
    class AssetMetadataView final : public QWidget {
    public:
        AssetMetadataView(QWidget* parent, std::function<void()> discoveryFinished);
        ~AssetMetadataView() override;
        void showAsset(std::filesystem::path catalog, std::optional<Asset> asset,
            bool discover = true, std::optional<DiscoveredMetadata> cached = { });

    private:
        void start(bool retry = false);
        void showResult(const DiscoveredMetadata& result);

        QLabel* status_;
        QTreeWidget* values_;
        QPushButton* retryButton_;
        std::filesystem::path catalog_;
        std::optional<Asset> asset_;
        QThread* active_ { nullptr };
        bool pending_ { false };
        bool retry_ { false };
        bool discover_ { true };
        std::optional<DiscoveredMetadata> cached_;
        std::function<void()> discoveryFinished_;
    };
}
