#pragma once

#include "application/library_session.hpp"

#include <QImage>
#include <QMainWindow>
#include <QString>
#include <QStringList>

#include <array>
#include <atomic>
#include <memory>
#include <optional>

class QAction;
class QCloseEvent;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListView;
class QMenu;
class QModelIndex;
class QPushButton;
class QProgressBar;
class QSpinBox;
class QSlider;
class QTimer;
class QThread;
class QTreeWidget;
class QVBoxLayout;
class QWidget;

namespace afterimage::frontend {

    class AssetMetadataView;
    class CatalogPhotoModel;
    class ImportWorker;
    struct MetadataBatchUiState;
    class PhotoHistogramView;
    class PhotoPreviewLoader;
    class PhotoPreviewView;
    class ThumbnailDelegate;
    struct PhotoPreviewResult;

    class MainWindow final : public QMainWindow {
    public:
        MainWindow();
        ~MainWindow() override;

        [[nodiscard]] QString catalogPath() const;
        // A nonempty return value is a user-facing error. The active session is retained.
        [[nodiscard]] QString createCatalog(const QString& path);
        [[nodiscard]] QString openCatalog(const QString& path);
        void closeCatalog();
        void previewImport(const QStringList& paths);

    protected:
        void closeEvent(QCloseEvent* event) override;

    private:
        friend class ProductionNativeStudy;
        enum class CatalogOperation { Create, Open };
        enum class CollectionAction { Create, Rename, Delete, Add, Remove };
        enum class RollAction { Create, Edit, Delete, Assign, Remove, Frame, Sequential };
        static constexpr std::uint32_t pageSize = 100;

        struct PendingImport final {
            ImportBatchPlan plan;
            ImportStorageOptions storage;
        };

        [[nodiscard]] QString changeCatalog(const QString& path, CatalogOperation operation);
        void chooseCatalog(CatalogOperation operation);
        void chooseImportFiles();
        void reviewPendingImport();
        void reviewImport(PendingImport candidate, bool allowKeep);
        void finishImport();
        void reviewImportRecovery();
        void refreshRecoveryNotice();
        void updateImportControls();
        void startMetadataBatch();
        void startPendingMetadataBatch();
        void cancelMetadataBatch();
        void finishMetadataBatch();
        void refreshAfterMetadataBatch();
        void updateMetadataBatchControls();
        void showMetadataBatchDetails();
        void showAllPhotos();
        void showCatalogPage(std::vector<CatalogPhotoSummary> photos,
            std::uint32_t limit = pageSize, const std::optional<PhotoId>& preferred = { },
            bool preserveDetails = false);
        void selectFirstPhoto(const std::optional<PhotoId>& preferred = { });
        void configurePhotoCulling(QVBoxLayout& browser, QVBoxLayout& details);
        void updateCullingControls();
        void changePhotoCulling(const PhotoCullingChange& change);
        void applyPhotoFilters();
        void reloadPhotoScope(CatalogPhotoFilter filter);
        void syncPhotoFilters();
        void syncCollectionSelector();
        void updateCollectionActions();
        void manageCollection(CollectionAction action);
        void manageFilmRoll(RollAction action);
        void syncFilmRollSelector();
        [[nodiscard]] std::vector<PhotoId> selectedPhotoIds() const;
        void refreshMetadataFacetOptions();
        void refreshCatalogState();
        void loadMorePhotos();
        void showPhotoDetails(const QModelIndex& selected);
        void refreshAssetMetadata();
        void beginVariantPreview(const Variant& variant);
        void selectVariant();
        void createVirtualCopy();
        void copyEdits(bool activeVariant);
        void pasteEdits(bool activeVariant);
        void updateHistoryActions();
        void restoreHistory(bool redo);
        void refreshCommittedRecipe(const Variant& before, const EditRecipe& after);
        [[nodiscard]] bool editTransferAvailable() const;
        void showPhotoPreview(PhotoPreviewResult result);
        void changeRawSource(RawSourceMode mode);
        void updateEditControls();
        void changeExposure(double stops);
        void changeRenderedRgbWhiteBalance();
        void beginTonalDraft();
        void updateTonalDraft();
        void finishTonalDraft();
        void clearTonalDraft();
        [[nodiscard]] EditRecipe tonalRecipe(EditRecipe recipe) const;
        void changeTonalControls();
        void editMasterToneCurve();
        void beginCrop();
        void finishCrop(bool apply);
        void clearCropDraft();
        void resetCrop();
        void changeRotation(UserRotation rotation);
        void beginStraightening();
        void updateStraighteningDraft();
        void finishStraightening(bool apply);
        void clearStraighteningDraft();
        void resetStraightening();
        void syncCropControls();
        void applyRecipe(EditRecipe recipe);
        void saveRecipe();
        void closeIfReady();
        void showEditedPreview();
        [[nodiscard]] bool previewMatchesEdit() const;
        void chooseJpegExport();
        void chooseBatchJpegExport();
        void updatePageControls();
        [[nodiscard]] bool catalogBusy() const noexcept;
        void updateRelinkControl();
        void chooseAssetReplacement();

