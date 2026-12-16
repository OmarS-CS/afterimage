#pragma once

#include "core/asset.hpp"
#include "core/edit_recipe.hpp"
#include "core/photo_file_type.hpp"
#include "core/variant.hpp"
#include "imaging/raw_source.hpp"
#include "imaging/rgb_histogram.hpp"
#include "imaging/color_management.hpp"

#include <QImage>
#include <QLabel>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QThread;

namespace darkroom::frontend {
    struct WorkingPreview;
    struct SourceThumbnailTiming;
    class MonitorProfileProvider;

    enum class PreviewFileState { Available, Missing, Unavailable };
    enum class PreviewStatus { NoJpeg, Unavailable, TooLarge, Unreadable };
    inline constexpr qint64 maxEncodedJpegBytes = 32 * 1024 * 1024;

    [[nodiscard]] bool isJpegPreviewCandidate(
        PhotoFileType primaryType, AssetRole role, const std::filesystem::path& path);
    [[nodiscard]] QImage readBoundedJpeg(const std::filesystem::path& path, int maxEdge,
        PreviewStatus& status, std::optional<FileHash>* hash, imaging::ProfileInput* profile,
        SourceThumbnailTiming* timing = nullptr);
    [[nodiscard]] QImage decodeBoundedJpeg(const QByteArray& encoded, int maxEdge,
        imaging::ProfileInput& profile);
    [[nodiscard]] QImage readEmbeddedRawThumbnail(const std::filesystem::path& path, int maxEdge,
        std::optional<FileHash>* hash, imaging::ProfileInput* profile);
    struct SourceRevision final {
        AssetId asset;
        FileHash contentHash;
        PhotoFileType decoder;
        SourceInterpretation interpretation {};
        std::optional<imaging::InputProfileIdentity> inputProfile;

        [[nodiscard]] bool matchesFile(const SourceRevision& rhs) const noexcept
        {
            return asset == rhs.asset && contentHash == rhs.contentHash && decoder == rhs.decoder
                && interpretation == rhs.interpretation;
        }

        friend bool operator==(const SourceRevision& lhs, const SourceRevision& rhs) noexcept
        {
            return lhs.matchesFile(rhs) && lhs.inputProfile == rhs.inputProfile;
        }

        friend bool operator!=(const SourceRevision& lhs, const SourceRevision& rhs) noexcept
        {
            return !(lhs == rhs);
        }
    };

    struct PhotoPreviewResult final {
        std::vector<PreviewFileState> files;
        QImage raster;
        std::shared_ptr<const imaging::RawLinearImage> rawRaster;
        std::shared_ptr<const imaging::ProfileInput> embeddedProfile;
        std::shared_ptr<const WorkingPreview> canonical;
        std::optional<SourceRevision> source;
        SourceInterpretation interpretation;
        std::optional<RawSourceMode> proxy;
        bool companionAvailable { false };
        bool embeddedAvailable { false };
        bool linearInput { false };
        bool complete { true };
        QImage image;
        imaging::RgbHistogram histogram;
        std::optional<VariantKey> variant;
        EditRecipe recipe;
        PreviewStatus status { PreviewStatus::NoJpeg };
        std::optional<imaging::RawStatus> rawStatus;
        std::optional<imaging::RawMetadata> rawMetadata;

        [[nodiscard]] bool hasRaster() const noexcept { return rawRaster || !raster.isNull(); }
        [[nodiscard]] bool hasManagedRgb() const noexcept { return rawRaster || embeddedProfile; }
    };

    [[nodiscard]] PhotoPreviewResult readPhotoForExport(
        const std::vector<Asset>& assets, EditRecipe recipe, SourceInterpretation interpretation = {});

    // Offer candidates in canonical decode order. A cache hit resolves that
    // candidate without loading pixels. Failed candidates proceed as usual.
    using SourceCacheProbe = std::function<bool(const Asset&, PhotoFileType)>;
    [[nodiscard]] PhotoPreviewResult readThumbnailSource(
        const std::vector<Asset>& assets, const Variant& variant, const SourceCacheProbe& cached);

    class PhotoPreviewLoader final : public QObject {
    public:
        using Completion = std::function<void(PhotoPreviewResult)>;
        PhotoPreviewLoader(Completion completion, QObject* parent);
        ~PhotoPreviewLoader() override;

        void request(std::vector<Asset> assets, const Variant& variant);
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
        ~PhotoPreviewView() override;
        void showPreview(QImage image, const QString& placeholder = { },
            std::shared_ptr<const WorkingPreview> canonical = { },
            std::optional<imaging::InputProfileIdentity> input = { });
        [[nodiscard]] const QImage& image() const noexcept;
        [[nodiscard]] const std::shared_ptr<const WorkingPreview>& workingPreview() const noexcept;
        [[nodiscard]] std::optional<FileHash> displayProfileFingerprint() const;
        void setMonitorProfileProvider(std::unique_ptr<MonitorProfileProvider> provider);
        void refreshDisplayProfile();

    protected:
        void paintEvent(QPaintEvent* event) override;

    private:
        void updateDisplay();
        struct DisplayState;
        std::unique_ptr<DisplayState> display_;
        QImage image_;
    };

} // namespace darkroom::frontend
