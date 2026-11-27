#pragma once

#include "core/asset.hpp"
#include "core/edit_recipe.hpp"
#include "core/photo_file_type.hpp"
#include "core/variant.hpp"
#include "imaging/raw_preview.hpp"
#include "imaging/rgb_histogram.hpp"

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
    struct SourceRevision final {
        AssetId asset;
        FileHash contentHash;
        PhotoFileType decoder;

        friend bool operator==(const SourceRevision& lhs, const SourceRevision& rhs) noexcept
        {
            return lhs.asset == rhs.asset && lhs.contentHash == rhs.contentHash
                && lhs.decoder == rhs.decoder;
        }

        friend bool operator!=(const SourceRevision& lhs, const SourceRevision& rhs) noexcept
        {
            return !(lhs == rhs);
        }
    };

    struct PhotoPreviewResult final {
        std::vector<PreviewFileState> files;
        QImage raster;
        std::optional<SourceRevision> source;
        bool linearInput { false };
        bool complete { true };
        QImage image;
        imaging::RgbHistogram histogram;
        std::optional<VariantKey> variant;
        EditRecipe recipe;
        PreviewStatus status { PreviewStatus::NoJpeg };
        std::optional<imaging::RawStatus> rawStatus;
        std::optional<imaging::RawMetadata> rawMetadata;
    };

    [[nodiscard]] PhotoPreviewResult readPhotoForExport(
        const std::vector<Asset>& assets, EditRecipe recipe);

    class PhotoPreviewLoader final : public QObject {
    public:
        using Completion = std::function<void(PhotoPreviewResult)>;
        PhotoPreviewLoader(Completion completion, QObject* parent);
        ~PhotoPreviewLoader() override;

        void request(std::vector<Asset> assets, VariantKey variant, EditRecipe recipe);
        void render(PhotoPreviewResult decoded, EditRecipe recipe);
        void clear();
        [[nodiscard]] bool loading() const noexcept { return active_ || pending_.has_value(); }

    private:
        struct Request final {
            std::vector<Asset> assets;
            PhotoPreviewResult decoded;
        };

        void startPending();

        Completion completion_;
        std::optional<Request> pending_;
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
