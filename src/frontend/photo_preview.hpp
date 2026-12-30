#pragma once

#include "core/asset.hpp"
#include "core/edit_recipe.hpp"
#include "core/photo_file_type.hpp"
#include "core/variant.hpp"
#include "imaging/raw_source.hpp"
#include "imaging/rgb_histogram.hpp"
#include "imaging/color_management.hpp"
#include "native_delivery.hpp"

#include <QImage>
#include <QLabel>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QThread;

namespace afterimage::frontend {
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

    inline std::string negativeProfileKey(const std::optional<imaging::InputProfileIdentity>& input, bool raw)
    {
        return raw ? "raw" : input ? std::to_string(int(input->status))+":"+input->fingerprint.toHex() : "unavailable";
    }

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
        bool cropDraft { false };
        bool straightenPreparation { false };
        bool tonalDraft { false };
        bool fullGeometry { false };
        bool decodedAtNativeSize { false };
        bool incompatibleCrop { false };
        bool incompatibleNegative { false };
        bool incompatibleStraightening { false };
        QImage image;
        imaging::RgbHistogram histogram;
        std::optional<VariantKey> variant;
        EditRecipe recipe;
        PreviewStatus status { PreviewStatus::NoJpeg };
        std::optional<imaging::RawStatus> rawStatus;
        std::optional<imaging::RawMetadata> rawMetadata;

        [[nodiscard]] bool hasRaster() const noexcept { return rawRaster || !raster.isNull(); }
        [[nodiscard]] bool hasManagedRgb() const noexcept { return rawRaster || embeddedProfile; }
        [[nodiscard]] QSize fullRasterSize() const noexcept
        {
            return rawRaster ? QSize { rawRaster->width, rawRaster->height } : raster.size();
        }
        [[nodiscard]] bool cropMatches() const noexcept
        {
            const auto size = fullRasterSize();
            return !recipe.crop || (source
                && recipe.crop->matchesSource(source->asset, source->contentHash, interpretation)
                && recipe.crop->matchesGeometry(size.width(), size.height()));
        }
        [[nodiscard]] bool negativeMatches() const noexcept
        {
            const auto size = fullRasterSize();
            return !recipe.negative || (source && hasManagedRgb() && !proxy
                && recipe.negative->matchesSource(source->asset,source->contentHash,interpretation)
                && recipe.negative->matchesGeometry(size.width(),size.height()));
        }
        [[nodiscard]] QSize retainedSize() const noexcept
        {
            if (!recipe.crop) return fullRasterSize();
            const auto e = recipe.crop->edges();
            return {e.right-e.left, e.bottom-e.top};
        }
        [[nodiscard]] QSize compositionSize() const noexcept
        {
            const auto retained = retainedSize();
            const auto geometry = straighteningGeometry(retained.width(), retained.height(), recipe.straightening);
            if (!geometry) return {};
            const QSize size(geometry->width, geometry->height);
            return swapsAxes(recipe.rotation) ? size.transposed() : size;
        }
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

