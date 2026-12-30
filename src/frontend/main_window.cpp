#include "main_window.hpp"
#include "asset_metadata_view.hpp"
#include "application/asset_metadata_discovery.hpp"
#include "application/metadata_discovery_batch.hpp"
#include "catalog_photo_model.hpp"
#include "import_preview_dialog.hpp"
#include "import_recovery_dialog.hpp"
#include "import_worker.hpp"
#include "photo_edit.hpp"
#include "batch_export.hpp"
#include "photo_histogram_view.hpp"
#include "photo_preview.hpp"
#include "managed_render.hpp"
#include "film_negative_dialog.hpp"
#include "thumbnail_delegate.hpp"
#include "qt_path.hpp"
#include "core/photo_file_type.hpp"

#include <QAction>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QCompleter>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPersistentModelIndex>
#include <QProgressBar>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QStringListModel>
#include <QSignalBlocker>
#include <QStatusBar>
#include <QSpinBox>
#include <QDialogButtonBox>
#include <QDialog>
#include <QFormLayout>
#include <QPlainTextEdit>
#include <QSlider>
#include <QThread>
#include <QSplitter>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <exception>
#include <set>
#include <limits>
#include <system_error>
#include <utility>

namespace afterimage::frontend {

    struct MetadataBatchUiState final {
        std::size_t total {};
        std::atomic<std::size_t> processed { 0 };
        std::atomic<bool> stop { false };
        MetadataBatchResult result;
    };

    namespace {
        struct RelinkOutcome final {
            std::optional<Asset> asset;
            QString error;
        };

        struct ExportOutcome final {
            std::optional<JpegExportResult> result;
            QString error;
        };

        QString filmRollDisplayName(const FilmRoll& roll, const std::vector<FilmRoll>& rolls)
        {
            auto label = QString::fromStdString(roll.metadata.name);
            const auto duplicates = std::count_if(rolls.begin(), rolls.end(),
                [&](const FilmRoll& candidate) { return candidate.metadata.name == roll.metadata.name; });
            if (duplicates > 1)
                label += QStringLiteral(" [%1]").arg(QString::fromStdString(roll.id.toString()));
            return label;
        }
    } // namespace