        std::unique_ptr<LibrarySession> library_;
        std::optional<EditClipboard> editClipboard_;
        std::optional<PendingImport> pendingImport_;
        ImportWorker* importWorker_ { nullptr };
        QThread* relinkWorker_ { nullptr };
        QThread* exportWorker_ { nullptr };
        std::shared_ptr<std::atomic<bool>> batchExportCancel_;
        QThread* editSaveWorker_ { nullptr };
        QThread* metadataBatchWorker_ { nullptr };
        std::shared_ptr<MetadataBatchUiState> metadataBatch_;
        bool metadataBatchWaiting_ { false };
        bool metadataRefreshPending_ { false };
        std::vector<Asset> displayedAssets_;
        std::optional<VariantKey> editVariant_;
        std::optional<EditRecipe> selectedRecipe_;
        EditRecipe savedRecipe_;
        SourceInterpretation selectedInterpretation_;
        bool selectedVariantIsDefault_ { false };
        bool cropDraftActive_ { false };
        bool straightenDraftActive_ { false };
        bool tonalDraftActive_ { false };
        bool tonalDraftShown_ { false };
        std::unique_ptr<PhotoPreviewResult> preview_;
        std::unique_ptr<PhotoPreviewResult> cropSourcePreview_;
        std::unique_ptr<PhotoPreviewResult> straightenBase_;
        CatalogPhotoFilter photoFilter_;
        std::vector<Collection> collections_;
        std::vector<FilmRoll> filmRolls_;
        MetadataFilterCounts metadataCounts_;
        std::int64_t collectionMembers_ { };
        bool suppressMetadataDiscovery_ { false };
        QAction* newCatalogAction_;
        QAction* openCatalogAction_;
        QAction* closeCatalogAction_;
        QAction* undoEditAction_ { nullptr };
        QAction* redoEditAction_ { nullptr };
        QAction* previewImportAction_;
        QAction* reviewImportAction_;
        QAction* reviewRecoveryAction_;
        QLabel* heading_;
        QLabel* pathLabel_;
        QWidget* landingActions_;
        QWidget* browser_;
        CatalogPhotoModel* photoModel_;
        QListView* photoList_;
        ThumbnailDelegate* thumbnailDelegate_;
        QPushButton* loadMore_;
        QLabel* browserMessage_;
        QLabel* detailsMessage_;
        QLabel* rawMetadata_;
        QLabel* rawSourceStatus_;
        QPushButton* companionFallback_;
        QPushButton* embeddedFallback_;
        QPushButton* retryNativeRaw_;
        PhotoPreviewView* photoPreview_;
        PhotoHistogramView* photoHistogram_;
        PhotoPreviewLoader* previewLoader_;
        QComboBox* variantSelector_;
        QPushButton* createCopyButton_;
        QDoubleSpinBox* exposureInput_;
        std::array<QDoubleSpinBox*, 3> renderedRgbGainInputs_ {};
        QPushButton* masterCurveButton_;
        QPushButton* fitPreviewButton_ { nullptr };
        QPushButton* cropButton_ { nullptr };
        QPushButton* comparisonButton_ { nullptr };
        QPushButton* negativeButton_ { nullptr };
        QPushButton* resetNegativeButton_ { nullptr };
        QPushButton* applyCropButton_ { nullptr };
        QPushButton* cancelCropButton_ { nullptr };
        QPushButton* resetCropButton_ { nullptr };
        QWidget* rotationControls_ { nullptr };
        QPushButton* rotateLeftButton_ { nullptr };
        QPushButton* rotateRightButton_ { nullptr };
        QPushButton* resetRotationButton_ { nullptr };
        QPushButton* straightenButton_ { nullptr };
        QPushButton* resetStraightenButton_ { nullptr };
        QWidget* straightenControls_ { nullptr };
        QSlider* straightenSlider_ { nullptr };
        QDoubleSpinBox* straightenAngle_ { nullptr };
        QPushButton* applyStraightenButton_ { nullptr };
        QLabel* straightenStatus_ { nullptr };
        QTimer* straightenTimer_ { nullptr };
        QPushButton* fullFrameCropButton_ { nullptr };
        QLabel* cropStatus_ { nullptr };
        QWidget* cropPrecisionControls_ { nullptr };
        std::array<QSpinBox*, 4> cropEdgeInputs_ {};
        QLabel* cropDimensions_ { nullptr };
        QWidget* whiteBalanceControls_ { nullptr };
        QWidget* tonalControls_ { nullptr };
        std::array<QSlider*, 4> tonalSliders_ {};
        std::array<QSpinBox*, 4> tonalInputs_ {};
        std::array<QPushButton*, 4> tonalResets_ {};
        std::array<QSlider*, 6> spatialSliders_ {};
        std::array<QDoubleSpinBox*, 6> spatialInputs_ {};
        QPushButton* resetSharpening_ {};
        QPushButton* resetNoise_ {};
        bool spatialGesture_ { false };
        QLabel* tonalStatus_ { nullptr };
        QTimer* tonalTimer_ { nullptr };
        QWidget* exportOptionsControls_ { nullptr };
        QPushButton* exportJpegButton_;
        QPushButton* refreshPreviewButton_;
        QSpinBox* jpegQuality_;
        QSpinBox* jpegResizeEdge_;
        QTreeWidget* assetList_;
        AssetMetadataView* assetMetadata_;
        QPushButton* relinkAssetButton_;
        QPushButton* showAllPhotos_;
        QPushButton* recoveryNotice_;
        QPushButton* gridViewButton_;
        QProgressBar* importProgress_;
        QPushButton* cancelImport_;
        QPushButton* discoverSelectedMetadata_ { nullptr };
        QPushButton* cancelMetadata_ { nullptr };
        QPushButton* metadataBatchDetails_ { nullptr };
        QLabel* metadataBatchStatus_ { nullptr };
        QTimer* metadataProgressTimer_ { nullptr };
        QTimer* progressTimer_;
        QWidget* photoFilters_;
        QWidget* cullingControls_;
        QComboBox* filterRating_;
        std::array<QLineEdit*, 5> metadataInputs_ { };
        QWidget* metadataFilters_ { nullptr };
        QPushButton* metadataFilterToggle_ { nullptr };
        QLineEdit* descriptiveSearch_ { nullptr };
        QComboBox* collectionScope_ { nullptr };
        QComboBox* filmRollScope_ { nullptr };
        std::array<QAction*, 7> filmRollActions_ { };
        QComboBox* librarySort_ { nullptr };
        std::array<QAction*, 5> collectionActions_ { };
        QCheckBox* filterFavourites_;
        QComboBox* filterPickState_;
        QComboBox* photoRating_;
        QCheckBox* photoFavourite_;
        QComboBox* photoPickState_;
        QMenu* cullingMenu_ { nullptr };
        bool morePhotos_ { false };
        bool showingImported_ { false };
        bool reviewingRecovery_ { false };
        bool refreshAfterSave_ { false };
        bool closeWhenIdle_ { false };
    };

} // namespace afterimage::frontend
