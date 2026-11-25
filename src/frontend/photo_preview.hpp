#pragma once

#include "core/asset.hpp"
#include "core/photo_file_type.hpp"
#include "imaging/raw_preview.hpp"

#include <QImage>
#include <QLabel>

#include <functional>
#include <optional>
#include <vector>

class QThread;

namespace darkroom::frontend {

    enum class PreviewFileState { Available, Missing, Unavailable };
    enum class PreviewStatus { NoJpeg, Unavailable, TooLarge, Unreadable };

    [[nodiscard]] bool isJpegPreviewCandidate(
        PhotoFileType primaryType, AssetRole role, const std::filesystem::path& path);
    [[nodiscard]] QImage readBoundedJpeg(
        const std::filesystem::path& path, int maxEdge, PreviewStatus& status);
    [[nodiscard]] QImage readPhotoForExport(const std::vector<Asset>& assets);

    struct PhotoPreviewResult final {
        std::vector<PreviewFileState> files;
        QImage image;
        PreviewStatus status { PreviewStatus::NoJpeg };
        std::optional<imaging::RawStatus> rawStatus;
        std::optional<imaging::RawMetadata> rawMetadata;
    };

    class PhotoPreviewLoader final : public QObject {
    public:
        using Completion = std::function<void(PhotoPreviewResult)>;
        PhotoPreviewLoader(Completion completion, QObject* parent);
        ~PhotoPreviewLoader() override;

        void request(std::vector<Asset> assets);
        void clear();
        [[nodiscard]] bool loading() const noexcept { return active_ || pending_.has_value(); }

    private:
        void startPending();

        Completion completion_;
        std::optional<std::vector<Asset>> pending_;
        QThread* active_ { nullptr };
        bool discardActive_ { false };
    };

    class PhotoPreviewView final : public QLabel {
    public:
        explicit PhotoPreviewView(QWidget* parent);
        void showPreview(QImage image, const QString& placeholder = { });
        [[nodiscard]] const QImage& image() const noexcept;

    protected:
        void paintEvent(QPaintEvent* event) override;

    private:
        QImage image_;
    };

} // namespace darkroom::frontend