    MainWindow::MainWindow()
        : newCatalogAction_ { new QAction { tr("&New Catalog..."), this } },
          openCatalogAction_ { new QAction { tr("&Open Catalog..."), this } },
          closeCatalogAction_ { new QAction { tr("&Close Catalog"), this } },
          previewImportAction_ { new QAction { tr("&Preview Import..."), this } },
          reviewImportAction_ { new QAction { tr("&Review Import Plan..."), this } },
          reviewRecoveryAction_ { new QAction { tr("Import Reco&very..."), this } },
          heading_ { new QLabel { this } }, pathLabel_ { new QLabel { this } },
          landingActions_ { new QWidget { this } }, browser_ { new QWidget { this } },
          photoModel_ { new CatalogPhotoModel { this } }, photoList_ { new QListView { browser_ } },
          thumbnailDelegate_ { new ThumbnailDelegate { *photoList_, *photoModel_ } },
          loadMore_ { new QPushButton { tr("Load more photos"), browser_ } },
          browserMessage_ { new QLabel { browser_ } }, detailsMessage_ { new QLabel { browser_ } },
          rawMetadata_ { new QLabel { browser_ } }, rawSourceStatus_ { new QLabel { browser_ } },
          companionFallback_ { new QPushButton { tr("Use companion fallback"), browser_ } },
          embeddedFallback_ { new QPushButton { tr("Use embedded fallback"), browser_ } },
          retryNativeRaw_ { new QPushButton { tr("Use RAW sensor"), browser_ } },
          photoPreview_ { new PhotoPreviewView { browser_ } },
          photoHistogram_ { new PhotoHistogramView { browser_ } },
          previewLoader_ { new PhotoPreviewLoader {
              [this](PhotoPreviewResult result) { showPhotoPreview(std::move(result)); }, this } },
          variantSelector_ { new QComboBox { browser_ } },
          createCopyButton_ { new QPushButton { tr("Create Virtual Copy"), browser_ } },
          exposureInput_ { new QDoubleSpinBox { browser_ } },
          masterCurveButton_ { new QPushButton { tr("Master Tone Curve..."), browser_ } },
          exportJpegButton_ { new QPushButton { tr("Export JPEG..."), browser_ } },
          refreshPreviewButton_ { new QPushButton { tr("Refresh Preview"), browser_ } },
          jpegQuality_ { new QSpinBox { browser_ } }, jpegResizeEdge_ { new QSpinBox { browser_ } },
          assetList_ { new QTreeWidget { browser_ } },
          assetMetadata_ { new AssetMetadataView { browser_,
              [this] {
                  if (metadataBatchWorker_)
                      startPendingMetadataBatch();
                  else if (photoFilter_.metadata.active())
                      applyPhotoFilters();
              } } },
          relinkAssetButton_ { new QPushButton { tr("Relink Missing Asset..."), browser_ } },
          showAllPhotos_ { new QPushButton { tr("Show all photos"), browser_ } },
          recoveryNotice_ { new QPushButton { browser_ } },
          gridViewButton_ { new QPushButton { tr("Grid View"), browser_ } },
          importProgress_ { new QProgressBar { browser_ } },
          cancelImport_ { new QPushButton { tr("Cancel Import"), browser_ } },
          progressTimer_ { new QTimer { this } }, photoFilters_ { new QWidget { browser_ } },
          cullingControls_ { new QWidget { browser_ } },
          filterRating_ { new QComboBox { photoFilters_ } },
          filterFavourites_ { new QCheckBox { tr("Favourites only"), photoFilters_ } },
          filterPickState_ { new QComboBox { photoFilters_ } },
          photoRating_ { new QComboBox { cullingControls_ } },
          photoFavourite_ { new QCheckBox { tr("Favourite"), cullingControls_ } },
          photoPickState_ { new QComboBox { cullingControls_ } }
    {
        auto* file = menuBar()->addMenu(tr("&File"));
        auto* batchExport = file->addAction(tr("Export Selected Photos as JPEG…"));
        batchExport->setObjectName(QStringLiteral("batchJpegExport"));
        connect(batchExport, &QAction::triggered, this, &MainWindow::chooseBatchJpegExport);
        connect(file, &QMenu::aboutToShow, this, [this, batchExport] {
            batchExport->setEnabled(editTransferAvailable() && !selectedPhotoIds().empty());
        });
        file->addSeparator();
        auto* edit = menuBar()->addMenu(tr("&Edit"));
        undoEditAction_ = edit->addAction(tr("Undo Edit"));
        redoEditAction_ = edit->addAction(tr("Redo Edit"));
        undoEditAction_->setObjectName(QStringLiteral("undoEdit"));
        redoEditAction_->setObjectName(QStringLiteral("redoEdit"));
        undoEditAction_->setShortcuts(QKeySequence::Undo);
        redoEditAction_->setShortcuts(QKeySequence::Redo);
        undoEditAction_->setEnabled(false);
        redoEditAction_->setEnabled(false);
        connect(undoEditAction_, &QAction::triggered, this, [this] { restoreHistory(false); });
        connect(redoEditAction_, &QAction::triggered, this, [this] { restoreHistory(true); });
        edit->addSeparator();
        auto* copyActive = edit->addAction(tr("Copy Edits from Active Variant…"));
        auto* pasteActive = edit->addAction(tr("Paste Edits to Active Variant…"));
        edit->addSeparator();
        auto* copyDefault = edit->addAction(tr("Copy Edits from Selected Photo…"));
        auto* pasteDefaults = edit->addAction(tr("Paste Edits to Selected Photos…"));
        copyActive->setObjectName(QStringLiteral("copyActiveEdits"));
        pasteActive->setObjectName(QStringLiteral("pasteActiveEdits"));
        copyDefault->setObjectName(QStringLiteral("copyDefaultEdits"));
        pasteDefaults->setObjectName(QStringLiteral("pasteDefaultEdits"));
        connect(copyActive, &QAction::triggered, this, [this] { copyEdits(true); });
        connect(pasteActive, &QAction::triggered, this, [this] { pasteEdits(true); });
        connect(copyDefault, &QAction::triggered, this, [this] { copyEdits(false); });
        connect(pasteDefaults, &QAction::triggered, this, [this] { pasteEdits(false); });
        connect(edit, &QMenu::aboutToShow, this, [=] {
            updateHistoryActions();
            const bool ready = editTransferAvailable();
            copyActive->setEnabled(ready && editVariant_.has_value());
            pasteActive->setEnabled(ready && editVariant_.has_value() && editClipboard_.has_value());
            copyDefault->setEnabled(ready && selectedPhotoIds().size() == 1);
            pasteDefaults->setEnabled(ready && !selectedPhotoIds().empty() && editClipboard_.has_value());
        });
        auto* create = newCatalogAction_;
        file->addAction(create);
        create->setShortcut(QKeySequence::New);
        connect(
            create, &QAction::triggered, this, [this] { chooseCatalog(CatalogOperation::Create); });
        auto* open = openCatalogAction_;
        file->addAction(open);
        open->setShortcut(QKeySequence::Open);
        connect(open, &QAction::triggered, this, [this] { chooseCatalog(CatalogOperation::Open); });
        closeCatalogAction_->setObjectName(QStringLiteral("closeCatalogAction"));
        closeCatalogAction_->setShortcut(QKeySequence::Close);
        file->addAction(closeCatalogAction_);
        connect(closeCatalogAction_, &QAction::triggered, this, &MainWindow::closeCatalog);
        file->addSeparator();
        previewImportAction_->setObjectName(QStringLiteral("previewImportAction"));
        reviewImportAction_->setObjectName(QStringLiteral("reviewImportAction"));
        file->addAction(previewImportAction_);
        file->addAction(reviewImportAction_);
        reviewRecoveryAction_->setObjectName(QStringLiteral("reviewImportRecoveryAction"));
        file->addAction(reviewRecoveryAction_);
        connect(previewImportAction_, &QAction::triggered, this, &MainWindow::chooseImportFiles);
        connect(reviewImportAction_, &QAction::triggered, this, &MainWindow::reviewPendingImport);
        connect(
            reviewRecoveryAction_, &QAction::triggered, this, &MainWindow::reviewImportRecovery);
        file->addSeparator();
        auto* quit = file->addAction(tr("&Quit"));
        quit->setShortcut(QKeySequence::Quit);
        connect(quit, &QAction::triggered, this, &QWidget::close);

        auto* central = new QWidget { this };
        setCentralWidget(central);
        auto* content = new QVBoxLayout { central };
        content->setContentsMargins(28, 28, 28, 28);
        content->setSpacing(12);
        auto titleFont = heading_->font();
        titleFont.setBold(true);
        if (titleFont.pointSizeF() > 0) {
            titleFont.setPointSizeF(titleFont.pointSizeF() + 5);
        }
        heading_->setFont(titleFont);
        heading_->setTextFormat(Qt::PlainText);
        heading_->setWordWrap(true);
        pathLabel_->setTextFormat(Qt::PlainText);
        pathLabel_->setTextInteractionFlags(
            Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        pathLabel_->setWordWrap(true);
        pathLabel_->setAccessibleName(tr("Catalog path"));
        content->addWidget(heading_);
        content->addWidget(pathLabel_);
        content->addWidget(landingActions_, 1);
        content->addWidget(browser_, 1);

        auto* choices = new QHBoxLayout { landingActions_ };
        choices->setContentsMargins(0, 0, 0, 0);
        choices->setAlignment(Qt::AlignTop);
        auto* newButton = new QPushButton { tr("New Catalog...") };
        auto* openButton = new QPushButton { tr("Open Catalog...") };
        choices->addWidget(newButton);
        choices->addWidget(openButton);
        choices->addStretch();
        connect(newButton, &QPushButton::clicked, create, &QAction::trigger);
        connect(openButton, &QPushButton::clicked, open, &QAction::trigger);

        auto* browserLayout = new QVBoxLayout { browser_ };
        browserLayout->setContentsMargins(0, 0, 0, 0);
        auto* previewButton = new QPushButton { tr("Preview Import..."), browser_ };
        previewButton->setObjectName(QStringLiteral("previewImportButton"));
        auto* browserActions = new QHBoxLayout;
        browserActions->addWidget(previewButton);
        gridViewButton_->setObjectName(QStringLiteral("thumbnailGridToggle"));
        gridViewButton_->setCheckable(true);
        browserActions->addWidget(gridViewButton_);
        browserActions->addWidget(showAllPhotos_);
        recoveryNotice_->setObjectName(QStringLiteral("importRecoveryNotice"));
        browserActions->addWidget(recoveryNotice_);
        discoverSelectedMetadata_ = new QPushButton(tr("Discover Selected Metadata"), browser_);
        discoverSelectedMetadata_->setObjectName(QStringLiteral("discoverSelectedMetadata"));
        browserActions->addWidget(discoverSelectedMetadata_);
        connect(discoverSelectedMetadata_, &QPushButton::clicked, this, &MainWindow::startMetadataBatch);
        browserActions->addStretch();
        browserLayout->addLayout(browserActions);
        connect(previewButton, &QPushButton::clicked, previewImportAction_, &QAction::trigger);
        connect(previewImportAction_, &QAction::changed, previewButton, [this, previewButton] {
            previewButton->setEnabled(previewImportAction_->isEnabled());
        });
        showAllPhotos_->setObjectName(QStringLiteral("showAllPhotos"));
        connect(showAllPhotos_, &QPushButton::clicked, this, &MainWindow::showAllPhotos);
        connect(recoveryNotice_, &QPushButton::clicked, reviewRecoveryAction_, &QAction::trigger);
        auto* progress = new QHBoxLayout;
        importProgress_->setObjectName(QStringLiteral("importProgress"));
        cancelImport_->setObjectName(QStringLiteral("cancelImport"));
        progress->addWidget(importProgress_, 1);
        progress->addWidget(cancelImport_);
        browserLayout->addLayout(progress);
        auto* metadataProgress = new QHBoxLayout;
        metadataBatchStatus_ = new QLabel(browser_);
        metadataBatchStatus_->setTextFormat(Qt::PlainText);
        metadataBatchStatus_->setWordWrap(true);
        metadataBatchStatus_->setObjectName(QStringLiteral("metadataBatchStatus"));
        metadataBatchStatus_->hide();
        cancelMetadata_ = new QPushButton(tr("Cancel Discovery"), browser_);
        cancelMetadata_->setObjectName(QStringLiteral("cancelMetadataBatch"));
        metadataBatchDetails_ = new QPushButton(tr("Details..."), browser_);
        metadataBatchDetails_->setObjectName(QStringLiteral("metadataBatchDetails"));
        metadataProgress->addWidget(metadataBatchStatus_, 1);
        metadataProgress->addWidget(cancelMetadata_);
        metadataProgress->addWidget(metadataBatchDetails_);
        browserLayout->addLayout(metadataProgress);
        metadataProgressTimer_ = new QTimer(this);
        metadataProgressTimer_->setInterval(100);
        connect(metadataProgressTimer_, &QTimer::timeout, this, &MainWindow::updateMetadataBatchControls);
        connect(cancelMetadata_, &QPushButton::clicked, this, &MainWindow::cancelMetadataBatch);
        connect(metadataBatchDetails_, &QPushButton::clicked, this, &MainWindow::showMetadataBatchDetails);
        connect(cancelImport_, &QPushButton::clicked, this, [this] {
            if (!importWorker_) {
                return;
            }
            importWorker_->requestInterruption();
            cancelImport_->setEnabled(false);
            importProgress_->setFormat(tr("Stopping after the current group (%v of %m)"));
        });
        progressTimer_->setInterval(100);
        connect(progressTimer_, &QTimer::timeout, this,
            [this] { importProgress_->setValue(static_cast<int>(importWorker_->completed())); });
        browserMessage_->setObjectName(QStringLiteral("browserMessage"));
        browserMessage_->setTextFormat(Qt::PlainText);
        browserMessage_->setWordWrap(true);
        browserLayout->addWidget(browserMessage_);
        auto* panes = new QSplitter { browser_ };
        browserLayout->addWidget(panes, 1);
        auto* listPane = new QWidget { panes };
        auto* listLayout = new QVBoxLayout { listPane };
        listLayout->setContentsMargins(0, 0, 0, 0);
        photoList_->setModel(photoModel_);
        photoList_->setItemDelegate(thumbnailDelegate_);
        photoList_->setObjectName(QStringLiteral("photoList"));
        photoList_->setAccessibleName(tr("Catalog photos"));
        photoList_->setUniformItemSizes(true);
        photoList_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        listLayout->addWidget(photoList_, 1);
        loadMore_->setObjectName(QStringLiteral("loadMorePhotos"));
        listLayout->addWidget(loadMore_);

        auto* assetPane = new QWidget { panes };
        auto* assetLayout = new QVBoxLayout { assetPane };
        assetLayout->setContentsMargins(0, 0, 0, 0);
        auto* variants = new QHBoxLayout;
        auto* variantLabel = new QLabel { tr("&Variant"), assetPane };
        variantLabel->setBuddy(variantSelector_);
        variantSelector_->setObjectName(QStringLiteral("photoVariant"));
        createCopyButton_->setObjectName(QStringLiteral("createVirtualCopy"));
        variants->addWidget(variantLabel);
        variants->addWidget(variantSelector_);
        variants->addWidget(createCopyButton_);
        variants->addStretch(1);
        assetLayout->addLayout(variants);
        connect(variantSelector_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &MainWindow::selectVariant);
        connect(createCopyButton_, &QPushButton::clicked, this, &MainWindow::createVirtualCopy);
        detailsMessage_->setObjectName(QStringLiteral("detailsMessage"));
        detailsMessage_->setTextFormat(Qt::PlainText);
        detailsMessage_->setWordWrap(true);
        photoPreview_->setObjectName(QStringLiteral("photoPreview"));
        photoPreview_->setAccessibleName(tr("Selected photo preview"));
        assetLayout->addWidget(photoPreview_, 2);
        auto* cropControls = new QHBoxLayout;
        auto* fit = new QPushButton(tr("Fit"), assetPane);
        fitPreviewButton_ = fit;
        auto* native = new QPushButton(tr("100%"), assetPane);
        fit->setObjectName(QStringLiteral("previewFit"));
        native->setObjectName(QStringLiteral("previewNative"));
        fit->setCheckable(true);
        native->setCheckable(true);
        cropControls->addWidget(fit);
        cropControls->addWidget(native);
        comparisonButton_ = new QPushButton(tr("Compare"), assetPane);
        comparisonButton_->setObjectName(QStringLiteral("comparePreview"));
        comparisonButton_->setCheckable(true);
        cropControls->addWidget(comparisonButton_);
        connect(comparisonButton_, &QPushButton::clicked, this, [this] {
            if (photoPreview_->comparing()) photoPreview_->endComparison();
            else if (previewMatchesEdit()) photoPreview_->beginComparison(*preview_);
            updateEditControls();
        });
        const auto refreshNavigation = [this, fit, native] {
            fit->setChecked(!photoPreview_->nativeZoom());
            native->setChecked(photoPreview_->nativeZoom());
            native->setEnabled(photoPreview_->canInspect());
            native->setToolTip(photoPreview_->canInspect()
                    ? tr("Inspect native pixels. Drag the middle mouse button to pan.")
                    : tr("Full-resolution preview is unavailable."));
        };
        photoPreview_->setNavigationChanged([this, refreshNavigation] {
            refreshNavigation();
            if (photoPreview_->comparing()) updateEditControls();
        });
        refreshNavigation();
        connect(fit, &QPushButton::clicked, this, [this, refreshNavigation] {
            if (spatialGesture_) finishTonalDraft();
            photoPreview_->setNativeZoom(false);
            refreshNavigation();
            updateEditControls();
        });
        connect(native, &QPushButton::clicked, this, [this, refreshNavigation] {
            photoPreview_->setNativeZoom(true);
            refreshNavigation();
            updateEditControls();
        });
        cropButton_ = new QPushButton(tr("Crop…"), assetPane);
        applyCropButton_ = new QPushButton(tr("Apply Crop"), assetPane);
        cancelCropButton_ = new QPushButton(tr("Cancel"), assetPane);
        resetCropButton_ = new QPushButton(tr("Reset Crop"), assetPane);
        cropButton_->setObjectName(QStringLiteral("beginCrop"));
        applyCropButton_->setObjectName(QStringLiteral("applyCrop"));
        cancelCropButton_->setObjectName(QStringLiteral("cancelCrop"));
        resetCropButton_->setObjectName(QStringLiteral("resetCrop"));
        cropControls->addWidget(cropButton_);
        cropControls->addWidget(applyCropButton_);
        cropControls->addWidget(cancelCropButton_);
        cropControls->addWidget(resetCropButton_);
        rotationControls_ = new QWidget(assetPane);
        auto* rotationLayout = new QHBoxLayout(rotationControls_);
        rotationLayout->setContentsMargins(0, 0, 0, 0);
        rotateLeftButton_ = new QPushButton(tr("Rotate Left"), rotationControls_);
        rotateRightButton_ = new QPushButton(tr("Rotate Right"), rotationControls_);
        resetRotationButton_ = new QPushButton(tr("Reset Rotation"), rotationControls_);
        rotateLeftButton_->setObjectName(QStringLiteral("rotateLeft"));
        rotateRightButton_->setObjectName(QStringLiteral("rotateRight"));
        resetRotationButton_->setObjectName(QStringLiteral("resetRotation"));
        rotationLayout->addWidget(rotateLeftButton_);
        rotationLayout->addWidget(rotateRightButton_);
        rotationLayout->addWidget(resetRotationButton_);
        cropControls->addWidget(rotationControls_);
        straightenButton_ = new QPushButton(tr("Straighten…"), assetPane);
        resetStraightenButton_ = new QPushButton(tr("Reset Straightening"), assetPane);
        straightenButton_->setObjectName(QStringLiteral("beginStraightening"));
        resetStraightenButton_->setObjectName(QStringLiteral("resetStraightening"));
        cropControls->addWidget(straightenButton_);
        cropControls->addWidget(resetStraightenButton_);
        cropControls->addStretch(1);
        assetLayout->addLayout(cropControls);
        auto* negativeControls=new QHBoxLayout;
        negativeButton_=new QPushButton(tr("Film Negative…"),assetPane);
        negativeButton_->setObjectName("filmNegative");
        resetNegativeButton_=new QPushButton(tr("Reset Negative Conversion"),assetPane);
        resetNegativeButton_->setObjectName("resetNegativeConversion");
        negativeControls->addWidget(negativeButton_);negativeControls->addWidget(resetNegativeButton_);negativeControls->addStretch();
        assetLayout->addLayout(negativeControls);
        connect(negativeButton_,&QPushButton::clicked,this,[this]{
            if(!preview_ || !preview_->source || !preview_->hasManagedRgb() || !selectedRecipe_ || !editVariant_
                || previewLoader_->loading() || catalogBusy() || cropDraftActive_ || straightenDraftActive_ || tonalDraftActive_ || photoPreview_->comparing())return;
            const auto key=editVariant_;const auto revision=preview_->source;const auto recipe=*selectedRecipe_;
            const auto replacement=editFilmNegative(this,*preview_,recipe);
            if(replacement && *replacement!=recipe && editVariant_==key && preview_ && preview_->source==revision
                && selectedRecipe_ && *selectedRecipe_==recipe) applyRecipe(*replacement);
        });
        connect(resetNegativeButton_,&QPushButton::clicked,this,[this]{
            if(!selectedRecipe_ || !selectedRecipe_->negative || catalogBusy() || photoPreview_->comparing())return;
            auto recipe=*selectedRecipe_;recipe.negative.reset();applyRecipe(std::move(recipe));
        });
        straightenControls_ = new QWidget(assetPane);
        auto* straightenLayout = new QVBoxLayout(straightenControls_);
        straightenLayout->setContentsMargins(0,0,0,0);
        auto* angleLayout = new QHBoxLayout;
        auto* angleLabel = new QLabel(tr("Angle"), straightenControls_);
        straightenSlider_ = new QSlider(Qt::Horizontal, straightenControls_);
        straightenSlider_->setObjectName(QStringLiteral("straighteningSlider"));
        straightenSlider_->setRange(-4500,4500);
        straightenSlider_->setSingleStep(1);
        straightenSlider_->setAccessibleName(tr("Straightening angle in centidegrees"));
        straightenAngle_ = new QDoubleSpinBox(straightenControls_);
        straightenAngle_->setObjectName(QStringLiteral("straighteningAngle"));
        straightenAngle_->setRange(-45,45);
        straightenAngle_->setDecimals(2);
        straightenAngle_->setSingleStep(0.01);
        straightenAngle_->setKeyboardTracking(false);
        straightenAngle_->setSuffix(tr("°"));
        angleLabel->setBuddy(straightenAngle_);
        applyStraightenButton_ = new QPushButton(tr("Apply Straightening"), straightenControls_);
        applyStraightenButton_->setObjectName(QStringLiteral("applyStraightening"));
        auto* cancelStraighten = new QPushButton(tr("Cancel"), straightenControls_);
        cancelStraighten->setObjectName(QStringLiteral("cancelStraightening"));
        angleLayout->addWidget(angleLabel);
        angleLayout->addWidget(straightenSlider_, 1);
        angleLayout->addWidget(straightenAngle_);
        angleLayout->addWidget(applyStraightenButton_);
        angleLayout->addWidget(cancelStraighten);
        straightenLayout->addLayout(angleLayout);
        straightenStatus_ = new QLabel(straightenControls_);
        straightenStatus_->setWordWrap(true);
        straightenLayout->addWidget(straightenStatus_);
        assetLayout->addWidget(straightenControls_);
        straightenControls_->hide();
        straightenTimer_ = new QTimer(this);
        straightenTimer_->setSingleShot(true);
        straightenTimer_->setInterval(40);
        connect(straightenTimer_, &QTimer::timeout, this, &MainWindow::updateStraighteningDraft);
        connect(straightenButton_, &QPushButton::clicked, this, &MainWindow::beginStraightening);
        connect(resetStraightenButton_, &QPushButton::clicked, this, &MainWindow::resetStraightening);
        connect(applyStraightenButton_, &QPushButton::clicked, this, [this] { finishStraightening(true); });
        connect(cancelStraighten, &QPushButton::clicked, this, [this] { finishStraightening(false); });
        connect(straightenSlider_, &QSlider::valueChanged, this, [this](int value) {
            const QSignalBlocker block(straightenAngle_);
            straightenAngle_->setValue(value / 100.0);
            applyStraightenButton_->setEnabled(false);
            if (straightenDraftActive_) straightenTimer_->start();
        });
        connect(straightenAngle_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            [this](double value) { straightenSlider_->setValue(qRound(value*100)); });
        connect(rotateLeftButton_, &QPushButton::clicked, this, [this] {
            if (selectedRecipe_) changeRotation(turn(selectedRecipe_->rotation, -1));
        });
        connect(rotateRightButton_, &QPushButton::clicked, this, [this] {
            if (selectedRecipe_) changeRotation(turn(selectedRecipe_->rotation, 1));
        });
        connect(resetRotationButton_, &QPushButton::clicked, this, [this] {
            changeRotation(UserRotation::Identity);
        });
        cropStatus_ = new QLabel(assetPane);
        cropStatus_->setWordWrap(true);
        assetLayout->addWidget(cropStatus_);
        connect(cropButton_, &QPushButton::clicked, this, &MainWindow::beginCrop);
        connect(applyCropButton_, &QPushButton::clicked, this, [this] { finishCrop(true); });
        connect(cancelCropButton_, &QPushButton::clicked, this, [this] { finishCrop(false); });
        connect(resetCropButton_, &QPushButton::clicked, this, &MainWindow::resetCrop);

        cropPrecisionControls_ = new QWidget(assetPane);
        auto* precision = new QHBoxLayout(cropPrecisionControls_);
        precision->setContentsMargins(0, 0, 0, 0);
        const std::array<QString, 4> edgeLabels { tr("Left"), tr("Top"), tr("Right"), tr("Bottom") };
        const std::array<QString, 4> edgeNames { QStringLiteral("cropLeft"),
            QStringLiteral("cropTop"), QStringLiteral("cropRight"), QStringLiteral("cropBottom") };
        const std::array<int CropEdges::*, 4> members { &CropEdges::left, &CropEdges::top,
            &CropEdges::right, &CropEdges::bottom };
        for (std::size_t i = 0; i < members.size(); ++i) {
            auto* label = new QLabel(edgeLabels[i], cropPrecisionControls_);
            auto* input = new QSpinBox(cropPrecisionControls_);
            cropEdgeInputs_[i] = input;
            label->setBuddy(input);
            input->setObjectName(edgeNames[i]);
            input->setAccessibleName(tr("%1 crop edge in displayed image pixels").arg(edgeLabels[i]));
            input->setToolTip(i < 2 ? tr("Inclusive displayed image pixel edge")
                                    : tr("Exclusive displayed image pixel edge"));
            input->setSingleStep(1);
            input->setKeyboardTracking(false);
            input->setCorrectionMode(QAbstractSpinBox::CorrectToPreviousValue);
            precision->addWidget(label);
            precision->addWidget(input);
            connect(input, QOverload<int>::of(&QSpinBox::valueChanged), this,
                [this, member = members[i]](int value) {
                    if (auto draft = photoPreview_->draftCrop()) {
                        (*draft).*member = value;
                        photoPreview_->setDraftCrop(*draft);
                    }
                });
        }
        cropDimensions_ = new QLabel(cropPrecisionControls_);
        cropDimensions_->setObjectName(QStringLiteral("cropDimensions"));
        precision->addWidget(cropDimensions_);
        fullFrameCropButton_ = new QPushButton(tr("Full Frame"), cropPrecisionControls_);
        fullFrameCropButton_->setObjectName(QStringLiteral("cropFullFrame"));
        fullFrameCropButton_->setToolTip(tr("Reset the draft to the whole source"));
        precision->addWidget(fullFrameCropButton_);
        precision->addStretch(1);
        assetLayout->addWidget(cropPrecisionControls_);
        cropPrecisionControls_->hide();
        connect(fullFrameCropButton_, &QPushButton::clicked, this, [this] {
            const auto size = photoPreview_->cropReferenceSize();
            photoPreview_->setDraftCrop({ 0, 0, size.width(), size.height() });
        });
        photoPreview_->setCropChanged([this] { syncCropControls(); });
        QWidget::setTabOrder(cropButton_, cropEdgeInputs_.front());
        for (std::size_t i = 1; i < cropEdgeInputs_.size(); ++i)
            QWidget::setTabOrder(cropEdgeInputs_[i - 1], cropEdgeInputs_[i]);
        QWidget::setTabOrder(cropEdgeInputs_.back(), fullFrameCropButton_);
        QWidget::setTabOrder(fullFrameCropButton_, applyCropButton_);
        QWidget::setTabOrder(applyCropButton_, cancelCropButton_);
        QWidget::setTabOrder(cancelCropButton_, resetCropButton_);
        assetLayout->addWidget(photoHistogram_);
        rawMetadata_->setObjectName(QStringLiteral("rawMetadata"));
        rawMetadata_->setAccessibleName(tr("Selected photo RAW metadata"));
        rawMetadata_->setTextFormat(Qt::PlainText);
        rawMetadata_->setWordWrap(true);
        rawMetadata_->hide();
        assetLayout->addWidget(rawMetadata_);
        rawSourceStatus_->setObjectName(QStringLiteral("rawSourceStatus"));
        rawSourceStatus_->setWordWrap(true);
        rawSourceStatus_->hide();
        assetLayout->addWidget(rawSourceStatus_);
        auto* rawSources = new QHBoxLayout;
        companionFallback_->setObjectName(QStringLiteral("companionFallback"));
        embeddedFallback_->setObjectName(QStringLiteral("embeddedFallback"));
        retryNativeRaw_->setObjectName(QStringLiteral("retryNativeRaw"));
        rawSources->addWidget(companionFallback_);
        rawSources->addWidget(embeddedFallback_);
        rawSources->addWidget(retryNativeRaw_);
        rawSources->addStretch(1);
        assetLayout->addLayout(rawSources);
        connect(companionFallback_, &QPushButton::clicked, this,
            [this] { changeRawSource(RawSourceMode::Companion); });
        connect(embeddedFallback_, &QPushButton::clicked, this,
            [this] { changeRawSource(RawSourceMode::Embedded); });
        connect(retryNativeRaw_, &QPushButton::clicked, this,
            [this] { changeRawSource(RawSourceMode::Canonical); });
        auto* editing = new QHBoxLayout;
        auto* exposureLabel = new QLabel { tr("&Exposure"), assetPane };
        exposureLabel->setBuddy(exposureInput_);
        exposureInput_->setObjectName(QStringLiteral("photoExposure"));
        exposureInput_->setAccessibleName(tr("Exposure adjustment"));
        exposureInput_->setDecimals(1);
        exposureInput_->setSingleStep(0.1);
        exposureInput_->setRange(
            -ExposureAdjustment::maxTenths / 10.0, ExposureAdjustment::maxTenths / 10.0);
        exposureInput_->setSuffix(tr(" EV"));
        exposureInput_->setKeyboardTracking(false);
        exportJpegButton_->setObjectName(QStringLiteral("exportJpeg"));
        refreshPreviewButton_->setObjectName(QStringLiteral("refreshPreview"));
        editing->addWidget(exposureLabel);
        editing->addWidget(exposureInput_);
        editing->addStretch(1);
        editing->addWidget(refreshPreviewButton_);
        editing->addWidget(exportJpegButton_);
        assetLayout->addLayout(editing);
        auto* whiteBalance = new QHBoxLayout;
        whiteBalance->addWidget(new QLabel { tr("Rendered RGB white balance"), assetPane });
        const std::array<QString, 3> channels { tr("R"), tr("G"), tr("B") };
        const std::array<QString, 3> descriptions { tr("Rendered red gain"),
            tr("Rendered green gain"), tr("Rendered blue gain") };
        const std::array<const char*, 3> names {
            "renderedRgbGainRed", "renderedRgbGainGreen", "renderedRgbGainBlue"
        };
        constexpr double gainScale = RenderedRgbGains::identity;
        for (std::size_t i = 0; i < renderedRgbGainInputs_.size(); ++i) {
            auto* label = new QLabel { channels[i], assetPane };
            auto* input = new QDoubleSpinBox { assetPane };
            renderedRgbGainInputs_[i] = input;
            label->setBuddy(input);
            input->setObjectName(QString::fromLatin1(names[i]));
            input->setAccessibleName(descriptions[i]);
            input->setDecimals(3);
            input->setSingleStep(0.01);
            input->setRange(RenderedRgbGains::minimum / gainScale,
                RenderedRgbGains::maximum / gainScale);
            input->setValue(1.0);
            input->setKeyboardTracking(false);
            connect(input, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
                &MainWindow::changeRenderedRgbWhiteBalance);
            whiteBalance->addWidget(label);
            whiteBalance->addWidget(input);
        }
        whiteBalance->addStretch(1);
        whiteBalanceControls_ = new QWidget(assetPane);
        whiteBalance->setContentsMargins(0, 0, 0, 0);
        whiteBalanceControls_->setLayout(whiteBalance);
        assetLayout->addWidget(whiteBalanceControls_);
        tonalControls_ = new QWidget(assetPane);
        auto* tonalLayout = new QVBoxLayout(tonalControls_);
        tonalLayout->setContentsMargins(0, 0, 0, 0);
        const std::array<QString, 4> tonalNames {
            tr("Highlights"), tr("Shadows"), tr("Saturation"), tr("Vibrance") };
        const std::array<const char*, 4> tonalIds { "highlights", "shadows", "saturation", "vibrance" };
        tonalTimer_ = new QTimer(this);
        tonalTimer_->setSingleShot(true);
        tonalTimer_->setInterval(15);
        connect(tonalTimer_, &QTimer::timeout, this, &MainWindow::updateTonalDraft);
        for (std::size_t i = 0; i < tonalInputs_.size(); ++i) {
            auto* line = new QHBoxLayout;
            auto* label = new QLabel(tonalNames[i], tonalControls_);
            auto* slider = tonalSliders_[i] = new QSlider(Qt::Horizontal, tonalControls_);
            auto* input = tonalInputs_[i] = new QSpinBox(tonalControls_);
            auto* reset = tonalResets_[i] = new QPushButton(tr("Reset"), tonalControls_);
            const auto id = QString::fromLatin1(tonalIds[i]);
            slider->setObjectName(id + QStringLiteral("Slider"));
            input->setObjectName(id + QStringLiteral("Input"));
            reset->setObjectName(id + QStringLiteral("Reset"));
            slider->setAccessibleName(tonalNames[i]);
            input->setAccessibleName(tonalNames[i]);
            reset->setAccessibleName(tr("Reset %1").arg(tonalNames[i]));
            slider->setRange(-100, 100);
            slider->setSingleStep(1);
            input->setRange(-100, 100);
            input->setKeyboardTracking(false);
            label->setBuddy(input);
            line->addWidget(label);
            line->addWidget(slider, 1);
            line->addWidget(input);
            line->addWidget(reset);
            tonalLayout->addLayout(line);
            connect(slider, &QSlider::sliderPressed, this, &MainWindow::beginTonalDraft);
            connect(slider, &QSlider::sliderReleased, this, &MainWindow::finishTonalDraft);
            connect(slider, &QSlider::valueChanged, this, [this, i](int value) {
                const QSignalBlocker block(tonalInputs_[i]);
                tonalInputs_[i]->setValue(value);
                if (tonalDraftActive_) {
                    if (!tonalTimer_->isActive())
                        tonalTimer_->start();
                }
                else if (!tonalSliders_[i]->isSliderDown()) {
                    changeTonalControls();
                }
            });
            connect(input, QOverload<int>::of(&QSpinBox::valueChanged), slider, &QSlider::setValue);
            connect(reset, &QPushButton::clicked, this, [slider] { slider->setValue(0); });
        }
        // Keep both native filters visible without taking another three rows
        // away from the image on short displays.
        auto* spatial = new QHBoxLayout;
        std::array<QVBoxLayout*, 2> groups { new QVBoxLayout, new QVBoxLayout };
        groups[0]->addWidget(new QLabel(tr("Sharpening"), tonalControls_));
        groups[1]->addWidget(new QLabel(tr("Noise reduction"), tonalControls_));
        for (auto* group : groups) spatial->addLayout(group, 1);
        tonalLayout->addLayout(spatial);
        const std::array<QString, 6> spatialNames { tr("Sharpening amount"), tr("Sharpening radius (px)"),
            tr("Threshold"), tr("Luminance"), tr("Chrominance"), tr("Noise reduction radius (px)") };
        const std::array<const char*, 6> spatialIds { "sharpenAmount", "sharpenRadius", "sharpenThreshold",
            "noiseLuminance", "noiseChrominance", "noiseRadius" };
        const std::array<int, 6> minimum { 0, 5, 0, 0, 0, 1 }, maximum { 200, 30, 20, 100, 100, 4 };
        const std::array<int, 6> scale { 1, 10, 1000, 1, 1, 1 };
        for (std::size_t i = 0; i < spatialSliders_.size(); ++i) {
            auto* line = new QHBoxLayout;
            const auto labelText = i == 0 ? tr("Amount") : i == 1 || i == 5 ? tr("Radius (px)") : spatialNames[i];
            auto* label = new QLabel(labelText, tonalControls_);
            auto* slider = spatialSliders_[i] = new QSlider(Qt::Horizontal, tonalControls_);
            auto* input = spatialInputs_[i] = new QDoubleSpinBox(tonalControls_);
            slider->setObjectName(QString::fromLatin1(spatialIds[i]) + QStringLiteral("Slider"));
            input->setObjectName(QString::fromLatin1(spatialIds[i]) + QStringLiteral("Input"));
            slider->setAccessibleName(spatialNames[i]); input->setAccessibleName(spatialNames[i]);
            slider->setRange(minimum[i], maximum[i]); slider->setSingleStep(1);
            input->setDecimals(i == 1 ? 1 : i == 2 ? 3 : 0);
            input->setRange(double(minimum[i]) / scale[i], double(maximum[i]) / scale[i]);
            input->setSingleStep(1.0 / scale[i]); input->setKeyboardTracking(false);
            if (i == 0 || i == 3 || i == 4) input->setSuffix(QStringLiteral("%"));
            label->setBuddy(input);
            line->addWidget(label); line->addWidget(slider, 1); line->addWidget(input);
            groups[i / 3]->addLayout(line);
            connect(slider, &QSlider::sliderPressed, this, [this] {
                spatialGesture_ = true;
                beginTonalDraft();
                if (tonalDraftActive_) {
                    tonalStatus_->setText(photoPreview_->canAdjustNativeSpatial()
                        ? tr("Exact 100% draft. Dark areas are pending. Histogram is committed.")
                        : tr("Preparing Fit draft using native neighborhoods. Histogram is committed."));
                } else spatialGesture_ = false;
            });
            connect(slider, &QSlider::sliderReleased, this, [this] { spatialGesture_ = false; finishTonalDraft(); });
            connect(slider, &QSlider::valueChanged, this, [this, i, divisor = scale[i]](int value) {
                const QSignalBlocker blocker(spatialInputs_[i]);
                spatialInputs_[i]->setValue(double(value) / divisor);
                if (tonalDraftActive_) {
                    if (selectedRecipe_ && photoPreview_->showNativeSpatialDraft(tonalRecipe(*selectedRecipe_))) return;
                    tonalStatus_->setText(tr("Fit update pending. Histogram is committed."));
                    if (!tonalTimer_->isActive()) tonalTimer_->start();
                } else if (!spatialSliders_[i]->isSliderDown()) changeTonalControls();
            });
            connect(input, QOverload<double>::of(&QDoubleSpinBox::valueChanged), slider,
                [slider, multiplier = scale[i]](double value) { slider->setValue(qRound(value * multiplier)); });
        }
        resetSharpening_ = new QPushButton(tr("Reset Sharpening"), tonalControls_);
        resetSharpening_->setObjectName(QStringLiteral("resetSharpening"));
        resetNoise_ = new QPushButton(tr("Reset Noise Reduction"), tonalControls_);
        resetNoise_->setObjectName(QStringLiteral("resetNoiseReduction"));
        groups[0]->addWidget(resetSharpening_, 0, Qt::AlignLeft);
        groups[1]->addWidget(resetNoise_, 0, Qt::AlignLeft);
        connect(resetNoise_, &QPushButton::clicked, this, [this] {
            if (!selectedRecipe_) return;
            auto recipe = *selectedRecipe_;
            recipe.noiseReduction = NoiseReduction {};
            if (recipe != *selectedRecipe_) applyRecipe(recipe);
        });
        connect(resetSharpening_, &QPushButton::clicked, this, [this] {
            if (!selectedRecipe_) return;
            auto recipe = *selectedRecipe_; recipe.sharpening = Sharpening {};
            if (recipe != *selectedRecipe_) applyRecipe(recipe);
        });
        tonalStatus_ = new QLabel(
            tr("Reduced tonal draft. Histogram shows the committed composition."), tonalControls_);
        tonalStatus_->setObjectName(QStringLiteral("tonalDraftStatus"));
        tonalStatus_->setWordWrap(true);
        tonalStatus_->hide();
        tonalLayout->addWidget(tonalStatus_);
        assetLayout->addWidget(tonalControls_);
        masterCurveButton_->setObjectName(QStringLiteral("masterToneCurve"));
        connect(masterCurveButton_, &QPushButton::clicked, this, &MainWindow::editMasterToneCurve);
        assetLayout->addWidget(masterCurveButton_, 0, Qt::AlignLeft);
        auto* exportOptions = new QHBoxLayout;
        auto* qualityLabel = new QLabel { tr("JPEG &quality"), assetPane };
        qualityLabel->setBuddy(jpegQuality_);
        jpegQuality_->setObjectName(QStringLiteral("jpegQuality"));
        jpegQuality_->setRange(0, 100);
        jpegQuality_->setValue(JpegExportOptions { }.quality);
        auto* resizeLabel = new QLabel { tr("Maximum &edge"), assetPane };
        resizeLabel->setBuddy(jpegResizeEdge_);
        jpegResizeEdge_->setObjectName(QStringLiteral("jpegResizeEdge"));
        jpegResizeEdge_->setRange(0, JpegExportOptions::maxEdge);
        jpegResizeEdge_->setSpecialValueText(tr("Native size"));
        jpegResizeEdge_->setSuffix(tr(" px"));
        exportOptions->addWidget(qualityLabel);
        exportOptions->addWidget(jpegQuality_);
        exportOptions->addWidget(resizeLabel);
        exportOptions->addWidget(jpegResizeEdge_);
        exportOptions->addStretch(1);
        exportOptionsControls_ = new QWidget(assetPane);
        exportOptions->setContentsMargins(0, 0, 0, 0);
        exportOptionsControls_->setLayout(exportOptions);
        assetLayout->addWidget(exportOptionsControls_);
        connect(exposureInput_, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
            &MainWindow::changeExposure);
        connect(exportJpegButton_, &QPushButton::clicked, this, &MainWindow::chooseJpegExport);
        connect(refreshPreviewButton_, &QPushButton::clicked, this,
            [this] { showPhotoDetails(photoList_->currentIndex()); });
        assetLayout->addWidget(detailsMessage_);
        assetList_->setObjectName(QStringLiteral("photoAssets"));
        assetList_->setAccessibleName(tr("Selected photo assets"));
        assetList_->setRootIsDecorated(false);
        assetList_->setHeaderLabels({ tr("Role"), tr("Status"), tr("Path") });
        assetList_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        assetList_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        assetLayout->addWidget(assetList_, 1);
        assetLayout->addWidget(assetMetadata_);
        relinkAssetButton_->setObjectName(QStringLiteral("relinkAsset"));
        assetLayout->addWidget(relinkAssetButton_, 0, Qt::AlignLeft);
        connect(
            assetList_, &QTreeWidget::currentItemChanged, this, &MainWindow::updateRelinkControl);
        connect(
            assetList_, &QTreeWidget::currentItemChanged, this, &MainWindow::refreshAssetMetadata);
        connect(
            relinkAssetButton_, &QPushButton::clicked, this, &MainWindow::chooseAssetReplacement);
        panes->setStretchFactor(1, 2);
        connect(gridViewButton_, &QPushButton::toggled, this, [this, panes](bool grid) {
            thumbnailDelegate_->setGridEnabled(grid);
            const int available = panes->width();
            const int left = grid ? available * 3 / 5 : available / 3;
            panes->setSizes({ left, available - left });
            gridViewButton_->setText(grid ? tr("List View") : tr("Grid View"));
            if (photoList_->currentIndex().isValid()) {
                photoList_->scrollTo(photoList_->currentIndex());
            }
        });
        connect(loadMore_, &QPushButton::clicked, this, &MainWindow::loadMorePhotos);
        connect(photoList_->selectionModel(), &QItemSelectionModel::currentChanged, this,
            &MainWindow::showPhotoDetails);
        configurePhotoCulling(*browserLayout, *assetLayout);

        resize(800, 480);
        refreshCatalogState();
    }

    MainWindow::~MainWindow()
    {
        previewLoader_->clear();
        if (metadataBatchWorker_) {
            metadataBatch_->stop.store(true);
            metadataBatchWorker_->wait();
        }
        if (importWorker_) {
            importWorker_->requestInterruption();
            importWorker_->wait();
        }
        if (relinkWorker_) {
            relinkWorker_->wait();
        }
        if (exportWorker_) {
            if (batchExportCancel_) batchExportCancel_->store(true);
            exportWorker_->requestInterruption();
            exportWorker_->wait();
        }
        if (editSaveWorker_) {
            editSaveWorker_->wait();
        }
    }

    void MainWindow::closeEvent(QCloseEvent* event)
    {
        if (reviewingRecovery_ || relinkWorker_) {
            event->ignore();
            return;
        }
        if (importWorker_) {
            cancelImport_->click();
            event->ignore();
            return;
        }
        if (exportWorker_ || editSaveWorker_ || metadataBatchWorker_) {
            closeWhenIdle_ = true;
            if (metadataBatchWorker_)
                cancelMetadataBatch();
            if (exportWorker_) {
                if (batchExportCancel_) batchExportCancel_->store(true);
                exportWorker_->requestInterruption();
            }
            event->ignore();
            return;
        }
        QMainWindow::closeEvent(event);
    }

    void MainWindow::closeIfReady()
    {
        if (closeWhenIdle_ && !editSaveWorker_ && !exportWorker_ && !metadataBatchWorker_) {
            closeWhenIdle_ = false;
            close();
        }
    }

    QString MainWindow::catalogPath() const
    {
        return library_ ? displayPath(library_->catalogPath()) : QString { };
    }

    QString MainWindow::createCatalog(const QString& path)
    {
        return changeCatalog(path, CatalogOperation::Create);
    }

    QString MainWindow::openCatalog(const QString& path)
    {
        return changeCatalog(path, CatalogOperation::Open);
    }

    void MainWindow::closeCatalog()
    {
        if (catalogBusy() || metadataBatchWorker_) {
            return;
        }
        editClipboard_.reset();
        library_.reset();
        metadataBatch_.reset();
        metadataRefreshPending_ = false;
        metadataBatchStatus_->hide();
        thumbnailDelegate_->setCatalog({ });
        pendingImport_.reset();
        photoFilter_ = { };
        collections_.clear();
        filmRolls_.clear();
        syncCollectionSelector();
        metadataFilterToggle_->setChecked(false);
        syncPhotoFilters();
        photoModel_->replace({ });
        morePhotos_ = false;
        showingImported_ = false;
        showPhotoDetails({ });
        refreshCatalogState();
    }

    QString MainWindow::changeCatalog(const QString& path, CatalogOperation operation)
    {
        if (batchExportCancel_) return tr("Wait for the batch export to finish before changing catalogs.");
        if (metadataBatchWorker_)
            return tr("Wait for metadata discovery to finish before changing catalogs.");
        if (reviewingRecovery_) {
            return tr("Close Import Recovery before changing catalogs.");
        }
        if (importWorker_) {
            return tr("Wait for the current import to finish before changing catalogs.");
        }
        if (relinkWorker_) {
            return tr("Wait for asset verification to finish before changing catalogs.");
        }
        if (editSaveWorker_) {
            return tr("Wait for the edit to finish saving before changing catalogs.");
        }
        const auto explainFailure = [&](const QString& detail) {
            if (operation == CatalogOperation::Create) {
                return tr("%1\n\nChoose a folder you can write to. If the path is long, "
                          "try a shorter filename or folder path.")
                    .arg(detail);
            }
            return tr("%1\n\nCheck that the catalog is accessible. If its path is long, "
                      "try a shorter folder path.")
                .arg(detail);
        };
        std::unique_ptr<LibrarySession> replacement;
        std::vector<CatalogPhotoSummary> photos;
        std::vector<Collection> collections;
        std::vector<FilmRoll> filmRolls;
        try {
            const auto file = nativePath(path);
            replacement = operation == CatalogOperation::Create ? LibrarySession::create(file)
                                                                : LibrarySession::open(file);
            photos = replacement->listPhotos(pageSize + 1);
            collections = replacement->listCollections();
            filmRolls = replacement->listFilmRolls();
        }
        catch (const std::filesystem::filesystem_error& error) {
            if (error.code() == std::errc::filename_too_long) {
                return tr("The catalog path or a required staging path exceeds the filesystem "
                          "limit. Choose a shorter filename or a folder with a shorter path.");
            }
            if (operation == CatalogOperation::Create && error.code() == std::errc::file_exists) {
                return tr("An entry already exists at this location. Choose a different filename "
                          "or open the existing catalog.");
            }
            return explainFailure(QString::fromLocal8Bit(error.what()));
        }
        catch (const std::exception& error) {
            return explainFailure(QString::fromUtf8(error.what()));
        }

        editClipboard_.reset();
        library_ = std::move(replacement);
        metadataBatch_.reset();
        metadataRefreshPending_ = false;
        metadataBatchStatus_->hide();
        thumbnailDelegate_->setCatalog(catalogPath());
        pendingImport_.reset();
        photoFilter_ = { };
        collections_ = std::move(collections);
        filmRolls_ = std::move(filmRolls);
        syncCollectionSelector();
        metadataFilterToggle_->setChecked(false);
        syncPhotoFilters();
        showCatalogPage(std::move(photos));
        refreshCatalogState();
        return { };
    }

    void MainWindow::chooseCatalog(CatalogOperation operation)
    {
        const auto initialDirectory
            = library_ ? QFileInfo(catalogPath()).absolutePath() : QString { };
        const auto filter = tr("Afterimage catalogs (*.db);;All files (*)");
        const bool creating = operation == CatalogOperation::Create;
        QString path;
        if (creating) {
            QFileDialog dialog { this, tr("New Catalog"), initialDirectory, filter };
            dialog.setAcceptMode(QFileDialog::AcceptSave);
            dialog.setFileMode(QFileDialog::AnyFile);
            dialog.setDefaultSuffix(QStringLiteral("db"));
            dialog.setOption(QFileDialog::DontConfirmOverwrite);
            if (dialog.exec() == QDialog::Accepted) {
                path = dialog.selectedFiles().value(0);
            }
        }
        else {
            path = QFileDialog::getOpenFileName(this, tr("Open Catalog"), initialDirectory, filter);
        }
        if (path.isEmpty()) {
            return;
        }

        const auto error = creating ? createCatalog(path) : openCatalog(path);
        if (!error.isEmpty()) {
            QMessageBox message { QMessageBox::Warning,
                creating ? tr("Could not create catalog") : tr("Could not open catalog"), error,
                QMessageBox::Ok, this };
            message.setTextFormat(Qt::PlainText);
            message.exec();
        }
    }

    void MainWindow::chooseImportFiles()
    {
        if (!library_ || catalogBusy()) {
            return;
        }
        const auto* session = library_.get();
        const auto paths = QFileDialog::getOpenFileNames(this, tr("Select Files for Import Preview"),
            QFileInfo(catalogPath()).absolutePath(), tr("All files (*)"));
        if (library_.get() == session) {
            previewImport(paths);
        }
    }

    void MainWindow::previewImport(const QStringList& paths)
    {
        if (!library_ || catalogBusy() || metadataBatchWorker_ || paths.isEmpty()) {
            return;
        }

        try {
            std::vector<std::filesystem::path> candidates;
            candidates.reserve(static_cast<std::size_t>(paths.size()));
            for (const auto& path : paths) {
                candidates.push_back(nativePath(path));
            }
            reviewImport(PendingImport { library_->previewImport(candidates), { } }, true);
        }
        catch (const std::exception& error) {
            QMessageBox message { QMessageBox::Warning, tr("Could not preview import"),
                QString::fromUtf8(error.what()), QMessageBox::Ok, this };
            message.setTextFormat(Qt::PlainText);
            message.exec();
        }
    }

    void MainWindow::reviewPendingImport()
    {
        if (!library_ || !pendingImport_ || catalogBusy()) {
            return;
        }
        try {
            auto refreshed = *pendingImport_;
            refreshed.plan = library_->refreshImportPlan(std::move(refreshed.plan));
            reviewImport(std::move(refreshed), false);
        }
        catch (const std::exception& error) {
            QMessageBox::warning(
                this, tr("Could not review import plan"), QString::fromUtf8(error.what()));
        }
    }

    void MainWindow::reviewImport(PendingImport candidate, bool allowKeep)
    {
        const auto* session = library_.get();
        auto decision = reviewImportPlan(candidate.plan, candidate.storage, allowKeep, this);
        if (!decision || library_.get() != session || catalogBusy()) {
            return;
        }
        candidate.storage = std::move(decision->storage);
        candidate.plan = std::move(decision->plan);
        if (!decision->importNow) {
            pendingImport_ = std::move(candidate);
            updateImportControls();
            return;
        }

        // Keep the reviewed catalog connection even if the selected path is a link that changes.
        importWorker_ = new ImportWorker { *session, candidate.plan, candidate.storage, this };
        // Retry failed or unprocessed groups with the last confirmed destination.
        pendingImport_ = std::move(candidate);
        connect(importWorker_, &QThread::finished, this, &MainWindow::finishImport);
        importProgress_->setRange(0, static_cast<int>(importWorker_->total()));
        importProgress_->setValue(0);
        importProgress_->setFormat(tr("Importing groups (%v of %m)"));
        cancelImport_->setEnabled(true);
        updateImportControls();
        progressTimer_->start();
        importWorker_->start();
    }

    void MainWindow::finishImport()
    {
        progressTimer_->stop();
        auto* worker = importWorker_;
        worker->wait();
        importWorker_ = nullptr;
        const auto result = worker->takeResult();
        const auto error = worker->error();
        worker->deleteLater();

        if (error.isEmpty()) {
            auto& imports = pendingImport_->plan.imports;
            imports.clear();
            for (const auto& failure : result.failures) {
                imports.push_back(failure.plannedImport);
            }
            imports.insert(imports.end(), result.unprocessed.begin(), result.unprocessed.end());
            if (imports.empty()) {
                pendingImport_.reset();
            }
            if (!result.imported.empty()) {
                showingImported_ = true;
                thumbnailDelegate_->setEditedEnabled(false);
                photoModel_->showImported(result.imported);
                selectFirstPhoto();
            }
        }
        updateImportControls();
        updatePageControls();
        refreshRecoveryNotice();

        if (error.isEmpty()) {
            showImportResults(result, this);
        }
        else {
            QMessageBox message { QMessageBox::Warning, tr("Could not complete the import"), error,
                QMessageBox::Ok, this };
            message.setTextFormat(Qt::PlainText);
            message.exec();
        }
    }

    void MainWindow::refreshRecoveryNotice()
    {
        if (!library_) {
            recoveryNotice_->hide();
            return;
        }
        try {
            recoveryNotice_->setText(tr("Review pending import records..."));
            recoveryNotice_->setVisible(library_->hasPendingImportRecovery());
        }
        catch (const std::exception&) {
            recoveryNotice_->setText(tr("Check import recovery..."));
            recoveryNotice_->show();
        }
    }

    void MainWindow::reviewImportRecovery()
    {
        if (!library_ || catalogBusy()) {
            return;
        }
        {
            // The dialog may acknowledge a record, so keep its catalog idle and attached.
            const QScopedValueRollback<bool> reviewing { reviewingRecovery_, true };
            updateImportControls();
            try {
                showImportRecovery(*library_, this);
            }
            catch (const std::exception& error) {
                QMessageBox warning { QMessageBox::Warning, tr("Could not read import recovery"),
                    QString::fromUtf8(error.what()), QMessageBox::Ok, this };
                warning.setTextFormat(Qt::PlainText);
                warning.exec();
            }
        }
        refreshRecoveryNotice();
        updateImportControls();
    }

    void MainWindow::configurePhotoCulling(QVBoxLayout& browser, QVBoxLayout& details)
    {
        filterRating_->setObjectName(QStringLiteral("filterRating"));
        filterRating_->setAccessibleName(tr("Filter by rating"));
        filterFavourites_->setObjectName(QStringLiteral("filterFavourites"));
        filterPickState_->setObjectName(QStringLiteral("filterPickState"));
        filterPickState_->setAccessibleName(tr("Filter by pick state"));
        photoRating_->setObjectName(QStringLiteral("photoRating"));
        photoRating_->setAccessibleName(tr("Photo rating"));
        photoFavourite_->setObjectName(QStringLiteral("photoFavourite"));
        photoPickState_->setObjectName(QStringLiteral("photoPickState"));
        photoPickState_->setAccessibleName(tr("Photo pick state"));

        filterRating_->addItem(tr("Any rating"));
        filterPickState_->addItem(tr("Any flag"));
        const QStringList ratings { tr("Unrated"), tr("1 star"), tr("2 stars"), tr("3 stars"),
            tr("4 stars"), tr("5 stars") };
        const QStringList flags { tr("Unflagged"), tr("Picked"), tr("Rejected") };
        filterRating_->addItems(ratings);
        photoRating_->addItems(ratings);
        filterPickState_->addItems(flags);
        photoPickState_->addItems(flags);

        auto* filterLayout = new QVBoxLayout { photoFilters_ };
        filterLayout->setContentsMargins(0, 0, 0, 0);
        auto* collectionsRow = new QHBoxLayout;
        filterLayout->addLayout(collectionsRow);
        collectionScope_ = new QComboBox(photoFilters_);
        collectionScope_->setObjectName(QStringLiteral("collectionScope"));
        auto* collectionLabel = new QLabel(tr("Library scope"), photoFilters_);
        collectionLabel->setBuddy(collectionScope_);
        auto* collectionButton = new QPushButton(tr("Collections"), photoFilters_);
        auto* collectionMenu = new QMenu(collectionButton);
        collectionButton->setMenu(collectionMenu);
        collectionsRow->addWidget(collectionLabel);
        collectionsRow->addWidget(collectionScope_, 1);
        collectionsRow->addWidget(collectionButton);
        librarySort_ = new QComboBox(photoFilters_);
        librarySort_->setObjectName(QStringLiteral("librarySort"));
        auto* sortLabel = new QLabel(tr("Sort"), photoFilters_);
        sortLabel->setBuddy(librarySort_);
        librarySort_->addItems({ tr("Photo ID"), tr("Capture Date - Oldest First"),
            tr("Capture Date - Newest First") });
        collectionsRow->addWidget(sortLabel);
        collectionsRow->addWidget(librarySort_);
        connect(librarySort_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
                if (!library_ || catalogBusy() || showingImported_ || index < 0)
                    return;
                auto filter = photoFilter_;
                filter.order = static_cast<LibraryPhotoOrder>(index);
                try {
                    reloadPhotoScope(std::move(filter));
                }
                catch (const std::exception& error) {
                    const QSignalBlocker blocker(librarySort_);
                    librarySort_->setCurrentIndex(static_cast<int>(photoFilter_.order));
                    statusBar()->showMessage(tr("Could not sort Library photos. %1")
                                                 .arg(QString::fromUtf8(error.what())),
                        7000);
                }
            });
        const std::array collectionLabels { tr("New Collection..."), tr("Rename Collection..."),
            tr("Delete Collection..."), tr("Add Selected Photos to Collection..."),
            tr("Remove Selected Photos from Collection") };
        const std::array<const char*, 5> collectionNames { "createCollection", "renameCollection",
            "deleteCollection", "addCollectionPhotos", "removeCollectionPhotos" };
        for (std::size_t i = 0; i < collectionActions_.size(); ++i) {
            auto* action = collectionMenu->addAction(collectionLabels[i]);
            action->setObjectName(QString::fromLatin1(collectionNames[i]));
            collectionActions_[i] = action;
            connect(action, &QAction::triggered, this,
                [this, i] { manageCollection(static_cast<CollectionAction>(i)); });
        }
        connect(collectionScope_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
                if (!library_ || catalogBusy() || showingImported_)
                    return;
                auto filter = photoFilter_;
                filter.roll.reset();
                filter.collection = index > 0
                    ? std::optional { collections_[static_cast<std::size_t>(index - 1)].id }
                    : std::nullopt;
                try {
                    reloadPhotoScope(std::move(filter));
                    syncCollectionSelector();
                }
                catch (const std::exception& error) {
                    syncCollectionSelector();
                    statusBar()->showMessage(
                        tr("Could not open Library scope. %1").arg(QString::fromUtf8(error.what())),
                        7000);
                }
            });
        connect(photoList_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            &MainWindow::updateCollectionActions);
        collectionScope_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        auto* rollRow = new QHBoxLayout;
        filterLayout->addLayout(rollRow);
        filmRollScope_ = new QComboBox(photoFilters_);
        filmRollScope_->setObjectName("filmRollScope");
        auto* rollLabel = new QLabel(tr("Film Rolls"), photoFilters_);
        rollLabel->setBuddy(filmRollScope_);
        auto* rollButton = new QPushButton(tr("Manage Rolls"), photoFilters_);
        auto* rollMenu = new QMenu(rollButton);
        rollButton->setMenu(rollMenu);
        rollRow->addWidget(rollLabel);
        rollRow->addWidget(filmRollScope_, 1);
        rollRow->addWidget(rollButton);
        const std::array rollLabels{tr("New Film Roll…"), tr("Edit Roll Information…"), tr("Delete Film Roll…"),
            tr("Assign or Move Selected Photos…"), tr("Remove Selected Photos from Roll"),
            tr("Edit Frame Number…"), tr("Number Selected Frames…")};
        const std::array<const char*, 7> rollNames{"createFilmRoll","editFilmRoll","deleteFilmRoll","assignFilmRoll",
            "removeFilmRollPhotos","editFilmFrame","numberSelectedFrames"};
        for (std::size_t i = 0; i < filmRollActions_.size(); ++i) {
            auto* action = rollMenu->addAction(rollLabels[i]);
            action->setObjectName(QString::fromLatin1(rollNames[i]));
            filmRollActions_[i] = action;
            connect(action, &QAction::triggered, this, [this, i] { manageFilmRoll(static_cast<RollAction>(i)); });
        }
        connect(filmRollScope_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
            if (!library_ || catalogBusy() || showingImported_ || index < 0) return;
            auto filter = photoFilter_;
            filter.collection.reset();
            filter.roll = index > 0 ? std::optional{filmRolls_.at(static_cast<std::size_t>(index - 1)).id} : std::nullopt;
            try { reloadPhotoScope(std::move(filter)); }
            catch (const std::exception& error) { statusBar()->showMessage(QString::fromUtf8(error.what()), 7000); }
            syncCollectionSelector();
        });
        syncCollectionSelector();
        auto* filters = new QHBoxLayout;
        filterLayout->addLayout(filters);
        filters->addWidget(new QLabel { tr("Filter"), photoFilters_ });
        filters->addWidget(filterRating_);
        filters->addWidget(filterPickState_);
        filters->addWidget(filterFavourites_);
        metadataFilterToggle_ = new QPushButton(tr("Metadata filters"), photoFilters_);
        metadataFilterToggle_->setObjectName(QStringLiteral("toggleMetadataFilters"));
        metadataFilterToggle_->setCheckable(true);
        filters->addWidget(metadataFilterToggle_);
        filters->addStretch();
        descriptiveSearch_ = new QLineEdit(photoFilters_);
        descriptiveSearch_->setObjectName(QStringLiteral("descriptiveMetadataSearch"));
        descriptiveSearch_->setAccessibleName(tr("Search descriptive metadata"));
        descriptiveSearch_->setPlaceholderText(tr("Search title, caption, creator, copyright"));
        descriptiveSearch_->setClearButtonEnabled(true);
        auto* search = new QPushButton(tr("Search"), photoFilters_);
        filters->addWidget(descriptiveSearch_, 1);
        filters->addWidget(search);
        connect(
            descriptiveSearch_, &QLineEdit::returnPressed, this, &MainWindow::applyPhotoFilters);
        connect(search, &QPushButton::clicked, this, &MainWindow::applyPhotoFilters);
        connect(descriptiveSearch_, &QLineEdit::textEdited, this, [this](const QString& value) {
            if (value.isEmpty())
                applyPhotoFilters();
        });
        metadataFilters_ = new QWidget(photoFilters_);
        auto* metadataLayout = new QGridLayout(metadataFilters_);
        metadataLayout->setContentsMargins(0, 0, 0, 0);
        const std::array<QString, 5> labels { tr("Camera make"), tr("Camera model"),
            tr("Flat keyword"), tr("From (YYYY-MM-DD)"), tr("Through (YYYY-MM-DD)") };
        const std::array<const char*, 5> names { "metadataMake", "metadataModel", "metadataKeyword",
            "metadataFrom", "metadataThrough" };
        for (std::size_t i = 0; i < metadataInputs_.size(); ++i) {
            auto* input = new QLineEdit(metadataFilters_);
            input->setObjectName(QString::fromLatin1(names[i]));
            if (i < 3) {
                auto* completion = new QCompleter(input);
                completion->setCaseSensitivity(Qt::CaseInsensitive);
                completion->setModel(new QStringListModel(completion));
                input->setCompleter(completion);
            }
            auto* label = new QLabel(labels[i], metadataFilters_);
            label->setBuddy(input);
            const int column = static_cast<int>(i);
            metadataLayout->addWidget(label, 0, column);
            metadataLayout->addWidget(input, 1, column);
            metadataInputs_[i] = input;
            connect(input, &QLineEdit::returnPressed, this, &MainWindow::applyPhotoFilters);
        }
        auto* apply = new QPushButton(tr("Apply"), metadataFilters_);
        apply->setObjectName(QStringLiteral("applyMetadataFilters"));
        auto* clear = new QPushButton(tr("Clear"), metadataFilters_);
        metadataLayout->addWidget(apply, 2, 0);
        metadataLayout->addWidget(clear, 2, 1);
        connect(apply, &QPushButton::clicked, this, &MainWindow::applyPhotoFilters);
        connect(clear, &QPushButton::clicked, this, [this] {
            for (auto* input : metadataInputs_)
                input->clear();
            applyPhotoFilters();
        });
        connect(metadataFilterToggle_, &QPushButton::toggled, this, [this](bool visible) {
            if (visible)
                refreshMetadataFacetOptions();
            metadataFilters_->setVisible(visible);
        });
        metadataFilters_->hide();
        filterLayout->addWidget(metadataFilters_);
        browser.insertWidget(1, photoFilters_);

        auto* culling = new QHBoxLayout { cullingControls_ };
        culling->setContentsMargins(0, 0, 0, 0);
        culling->addWidget(photoRating_);
        culling->addWidget(photoPickState_);
        culling->addWidget(photoFavourite_);
        culling->addStretch();
        details.insertWidget(2, cullingControls_);

        const auto changed = QOverload<int>::of(&QComboBox::currentIndexChanged);
        connect(filterRating_, changed, this, &MainWindow::applyPhotoFilters);
        connect(filterPickState_, changed, this, &MainWindow::applyPhotoFilters);
        connect(filterFavourites_, &QCheckBox::toggled, this, &MainWindow::applyPhotoFilters);
        connect(photoRating_, changed, this,
            [this](int rating) { changePhotoCulling({ rating, { }, { } }); });
        connect(photoPickState_, changed, this,
            [this](int state) { changePhotoCulling({ { }, { }, static_cast<PickState>(state) }); });
        connect(photoFavourite_, &QCheckBox::toggled, this,
            [this](bool favourite) { changePhotoCulling({ { }, favourite, { } }); });

        cullingMenu_ = menuBar()->addMenu(tr("&Photo"));
        const auto addCommand = [&](const QString& text, int key, auto command) {
            auto* action = cullingMenu_->addAction(text);
            action->setShortcut(QKeySequence { key });
            action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
            action->setAutoRepeat(false);
            photoList_->addAction(action);
            connect(action, &QAction::triggered, this, command);
        };
        for (int rating = 0; rating < ratings.size(); ++rating) {
            addCommand(ratings[rating], Qt::Key_0 + rating,
                [this, rating] { changePhotoCulling({ rating, { }, { } }); });
        }
        cullingMenu_->addSeparator();
        addCommand(tr("Toggle Favourite"), Qt::Key_F, [this] { photoFavourite_->click(); });
        addCommand(
            tr("Pick"), Qt::Key_P, [this] { changePhotoCulling({ { }, { }, PickState::Picked }); });
        addCommand(tr("Reject"), Qt::Key_X,
            [this] { changePhotoCulling({ { }, { }, PickState::Rejected }); });
        addCommand(tr("Clear Flag"), Qt::Key_U,
            [this] { changePhotoCulling({ { }, { }, PickState::None }); });
    }

    void MainWindow::updateCullingControls()
    {
        const auto* selected = photoModel_->photoAt(photoList_->currentIndex());
        const bool enabled = selected && library_ && !catalogBusy();
        cullingControls_->setVisible(selected != nullptr);
        cullingControls_->setEnabled(enabled);
        cullingMenu_->setEnabled(enabled);
        if (selected) {
            const QSignalBlocker rating { photoRating_ };
            const QSignalBlocker favourite { photoFavourite_ };
            const QSignalBlocker pick { photoPickState_ };
            photoRating_->setCurrentIndex(selected->photo.rating());
            photoFavourite_->setChecked(selected->photo.favourite());
            photoPickState_->setCurrentIndex(static_cast<int>(selected->photo.pickState()));
        }
    }

    void MainWindow::changePhotoCulling(const PhotoCullingChange& change)
    {
        const auto index = photoList_->currentIndex();
        const auto* selected = photoModel_->photoAt(index);
        if (!library_ || !selected || catalogBusy()) {
            return;
        }
        try {
            const auto updated = library_->updatePhotoCulling(selected->photo.id(), change);
            if (showingImported_ || photoFilter_.matchesCulling(updated)) {
                photoModel_->updateCulling(index, updated);
            }
            else {
                const auto row = index.row();
                photoModel_->removePhoto(index);
                if (photoModel_->rowCount() == 0 && morePhotos_) {
                    loadMorePhotos();
                }
                const auto next = photoModel_->index(std::min(row, photoModel_->rowCount() - 1), 0);
                if (next == photoList_->currentIndex()) {
                    showPhotoDetails(next);
                }
                else {
                    photoList_->setCurrentIndex(next);
                }
                updatePageControls();
            }
            if (!showingImported_ && photoFilter_.metadata.active()) {
                metadataCounts_ = library_->metadataFilterCounts(photoFilter_);
                updatePageControls();
            }
        }
        catch (const std::exception& error) {
            statusBar()->showMessage(
                tr("Could not save photo changes. %1").arg(QString::fromUtf8(error.what())), 7000);
        }
        updateCullingControls();
    }

    void MainWindow::refreshMetadataFacetOptions()
    {
        constexpr std::array fields { MetadataField::CameraMake, MetadataField::CameraModel,
            MetadataField::Keyword };
        try {
            for (std::size_t i = 0; i < fields.size(); ++i) {
                auto* model
                    = static_cast<QStringListModel*>(metadataInputs_[i]->completer()->model());
                model->setStringList({ });
            }
            if (!library_ || catalogBusy())
                return;
            for (std::size_t i = 0; i < fields.size(); ++i) {
                QStringList values;
                for (const auto& value :
                    library_->metadataFacetOptions(fields[i], photoFilter_.collection, photoFilter_.roll)) {
                    values.push_back(QString::fromStdString(value));
                }
                auto* model
                    = static_cast<QStringListModel*>(metadataInputs_[i]->completer()->model());
                model->setStringList(values);
            }
        }
        catch (const std::exception& error) {
            statusBar()->showMessage(
                tr("Could not load metadata suggestions. %1").arg(QString::fromUtf8(error.what())),
                7000);
        }
    }

    void MainWindow::syncPhotoFilters()
    {
        const QSignalBlocker rating { filterRating_ };
        const QSignalBlocker favourites { filterFavourites_ };
        const QSignalBlocker pick { filterPickState_ };
        const QSignalBlocker sort { librarySort_ };
        librarySort_->setCurrentIndex(static_cast<int>(photoFilter_.order));
        filterRating_->setCurrentIndex(photoFilter_.rating ? *photoFilter_.rating + 1 : 0);
        filterFavourites_->setChecked(photoFilter_.favouritesOnly);
        filterPickState_->setCurrentIndex(
            photoFilter_.pickState ? static_cast<int>(*photoFilter_.pickState) + 1 : 0);
        const auto& metadata = photoFilter_.metadata;
        const std::array values { &metadata.cameraMake, &metadata.cameraModel,
            &metadata.flatKeyword, &metadata.fromDate, &metadata.throughDate };
        for (std::size_t i = 0; i < values.size(); ++i)
            metadataInputs_[i]->setText(QString::fromStdString(*values[i]));
        descriptiveSearch_->setText(QString::fromStdString(metadata.descriptive.query()));
    }

    std::vector<PhotoId> MainWindow::selectedPhotoIds() const
    {
        std::vector<PhotoId> photos;
        for (const auto& index : photoList_->selectionModel()->selectedIndexes()) {
            if (const auto* summary = photoModel_->photoAt(index))
                photos.push_back(summary->photo.id());
        }
        return photos;
    }

    void MainWindow::syncCollectionSelector()
    {
        const QSignalBlocker blocker(collectionScope_);
        collectionScope_->clear();
        collectionScope_->addItem(tr("All Photos"));
        int active = 0;
        for (const auto& collection : collections_) {
            if (photoFilter_.collection == collection.id)
                active = collectionScope_->count();
            collectionScope_->addItem(QString::fromStdString(collection.name.display));
        }
        collectionScope_->setCurrentIndex(active);
        syncFilmRollSelector();
        updateCollectionActions();
    }

    void MainWindow::updateCollectionActions()
    {
        const bool enabled = library_ && !catalogBusy() && !showingImported_;
        const bool manual = enabled && photoFilter_.collection.has_value();
        const bool selected = enabled && photoList_->selectionModel()->hasSelection();
        collectionActions_[0]->setEnabled(enabled);
        collectionActions_[1]->setEnabled(manual);
        collectionActions_[2]->setEnabled(manual);
        collectionActions_[3]->setEnabled(selected && !collections_.empty());
        collectionActions_[4]->setEnabled(manual && selected);
        if (filmRollActions_[0]) {
            filmRollScope_->setEnabled(enabled);
            const bool roll = enabled && photoFilter_.roll.has_value();
            filmRollActions_[0]->setEnabled(enabled);
            filmRollActions_[1]->setEnabled(roll);
            filmRollActions_[2]->setEnabled(roll);
            filmRollActions_[3]->setEnabled(selected && !filmRolls_.empty());
            filmRollActions_[4]->setEnabled(roll && selected);
            const auto count = photoList_->selectionModel()->selectedIndexes().size();
            filmRollActions_[5]->setEnabled(selected && count == 1 && !filmRolls_.empty());
            filmRollActions_[6]->setEnabled(selected && count > 1 && !filmRolls_.empty());
        }
        updateMetadataBatchControls();
    }

    void MainWindow::manageCollection(CollectionAction action)
    {
        if (!library_ || catalogBusy() || showingImported_)
            return;
        const auto active = photoFilter_.collection;
        const auto display = collectionScope_->currentText();
        bool accepted = false;
        try {
            switch (action) {
            case CollectionAction::Create:
            case CollectionAction::Rename: {
                const bool creating = action == CollectionAction::Create;
                if (!creating && !active)
                    return;
                const auto name = QInputDialog::getText(this,
                    creating ? tr("New Collection") : tr("Rename Collection"), tr("Name"),
                    QLineEdit::Normal, creating ? QString { } : display, &accepted);
                if (!accepted)
                    return;
                const auto utf8 = name.toUtf8().toStdString();
                if (creating)
                    (void)library_->createCollection(utf8);
                else if (!library_->renameCollection(*active, utf8))
                    throw std::runtime_error("The collection no longer exists.");
                break;
            }
            case CollectionAction::Delete: {
                if (!active
                    || QMessageBox::question(this, tr("Delete Collection"),
                           tr("Delete collection \"%1\"?\nPhotos will remain in the catalog.")
                               .arg(display),
                           QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
                        != QMessageBox::Yes)
                    return;
                (void)library_->deleteCollection(*active);
                auto filter = photoFilter_;
                filter.collection.reset();
                reloadPhotoScope(std::move(filter));
                break;
            }
            case CollectionAction::Add: {
                const auto photos = selectedPhotoIds();
                if (photos.empty() || collections_.empty())
                    return;
                QStringList names;
                for (const auto& collection : collections_)
                    names.push_back(QString::fromStdString(collection.name.display));
                const auto name
                    = QInputDialog::getItem(this, tr("Add Selected Photos"), tr("Collection"),
                        names, std::max(0, collectionScope_->currentIndex() - 1), false, &accepted);
                if (accepted) {
                    const auto index = static_cast<std::size_t>(names.indexOf(name));
                    library_->addCollectionPhotos(collections_.at(index).id, photos);
                }
                return;
            }
            case CollectionAction::Remove:
                if (active) {
                    library_->removeCollectionPhotos(*active, selectedPhotoIds());
                    reloadPhotoScope(photoFilter_);
                    if (metadataFilterToggle_->isChecked())
                        refreshMetadataFacetOptions();
                }
                return;
            }
            collections_ = library_->listCollections();
            syncCollectionSelector();
        }
        catch (const std::exception& error) {
            statusBar()->showMessage(
                tr("Could not change collections. %1").arg(QString::fromUtf8(error.what())), 7000);
        }
    }

    void MainWindow::syncFilmRollSelector()
    {
        if (!filmRollScope_) return;
        const QSignalBlocker blocker(filmRollScope_);
        filmRollScope_->clear();
        filmRollScope_->addItem(tr("All Photos / Collections"));
        int active = 0;
        for (const auto& roll : filmRolls_) {
            if (photoFilter_.roll == roll.id) active = filmRollScope_->count();
            filmRollScope_->addItem(filmRollDisplayName(roll, filmRolls_));
        }
        filmRollScope_->setCurrentIndex(active);
        librarySort_->setEnabled(!photoFilter_.roll);
        librarySort_->setToolTip(photoFilter_.roll ? tr("Film rolls use frame-number order.") : QString{});
    }

    void MainWindow::manageFilmRoll(RollAction action)
    {
        if (!library_ || catalogBusy() || showingImported_) return;
        try {
            const auto active = photoFilter_.roll;
            const auto roll = std::find_if(filmRolls_.begin(), filmRolls_.end(),
                [&](const FilmRoll& candidate) { return active == candidate.id; });
            auto selected = photoList_->selectionModel()->selectedIndexes();
            std::sort(selected.begin(), selected.end(), [](const QModelIndex& a, const QModelIndex& b) { return a.row() < b.row(); });
            const auto photos = selectedPhotoIds();
            if (action == RollAction::Create || action == RollAction::Edit) {
                if (action == RollAction::Edit && roll == filmRolls_.end()) return;
                const auto metadata = action == RollAction::Create ? FilmRollMetadata{} : roll->metadata;
                QDialog dialog(this);
                dialog.setObjectName("filmRollMetadataDialog");
                dialog.setWindowTitle(action == RollAction::Create ? tr("New Film Roll") : tr("Edit Film Roll"));
                auto* form = new QFormLayout(&dialog);
                auto* name = new QLineEdit(QString::fromStdString(metadata.name), &dialog);
                name->setObjectName("filmRollName");
                auto* stock = new QLineEdit(QString::fromStdString(metadata.stock), &dialog);
                auto* format = new QLineEdit(QString::fromStdString(metadata.format), &dialog);
                auto* iso = new QSpinBox(&dialog);
                iso->setRange(0, std::numeric_limits<int>::max());
                iso->setSpecialValueText(tr("Unspecified"));
                iso->setValue(metadata.nominalIso.value_or(0));
                auto* notes = new QPlainTextEdit(QString::fromStdString(metadata.notes), &dialog);
                form->addRow(tr("Roll name"), name);
                form->addRow(tr("Film stock"), stock);
                form->addRow(tr("Film format"), format);
                form->addRow(tr("Nominal ISO"), iso);
                form->addRow(tr("Notes"), notes);
                auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
                form->addRow(buttons);
                connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
                connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
                if (dialog.exec() != QDialog::Accepted) return;
                FilmRollMetadata changed{name->text().toUtf8().toStdString(), stock->text().toUtf8().toStdString(),
                    format->text().toUtf8().toStdString(), iso->value() ? std::optional<int>{iso->value()} : std::nullopt,
                    notes->toPlainText().toUtf8().toStdString()};
                if (action == RollAction::Create) (void)library_->createFilmRoll(std::move(changed));
                else if (!library_->updateFilmRoll(roll->id, std::move(changed))) throw std::runtime_error("Film roll no longer exists.");
                filmRolls_ = library_->listFilmRolls();
                syncCollectionSelector();
                return;
            }
            if (action == RollAction::Delete) {
                if (roll == filmRolls_.end()) return;
                if (QMessageBox::question(this, tr("Delete Film Roll"),
                    tr("Delete '%1' and its membership? Photos and files will remain in the catalog.")
                        .arg(QString::fromStdString(roll->metadata.name)), QMessageBox::Yes | QMessageBox::Cancel,
                    QMessageBox::Cancel) != QMessageBox::Yes) return;
                (void)library_->deleteFilmRoll(roll->id);
                filmRolls_ = library_->listFilmRolls();
                auto filter = photoFilter_;
                filter.roll.reset();
                reloadPhotoScope(std::move(filter));
                syncCollectionSelector();
                return;
            }
            if (photos.empty()) return;
            if (action == RollAction::Assign) {
                if (filmRolls_.empty()) return;
                QStringList labels;
                for (const auto& item : filmRolls_)
                    labels << filmRollDisplayName(item, filmRolls_);
                bool accepted = false;
                const auto choice = QInputDialog::getItem(this, tr("Assign or Move Selected Photos"), tr("Film roll"),
                    labels, std::max(0, filmRollScope_->currentIndex() - 1), false, &accepted);
                if (!accepted) return;
                const auto target = filmRolls_.at(static_cast<std::size_t>(labels.indexOf(choice))).id;
                bool moving = false;
                for (const auto& photo : photos) {
                    const auto member = library_->filmRollMember(photo);
                    moving = moving || (member && member->roll != target);
                }
                if (moving && QMessageBox::question(this, tr("Move Photos Between Rolls"),
                    tr("Move selected photos that belong to other rolls? Their previous frame numbers will be cleared."),
                    QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes) return;
                library_->assignFilmRoll(target, photos, moving);
            } else if (action == RollAction::Remove) {
                if (!active) return;
                library_->removeFilmRollPhotos(*active, photos);
            } else {
                const bool sequential = action == RollAction::Sequential;
                if ((!sequential && selected.size() != 1) || (sequential && selected.size() < 2)) return;
                std::vector<FilmRollMember> members;
                QStringList selectedLabels;
                for (const auto& index : selected) {
                    const auto* photo = photoModel_->photoAt(index);
                    if (!photo) throw std::runtime_error("Selected photo is unavailable.");
                    const auto member = library_->filmRollMember(photo->photo.id());
                    if (!member || (!members.empty() && members.front().roll != member->roll))
                        throw std::invalid_argument("Select photos belonging to the same film roll.");
                    members.push_back(*member);
                    selectedLabels << photoModel_->data(index, Qt::DisplayRole).toString();
                }
                const auto target = members.front().roll;
                const int maximum = std::numeric_limits<int>::max() - (sequential ? selected.size() - 1 : 0);
                bool accepted = false;
                const int start = QInputDialog::getInt(this, sequential ? tr("Number Selected Frames") : tr("Edit Frame Number"),
                    sequential ? tr("Starting frame") : tr("Frame number (-1 clears)"),
                    sequential ? 1 : members.front().frame.value_or(-1), sequential ? 0 : -1, maximum, 1, &accepted);
                if (!accepted) return;
                std::vector<FrameAssignment> assignments;
                std::set<std::string> selectedIds;
                std::set<int> proposed;
                QStringList preview;
                bool replacing = false;
                for (int i = 0; i < selected.size(); ++i) {
                    const auto& member = members.at(static_cast<std::size_t>(i));
                    const auto number = start < 0 ? std::nullopt : std::optional<int>{start + (sequential ? i : 0)};
                    assignments.push_back({member.photo, member.frame, number});
                    selectedIds.insert(member.photo.toString());
                    if (number) proposed.insert(*number);
                    replacing = replacing || (member.frame && member.frame != number);
                    preview << tr("%1: %2 → %3")
                        .arg(selectedLabels[i])
                        .arg(member.frame ? QString::number(*member.frame) : tr("Unnumbered"))
                        .arg(number ? QString::number(*number) : tr("Unnumbered"));
                }
                for (const auto& member : library_->filmRollMembers(target))
                    if (member.frame && proposed.count(*member.frame) && !selectedIds.count(member.photo.toString()))
                        throw std::invalid_argument("An unselected member already has a proposed frame number.");
                QDialog confirmation(this);
                confirmation.setObjectName("filmFrameAssignmentPreview");
                confirmation.setWindowTitle(tr("Confirm Frame Assignments"));
                auto* layout = new QVBoxLayout(&confirmation);
                layout->addWidget(new QLabel(replacing ? tr("Confirm replacing existing frame numbers on the selected photos.")
                    : tr("Confirm these frame assignments in Library display order."), &confirmation));
                auto* listing = new QPlainTextEdit(preview.join('\n'), &confirmation);
                listing->setReadOnly(true);
                layout->addWidget(listing);
                auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &confirmation);
                layout->addWidget(buttons);
                connect(buttons, &QDialogButtonBox::accepted, &confirmation, &QDialog::accept);
                connect(buttons, &QDialogButtonBox::rejected, &confirmation, &QDialog::reject);
                if (confirmation.exec() != QDialog::Accepted) return;
                library_->setFilmRollFrames(target, assignments);
            }
            reloadPhotoScope(photoFilter_);
        } catch (const std::exception& error) {
            statusBar()->showMessage(tr("Could not change film rolls. %1").arg(QString::fromUtf8(error.what())), 7000);
        }
    }

    void MainWindow::applyPhotoFilters()
    {
        if (!library_ || catalogBusy() || showingImported_) {
            syncPhotoFilters();
            return;
        }
        CatalogPhotoFilter filter;
        filter.collection = photoFilter_.collection;
        filter.roll = photoFilter_.roll;
        filter.order = photoFilter_.order;
        if (filterRating_->currentIndex() > 0) {
            filter.rating = filterRating_->currentIndex() - 1;
        }
        filter.favouritesOnly = filterFavourites_->isChecked();
        if (filterPickState_->currentIndex() > 0) {
            filter.pickState = static_cast<PickState>(filterPickState_->currentIndex() - 1);
        }
        const auto input = [&](std::size_t index) {
            return metadataInputs_[index]->text().toUtf8().toStdString();
        };
        try {
            filter.metadata = { input(0), input(1), input(2), input(3), input(4),
                DescriptiveSearch(descriptiveSearch_->text().toUtf8().toStdString()) };
            reloadPhotoScope(std::move(filter));
        }
        catch (const std::exception& error) {
            syncPhotoFilters();
            statusBar()->showMessage(
                tr("Could not filter photos. %1").arg(QString::fromUtf8(error.what())), 7000);
        }
    }

    void MainWindow::reloadPhotoScope(CatalogPhotoFilter filter)
    {
        const auto* selected = photoModel_->photoAt(photoList_->currentIndex());
        std::optional<PhotoId> preferred;
        auto limit = pageSize;
        if (selected && filter.matchesCulling(selected->photo)) {
            preferred = selected->photo.id();
            // Keep the matching prefix so a surviving selection stays visible without a gap.
            limit = std::max(limit, library_->countPhotosThrough(*preferred, filter));
        }
        auto photos = library_->listPhotos(limit + 1, std::nullopt, filter);
        const auto counts = filter.metadata.active() ? library_->metadataFilterCounts(filter)
                                                     : MetadataFilterCounts { };
        const auto members
            = filter.roll ? static_cast<std::int64_t>(library_->filmRollMembers(*filter.roll).size())
                : filter.collection ? library_->collectionPhotoCount(*filter.collection) : 0;
        const bool scopeChanged = filter.collection != photoFilter_.collection || filter.roll != photoFilter_.roll;
        photoFilter_ = std::move(filter);
        metadataCounts_ = counts;
        collectionMembers_ = members;
        const QScopedValueRollback<bool> noDiscovery(suppressMetadataDiscovery_, true);
        showCatalogPage(std::move(photos), limit, preferred, true);
        updatePageControls();
        if (scopeChanged && metadataFilterToggle_->isChecked())
            refreshMetadataFacetOptions();
    }

    void MainWindow::showAllPhotos()
    {
        if (!library_ || catalogBusy() || !showingImported_) {
            return;
        }
        try {
            if (photoFilter_.metadata.active())
                metadataCounts_ = library_->metadataFilterCounts(photoFilter_);
            if (photoFilter_.collection)
                collectionMembers_ = library_->collectionPhotoCount(*photoFilter_.collection);
            if (photoFilter_.roll)
                collectionMembers_ = static_cast<std::int64_t>(library_->filmRollMembers(*photoFilter_.roll).size());
            showCatalogPage(library_->listPhotos(pageSize + 1, std::nullopt, photoFilter_));
            updatePageControls();
        }
        catch (const std::exception& error) {
            browserMessage_->setText(
                tr("Could not load catalog photos. %1").arg(QString::fromUtf8(error.what())));
            browserMessage_->show();
        }
    }

    void MainWindow::showCatalogPage(std::vector<CatalogPhotoSummary> photos, std::uint32_t limit,
        const std::optional<PhotoId>& preferred, bool preserveDetails)
    {
        showingImported_ = false;
        thumbnailDelegate_->setEditedEnabled(true);
        morePhotos_ = photos.size() > limit;
        if (morePhotos_) {
            photos.pop_back();
        }
        if (preserveDetails && preferred) {
            const auto match = std::find_if(photos.begin(), photos.end(),
                [&](const auto& summary) { return summary.photo.id() == *preferred; });
            if (match != photos.end()) {
                const auto row = static_cast<int>(std::distance(photos.begin(), match));
                std::set<std::string> selected;
                for (const auto& id : selectedPhotoIds())
                    selected.insert(id.toString());
                auto* selection = photoList_->selectionModel();
                const QSignalBlocker blocker(selection);
                photoModel_->replace(photos);
                const auto index = photoModel_->index(row, 0);
                QItemSelection visible;
                for (std::size_t i = 0; i < photos.size(); ++i) {
                    if (selected.count(photos[i].photo.id().toString())
                        || i == static_cast<std::size_t>(row)) {
                        const auto selectedIndex = photoModel_->index(static_cast<int>(i), 0);
                        visible.select(selectedIndex, selectedIndex);
                    }
                }
                selection->select(visible, QItemSelectionModel::ClearAndSelect);
                selection->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
                photoList_->scrollTo(index);
                return;
            }
        }
        photoModel_->replace(photos);
        selectFirstPhoto(preferred);
    }

    void MainWindow::selectFirstPhoto(const std::optional<PhotoId>& preferred)
    {
        showPhotoDetails({ });
        if (preferred) {
            for (int row = 0; row < photoModel_->rowCount(); ++row) {
                const auto index = photoModel_->index(row, 0);
                if (photoModel_->photoAt(index)->photo.id() == *preferred) {
                    photoList_->setCurrentIndex(index);
                    photoList_->scrollTo(index);
                    return;
                }
            }
        }
        photoList_->setCurrentIndex(photoModel_->index(0, 0));
    }

    void MainWindow::startMetadataBatch()
    {
        if (!library_ || catalogBusy() || showingImported_ || metadataBatchWorker_)
            return;
        auto selected = metadataBatchSelection(selectedPhotoIds());
        if (selected.empty())
            return;
        auto state = std::make_shared<MetadataBatchUiState>();
        state->total = selected.size();
        metadataBatch_ = state;
        metadataBatchWorker_ = QThread::create(
            [state, catalog = library_->catalogPath(), selected = std::move(selected)]() mutable {
                try {
                    if (state->stop.load()) {
                        state->result.selected = state->total;
                        state->result.cancelled = true;
                        return;
                    }
                    auto session = LibrarySession::open(catalog, false);
                    state->result = discoverSelectedMetadata(*session, std::move(selected),
                        [state] { return state->stop.load(); },
                        [state](std::size_t count) { state->processed.store(count); });
                }
                catch (const std::exception& error) {
                    state->result.selected = state->total;
                    state->result.fatalError = error.what();
                }
            });
        metadataBatchWorker_->setParent(this);
        connect(metadataBatchWorker_, &QThread::finished, this, &MainWindow::finishMetadataBatch);
        metadataBatchWaiting_ = true;
        assetMetadata_->pauseDiscovery(true);
        metadataProgressTimer_->start();
        updateImportControls();
        startPendingMetadataBatch();
    }

    void MainWindow::startPendingMetadataBatch()
    {
        if (metadataBatchWaiting_ && !assetMetadata_->discoveryRunning()) {
            metadataBatchWaiting_ = false;
            metadataBatchWorker_->start();
        }
    }

    void MainWindow::cancelMetadataBatch()
    {
        if (metadataBatchWorker_) {
            metadataBatch_->stop.store(true);
            updateMetadataBatchControls();
        }
    }

    void MainWindow::updateMetadataBatchControls()
    {
        const bool running = metadataBatchWorker_ != nullptr;
        discoverSelectedMetadata_->setEnabled(library_ && !catalogBusy() && !showingImported_
            && !running && photoList_->selectionModel()->hasSelection());
        cancelMetadata_->setVisible(running);
        metadataBatchDetails_->setVisible(!running && metadataBatch_
            && (!metadataBatch_->result.diagnostics.empty() || !metadataBatch_->result.fatalError.empty()));
        if (running) {
            const bool stopping = metadataBatch_->stop.load();
            const auto done = metadataBatch_->processed.load();
            cancelMetadata_->setEnabled(!stopping);
            metadataBatchStatus_->setText((stopping
                    ? tr("Stopping metadata discovery. %1 of %2 processed, %3 remaining.")
                    : tr("Discovering metadata. %1 of %2 processed, %3 remaining."))
                .arg(static_cast<qulonglong>(done))
                .arg(static_cast<qulonglong>(metadataBatch_->total))
                .arg(static_cast<qulonglong>(metadataBatch_->total - done)));
            metadataBatchStatus_->show();
        }
    }

    void MainWindow::finishMetadataBatch()
    {
        metadataBatchWorker_->wait();
        metadataBatchWorker_->deleteLater();
        metadataBatchWorker_ = nullptr;
        metadataProgressTimer_->stop();
        assetMetadata_->pauseDiscovery(false);
        const auto& result = metadataBatch_->result;
        const auto heading = !result.fatalError.empty() ? tr("Metadata discovery stopped.")
            : result.cancelled ? tr("Metadata discovery cancelled.")
                               : tr("Metadata discovery complete.");
        metadataBatchStatus_->setText(heading + QLatin1Char(' ')
            + tr("%1 of %2 processed. %3 current, %4 refreshed, %5 with warnings, %6 failed, %7 remaining.")
                  .arg(static_cast<qulonglong>(result.processed()))
                  .arg(static_cast<qulonglong>(result.selected))
                  .arg(static_cast<qulonglong>(result.current))
                  .arg(static_cast<qulonglong>(result.refreshed))
                  .arg(static_cast<qulonglong>(result.partial))
                  .arg(static_cast<qulonglong>(result.failed))
                  .arg(static_cast<qulonglong>(result.remaining())));
        metadataRefreshPending_ = true;
        updateImportControls();
        closeIfReady();
    }

    void MainWindow::refreshAfterMetadataBatch()
    {
        metadataRefreshPending_ = false;
        try {
            const QScopedValueRollback<bool> noDiscovery(suppressMetadataDiscovery_, true);
            const auto selected = editVariant_;
            reloadPhotoScope(photoFilter_);
            if (editVariant_ == selected)
                refreshAssetMetadata();
            if (metadataFilterToggle_->isChecked())
                refreshMetadataFacetOptions();
        }
        catch (const std::exception& error) {
            statusBar()->showMessage(tr("Could not refresh Library metadata. %1")
                .arg(QString::fromUtf8(error.what())), 7000);
        }
    }

    void MainWindow::showMetadataBatchDetails()
    {
        if (metadataBatchWorker_ || !metadataBatch_)
            return;
        const auto& result = metadataBatch_->result;
        QStringList details;
        if (!result.fatalError.empty()) {
            if (result.fatalPhoto)
                details << tr("Catalog failure at Photo %1.").arg(QString::fromStdString(result.fatalPhoto->toString()));
            details << QString::fromUtf8(result.fatalError.c_str());
        }
        const std::array issues { tr("Photo was deleted"), tr("Unsupported metadata source"),
            tr("Source unavailable"), tr("Malformed embedded metadata"), tr("Sidecar unavailable"),
            tr("Malformed sidecar"), tr("Ambiguous sidecar association"), tr("Source or catalog revision changed") };
        for (const auto& diagnostic : result.diagnostics) {
            auto line = tr("%1 (Photo %2)").arg(issues[static_cast<std::size_t>(diagnostic.issue)],
                QString::fromStdString(diagnostic.photo.toString()));
            if (!diagnostic.path.empty())
                line += QLatin1Char('\n') + displayPath(diagnostic.path);
            details << line;
        }
        QMessageBox message(this);
        message.setWindowTitle(tr("Metadata discovery details"));
        message.setText(tr("%1 snapshots reused.").arg(static_cast<qulonglong>(result.snapshotsReused)));
        message.setTextFormat(Qt::PlainText);
        message.setDetailedText(details.join(QStringLiteral("\n")));
        message.exec();
    }

    void MainWindow::updateImportControls()
    {
        const bool importing = importWorker_ != nullptr;
        const bool busy = catalogBusy();
        const bool canChangeCatalog = !busy && !metadataBatchWorker_;
        newCatalogAction_->setEnabled(canChangeCatalog);
        openCatalogAction_->setEnabled(canChangeCatalog);
        closeCatalogAction_->setEnabled(library_ && canChangeCatalog);
        previewImportAction_->setEnabled(library_ && canChangeCatalog);
        reviewImportAction_->setEnabled(pendingImport_.has_value() && canChangeCatalog);
        reviewRecoveryAction_->setEnabled(library_ && canChangeCatalog);
        recoveryNotice_->setEnabled(library_ && canChangeCatalog);
        gridViewButton_->setEnabled(library_ && !busy);
        photoFilters_->setEnabled(library_ && !busy);
        photoList_->setEnabled(!busy);
        assetList_->setEnabled(!busy);
        showAllPhotos_->setEnabled(!busy);
        loadMore_->setEnabled(morePhotos_ && !showingImported_ && !busy);
        importProgress_->setVisible(importing);
        cancelImport_->setVisible(importing);
        updateRelinkControl();
        updateCullingControls();
        updateEditControls();
        updateCollectionActions();
        if (metadataRefreshPending_ && !busy && library_)
            refreshAfterMetadataBatch();
    }

    void MainWindow::refreshCatalogState()
    {
        const auto path = catalogPath();
        const auto name = QFileInfo(path).fileName();
        updateImportControls();
        landingActions_->setVisible(!library_);
        browser_->setVisible(static_cast<bool>(library_));
        refreshRecoveryNotice();
        heading_->setText(library_ ? name : tr("Open a catalog"));
        pathLabel_->setText(path);
        pathLabel_->setVisible(static_cast<bool>(library_));
        setWindowTitle(library_ ? tr("%1 - Afterimage").arg(name) : tr("Afterimage"));
        updatePageControls();
    }

    void MainWindow::updatePageControls()
    {
        const bool empty = photoModel_->rowCount() == 0;
        browserMessage_->setText(showingImported_ ? tr("Showing photos from this import.")
                : empty && photoFilter_.active()  ? tr("No photos match the filters.")
                : empty                           ? tr("This catalog has no photos.")
                                                  : QString { });
        browserMessage_->setVisible(empty || showingImported_);
        if (!showingImported_ && photoFilter_.metadata.active()) {
            auto message = tr("Matching photos: %1").arg(metadataCounts_.matched);
            if (metadataCounts_.unknown != 0) {
                message += tr(". Metadata could not be evaluated for %1 photos "
                              "(%2 unavailable, %3 malformed).")
                               .arg(metadataCounts_.unknown)
                               .arg(metadataCounts_.unavailable)
                               .arg(metadataCounts_.malformed);
            }
            browserMessage_->setText(message);
            browserMessage_->show();
        }
        else if (!showingImported_ && photoFilter_.roll) {
            browserMessage_->setText(collectionMembers_ == 0 ? tr("This film roll is empty.")
                    : empty ? tr("No roll members match the filters.") : tr("Roll members: %1").arg(collectionMembers_));
            browserMessage_->show();
        }
        else if (!showingImported_ && photoFilter_.collection) {
            browserMessage_->setText(collectionMembers_ == 0 ? tr("This collection is empty.")
                    : empty ? tr("No collection members match the filters.")
                            : tr("Collection members: %1").arg(collectionMembers_));
            browserMessage_->show();
        }
        showAllPhotos_->setVisible(showingImported_);
        showAllPhotos_->setText(
            photoFilter_.active() ? tr("Back to Filtered Catalog") : tr("Show all photos"));
        photoFilters_->setVisible(!showingImported_);
        loadMore_->setEnabled(morePhotos_ && !showingImported_ && !catalogBusy());
        updateCollectionActions();
    }

    void MainWindow::loadMorePhotos()
    {
        if (!library_ || !morePhotos_ || showingImported_ || catalogBusy()) {
            return;
        }
        try {
            const auto* last
                = photoModel_->photoAt(photoModel_->index(photoModel_->rowCount() - 1, 0));
            auto photos = library_->listPhotos(
                pageSize + 1, last ? std::optional { last->cursor() } : std::nullopt, photoFilter_);
            const bool hasMore = photos.size() > pageSize;
            if (hasMore) {
                photos.pop_back();
            }
            photoModel_->append(photos);
            morePhotos_ = hasMore;
            updatePageControls();
        }
        catch (const std::exception& error) {
            browserMessage_->setText(
                tr("Could not load more photos. %1").arg(QString::fromUtf8(error.what())));
            browserMessage_->show();
        }
    }

    void MainWindow::showPhotoDetails(const QModelIndex& selected)
    {
        if (importWorker_ || relinkWorker_ || editSaveWorker_ || batchExportCancel_) {
            return;
        }
        previewLoader_->clear();
        clearCropDraft();
        clearStraighteningDraft();
        clearTonalDraft();
        const auto preferred = editVariant_;
        refreshAfterSave_ = false;
        selectedRecipe_.reset();
        editVariant_.reset();
        preview_.reset();
        const QSignalBlocker variantsBlocked { variantSelector_ };
        variantSelector_->clear();
        photoPreview_->showPreview({ }, tr("Select a photo to preview."));
        photoHistogram_->showHistogram({});
        rawMetadata_->clear();
        rawMetadata_->hide();
        displayedAssets_.clear();
        assetList_->clear();
        refreshAssetMetadata();
        updateRelinkControl();
        updateCullingControls();
        updateEditControls();
        const auto* summary = photoModel_->photoAt(selected);
        if (!library_ || !summary) {
            detailsMessage_->setText(tr("Select a photo to view its assets."));
            detailsMessage_->show();
            return;
        }

        try {
            displayedAssets_ = library_->assetsForPhoto(summary->photo.id());
            const auto variants = library_->variantsForPhoto(summary->photo.id());
            int active = 0;
            for (const auto& variant : variants) {
                if (preferred == variant.key) {
                    active = variantSelector_->count();
                }
                variantSelector_->addItem(variant.isDefault() ? tr("Default")
                    : tr("Copy %1").arg(static_cast<qlonglong>(variant.copyNumber)),
                    QString::fromStdString(variant.key.id.toString()));
            }
            bool hasPrimary = false;
            for (const auto& asset : displayedAssets_) {
                const auto primary = asset.role() == AssetRole::Primary;
                hasPrimary = hasPrimary || primary;
                const auto path = displayPath(asset.path());
                auto* row = new QTreeWidgetItem { assetList_,
                    { primary ? tr("Primary") : tr("Companion"), tr("Checking..."), path } };
                row->setToolTip(2, path);
            }
            detailsMessage_->setText(tr("No primary asset is recorded for this photo."));
            detailsMessage_->setVisible(!hasPrimary);
            refreshAssetMetadata();
            variantSelector_->setCurrentIndex(active);
            beginVariantPreview(variants[static_cast<std::size_t>(active)]);
        }
        catch (const std::exception& error) {
            selectedRecipe_.reset();
            editVariant_.reset();
            variantSelector_->clear();
            updateEditControls();
            displayedAssets_.clear();
            assetList_->clear();
            refreshAssetMetadata();
            detailsMessage_->setText(
                tr("Could not load photo details. %1").arg(QString::fromUtf8(error.what())));
            detailsMessage_->show();
            photoPreview_->showPreview({ }, tr("Could not load preview."));
        }
    }

    void MainWindow::refreshAssetMetadata()
    {
        const auto show = [&](const Asset& asset, bool resolvePhoto = false,
                              std::optional<Asset> companion = {}) {
            const bool discover = !metadataBatchWorker_ && !suppressMetadataDiscovery_
                && !photoFilter_.metadata.active();
            const auto type = classifyPhotoFile(asset.path());
            std::optional<DiscoveredMetadata> cached;
            if (!discover && (type == PhotoFileType::Jpeg || type == PhotoFileType::Raw)) {
                const auto version = type == PhotoFileType::Raw ? rawMetadataDiscoveryVersion
                                                                : metadataDiscoveryVersion;
                const auto container
                    = type == PhotoFileType::Raw ? MetadataContainer::Raw : MetadataContainer::Jpeg;
                DiscoveredMetadata embedded;
                bool discovered = false;
                if (asset.availability() == AssetAvailability::Missing
                    || library_->isAssetMetadataUnavailable(asset.id())) {
                    embedded.status = MetadataStatus::Unavailable;
                    discovered = true;
                }
                else if (auto snapshot = library_->assetMetadata(asset.id()); snapshot
                    && snapshot->discoveryVersion == version && snapshot->container == container) {
                    embedded = std::move(snapshot->metadata);
                    discovered = true;
                }
                auto details
                    = resolveAssetDetails(*library_, asset, resolvePhoto, std::move(embedded));
                if (discovered || !details.values.empty() || details.lens || details.sidecarStatus)
                    cached = std::move(details);
            }
            assetMetadata_->showAsset(library_->catalogPath(), asset, discover, std::move(cached),
                resolvePhoto, std::move(companion));
        };
        const auto row = assetList_->indexOfTopLevelItem(assetList_->currentItem());
        if (library_ && row >= 0 && static_cast<std::size_t>(row) < displayedAssets_.size()) {
            show(displayedAssets_[static_cast<std::size_t>(row)]);
            return;
        }
        if (library_ && !displayedAssets_.empty()) {
            const auto contributors = library_->metadataContributors(displayedAssets_.front().photoId());
            if (contributors && contributors->sidecarOwner()) {
                show(*contributors->sidecarOwner(), contributors->raw.has_value(),
                    contributors->raw ? contributors->jpeg : std::nullopt);
                return;
            }
        }
        const auto jpeg = std::find_if(
            displayedAssets_.begin(), displayedAssets_.end(), [](const Asset& asset) {
                return classifyPhotoFile(asset.path()) == PhotoFileType::Jpeg;
            });
        if (library_ && jpeg != displayedAssets_.end()) {
            show(*jpeg);
            return;
        }
        assetMetadata_->showAsset({ }, { });
    }

    void MainWindow::beginVariantPreview(const Variant& variant)
    {
        previewLoader_->clear();
        clearCropDraft();
        clearStraighteningDraft();
        clearTonalDraft();
        preview_.reset();
        editVariant_ = variant.key;
        savedRecipe_ = variant.recipe;
        selectedRecipe_ = savedRecipe_;
        selectedInterpretation_ = variant.source;
        selectedVariantIsDefault_ = variant.isDefault();
        photoHistogram_->showHistogram({});
        rawMetadata_->clear();
        rawMetadata_->hide();
        if (displayedAssets_.empty()) {
            photoPreview_->showPreview({}, tr("No JPEG preview is available for this photo."));
        }
        else {
            photoPreview_->showPreview({}, tr("Loading preview..."));
            previewLoader_->request(displayedAssets_, variant);
        }
        updateEditControls();
    }

    void MainWindow::selectVariant()
    {
        if (!editVariant_) {
            return;
        }
        const auto id = VariantId::parse(variantSelector_->currentData().toString().toStdString());
        if (id == editVariant_->id) {
            return;
        }
        if (id && library_ && !catalogBusy()) {
            try {
                const auto variant = library_->variant(*id);
                if (variant.key.photoId == editVariant_->photoId) {
                    beginVariantPreview(variant);
                    return;
                }
            }
            catch (const std::exception& failure) {
                statusBar()->showMessage(tr("Could not load variant. %1")
                                             .arg(QString::fromUtf8(failure.what())), 8000);
            }
        }
        const QSignalBlocker block { variantSelector_ };
        variantSelector_->setCurrentIndex(
            variantSelector_->findData(QString::fromStdString(editVariant_->id.toString())));
    }

    void MainWindow::createVirtualCopy()
    {
        if (!editVariant_ || !library_ || catalogBusy()) {
            return;
        }
        try {
            editVariant_ = library_->createVirtualCopy(editVariant_->id).key;
            showPhotoDetails(photoList_->currentIndex());
        }
        catch (const std::exception& failure) {
            statusBar()->showMessage(tr("Could not create virtual copy. %1")
                                         .arg(QString::fromUtf8(failure.what())), 8000);
        }
    }

    void MainWindow::showPhotoPreview(PhotoPreviewResult result)
    {
        if (!editVariant_ || result.variant != editVariant_
            || result.interpretation != selectedInterpretation_) {
            return;
        }
        if (result.tonalDraft) {
            if (tonalDraftActive_ && preview_ && selectedRecipe_ && result.source == preview_->source) {
                if (result.recipe != tonalRecipe(*selectedRecipe_))
                    tonalTimer_->start();
                else if (!result.image.isNull()) {
                    photoPreview_->showTonalDraft(result);
                    tonalStatus_->setText(tr("Fit draft. Histogram is committed."));
                }
                else tonalStatus_->setText(tr("Draft unavailable. Histogram is committed."));
            }
            return;
        }
        if (result.straightenPreparation) {
            if (!straightenDraftActive_ || !result.complete || !preview_ || !selectedRecipe_)
                return;
            if (!result.canonical || !result.source || !preview_->source || !result.source->matchesFile(*preview_->source)) {
                finishStraightening(false);
                statusBar()->showMessage(tr("Could not prepare the straightening draft."), 8000);
                return;
            }
            straightenBase_ = std::make_unique<PhotoPreviewResult>(std::move(result));
            updateStraighteningDraft();
            updateEditControls();
            return;
        }
        if (result.cropDraft) {
            if (!cropDraftActive_ || !preview_ || !selectedRecipe_ || !result.complete)
                return;
            if (result.image.isNull() || !result.source || !preview_->source
                || !result.source->matchesFile(*preview_->source)) {
                finishCrop(false);
                statusBar()->showMessage(tr("Could not display the full image for cropping."), 8000);
                return;
            }
            photoPreview_->showPreview(result);
            const auto size = result.fullRasterSize();
            const auto rotation = selectedRecipe_->rotation;
            const auto edges = selectedRecipe_->crop ? selectedRecipe_->crop->edges()
                : CropEdges { 0, 0, size.width(), size.height() };
            photoPreview_->showCrop(swapsAxes(rotation) ? size.transposed() : size,
                rotateEdges(edges, size.width(), size.height(), rotation), selectedRecipe_->straightening, swapsAxes(rotation));
            if (!preview_->fullGeometry)
                cropSourcePreview_ = std::make_unique<PhotoPreviewResult>(std::move(result));
            updateEditControls();
            if (cancelCropButton_->hasFocus())
                cropEdgeInputs_.front()->setFocus(Qt::OtherFocusReason);
            return;
        }
        if (result.rawMetadata) {
            const auto& raw = *result.rawMetadata;
            const auto make = QString::fromUtf8(raw.make.c_str()).simplified();
            const auto model = QString::fromUtf8(raw.model.c_str()).simplified();
            const auto camera = model.compare(make, Qt::CaseInsensitive) == 0
                    || model.startsWith(make + QLatin1Char(' '), Qt::CaseInsensitive)
                ? model
                : (make + QLatin1Char(' ') + model).trimmed();
            const auto dimensions = tr("%1 x %2 pixels").arg(raw.width).arg(raw.height);
            rawMetadata_->setText(
                camera.isEmpty() ? dimensions : tr("%1 (%2)").arg(camera, dimensions));
            rawMetadata_->show();
        }
        for (std::size_t index = 0; index < displayedAssets_.size(); ++index) {
            const auto& asset = displayedAssets_[index];
            const auto state
                = index < result.files.size() ? result.files[index] : PreviewFileState::Unavailable;
            QString status;
            if (state == PreviewFileState::Missing
                || asset.availability() == AssetAvailability::Missing) {
                status = tr("Missing or inaccessible");
            }
            else if (state == PreviewFileState::Unavailable) {
                status = tr("Unavailable");
            }
            else if (asset.availability() == AssetAvailability::ModifiedExternally) {
                status = tr("Modified externally");
            }
            else if (asset.availability() == AssetAvailability::Unknown) {
                status = tr("Unknown");
            }
            else {
                status = tr("Available");
            }
            auto* row = assetList_->topLevelItem(static_cast<int>(index));
            row->setText(1, status);
            row->setData(0, Qt::UserRole, state == PreviewFileState::Missing);
        }
        updateRelinkControl();
        preview_ = std::make_unique<PhotoPreviewResult>(std::move(result));
        tonalDraftShown_ = false;
        if (!preview_->image.isNull()) {
            if (preview_->proxy || (selectedRecipe_ && preview_->recipe == *selectedRecipe_)) {
                photoPreview_->showPreview(*preview_);
                photoHistogram_->showHistogram(preview_->histogram);
            }
            else if (!previewLoader_->loading()) {
                showEditedPreview();
            }
            updateEditControls();
            return;
        }
        updateEditControls();
        photoHistogram_->showHistogram({});
        if (preview_->incompatibleNegative) {
            photoPreview_->showPreview({}, tr("Saved film-base sample does not match this source. Resample or reset negative conversion."));
            photoHistogram_->showHistogram({});
            updateEditControls();
            return;
        }
        if (preview_->incompatibleCrop) {
            photoPreview_->showPreview({}, tr("Saved crop does not match this source. Reset Crop to continue."));
            return;
        }
        if (preview_->incompatibleStraightening) {
            photoPreview_->showPreview({}, tr("This source or crop cannot support the saved angle. Reset Straightening to continue."));
            return;
        }
        if (!preview_->raster.isNull()) {
            photoPreview_->showPreview({}, tr("Could not render the preview."));
            return;
        }
        if (preview_->rawStatus) {
            switch (*preview_->rawStatus) {
            case imaging::RawStatus::Unavailable:
                photoPreview_->showPreview({ }, tr("The RAW file is missing or unavailable."));
                return;
            case imaging::RawStatus::Unsupported:
                photoPreview_->showPreview(
                    { }, tr("This RAW format is not supported for previews."));
                return;
            case imaging::RawStatus::TooLarge:
                photoPreview_->showPreview({ }, tr("This RAW file is too large to preview."));
                return;
            case imaging::RawStatus::Unreadable:
                photoPreview_->showPreview({ }, tr("Could not read the RAW preview."));
                return;
            case imaging::RawStatus::Ready:
            case imaging::RawStatus::Cancelled:
                break;
            }
        }
        switch (preview_->status) {
        case PreviewStatus::NoJpeg:
            photoPreview_->showPreview({ }, tr("No JPEG preview is available for this photo."));
            break;
        case PreviewStatus::Unavailable:
            photoPreview_->showPreview({ }, tr("The JPEG preview file is missing or unavailable."));
            break;
        case PreviewStatus::TooLarge:
            photoPreview_->showPreview({ }, tr("This JPEG is too large to preview."));
            break;
        case PreviewStatus::Unreadable:
            photoPreview_->showPreview({ }, tr("Could not read the JPEG preview."));
            break;
        }
    }

    bool MainWindow::catalogBusy() const noexcept
    {
        return importWorker_ || relinkWorker_ || editSaveWorker_ || reviewingRecovery_ || batchExportCancel_;
    }

    void MainWindow::changeRawSource(RawSourceMode mode)
    {
        if (!library_ || !editVariant_ || !preview_ || !preview_->complete || catalogBusy()
            || selectedInterpretation_.version != SourceInterpretationVersion::RawNativeV1) {
            return;
        }
        try {
            library_->setVariantRawSourceMode(editVariant_->id, mode);
            if (selectedVariantIsDefault_)
                thumbnailDelegate_->invalidateEditedThumbnail(editVariant_->photoId);
            beginVariantPreview(library_->variant(editVariant_->id));
        }
        catch (const std::exception& failure) {
            statusBar()->showMessage(tr("Could not select RAW source. %1")
                                         .arg(QString::fromUtf8(failure.what())), 8000);
        }
    }

    void MainWindow::updateEditControls()
    {
        updateHistoryActions();
        const QSignalBlocker block { exposureInput_ };
        const double stops = selectedRecipe_ ? selectedRecipe_->exposure.tenths() / 10.0 : 0.0;
        if (exposureInput_->value() != stops) {
            exposureInput_->setValue(stops);
        }
        const bool geometryDraft = cropDraftActive_ || straightenDraftActive_;
        const bool comparing = photoPreview_->comparing();
        comparisonButton_->setChecked(comparing);
        comparisonButton_->setText(comparing ? tr("Exit Comparison") : tr("Compare"));
        comparisonButton_->setEnabled(!tonalDraftActive_ && (comparing || previewMatchesEdit()));
        const bool editable = selectedRecipe_ && !geometryDraft && !tonalDraftActive_ && !comparing
            && !importWorker_ && !relinkWorker_ && !reviewingRecovery_ && !batchExportCancel_;
        negativeButton_->setEnabled(editable && !catalogBusy() && !exportWorker_ && !previewLoader_->loading()
            && preview_ && preview_->complete && preview_->source && !preview_->proxy && preview_->hasManagedRgb()
            && selectedInterpretation_.managesEncodedRgb() && selectedInterpretation_.mode==RawSourceMode::Canonical
            && (preview_->rawRaster || preview_->decodedAtNativeSize));
        resetNegativeButton_->setVisible(selectedRecipe_ && selectedRecipe_->negative.has_value());
        resetNegativeButton_->setEnabled(editable && !catalogBusy() && !exportWorker_ && !previewLoader_->loading());
        exposureInput_->setEnabled(editable);
        variantSelector_->setEnabled(editVariant_ && !catalogBusy());
        createCopyButton_->setEnabled(editVariant_ && !catalogBusy());
        const bool rawMode = editVariant_ && preview_
            && selectedInterpretation_.version == SourceInterpretationVersion::RawNativeV1
            && (preview_->rawStatus || preview_->proxy
                || selectedInterpretation_.mode != RawSourceMode::Canonical);
        const bool nativeFailed = rawMode && preview_->complete && !preview_->rawRaster
            && selectedInterpretation_.mode == RawSourceMode::Canonical;
        companionFallback_->setVisible(nativeFailed && preview_->companionAvailable);
        embeddedFallback_->setVisible(nativeFailed && preview_->embeddedAvailable);
        retryNativeRaw_->setVisible(rawMode && selectedInterpretation_.mode != RawSourceMode::Canonical);
        companionFallback_->setEnabled(!catalogBusy() && !geometryDraft && !tonalDraftActive_);
        embeddedFallback_->setEnabled(!catalogBusy() && !geometryDraft && !tonalDraftActive_);
        retryNativeRaw_->setEnabled(!catalogBusy() && !geometryDraft && !tonalDraftActive_);
        rawSourceStatus_->setVisible(rawMode);
        if (rawMode) {
            QString source;
            if (preview_->proxy) {
                source = *preview_->proxy == RawSourceMode::Embedded
                    ? tr("Temporary embedded preview. Waiting for the RAW sensor render.")
                    : tr("Temporary companion preview. Waiting for the RAW sensor render.");
            }
            else if (selectedInterpretation_.mode == RawSourceMode::Companion) {
                source = tr("Companion file fallback");
            }
            else if (selectedInterpretation_.mode == RawSourceMode::Embedded) {
                source = tr("Embedded JPEG fallback");
            }
            else if (preview_->rawRaster) {
                source = preview_->rawRaster->balance == imaging::RawCameraBalance::AsShot
                    ? tr("RAW sensor render. As-shot camera white balance")
                    : tr("RAW sensor render. Daylight camera white balance");
            }
            else {
                source = tr("RAW sensor render unavailable");
            }
            rawSourceStatus_->setText(source);
        }
        const auto gains = selectedRecipe_ ? selectedRecipe_->whiteBalance : RenderedRgbGains {};
        const std::array<int, 3> values { gains.red(), gains.green(), gains.blue() };
        const bool legacy = selectedRecipe_ && selectedRecipe_->version == RecipeVersion::Legacy;
        const auto controls
            = selectedRecipe_ ? selectedRecipe_->highlightsShadows : HighlightsShadows {};
        const auto chroma = selectedRecipe_ ? selectedRecipe_->saturationVibrance : SaturationVibrance {};
        const std::array<int, 4> tonalValues {
            controls.highlights(), controls.shadows(), chroma.saturation(), chroma.vibrance() };
        for (std::size_t i = 0; i < tonalInputs_.size(); ++i) {
            if (!tonalDraftActive_ && !tonalSliders_[i]->isSliderDown()) {
                const QSignalBlocker inputBlock(tonalInputs_[i]), sliderBlock(tonalSliders_[i]);
                tonalInputs_[i]->setValue(tonalValues[i]);
                tonalSliders_[i]->setValue(tonalValues[i]);
            }
            tonalSliders_[i]->setEnabled(editable || (tonalDraftActive_ && !spatialGesture_));
            tonalInputs_[i]->setEnabled(editable);
            tonalResets_[i]->setEnabled(editable && tonalValues[i] != 0);
        }
        const auto sharpen = selectedRecipe_ ? selectedRecipe_->sharpening : Sharpening {};
        const auto noise = selectedRecipe_ ? selectedRecipe_->noiseReduction : NoiseReduction {};
        const std::array<int, 6> spatialValues { sharpen.amount(), sharpen.radiusTenths(), sharpen.thresholdThousandths(),
            noise.luminance(), noise.chrominance(), noise.radius() };
        const std::array<int, 6> spatialScale { 1, 10, 1000, 1, 1, 1 };
        const bool spatialEditable = selectedRecipe_ && selectedInterpretation_.managesEncodedRgb();
        const bool adjustSpatial = editable || (comparing && photoPreview_->canAdjustNativeSpatial()
            && previewMatchesEdit());
        for (std::size_t i = 0; i < spatialSliders_.size(); ++i) {
            if (!tonalDraftActive_ && !spatialSliders_[i]->isSliderDown()) {
                const QSignalBlocker sliderBlock(spatialSliders_[i]), inputBlock(spatialInputs_[i]);
                spatialSliders_[i]->setValue(spatialValues[i]);
                spatialInputs_[i]->setValue(double(spatialValues[i]) / spatialScale[i]);
            }
            spatialSliders_[i]->setEnabled(spatialEditable && (adjustSpatial || spatialGesture_));
            spatialInputs_[i]->setEnabled(spatialEditable && adjustSpatial);
        }
        resetSharpening_->setEnabled(adjustSpatial && sharpen != Sharpening {});
        resetNoise_->setEnabled(adjustSpatial && noise != NoiseReduction {});
        tonalControls_->setVisible(!geometryDraft);
        tonalStatus_->setVisible(tonalDraftShown_);
        masterCurveButton_->setEnabled(editable && !legacy);
        masterCurveButton_->setToolTip(legacy ? tr("Recipe 1 keeps its original tone.")
                                             : QString {});
        for (std::size_t i = 0; i < renderedRgbGainInputs_.size(); ++i) {
            auto* input = renderedRgbGainInputs_[i];
            const QSignalBlocker blockGain { input };
            input->setValue(values[i] / static_cast<double>(RenderedRgbGains::identity));
            input->setEnabled(editable && !legacy);
            input->setToolTip(legacy ? tr("Recipe 1 keeps its original rendered RGB.") : QString {});
        }
        refreshPreviewButton_->setEnabled(
            editable && !editSaveWorker_ && !previewLoader_->loading());
        jpegQuality_->setEnabled(editable);
        jpegResizeEdge_->setEnabled(editable);
        exportJpegButton_->setEnabled(previewMatchesEdit());
        cropButton_->setEnabled(previewMatchesEdit() && !comparing);
        cropButton_->setVisible(!geometryDraft);
        applyCropButton_->setVisible(cropDraftActive_);
        applyCropButton_->setEnabled(photoPreview_->draftCrop().has_value());
        cancelCropButton_->setVisible(cropDraftActive_);
        resetCropButton_->setVisible(!geometryDraft && selectedRecipe_ && selectedRecipe_->crop);
        resetCropButton_->setEnabled(!comparing && !catalogBusy() && !exportWorker_ && !tonalDraftActive_);
        rotationControls_->setVisible(!geometryDraft);
        rotateLeftButton_->setEnabled(previewMatchesEdit() && !comparing);
        rotateRightButton_->setEnabled(previewMatchesEdit() && !comparing);
        resetRotationButton_->setEnabled(selectedRecipe_ && selectedRecipe_->rotation != UserRotation::Identity
            && !comparing && !geometryDraft && !tonalDraftActive_ && !catalogBusy() && !exportWorker_ && !previewLoader_->loading());
        straightenButton_->setVisible(!geometryDraft);
        straightenButton_->setEnabled(previewMatchesEdit() && !comparing);
        resetStraightenButton_->setVisible(!geometryDraft && selectedRecipe_ && selectedRecipe_->straightening.centidegrees());
        resetStraightenButton_->setEnabled(!comparing && !geometryDraft && !tonalDraftActive_ && !catalogBusy() && !exportWorker_ && !previewLoader_->loading());
        straightenControls_->setVisible(straightenDraftActive_);
        straightenSlider_->setEnabled(straightenBase_ != nullptr);
        straightenAngle_->setEnabled(straightenBase_ != nullptr);
        cropStatus_->setVisible(cropDraftActive_);
        whiteBalanceControls_->setVisible(!geometryDraft);
        masterCurveButton_->setVisible(!geometryDraft);
        exportOptionsControls_->setVisible(!geometryDraft);
        assetList_->setVisible(!geometryDraft);
        relinkAssetButton_->setVisible(!geometryDraft);
        if (cropDraftActive_) {
            cropStatus_->setText(photoPreview_->draftCrop()
                    ? (selectedRecipe_ && selectedRecipe_->straightening.centidegrees()
                        ? tr("Dashed outline shows the straightening trim. Histogram shows the committed composition.")
                        : tr("Drag the crop or edit its pixel edges. Histogram shows the committed composition."))
                    : tr("Preparing the full image. Histogram shows the committed composition."));
        }
    }

    void MainWindow::syncCropControls()
    {
        const auto draft = photoPreview_->draftCrop();
        cropPrecisionControls_->setVisible(cropDraftActive_ && draft.has_value());
        if (!cropDraftActive_ || !draft)
            return;

        const auto size = photoPreview_->cropReferenceSize();
        const std::array<int, 4> values { draft->left, draft->top, draft->right, draft->bottom };
        const std::array<int, 4> minimum { 0, 0, draft->left + 1, draft->top + 1 };
        const std::array<int, 4> maximum { draft->right - 1, draft->bottom - 1,
            size.width(), size.height() };
        for (std::size_t i = 0; i < values.size(); ++i) {
            const QSignalBlocker block(cropEdgeInputs_[i]);
            cropEdgeInputs_[i]->setRange(minimum[i], maximum[i]);
            cropEdgeInputs_[i]->setValue(values[i]);
        }
        const auto width = draft->right - draft->left;
        const auto height = draft->bottom - draft->top;
        cropDimensions_->setMinimumWidth(cropDimensions_->fontMetrics().horizontalAdvance(
            tr("%1 x %2 px").arg(size.width()).arg(size.height())));
        cropDimensions_->setText(tr("%1 x %2 px").arg(width).arg(height));
        cropDimensions_->setAccessibleName(
            tr("Cropped width %1 pixels, height %2 pixels").arg(width).arg(height));
    }

    void MainWindow::beginCrop()
    {
        if (!previewMatchesEdit() || photoPreview_->comparing())
            return;
        cropDraftActive_ = true;
        photoPreview_->resetNavigation();
        if (selectedRecipe_->crop || selectedRecipe_->straightening.centidegrees()) {
            auto full = *selectedRecipe_;
            full.crop.reset();
            full.straightening = StraighteningAngle {};
            photoPreview_->showPreview({}, tr("Preparing the full image for cropping…"));
            previewLoader_->render(*preview_, std::move(full), true);
        }
        else if (!preview_->fullGeometry && !preview_->rawRaster) {
            photoPreview_->showPreview({}, tr("Preparing the full image for cropping…"));
            previewLoader_->request(displayedAssets_,
                Variant { *editVariant_, 0, *selectedRecipe_, selectedInterpretation_ }, true);
        }
        else {
            const auto size = preview_->fullRasterSize();
            const auto rotated = swapsAxes(selectedRecipe_->rotation) ? size.transposed() : size;
            photoPreview_->showCrop(rotated, { 0, 0, rotated.width(), rotated.height() });
        }
        updateEditControls();
        if (photoPreview_->draftCrop())
            cropEdgeInputs_.front()->setFocus(Qt::OtherFocusReason);
        else
            cancelCropButton_->setFocus(Qt::OtherFocusReason);
    }

    void MainWindow::clearCropDraft()
    {
        cropDraftActive_ = false;
        cropSourcePreview_.reset();
        photoPreview_->clearCrop();
    }

    void MainWindow::finishCrop(bool apply)
    {
        if (!cropDraftActive_ || !preview_ || !selectedRecipe_)
            return;
        if (apply) {
            for (auto* edge : cropEdgeInputs_) {
                if (edge->hasFocus())
                    edge->interpretText();
            }
        }
        const auto draft = photoPreview_->draftCrop();
        if (apply && !draft)
            return;
        auto fullPreview = std::move(cropSourcePreview_);
        previewLoader_->clear();
        clearCropDraft();
        photoPreview_->resetNavigation();
        photoPreview_->showPreview(*preview_);
        if (apply) {
            auto recipe = *selectedRecipe_;
            const auto& reference = fullPreview ? *fullPreview : *preview_;
            const auto size = reference.fullRasterSize();
            const auto& source = *reference.source;
            const auto displayed = swapsAxes(recipe.rotation) ? size.transposed() : size;
            const auto edges = rotateEdges(*draft, displayed.width(), displayed.height(), inverse(recipe.rotation));
            recipe.crop = Crop::forSource(edges, size.width(), size.height(), source.asset,
                source.contentHash, source.interpretation);
            if (recipe != *selectedRecipe_) {
                if (fullPreview)
                    preview_ = std::move(fullPreview);
                applyRecipe(std::move(recipe));
            }
        }
        updateEditControls();
        if (cropButton_->isEnabled())
            cropButton_->setFocus(Qt::OtherFocusReason);
        else
            fitPreviewButton_->setFocus(Qt::OtherFocusReason);
    }

    void MainWindow::resetCrop()
    {
        if (!selectedRecipe_ || !selectedRecipe_->crop || cropDraftActive_ || straightenDraftActive_ || catalogBusy())
            return;
        auto recipe = *selectedRecipe_;
        recipe.crop.reset();
        if (preview_ && recipe.straightening.centidegrees()) {
            const auto full = preview_->fullRasterSize();
            if (!straighteningGeometry(full.width(), full.height(), recipe.straightening)) {
                statusBar()->showMessage(tr("Reset Straightening before resetting this crop."), 8000);
                return;
            }
        }
        applyRecipe(std::move(recipe));
        fitPreviewButton_->setFocus(Qt::OtherFocusReason);
    }

    void MainWindow::changeRotation(UserRotation rotation)
    {
        if (!selectedRecipe_ || selectedRecipe_->rotation == rotation || cropDraftActive_ || straightenDraftActive_
            || catalogBusy() || exportWorker_ || !validRotation(rotation))
            return;
        auto recipe = *selectedRecipe_;
        recipe.rotation = rotation;
        photoPreview_->resetNavigation();
        applyRecipe(std::move(recipe));
    }

    void MainWindow::beginStraightening()
    {
        if (!previewMatchesEdit() || photoPreview_->comparing())
            return;
        straightenDraftActive_ = true;
        photoPreview_->resetNavigation();
        photoPreview_->showPreview({}, tr("Preparing straightening draft…"));
        photoPreview_->setStraighteningGuides(true);
        {
            const QSignalBlocker sliderBlock(straightenSlider_);
            const QSignalBlocker angleBlock(straightenAngle_);
            straightenSlider_->setValue(selectedRecipe_->straightening.centidegrees());
            straightenAngle_->setValue(selectedRecipe_->straightening.centidegrees() / 100.0);
        }
        applyStraightenButton_->setEnabled(false);
        straightenStatus_->setText(
            tr("Preparing reduced draft (spatial edits omitted). Histogram shows the committed composition."));
        if (preview_->canonical && selectedRecipe_->noiseReduction.neutral() && selectedRecipe_->sharpening.neutral() && !selectedRecipe_->straightening.centidegrees()
            && selectedRecipe_->rotation == UserRotation::Identity) {
            straightenBase_ = std::make_unique<PhotoPreviewResult>(*preview_);
            updateStraighteningDraft();
        }
        else {
            auto base = *selectedRecipe_;
            base.straightening = StraighteningAngle {};
            base.rotation = UserRotation::Identity;
            if (!preview_->rawRaster && !preview_->fullGeometry && !preview_->decodedAtNativeSize)
                previewLoader_->request(displayedAssets_,
                    Variant { *editVariant_, 0, base, selectedInterpretation_ }, false, true);
            else {
                auto decoded = *preview_;
                decoded.fullGeometry = true;
                previewLoader_->render(std::move(decoded), base, false, true);
            }
        }
        updateEditControls();
    }

    void MainWindow::updateStraighteningDraft()
    {
        if (!straightenDraftActive_ || !straightenBase_ || !selectedRecipe_)
            return;
        const StraighteningAngle angle(straightenSlider_->value());
        const auto size = straightenBase_->retainedSize();
        const auto geometry = straighteningGeometry(size.width(), size.height(), angle);
        if (!geometry) {
            photoPreview_->showPreview(
                {}, tr("This angle and crop leave no fully covered output."));
            straightenStatus_->setText(tr("Choose a smaller angle or a larger crop. Histogram "
                                          "shows the committed composition."));
            applyStraightenButton_->setEnabled(false);
            return;
        }
        try {
            auto draft = renderStraighteningDraft(
                *straightenBase_->canonical, size, angle, selectedRecipe_->rotation);
            if (draft.image.isNull())
                throw std::runtime_error("Draft render unavailable");
            photoPreview_->showPreview(std::move(draft.image), {}, std::move(draft.canonical));
            const bool swapped = swapsAxes(selectedRecipe_->rotation);
            photoPreview_->setStraighteningGuides(true,
                swapped ? QSize(geometry->height, geometry->width)
                        : QSize(geometry->width, geometry->height));
            straightenStatus_->setText(tr(
                "Reduced draft, final size %1 x %2 px. Histogram shows the committed composition.")
                                           .arg(swapped ? geometry->height : geometry->width)
                                           .arg(swapped ? geometry->width : geometry->height));
            applyStraightenButton_->setEnabled(true);
        }
        catch (const std::exception&) {
            straightenStatus_->setText(
                tr("Could not render the reduced draft. Cancel or choose another angle."));
            applyStraightenButton_->setEnabled(false);
        }
    }

    void MainWindow::finishStraightening(bool apply)
    {
        if (!straightenDraftActive_ || !preview_ || !selectedRecipe_)
            return;
        if (apply && (!straightenBase_ || !applyStraightenButton_->isEnabled()))
            return;
        const StraighteningAngle angle(straightenSlider_->value());
        if (apply) {
            const auto size = straightenBase_->retainedSize();
            if (!straighteningGeometry(size.width(), size.height(), angle))
                return;
        }
        auto base = std::move(straightenBase_);
        previewLoader_->clear();
        clearStraighteningDraft();
        photoPreview_->resetNavigation();
        photoPreview_->showPreview(*preview_);
        if (apply && angle != selectedRecipe_->straightening) {
            auto recipe = *selectedRecipe_;
            recipe.straightening = angle;
            if (base && !preview_->fullGeometry && !preview_->rawRaster)
                preview_ = std::move(base);
            applyRecipe(std::move(recipe));
        }
        updateEditControls();
        fitPreviewButton_->setFocus(Qt::OtherFocusReason);
    }

    void MainWindow::clearStraighteningDraft()
    {
        straightenDraftActive_ = false;
        straightenTimer_->stop();
        straightenBase_.reset();
        photoPreview_->setStraighteningGuides(false);
    }

    void MainWindow::resetStraightening()
    {
        if (!selectedRecipe_ || !selectedRecipe_->straightening.centidegrees() || cropDraftActive_
            || straightenDraftActive_ || catalogBusy() || exportWorker_)
            return;
        auto recipe = *selectedRecipe_;
        recipe.straightening = StraighteningAngle {};
        photoPreview_->resetNavigation();
        applyRecipe(std::move(recipe));
    }

    void MainWindow::changeExposure(double stops)
    {
        if (selectedRecipe_) {
            auto recipe = *selectedRecipe_;
            recipe.exposure = ExposureAdjustment { qRound(stops * 10.0) };
            applyRecipe(recipe);
        }
    }

    void MainWindow::beginTonalDraft()
    {
        const bool native = spatialGesture_ && photoPreview_->canAdjustNativeSpatial();
        if (!previewMatchesEdit() || (photoPreview_->comparing() && !native))
            return;
        tonalStatus_->setText(!selectedRecipe_->noiseReduction.neutral() || !selectedRecipe_->sharpening.neutral()
            ? tr("Preparing Fit draft using native neighborhoods. Histogram shows the committed composition.")
            : tr("Reduced tonal draft. Histogram shows the committed composition."));
        tonalDraftActive_ = true;
        tonalDraftShown_ = true;
        if (!native) photoPreview_->showTonalDraft(*preview_);
        updateEditControls();
    }

    void MainWindow::updateTonalDraft()
    {
        if (!tonalDraftActive_ || !preview_ || !selectedRecipe_ || previewLoader_->loading())
            return;
        previewLoader_->render(*preview_, tonalRecipe(*selectedRecipe_), false, false, true);
    }

    void MainWindow::finishTonalDraft()
    {
        if (tonalDraftActive_) {
            tonalTimer_->stop();
            tonalDraftActive_ = false;
            previewLoader_->clear();
        }
        if (selectedRecipe_ && *selectedRecipe_ == tonalRecipe(*selectedRecipe_)) {
            if (tonalDraftShown_ && preview_) {
                photoPreview_->showNativeSpatialDraft(*selectedRecipe_);
                photoPreview_->showPreview(*preview_);
            }
            tonalDraftShown_ = false;
            if (previewLoader_->loading())
                showEditedPreview();
            updateEditControls();
        }
        else {
            changeTonalControls();
        }
    }

    void MainWindow::clearTonalDraft()
    {
        spatialGesture_ = false;
        tonalDraftActive_ = false;
        tonalDraftShown_ = false;
        tonalTimer_->stop();
        for (auto* slider : spatialSliders_) {
            const QSignalBlocker block(slider); slider->setSliderDown(false);
        }
        for (auto* slider : tonalSliders_) {
            const QSignalBlocker block(slider);
            slider->setSliderDown(false);
        }
    }

    EditRecipe MainWindow::tonalRecipe(EditRecipe recipe) const
    {
        recipe.highlightsShadows = HighlightsShadows(tonalInputs_[0]->value(), tonalInputs_[1]->value());
        recipe.saturationVibrance = SaturationVibrance(tonalInputs_[2]->value(), tonalInputs_[3]->value());
        recipe.noiseReduction = NoiseReduction(spatialSliders_[3]->value(),
            spatialSliders_[4]->value(), spatialSliders_[5]->value());
        recipe.sharpening = Sharpening(spatialSliders_[0]->value(), spatialSliders_[1]->value(), spatialSliders_[2]->value());
        return recipe;
    }

    void MainWindow::changeTonalControls()
    {
        if (!selectedRecipe_ || cropDraftActive_ || straightenDraftActive_ || tonalDraftActive_)
            return;
        const auto recipe = tonalRecipe(*selectedRecipe_);
        if (recipe != *selectedRecipe_)
            applyRecipe(recipe);
    }

    void MainWindow::changeRenderedRgbWhiteBalance()
    {
        if (!selectedRecipe_ || selectedRecipe_->version == RecipeVersion::Legacy) {
            return;
        }
        auto recipe = *selectedRecipe_;
        const auto gain = [this](std::size_t channel) {
            return qRound(renderedRgbGainInputs_[channel]->value() * RenderedRgbGains::identity);
        };
        recipe.whiteBalance = RenderedRgbGains { gain(0), gain(1), gain(2) };
        if (recipe.whiteBalance != selectedRecipe_->whiteBalance) {
            if (recipe.version == RecipeVersion::LinearRgb) {
                recipe.version = RecipeVersion::RenderedRgbWhiteBalance;
            }
            applyRecipe(recipe);
        }
    }

    void MainWindow::editMasterToneCurve()
    {
        if (!masterCurveButton_->isEnabled()) {
            return;
        }
        const auto* session = library_.get();
        const QPersistentModelIndex selection { photoList_->currentIndex() };
        const auto variant = editVariant_;
        bool accepted = false;
        const auto points = QInputDialog::getText(this, tr("Master RGB tone curve"),
            tr("Enter input,output pairs from 0 to 1. Separate points with semicolons.\n"
               "Example 0,0; 0.5,0.35; 1,1"),
            QLineEdit::Normal, QString::fromStdString(selectedRecipe_->masterCurve.toText()),
            &accepted);
        if (!accepted || library_.get() != session || selection != photoList_->currentIndex()
            || variant != editVariant_
            || !masterCurveButton_->isEnabled()) {
            return;
        }
        try {
            auto curve = MasterToneCurve::fromText(points.toStdString());
            if (!(curve == selectedRecipe_->masterCurve)) {
                auto recipe = *selectedRecipe_;
                recipe.version = RecipeVersion::MasterPointCurve;
                recipe.masterCurve = std::move(curve);
                applyRecipe(std::move(recipe));
            }
        }
        catch (const std::invalid_argument& error) {
            statusBar()->showMessage(tr("Could not apply tone curve. %1")
                                         .arg(QString::fromUtf8(error.what())), 8000);
        }
    }

    namespace {
        QStringList editComponentNames()
        {
            return { QObject::tr("Rendered RGB white balance"), QObject::tr("Exposure"),
                QObject::tr("Highlights"), QObject::tr("Shadows"), QObject::tr("Master tone curve"),
                QObject::tr("Saturation"), QObject::tr("Vibrance"), QObject::tr("Negative density endpoints"), QObject::tr("Sharpening"),
                QObject::tr("Noise reduction (luminance / chrominance / radius)") };
        }

        QStringList editComponentValues(const EditRecipe& recipe)
        {
            QString endpoints;
            if (recipe.negative) {
                for (std::size_t i = 0; i < 3; ++i) {
                    if (i) endpoints += QStringLiteral(" / ");
                    endpoints += QStringLiteral("%1–%2").arg(recipe.negative->black()[i] / 10000.0)
                        .arg(recipe.negative->white()[i] / 10000.0);
                }
            }
            return { QStringLiteral("%1 / %2 / %3").arg(recipe.whiteBalance.red() / 1000.0)
                         .arg(recipe.whiteBalance.green() / 1000.0).arg(recipe.whiteBalance.blue() / 1000.0),
                QString::number(recipe.exposure.tenths() / 10.0),
                QString::number(recipe.highlightsShadows.highlights()),
                QString::number(recipe.highlightsShadows.shadows()),
                QString::fromStdString(recipe.masterCurve.toText()),
                QString::number(recipe.saturationVibrance.saturation()),
                QString::number(recipe.saturationVibrance.vibrance()), endpoints,
                QStringLiteral("%1% / %2 px / %3").arg(recipe.sharpening.amount()).arg(recipe.sharpening.radiusTenths()/10.0).arg(recipe.sharpening.thresholdThousandths()/1000.0),
                QStringLiteral("%1% / %2% / %3 px").arg(recipe.noiseReduction.luminance())
                    .arg(recipe.noiseReduction.chrominance()).arg(recipe.noiseReduction.radius()) };
        }
    }

    bool MainWindow::editTransferAvailable() const
    {
        return library_ && !catalogBusy() && !metadataBatchWorker_ && !exportWorker_
            && !cropDraftActive_ && !straightenDraftActive_ && !tonalDraftActive_
            && !photoPreview_->comparing() && (!selectedRecipe_ || *selectedRecipe_ == savedRecipe_);
    }

    void MainWindow::updateHistoryActions()
    {
        const bool ready = editTransferAvailable();
        const auto update = [this](QAction* action, const HistoryEntry* entry, bool redo) {
            QString label = redo ? tr("Redo Edit") : tr("Undo Edit");
            // Empty and busy sessions never expose the worker-owned history.
            if (entry) {
                const bool other = std::any_of(entry->changes.begin(), entry->changes.end(), [this](const auto& change) {
                    return !editVariant_ || change.before.key != *editVariant_;
                });
                label = (redo ? tr("Redo %1") : tr("Undo %1")).arg(QString::fromStdString(entry->label));
                if (entry->changes.size() > 1)
                    label += tr(" (%1 Variants)").arg(entry->changes.size());
                else if (other)
                    label += tr(" (other Variant)");
            }
            action->setText(label);
            action->setEnabled(entry != nullptr);
        };
        update(undoEditAction_, ready ? library_->editHistory().nextUndo() : nullptr, false);
        update(redoEditAction_, ready ? library_->editHistory().nextRedo() : nullptr, true);
    }

    void MainWindow::refreshCommittedRecipe(const Variant& before, const EditRecipe& after)
    {
        if (before.recipe == after) return;
        if (before.isDefault()) thumbnailDelegate_->invalidateEditedThumbnail(before.key.photoId);
        if (editVariant_ && *editVariant_ == before.key) {
            if (before.recipe.rotation != after.rotation || !(before.recipe.crop == after.crop)
                || before.recipe.straightening != after.straightening)
                photoPreview_->resetNavigation();
            savedRecipe_ = selectedRecipe_.emplace(after);
            if (preview_ && preview_->variant == editVariant_ && preview_->complete && preview_->hasRaster() && !preview_->proxy)
                showEditedPreview();
            else
                beginVariantPreview(library_->variant(before.key.id));
        }
    }

    void MainWindow::restoreHistory(bool redo)
    {
        if (!editTransferAvailable()) return;
        auto* session = library_.get();
        const auto* entry = redo ? session->editHistory().nextRedo() : session->editHistory().nextUndo();
        if (!entry) return;
        const auto label = QString::fromStdString(entry->label);
        const auto count = entry->changes.size();
        if (count > 1) {
            std::set<std::string> photos;
            for (const auto& item : entry->changes) photos.insert(item.before.key.photoId.toString());
            if (QMessageBox::question(this, redo ? tr("Redo batch edit") : tr("Undo batch edit"),
                tr("%1 affects %2 Variants across %3 Photos. Restore all targets, including any outside the current selection?")
                    .arg(label).arg(count).arg(photos.size()), QMessageBox::Yes | QMessageBox::Cancel,
                QMessageBox::Cancel) != QMessageBox::Yes) return;
        }
        if (library_.get() != session || !editTransferAvailable()
            || entry != (redo ? session->editHistory().nextRedo() : session->editHistory().nextUndo())) return;
        try {
            const auto& restored = session->restoreHistory(redo);
            for (const auto& item : restored.changes) {
                auto before = item.before;
                if (!redo) before.recipe = item.after;
                refreshCommittedRecipe(before, redo ? item.after : item.before.recipe);
            }
            statusBar()->showMessage((redo ? tr("Redid %1 on %2 Variants.") : tr("Undid %1 on %2 Variants."))
                .arg(label).arg(count), 5000);
        } catch (const std::exception& error) {
            QMessageBox::warning(this, redo ? tr("Redo edit") : tr("Undo edit"), QString::fromUtf8(error.what()));
        }
        updateEditControls();
    }

    void MainWindow::copyEdits(bool activeVariant)
    {
        if (!editTransferAvailable()) return;
        try {
            const auto photos = selectedPhotoIds();
            if (activeVariant ? !editVariant_ : photos.size() != 1) return;
            const auto source = activeVariant ? library_->variant(editVariant_->id)
                                              : library_->variantsForPhoto(photos.front()).front();
            QDialog dialog(this);
            dialog.setWindowTitle(tr("Copy committed edits"));
            dialog.setObjectName(QStringLiteral("copyEditsDialog"));
            auto* layout = new QVBoxLayout(&dialog);
            layout->addWidget(new QLabel(tr("Select adjustments to copy, including neutral values."), &dialog));
            std::array<QCheckBox*, static_cast<std::size_t>(EditComponent::Count)> boxes {};
            const auto names = editComponentNames();
            for (std::size_t i = 0; i < boxes.size(); ++i) {
                auto* box = new QCheckBox(names[int(i)], &dialog);
                box->setObjectName(QStringLiteral("copyEditComponent%1").arg(int(i)));
                const bool available = (i != 7 || source.recipe.negative.has_value())
                    && (i != 0 || source.recipe.version >= RecipeVersion::RenderedRgbWhiteBalance)
                    && (i != 4 || source.recipe.version == RecipeVersion::MasterPointCurve)
                    && ((i != static_cast<std::size_t>(EditComponent::Sharpening)
                            && i != static_cast<std::size_t>(EditComponent::NoiseReduction))
                        || source.source.managesEncodedRgb());
                box->setEnabled(available);
                box->setChecked(available && i != 7);
                boxes[i] = box;
                layout->addWidget(box);
            }
            auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
            layout->addWidget(buttons);
            connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
            auto* session = library_.get();
            if (dialog.exec() != QDialog::Accepted || library_.get() != session || !editTransferAvailable()) return;
            EditComponents selected {};
            for (std::size_t i = 0; i < boxes.size(); ++i) selected[i] = boxes[i]->isChecked();
            const auto current = library_->variant(source.key.id);
            if (current.recipe != source.recipe || current.source != source.source)
                throw std::runtime_error("The source recipe changed while selecting adjustments.");
            editClipboard_ = library_->copyEdits(source.key.id, selected);
            statusBar()->showMessage(tr("Committed adjustments copied."), 5000);
        }
        catch (const std::exception& error) {
            QMessageBox::warning(this, tr("Copy edits"), QString::fromUtf8(error.what()));
        }
    }

    void MainWindow::pasteEdits(bool activeVariant)
    {
        if (!editTransferAvailable() || !editClipboard_) return;
        try {
            std::vector<VariantId> targets;
            if (activeVariant) {
                if (!editVariant_) return;
                targets.push_back(editVariant_->id);
            } else {
                for (const auto& photo : selectedPhotoIds())
                    targets.push_back(library_->variantsForPhoto(photo).front().key.id);
            }
            if (targets.empty()) return;
            auto* session = library_.get();
            const auto selected = editClipboard_->components();
            const auto names = editComponentNames();
            QStringList copied;
            for (std::size_t i = 0; i < selected.size(); ++i) if (selected[i]) copied.append(names[int(i)]);
            QDialog dialog(this);
            dialog.setWindowTitle(tr("Review edit paste"));
            dialog.setObjectName(QStringLiteral("pasteEditsReview"));
            dialog.resize(850, 500);
            auto* layout = new QVBoxLayout(&dialog);
            auto* summary = new QLabel(&dialog);
            summary->setWordWrap(true);
            layout->addWidget(summary);
            auto* rows = new QTreeWidget(&dialog);
            rows->setHeaderLabels({ tr("Target / adjustment"), tr("Current"), tr("Replacement / result") });
            rows->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
            layout->addWidget(rows);
            std::vector<VariantRecipeChange> changes;
            int incompatible = 0, noops = 0;
            for (const auto& id : targets) {
                auto* row = new QTreeWidgetItem(rows, { QString::fromStdString(id.toString()) });
                try {
                    const auto target = library_->variant(id);
                    QString filename;
                    for (const auto& asset : library_->assetsForPhoto(target.key.photoId)) {
                        if (asset.role() == AssetRole::Primary) filename = displayPath(asset.path().filename());
                    }
                    row->setText(0, tr("%1 — Photo %2 / Variant %3").arg(filename,
                        QString::fromStdString(target.key.photoId.toString()), QString::fromStdString(id.toString())));
                    auto change = library_->reviewEditPaste(*editClipboard_, id);
                    const auto before = editComponentValues(change.expected.recipe);
                    const auto after = editComponentValues(change.replacement);
                    if (change.expected.recipe == change.replacement) {
                        ++noops;
                        row->setText(2, tr("No change"));
                    }
                    for (std::size_t i = 0; i < selected.size(); ++i) {
                        if (selected[i]) new QTreeWidgetItem(row, { names[int(i)], before[int(i)], after[int(i)] });
                    }
                    changes.push_back(std::move(change));
                } catch (const std::exception& error) {
                    ++incompatible;
                    row->setText(2, QString::fromUtf8(error.what()));
                }
            }
            summary->setText(tr("%1 targets, %2 unchanged, %3 incompatible.\n%4\nConfirm replacement of the selected adjustments. Cancel to change the selection or copy different components.")
                .arg(targets.size()).arg(noops).arg(incompatible).arg(copied.join(QStringLiteral(", "))));
            auto* buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Cancel, &dialog);
            layout->addWidget(buttons);
            auto* apply = buttons->button(QDialogButtonBox::Apply);
            apply->setEnabled(incompatible == 0 && noops != int(targets.size()));
            connect(apply, &QPushButton::clicked, &dialog, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
            if (dialog.exec() != QDialog::Accepted || incompatible != 0 || library_.get() != session
                || !editTransferAvailable()) return;
            library_->applyEditPaste(changes);
            for (const auto& change : changes) {
                refreshCommittedRecipe(change.expected, change.replacement);
            }
            updateEditControls();
            statusBar()->showMessage(tr("Pasted edits to %1 Variants.").arg(changes.size() - noops), 5000);
        } catch (const std::exception& error) {
            QMessageBox::warning(this, tr("Paste edits"), QString::fromUtf8(error.what()));
        }
    }

    void MainWindow::applyRecipe(EditRecipe recipe)
    {
        const auto* photo = photoModel_->photoAt(photoList_->currentIndex());
        auto nonSpatial = recipe;
        if (selectedRecipe_) {
            nonSpatial.sharpening = selectedRecipe_->sharpening;
            nonSpatial.noiseReduction = selectedRecipe_->noiseReduction;
        }
        const bool comparisonEdit = photoPreview_->canAdjustNativeSpatial() && selectedRecipe_
            && nonSpatial == *selectedRecipe_;
        if ((photoPreview_->comparing() && !comparisonEdit) || !photo || !library_ || !selectedRecipe_ || !editVariant_
            || editVariant_->photoId != photo->photo.id()
            || importWorker_ || relinkWorker_ || reviewingRecovery_ || batchExportCancel_) {
            return;
        }
        selectedRecipe_ = recipe;
        showEditedPreview();
        saveRecipe();
        updateEditControls();
    }

    void MainWindow::saveRecipe()
    {
        if (editSaveWorker_ || *selectedRecipe_ == savedRecipe_) {
            return;
        }
        const auto recipe = *selectedRecipe_;
        const auto before = savedRecipe_;
        const auto label = [&]() {
            if (!(before.negative == recipe.negative)) return tr("Film negative conversion");
            if (!(before.crop == recipe.crop)) return tr("Crop");
            if (before.rotation != recipe.rotation) return tr("Rotation");
            if (before.straightening != recipe.straightening) return tr("Straightening");
            if (!(before.masterCurve == recipe.masterCurve)) return tr("Master tone curve");
            if (!(before.whiteBalance == recipe.whiteBalance)) return tr("White balance");
            if (before.exposure.tenths() != recipe.exposure.tenths()) return tr("Exposure");
            if (before.highlightsShadows.highlights() != recipe.highlightsShadows.highlights()) return tr("Highlights");
            if (before.highlightsShadows.shadows() != recipe.highlightsShadows.shadows()) return tr("Shadows");
            if (before.saturationVibrance.saturation() != recipe.saturationVibrance.saturation()) return tr("Saturation");
            if (before.saturationVibrance.vibrance() != recipe.saturationVibrance.vibrance()) return tr("Vibrance");
            if (before.noiseReduction != recipe.noiseReduction) return tr("Noise reduction");
            if (before.sharpening != recipe.sharpening) return tr("Sharpening");
            return tr("Recipe adjustment");
        }().toStdString();
        const auto photo = editVariant_->photoId;
        const bool defaultVariant = selectedVariantIsDefault_;
        if (defaultVariant)
            thumbnailDelegate_->setEditedRecipeSaving(photo, true);
        const auto error = std::make_shared<QString>();
        auto* worker = QThread::create([session = library_.get(), key = *editVariant_, source = selectedInterpretation_, before, recipe, label, error] {
            try {
                session->commitRecipeEdit(key, source, before, recipe, label);
            }
            catch (const std::exception& failure) {
                *error = QString::fromUtf8(failure.what());
            }
        });
        worker->setParent(this);
        editSaveWorker_ = worker;
        connect(
            worker, &QThread::finished, this, [this, worker, recipe, error, photo, defaultVariant] {
                worker->wait();
                editSaveWorker_ = nullptr;
                worker->deleteLater();
                if (error->isEmpty()) {
                    savedRecipe_ = recipe;
                    saveRecipe();
                }
                else {
                    closeWhenIdle_ = false;
                    selectedRecipe_ = savedRecipe_;
                    showEditedPreview();
                    statusBar()->showMessage(tr("Could not save edit. %1").arg(*error), 8000);
                }
                if (defaultVariant && !editSaveWorker_)
                    thumbnailDelegate_->setEditedRecipeSaving(photo, false);
                const auto* photo = photoModel_->photoAt(photoList_->currentIndex());
                if (!editSaveWorker_
                    && (refreshAfterSave_ || !photo
                        || editVariant_->photoId != photo->photo.id())) {
                    showPhotoDetails(photoList_->currentIndex());
                }
                updateImportControls();
                closeIfReady();
            });
        updateImportControls();
        worker->start();
    }

    void MainWindow::showEditedPreview()
    {
        if (preview_ && preview_->variant == editVariant_ && preview_->complete
            && !preview_->proxy && preview_->hasRaster()) {
            if ((preview_->incompatibleCrop && !selectedRecipe_->crop)
                || (!preview_->interpretation.managesEncodedRgb() && !preview_->rawRaster
                    && preview_->fullGeometry != (selectedRecipe_->crop.has_value() || selectedRecipe_->straightening.centidegrees() != 0
                        || !selectedRecipe_->highlightsShadows.neutral()
                        || !selectedRecipe_->saturationVibrance.neutral()))) {
                previewLoader_->request(displayedAssets_,
                    Variant { *editVariant_, 0, *selectedRecipe_, selectedInterpretation_ });
            }
            else {
                if (!photoPreview_->showNativeSpatialDraft(*selectedRecipe_) && photoPreview_->nativeZoom())
                    photoPreview_->invalidateNativeEdit();
                previewLoader_->render(*preview_, *selectedRecipe_);
            }
        }
    }

    bool MainWindow::previewMatchesEdit() const
    {
        const auto* photo = photoModel_->photoAt(photoList_->currentIndex());
        return library_ && photo && editVariant_ && editVariant_->photoId == photo->photo.id()
            && selectedRecipe_ && !cropDraftActive_ && !straightenDraftActive_ && !tonalDraftActive_ && !catalogBusy() && !exportWorker_
            && !previewLoader_->loading()
            && preview_ && preview_->complete && preview_->source && !preview_->image.isNull()
            && !preview_->proxy && preview_->variant == editVariant_
            && preview_->source->interpretation == selectedInterpretation_
            && preview_->recipe == *selectedRecipe_;
    }

    void MainWindow::chooseBatchJpegExport()
    {
        if (!editTransferAvailable())
            return;
        const auto photos = selectedPhotoIds();
        if (photos.empty())
            return;
        auto* session = library_.get();
        QDialog review(this);
        review.setObjectName(QStringLiteral("batchExportReview"));
        review.setWindowTitle(tr("Review Batch JPEG Export"));
        review.resize(850, 500);
        auto* layout = new QVBoxLayout(&review);
        auto* form = new QFormLayout;
        auto* destinationControls = new QWidget(&review);
        auto* destinationLayout = new QHBoxLayout(destinationControls);
        destinationLayout->setContentsMargins(0, 0, 0, 0);
        auto* path = new QLineEdit(QFileInfo(catalogPath()).absolutePath(), destinationControls);
        path->setObjectName(QStringLiteral("batchExportDestination"));
        auto* browse = new QPushButton(tr("Browse…"), destinationControls);
        destinationLayout->addWidget(path, 1);
        destinationLayout->addWidget(browse);
        form->addRow(tr("Destination"), destinationControls);
        auto* naming = new QComboBox(&review);
        naming->setObjectName(QStringLiteral("batchExportNaming"));
        naming->addItem(tr("Original source basename"));
        try {
            if (canUseRollFrameNames(*library_, photos))
                naming->addItem(tr("Roll name and frame number"));
        }
        catch (const std::exception& error) {
            QMessageBox::warning(this, tr("Batch export"), QString::fromUtf8(error.what()));
            return;
        }
        form->addRow(tr("Filename"), naming);
        auto* collisions = new QComboBox(&review);
        collisions->setObjectName(QStringLiteral("batchExportCollision"));
        collisions->addItems({ tr("Skip collisions"), tr("Add numeric suffix") });
        form->addRow(tr("Collisions"), collisions);
        auto* quality = new QSpinBox(&review);
        quality->setRange(0, 100);
        quality->setValue(jpegQuality_->value());
        form->addRow(tr("JPEG quality"), quality);
        auto* edge = new QSpinBox(&review);
        edge->setRange(0, JpegExportOptions::maxEdge);
        edge->setSpecialValueText(tr("Native size"));
        edge->setValue(jpegResizeEdge_->value());
        form->addRow(tr("Maximum edge (pixels)"), edge);
        layout->addLayout(form);
        auto* summary = new QLabel(&review);
        summary->setWordWrap(true);
        layout->addWidget(summary);
        auto* rows = new QTreeWidget(&review);
        rows->setHeaderLabels(
            { tr("Photo / default Variant"), tr("Final filename"), tr("Review status") });
        rows->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
        layout->addWidget(rows);
        auto* buttons
            = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Cancel, &review);
        auto* apply = buttons->button(QDialogButtonBox::Apply);
        apply->setText(tr("Export reviewed filenames"));
        apply->setAutoDefault(false);
        apply->setDefault(false);
        layout->addWidget(buttons);
        connect(apply, &QPushButton::clicked, &review, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &review, &QDialog::reject);
        std::optional<BatchExportPlan> plan;
        const auto refresh = [&] {
            rows->clear();
            plan.reset();
            apply->setEnabled(false);
            if (library_.get() != session || !editTransferAvailable()) {
                summary->setText(tr("The catalog or edit state changed. Close and review again."));
                return;
            }
            try {
                if (path->text().isEmpty()) throw std::invalid_argument("Choose an existing destination directory.");
                plan = planBatchExport(*session, photos, nativePath(path->text()),
                    { quality->value(), edge->value() },
                    naming->currentIndex() ? BatchExportNaming::RollFrame
                                           : BatchExportNaming::SourceBasename,
                    collisions->currentIndex() ? BatchExportCollision::Suffix
                                               : BatchExportCollision::Skip);
                int eligible = 0;
                for (const auto& item : plan->items) {
                    QString identity = QString::fromStdString(item.photo.toString());
                    if (item.variant)
                        identity += QStringLiteral(" / ")
                            + QString::fromStdString(item.variant->key.id.toString());
                    auto* row = new QTreeWidgetItem(rows,
                        { identity, displayPath(item.destination.filename()),
                            item.issue.isEmpty()
                                ? (item.disambiguated ? tr("Renamed — verification pending")
                                                      : tr("Verification pending"))
                                : item.issue });
                    QStringList revisions;
                    for (const auto& source : item.sources)
                        revisions.append(displayPath(source.asset.path())
                            + QStringLiteral(" SHA-256 ")
                            + QString::fromStdString(
                                source.asset.fingerprint().contentHash.toHex()));
                    row->setToolTip(0, revisions.join(QLatin1Char('\n')));
                    if (item.issue.isEmpty())
                        ++eligible;
                }
                summary->setText(
                    tr("%1 planned exports, %2 skipped. Sources and saved recipes will be verified "
                       "at execution. Existing files will be preserved.")
                        .arg(eligible)
                        .arg(int(plan->items.size()) - eligible));
                apply->setEnabled(eligible > 0);
            }
            catch (const std::exception& error) {
                summary->setText(QString::fromUtf8(error.what()));
            }
        };
        connect(naming, qOverload<int>(&QComboBox::currentIndexChanged), &review,
            [&](int) { refresh(); });
        connect(collisions, qOverload<int>(&QComboBox::currentIndexChanged), &review,
            [&](int) { refresh(); });
        connect(quality, qOverload<int>(&QSpinBox::valueChanged), &review, [&](int) { refresh(); });
        connect(edge, qOverload<int>(&QSpinBox::valueChanged), &review, [&](int) { refresh(); });
        connect(path, &QLineEdit::textChanged, &review, [&](const QString&) {
            plan.reset();
            rows->clear();
            apply->setEnabled(false);
            summary->setText(tr("Review destination after finishing entry."));
        });
        connect(path, &QLineEdit::editingFinished, &review, [&] { if (!plan) refresh(); });
        connect(browse, &QPushButton::clicked, &review, [&] {
            const auto chosen = QFileDialog::getExistingDirectory(&review, tr("Batch JPEG destination"), path->text());
            if (!chosen.isEmpty()) { path->setText(chosen); refresh(); }
        });
        refresh();
        if (review.exec() != QDialog::Accepted || library_.get() != session
            || !editTransferAvailable() || !plan
            || std::none_of(plan->items.begin(), plan->items.end(), [](const BatchExportItem& item) { return item.issue.isEmpty(); }))
            return;

        // Give the sequential export worker exclusive access to large developed rasters.
        batchExportCancel_ = std::make_shared<std::atomic<bool>>(false);
        const auto cancel = batchExportCancel_;
        thumbnailDelegate_->setExportPaused(true);
        previewLoader_->clear();
        preview_.reset();
        photoPreview_->showPreview({}, tr("Batch export in progress"));
        photoHistogram_->showHistogram({});
        struct BatchProgress final {
            std::atomic<int> processed { 0 };
            std::vector<BatchExportItemResult> results;
            QString failure;
        };
        const auto state = std::make_shared<BatchProgress>();
        const int total = int(plan->items.size());
        auto* progressDialog = new QDialog(this);
        progressDialog->setObjectName(QStringLiteral("batchExportProgress"));
        progressDialog->setWindowTitle(tr("Batch JPEG Export"));
        progressDialog->setWindowModality(Qt::WindowModal);
        auto* progressLayout = new QVBoxLayout(progressDialog);
        auto* progressLabel
            = new QLabel(tr("Waiting for current render work to finish…"), progressDialog);
        auto* bar = new QProgressBar(progressDialog);
        bar->setRange(0, total);
        auto* cancelButton = new QPushButton(tr("Cancel"), progressDialog);
        progressLayout->addWidget(progressLabel);
        progressLayout->addWidget(bar);
        progressLayout->addWidget(cancelButton);
        auto* worker = QThread::create([plan = std::move(*plan), cancel, state] {
            try {
                state->results = executeBatchExport(
                    plan, [cancel] { return cancel->load(); },
                    [state](const BatchExportItemResult&) { ++state->processed; });
            }
            catch (const std::exception& error) {
                state->failure = QString::fromUtf8(error.what());
            }
        });
        worker->setParent(this);
        exportWorker_ = worker;
        const auto stop = [cancel, worker, cancelButton, progressLabel] {
            cancel->store(true);
            worker->requestInterruption();
            cancelButton->setEnabled(false);
            progressLabel->setText(QObject::tr("Cancelling at a safe point…"));
        };
        connect(cancelButton, &QPushButton::clicked, progressDialog, stop);
        connect(progressDialog, &QDialog::rejected, this, stop);
        auto* progressTimer = new QTimer(progressDialog);
        progressTimer->setInterval(40);
        connect(progressTimer, &QTimer::timeout, this, [=] {
            if (!worker->isRunning() && state->processed.load() == 0 && !previewLoader_->loading()
                && !thumbnailDelegate_->sourceThumbnailWorkActive()
                && !thumbnailDelegate_->editedThumbnailWorkActive()) {
                if (!worker->isFinished())
                    worker->start();
            }
            bar->setValue(state->processed.load());
            if (worker->isRunning() && !cancel->load())
                progressLabel->setText(
                    tr("%1 of %2 Photos processed").arg(state->processed.load()).arg(total));
        });
        connect(worker, &QThread::finished, this, [=] {
            progressTimer->stop();
            worker->wait();
            exportWorker_ = nullptr;
            batchExportCancel_.reset();
            worker->deleteLater();
            progressDialog->hide();
            progressDialog->deleteLater();
            thumbnailDelegate_->setExportPaused(false);
            if (!closeWhenIdle_)
                showPhotoDetails(photoList_->currentIndex());
            updateImportControls();
            int exported = 0, skipped = 0, failed = 0, cancelledCount = 0;
            QStringList details;
            for (const auto& result : state->results) {
                QString status;
                switch (result.status) {
                case BatchExportStatus::Exported:
                    ++exported;
                    status = tr("Exported");
                    break;
                case BatchExportStatus::Skipped:
                    ++skipped;
                    status = tr("Skipped");
                    break;
                case BatchExportStatus::Failed:
                    ++failed;
                    status = tr("Failed");
                    break;
                case BatchExportStatus::Cancelled:
                    ++cancelledCount;
                    status = tr("Cancelled");
                    break;
                }
                const auto name = result.destination.empty()
                    ? QString::fromStdString(result.photo.toString())
                    : displayPath(result.destination);
                details.append(status + QStringLiteral(": ") + name
                    + (result.detail.isEmpty() ? QString {}
                                               : QStringLiteral(" — ") + result.detail));
            }
            if (!state->failure.isEmpty())
                details.append(state->failure);
            failed += total - exported - skipped - failed - cancelledCount;
            const auto message = tr("Exported %1, skipped %2, failed %3, cancelled %4.")
                                     .arg(exported)
                                     .arg(skipped)
                                     .arg(failed)
                                     .arg(cancelledCount);
            statusBar()->showMessage(message, 10000);
            if (!closeWhenIdle_) {
                QMessageBox report(QMessageBox::Information, tr("Batch JPEG Export"), message,
                    QMessageBox::Ok, this);
                report.setDetailedText(details.join(QLatin1Char('\n')));
                report.exec();
            }
            closeIfReady();
        });
        updateImportControls();
        progressDialog->show();
        progressTimer->start();
    }

    void MainWindow::chooseJpegExport()
    {
        if (!previewMatchesEdit()) {
            return;
        }
        const auto* session = library_.get();
        const QPersistentModelIndex selected { photoList_->currentIndex() };
        const auto variant = *editVariant_;
        const auto recipe = preview_->recipe;
        const auto source = *preview_->source;
        QFileDialog dialog { this, tr("Export JPEG"), QFileInfo(catalogPath()).absolutePath(),
            tr("JPEG images (*.jpg *.jpeg *.jpe)") };
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setFileMode(QFileDialog::AnyFile);
        dialog.setDefaultSuffix(QStringLiteral("jpg"));
        dialog.setOption(QFileDialog::DontConfirmOverwrite);
        if (dialog.exec() != QDialog::Accepted || library_.get() != session
            || selected != photoList_->currentIndex() || editVariant_ != variant
            || !previewMatchesEdit() || preview_->recipe != recipe || *preview_->source != source) {
            return;
        }
        const auto chosen = dialog.selectedFiles().value(0);
        if (chosen.isEmpty()) {
            return;
        }
        std::vector<Asset> assets;
        try {
            const auto saved = library_->variant(variant.id);
            const bool changedSource = saved.source != source.interpretation;
            if (saved.key != variant || saved.recipe != recipe || changedSource) {
                showPhotoDetails(photoList_->currentIndex());
                statusBar()->showMessage(
                    changedSource ? tr("Variant source changed. The preview must refresh before export.")
                                  : tr("Variant recipe changed. The preview must refresh before export."),
                    8000);
                return;
            }
            assets = library_->assetsForPhoto(variant.photoId);
        }
        catch (const std::exception& failure) {
            statusBar()->showMessage(
                tr("Could not load the export source. %1").arg(QString::fromUtf8(failure.what())),
                8000);
            return;
        }
        const auto outcome = std::make_shared<ExportOutcome>();
        const JpegExportOptions options { jpegQuality_->value(), jpegResizeEdge_->value() };
        auto* worker = QThread::create([assets = std::move(assets), recipe, source,
                                           chosen, options, outcome, raw = preview_->rawRaster] {
            try {
                outcome->result
                    = exportPhotoJpeg(assets, recipe, source, nativePath(chosen), options, raw);
            }
            catch (const std::filesystem::filesystem_error& failure) {
                outcome->error = failure.code() == std::errc::file_exists
                    ? tr("An entry already exists at that location. Choose a new filename.")
                    : QString::fromLocal8Bit(failure.what());
            }
            catch (const std::exception& failure) {
                outcome->error = QString::fromUtf8(failure.what());
            }
        });
        worker->setParent(this);
        exportWorker_ = worker;
        connect(worker, &QThread::finished, this, [this, worker, selected, chosen, outcome] {
            worker->wait();
            exportWorker_ = nullptr;
            worker->deleteLater();
            QString message;
            if (outcome->result == JpegExportResult::Published) {
                message = tr("JPEG exported to %1").arg(chosen);
            }
            else if (outcome->result) {
                if (selected.isValid() && selected == photoList_->currentIndex()) {
                    // A pending save owns the session. Its completion will refresh this selection.
                    if (editSaveWorker_) {
                        refreshAfterSave_ = true;
                        previewLoader_->clear();
                        preview_.reset();
                        photoPreview_->showPreview({}, tr("Loading preview..."));
                        photoHistogram_->showHistogram({});
                    }
                    else {
                        showPhotoDetails(photoList_->currentIndex());
                    }
                }
                switch (*outcome->result) {
                case JpegExportResult::SourceChanged:
                    message = tr("Source changed on disk. The preview must refresh before export.");
                    break;
                case JpegExportResult::CompanionChanged:
                    message = tr("The selected source asset changed. The preview must refresh "
                                 "before export.");
                    break;
                case JpegExportResult::SourceUnavailable:
                    message = tr("Could not decode the export source. Refresh the preview when it "
                                 "is available.");
                    break;
                case JpegExportResult::Published:
                    break;
                }
            }
            else {
                message = tr("Could not export JPEG. %1").arg(outcome->error);
            }
            updateEditControls();
            statusBar()->showMessage(message, 8000);
            closeIfReady();
        });
        updateEditControls();
        statusBar()->showMessage(tr("Exporting JPEG..."));
        worker->start();
    }

    void MainWindow::updateRelinkControl()
    {
        const auto* row = assetList_->currentItem();
        relinkAssetButton_->setEnabled(
            library_ && !catalogBusy() && !metadataBatchWorker_ && row
            && row->data(0, Qt::UserRole).toBool());
    }

    void MainWindow::chooseAssetReplacement()
    {
        if (!relinkAssetButton_->isEnabled()) {
            return;
        }
        const auto row = assetList_->indexOfTopLevelItem(assetList_->currentItem());
        const auto asset = displayedAssets_.at(static_cast<std::size_t>(row));
        const QPersistentModelIndex reviewedPhoto { photoList_->currentIndex() };
        const auto* session = library_.get();
        const auto chosen = QFileDialog::getOpenFileName(this,
            tr("Locate Replacement for %1").arg(displayPath(asset.path().filename())),
            QFileInfo(catalogPath()).absolutePath(), tr("All files (*)"));
        if (chosen.isEmpty() || library_.get() != session || catalogBusy()) {
            return;
        }

        const auto outcome = std::make_shared<RelinkOutcome>();
        auto* worker = QThread::create([session, asset, path = nativePath(chosen), outcome] {
            try {
                outcome->asset = session->relinkMissingAsset(asset, path);
            }
            catch (const std::exception& error) {
                outcome->error = QString::fromUtf8(error.what());
            }
        });
        worker->setParent(this);
        relinkWorker_ = worker;
        connect(worker, &QThread::finished, this, [this, worker, outcome, reviewedPhoto, asset] {
            worker->wait();
            relinkWorker_ = nullptr;
            worker->deleteLater();
            statusBar()->clearMessage();
            const auto selected = photoList_->currentIndex();
            if (outcome->asset) {
                photoModel_->updateAssetPath(reviewedPhoto, asset, *outcome->asset);
                statusBar()->showMessage(tr("Asset relinked."), 5000);
            }
            showPhotoDetails(selected);
            updateImportControls();
            if (!outcome->error.isEmpty()) {
                QMessageBox warning { QMessageBox::Warning, tr("Could not relink asset"),
                    outcome->error, QMessageBox::Ok, this };
                warning.setTextFormat(Qt::PlainText);
                warning.exec();
            }
        });
        updateImportControls();
        statusBar()->showMessage(tr("Verifying replacement file..."));
        worker->start();
    }

} // namespace afterimage::frontend