        void request(std::vector<Asset> assets, const Variant& variant, bool cropDraft = false,
            bool straightenPreparation = false);
        void render(PhotoPreviewResult decoded, EditRecipe recipe, bool cropDraft = false,
            bool straightenPreparation = false, bool tonalDraft = false);
        void clear();
        [[nodiscard]] bool loading() const noexcept { return active_ || pending_.has_value(); }
        [[nodiscard]] unsigned sourceLoadCount() const noexcept { return sourceLoadCount_; }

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
        unsigned sourceLoadCount_ { 0 };
    };

    class PhotoPreviewView final : public QLabel {
    public:
        explicit PhotoPreviewView(QWidget* parent);
        ~PhotoPreviewView() override;
        void showPreview(QImage image, const QString& placeholder = { },
            std::shared_ptr<const WorkingPreview> canonical = { },
            std::optional<imaging::InputProfileIdentity> input = { });
        void showPreview(const PhotoPreviewResult& result);
        void showTonalDraft(const PhotoPreviewResult& result);
        bool showNativeSpatialDraft(const EditRecipe& recipe);
        void invalidateNativeEdit();
        [[nodiscard]] bool canAdjustNativeSpatial() const;
        bool beginComparison(const PhotoPreviewResult& result);
        void endComparison();
        [[nodiscard]] bool comparing() const noexcept;
        [[nodiscard]] const QImage& comparisonBeforeImage() const noexcept;
        void setNativeZoom(bool enabled);
        void resetNavigation();
        void setNavigationChanged(std::function<void()> callback);
        [[nodiscard]] bool canInspect() const noexcept;
        [[nodiscard]] bool nativeZoom() const noexcept;
        [[nodiscard]] bool inspectionReady() const;
        [[nodiscard]] double inspectionCoverage() const;
        [[nodiscard]] unsigned inspectionRenderCount() const noexcept;
        [[nodiscard]] const QImage& image() const noexcept;
        [[nodiscard]] const std::shared_ptr<const WorkingPreview>& workingPreview() const noexcept;
        [[nodiscard]] std::optional<FileHash> displayProfileFingerprint() const;
        void setMonitorProfileProvider(std::unique_ptr<MonitorProfileProvider> provider);
        void refreshDisplayProfile();
        void showCrop(QSize source, CropEdges edges, StraighteningAngle angle = StraighteningAngle {}, bool swapped = false);
        void setStraighteningGuides(bool enabled, QSize composition = {});
        void clearCrop();
        void setCropChanged(std::function<void()> callback);
        void setDraftCrop(CropEdges edges);
        [[nodiscard]] std::optional<CropEdges> draftCrop() const noexcept { return crop_; }
        [[nodiscard]] QSize cropReferenceSize() const noexcept { return cropSource_; }

    protected:
        void paintEvent(QPaintEvent* event) override;
        void mousePressEvent(QMouseEvent* event) override;
        void mouseMoveEvent(QMouseEvent* event) override;
        void mouseReleaseEvent(QMouseEvent* event) override;
        void resizeEvent(QResizeEvent* event) override;

    private:
        // Offscreen qualification observes the production viewport mapping.
        friend class NativeInspectionStudy;
        friend class ProductionNativeStudy;
        enum class NativeMode { Legacy, Uncached, Adaptive };
        struct NativeSnapshot {
            QRegion coverage;
            QRect visible, bounds;
            QImage pixels;
            quint64 generation;
        };
        using NativeStats = NativeDelivery::Stats;
        static constexpr auto queueLimit = NativeDelivery::queueLimit;
        static constexpr auto queueByteLimit = NativeDelivery::queueByteLimit;
        void setNativeMode(NativeMode mode);
        void setNativeProbes(NativeDelivery::Sample sample, NativeDelivery::Allocate allocate);
        void holdNativeDelivery(bool hold);
        NativeStats nativeStats() const;
        NativeSnapshot nativeSnapshot(bool before) const;
        const PhotoPreviewResult* nativeInput(bool before) const;
        imaging::ProfileInput nativeMonitor() const;
        void consumeNative();
        void requestProgressive(QRect visible);
        void paintProgressive(QPainter& painter, QRectF target, bool before);
        [[nodiscard]] QSize compositionSize() const;
        [[nodiscard]] QRectF inspectionPane() const;
        [[nodiscard]] QRectF comparisonPane(bool before) const;
        [[nodiscard]] QRectF alignedPane() const;
        [[nodiscard]] QRectF imageBounds() const;
        [[nodiscard]] QRect inspectionRect() const;
        [[nodiscard]] QPoint sourceEdge(QPointF point) const;
        void setPreviewPixels(QImage image, const QString& placeholder,
            std::shared_ptr<const WorkingPreview> canonical,
            std::optional<imaging::InputProfileIdentity> input);
        void discardInspection(bool wait);
        void requestInspection();
        void requestComparisonFit();
        void updateComparisonDisplay();
        void paintComparison(QPainter& painter);
        [[nodiscard]] QRectF cropBounds() const;
        void changeDraftCrop(CropEdges edges);
        struct CropDrag final {
            QPoint start;
            CropEdges initial;
            int horizontal, vertical;
            bool create;
        };
        std::optional<CropEdges> crop_;
        std::optional<CropDrag> cropDrag_;
        QSize cropSource_;
        StraighteningAngle cropStraightening_ {};
        bool cropSwapped_ { false };
        bool straighteningGuides_ { false };
        QSize straighteningDraftSize_;
        std::function<void()> cropChanged_;
        void updateDisplay();
        struct DisplayState;
        std::unique_ptr<DisplayState> display_;
        QImage image_;
    };

} // namespace afterimage::frontend
