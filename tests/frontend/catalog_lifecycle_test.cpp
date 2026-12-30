#include "frontend/main_window.hpp"
#include "frontend/asset_metadata_view.hpp"
#include "frontend/catalog_photo_model.hpp"
#include "frontend/edited_thumbnail.hpp"
#include "frontend/export_file.hpp"
#include "frontend/batch_export.hpp"
#include "frontend/photo_preview.hpp"
#include "frontend/photo_edit.hpp"
#include "frontend/photo_histogram_view.hpp"
#include "frontend/thumbnail_delegate.hpp"
#include "frontend/thumbnail_cache.hpp"
#include "production_native_study.hpp"
#include "frontend/qt_path.hpp"
#include "frontend/managed_render.hpp"
#include "frontend/film_negative_dialog.hpp"
#include "frontend/monitor_profile_provider.hpp"
#include "imaging/jpeg_icc.hpp"
#include "imaging/romm_rgb.hpp"
#include "imaging/highlights_shadows.hpp"
#include "imaging/saturation_vibrance.hpp"
#include "imaging/raw_asset_metadata.hpp"
#include "core/file_hasher.hpp"
#include "core/file_inspector.hpp"
#include "persistence/sqlite_catalog_repository.hpp"
#include "application/asset_metadata_discovery.hpp"
#include "application/metadata_discovery_batch.hpp"
#include "../persistence/catalog_schema_fixture.hpp"
#include "../application/metadata_fixture.hpp"
#include "../imaging/film_negative_candidate.hpp"
#include "sharpening_study.hpp"
#include "../imaging/sharpening_reference.hpp"

#include <QAction>
#include <QApplication>
#include <QThread>
#include <QSemaphore>
#include <QBuffer>
#include <QCheckBox>
#include <QColorSpace>
#include <QColorTransform>
#include <QComboBox>
#include <QCompleter>
#include <QDataStream>
#include <QDateTime>
#include <QElapsedTimer>
#include <QDoubleSpinBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QImageReader>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QLockFile>
#include <QMessageBox>
#include <QtMath>
#include <QPushButton>
#include <QStatusBar>
#include <QSpinBox>
#include <QSlider>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>

#include <array>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#ifdef _DEBUG
#include <crtdbg.h>
#endif
#else
#include <sys/resource.h>
#endif

namespace {

    void check(bool condition, const char* message)
    {
        if (!condition) {
            throw std::runtime_error(message);
        }
    }

    void checkSuccess(const QString& error, const char* operation)
    {
        if (!error.isEmpty()) {
            throw std::runtime_error(
                std::string { operation } + ": " + error.toUtf8().toStdString());
        }
    }

    void writeFixture(const QString& path, const QByteArray& contents = "sample")
    {
        QFile file { path };
        check(file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size(),
            "Cannot write an asset fixture.");
    }

    QByteArray readFixture(const QString& path)
    {
        QFile file { path };
        check(file.open(QIODevice::ReadOnly), "Cannot read an asset fixture.");
        return file.readAll();
    }

    afterimage::imaging::ProfileInput readJpegProfile(const QString& path)
    {
        const auto bytes = readFixture(path);
        return afterimage::imaging::jpegIccProfile(bytes.constData(), bytes.size());
    }

    void makeSchemaTenFixture(const QString& catalog)
    {
        afterimage::SqliteDatabase legacy { afterimage::frontend::nativePath(catalog) };
        afterimage::test::removeAssetMetadataStorage(legacy);
        legacy.execute("ALTER TABLE photo_variants DROP COLUMN encoded_color_version;"
                       "PRAGMA user_version = 10;");
    }

    template <typename Ready> void waitFor(Ready ready, const char* message, int deadlineMs = 5000)
    {
        QEventLoop loop;
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
            if (ready()) {
                loop.quit();
            }
        });
        if (!ready()) {
            QTimer::singleShot(deadlineMs, &loop, &QEventLoop::quit);
            poll.start(5);
            loop.exec();
        }
        check(ready(), message);
    }

    void makeSchemaNineFixture(const QString& catalog)
    {
        afterimage::SqliteDatabase legacy { afterimage::frontend::nativePath(catalog) };
        afterimage::test::removeAssetMetadataStorage(legacy);
        legacy.execute("ALTER TABLE photo_variants DROP COLUMN encoded_color_version;"
                       "ALTER TABLE photo_variants DROP COLUMN raw_source_mode;"
                       "ALTER TABLE photo_variants DROP COLUMN source_version;"
                       "PRAGMA user_version = 9;");
    }

    void checkAssetMetadata(afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using namespace afterimage;
        using afterimage::frontend::nativePath;
        const auto path = root.filePath(QStringLiteral("metadata.jpg"));
        const auto catalog = root.filePath(QStringLiteral("metadata.db"));
        QImage image(8, 8, QImage::Format_RGB32);
        image.fill(Qt::lightGray);
        check(image.save(path, "JPEG"), "Could not encode the metadata test photograph.");
        auto bytes = readFixture(path);
        const auto app = test::metadataExif("")
            + test::metadataXmp("<xmp:Rating>4</xmp:Rating><dc:title><rdf:Alt>"
                                "<rdf:li xml:lang=\"x-default\">Winter sunset</rdf:li>"
                                "</rdf:Alt></dc:title>");
        bytes.insert(2, QByteArray(app.data(), static_cast<int>(app.size())));
        writeFixture(path, bytes);
        auto library = LibrarySession::create(nativePath(catalog));
        const auto result = library->importPlan(library->previewImport({ nativePath(path) }));
        check(result.imported.size() == 1, "Could not import the metadata test photograph.");
        const auto photo = result.imported.front().result.photoId;
        const auto asset = library->assetsForPhoto(photo).front();
        check(!library->assetMetadata(asset.id()), "Import should leave metadata undiscovered.");
        checkSuccess(window.openCatalog(catalog), "Opening the metadata test catalog");
        auto* values = window.findChild<QTreeWidget*>(QStringLiteral("assetMetadataValues"));
        auto* status = window.findChild<QLabel*>(QStringLiteral("assetMetadataStatus"));
        check(values && status, "Library Details is missing asset metadata controls.");
        waitFor([&] { return values->topLevelItemCount() > 0; },
            "Library Details did not show metadata.");
        const auto lookup = [values](const QString& name) {
            const auto found = values->findItems(name, Qt::MatchExactly);
            return found.isEmpty() ? QString { } : found.front()->text(1);
        };
        check(lookup(QStringLiteral("Camera model")) == QStringLiteral("D40"),
            "Camera model was incorrect.");
        check(lookup(QStringLiteral("Exposure")) == QStringLiteral("1/250 s"),
            "Shutter formatting was incorrect.");
        check(lookup(QStringLiteral("Captured")).endsWith(QStringLiteral("(timezone unknown)")),
            "Unknown capture offset was hidden or fabricated.");
        check(lookup(QStringLiteral("Embedded rating")) == QStringLiteral("4"),
            "Embedded rating was missing.");
        const auto saved = library->assetMetadata(asset.id());
        check(saved && saved->contentHash == Sha256FileHasher { }.hashFile(nativePath(path)),
            "Library Details did not persist source-scoped metadata.");
        check(library->listPhotos().front().photo.rating() == 0,
            "Embedded rating changed the catalog rating.");
        const Photo unknown { PhotoId::generate() };
        const Asset undiscovered { AssetId::generate(), unknown.id(), nativePath(path),
            AssetRole::Primary, asset.fingerprint() };
        SqliteCatalogRepository(nativePath(catalog)).addPhotoWithAssets(unknown, { undiscovered });
        const Photo knownNonMatch { PhotoId::generate() };
        const Asset known { AssetId::generate(), knownNonMatch.id(), nativePath(path),
            AssetRole::Primary, asset.fingerprint() };
        SqliteCatalogRepository(nativePath(catalog)).addPhotoWithAssets(knownNonMatch, { known });
        library->saveAssetMetadata(known,
            { known.id(), known.fingerprint().contentHash, metadataDiscoveryVersion,
                { MetadataStatus::Absent, { } } });
        auto* modelFilter = window.findChild<QLineEdit*>(QStringLiteral("metadataModel"));
        auto* apply = window.findChild<QPushButton*>(QStringLiteral("applyMetadataFilters"));
        auto* toggle = window.findChild<QPushButton*>(QStringLiteral("toggleMetadataFilters"));
        auto* message = window.findChild<QLabel*>(QStringLiteral("browserMessage"));
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        auto* exportButton = window.findChild<QPushButton*>(QStringLiteral("exportJpeg"));
        auto* search = window.findChild<QLineEdit*>(QStringLiteral("descriptiveMetadataSearch"));
        check(modelFilter && apply && toggle && message && list && exportButton && search,
            "Metadata filter controls are missing.");
        toggle->click();
        const auto* suggestions = modelFilter->completer()->model();
        check(suggestions->rowCount() == 1
                && suggestions->index(0, 0).data().toString() == QStringLiteral("D40"),
            "Camera filter suggestions did not use original representative metadata.");
        waitFor([&] { return exportButton->isEnabled(); },
            "Metadata fixture preview did not authorize export.");
        auto* refresh = window.findChild<QPushButton*>(QStringLiteral("refreshAssetMetadata"));
        check(refresh, "Metadata refresh is missing.");
        const auto sidecar = path + QStringLiteral(".XMP");
        const auto packet = QByteArray::fromStdString(test::xmpPacket(
            "<dc:description><rdf:Alt><rdf:li xml:lang=\"x-default\"/></rdf:Alt></dc:description>"
            "<xmp:Rating>2</xmp:Rating><dc:subject><rdf:Bag>"
            "<rdf:li>Sidecar keyword</rdf:li></rdf:Bag></dc:subject>"));
        writeFixture(sidecar, packet);
        refresh->click();
        waitFor([&] { return lookup(QStringLiteral("Keywords")) == QStringLiteral("Sidecar keyword"); },
            "Library Details did not show the sidecar keyword.");
        check(lookup(QStringLiteral("Caption")) == QStringLiteral("(empty)")
                && lookup(QStringLiteral("Embedded rating")) == QStringLiteral("2")
                && exportButton->isEnabled(),
            "Sidecar precedence or preview authorization is incorrect.");
        check(readFixture(sidecar) == packet && readFixture(path) == bytes,
            "Sidecar discovery wrote to the image or sidecar.");
        check(QFile::remove(sidecar), "The sidecar fixture could not be removed.");
        refresh->click();
        waitFor([&] { return lookup(QStringLiteral("Embedded rating")) == QStringLiteral("4"); },
            "A missing sidecar did not restore embedded metadata.");
        check(lookup(QStringLiteral("XMP sidecar")).contains(QStringLiteral("missing"))
                && exportButton->isEnabled(),
            "Sidecar removal was not diagnosed or invalidated the preview.");
        search->setText(QStringLiteral("SUNSET"));
        check(QMetaObject::invokeMethod(search, "returnPressed"), "Could not submit search.");
        check(list->model()->rowCount() == 1 && exportButton->isEnabled()
                && lookup(QStringLiteral("Title")) == QStringLiteral("Winter sunset")
                && message->text().contains(QStringLiteral("Matching photos: 1"))
                && message->text().contains(QStringLiteral("evaluated for 1"))
                && !library->assetMetadata(undiscovered.id()),
            "Search changed discovery, the selected preview, or the incomplete result count.");
        search->setText(QStringLiteral("sun"));
        check(QMetaObject::invokeMethod(search, "returnPressed"), "Could not submit search.");
        check(list->model()->rowCount() == 0
                && message->text().contains(QStringLiteral("Matching photos: 0"))
                && message->text().contains(QStringLiteral("evaluated for 1")),
            "Search matched a prefix or hid incomplete discovery.");
        search->clear();
        modelFilter->setText(QStringLiteral("d40"));
        apply->click();
        waitFor([&] { return exportButton->isEnabled(); }, "Filtered preview did not recover.");
        check(list->model()->rowCount() == 1 && exportButton->isEnabled(),
            "Metadata filtering lost a matching photo or its current preview authorization.");
        check(message->text().contains(QStringLiteral("Matching photos: 1"))
                && message->text().contains(QStringLiteral("evaluated for 1")),
            "Metadata filtering did not report the one unevaluated photo.");
        check(lookup(QStringLiteral("Camera model")) == QStringLiteral("D40"),
            "Metadata filtering changed the original camera model spelling.");
        modelFilter->setText(QStringLiteral("another camera"));
        apply->click();
        check(list->model()->rowCount() == 0
                && message->text().contains(QStringLiteral("Matching photos: 0"))
                && message->text().contains(QStringLiteral("evaluated for 1")),
            "A zero-match metadata query hid incomplete discovery.");
        check(
            !library->assetMetadata(undiscovered.id()), "Filtering discovered an unselected JPEG.");
        check(readFixture(path) == bytes, "Library Details modified the original JPEG.");
        window.closeCatalog();
    }

    void checkManualFilmRolls(afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto catalog = root.filePath("film-rolls.db");
        auto library = LibrarySession::create(nativePath(catalog));
        std::vector<std::filesystem::path> paths;
        for(int i=0;i<4;++i) {
            const auto path = root.filePath(QStringLiteral("roll-%1.jpg").arg(i));
            QImage image(17,13,QImage::Format_RGB32);
            image.fill(QColor(30*i,50,120));
            check(image.save(path,"JPEG"),"Could not create roll fixture.");
            paths.push_back(nativePath(path));
        }
        check(library->importPlan(library->previewImport(paths)).imported.size()==4,"Roll fixture import failed.");
        const auto roll=library->createFilmRoll({"Roll A","HP5","35 mm",400,{}});
        const auto photos=library->listPhotos();
        library->assignFilmRoll(roll.id,{photos[0].photo.id(),photos[1].photo.id(),photos[2].photo.id()},false);
        library->setFilmRollFrames(roll.id,{{photos[0].photo.id(),{},7},{photos[1].photo.id(),{},8}});
        checkSuccess(window.openCatalog(catalog),"Open roll fixture");
        auto* scope=window.findChild<QComboBox*>("filmRollScope");
        auto* list=window.findChild<QListView*>("photoList");
        auto* model=dynamic_cast<CatalogPhotoModel*>(list->model());
        auto* sort=window.findChild<QComboBox*>("librarySort");
        auto* command=window.findChild<QAction*>("numberSelectedFrames");
        check(scope && model && sort && command && scope->count()==2,"Film-roll navigation unavailable.");
        scope->setCurrentIndex(1);
        check(model->rowCount()==3 && !sort->isEnabled(),"Film-roll scope did not use frame order.");
        check(model->photoAt(model->index(0,0))->frameNumber==7 && model->photoAt(model->index(1,0))->frameNumber==8,
            "Existing frames are not in numeric order.");
        const auto first=model->photoAt(model->index(0,0))->photo.id();
        const auto third=model->photoAt(model->index(2,0))->photo.id();
        auto* selection=list->selectionModel();
        selection->clearSelection();
        selection->select(model->index(2,0),QItemSelectionModel::Select);
        selection->select(model->index(0,0),QItemSelectionModel::Select);
        check(command->isEnabled(),"Sequential frame action unavailable for two selected members.");
        const auto number=[&](int start,bool apply,bool expectedPreview) {
            QTimer timer;timer.setInterval(10);int stage=0;
            QObject::connect(&timer,&QTimer::timeout,&window,[&] {
                auto* modal=QApplication::activeModalWidget();
                if(stage==0) {
                    if(auto* input=qobject_cast<QInputDialog*>(modal)) { input->setIntValue(start);input->accept(); stage=1; }
                } else if(stage==1 && modal && modal->objectName()=="filmFrameAssignmentPreview") {
                    auto* preview=qobject_cast<QDialog*>(modal);stage=2;
                    if(apply)preview->accept();else preview->reject();
                }
            });
            timer.start();command->trigger();timer.stop();
            check(stage==(expectedPreview?2:1),"Unexpected sequential numbering preview state.");
        };
        number(1,false,true);
        check(library->filmRollMember(first)->frame==7 && !library->filmRollMember(third)->frame,"Cancel changed frame numbers.");
        number(8,true,false);
        check(library->filmRollMember(first)->frame==7,"Conflicting frame number changed a selected photo.");
        number(1,true,true);
        check(library->filmRollMember(first)->frame==1 && library->filmRollMember(third)->frame==2,
            "Sequential numbering used selection-click order instead of Library order.");
        check(library->filmRollMember(photos[1].photo.id())->frame==8,"Sequential numbering modified an unselected frame.");
        check(model->photoAt(model->index(0,0))->photo.id()==first && model->photoAt(model->index(1,0))->photo.id()==third,
            "Roll did not refresh in frame order.");
        const auto firstVariant = library->variantsForPhoto(first).front();
        const auto thirdVariant = library->variantsForPhoto(third).front();
        const auto virtualCopy = library->createVirtualCopy(thirdVariant.key.id);
        const auto thumbnailCache = ThumbnailCache(root.filePath("batch-edited-cache"), editedThumbnailBudget);
        const auto thumbnailNamespace = ThumbnailCache::catalogNamespace(catalog);
        const auto previousTile = loadEditedThumbnail(nativePath(catalog), third,
            thumbnailNamespace, thumbnailCache);
        check(previousTile.outcome == EditedThumbnailOutcome::SourceOnly, "Unexpected edited roll tile before paste.");
        auto edits = firstVariant.recipe;
        edits.exposure = ExposureAdjustment(17);
        library->setVariantRecipe(firstVariant.key.id, edits);
        auto* copyEdits = window.findChild<QAction*>("copyDefaultEdits");
        auto* pasteEdits = window.findChild<QAction*>("pasteDefaultEdits");
        check(copyEdits && pasteEdits, "Edit transfer menu actions missing.");
        selection->clearSelection();
        selection->select(model->index(0,0), QItemSelectionModel::Select);
        const auto answerDialog = [&](QAction* action, const char* name, bool accept) {
            QTimer timer;
            timer.setInterval(10);
            bool visited = false;
            QObject::connect(&timer, &QTimer::timeout, &window, [&] {
                auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                if (!modal) return;
                if (modal->objectName() != QString::fromLatin1(name)) { modal->reject(); return; }
                visited = true;
                if (accept) modal->accept(); else modal->reject();
            });
            timer.start(); action->trigger(); timer.stop();
            check(visited, "Expected edit transfer review did not appear.");
        };
        answerDialog(copyEdits, "copyEditsDialog", true);
        edits.exposure = ExposureAdjustment(-8);
        library->setVariantRecipe(firstVariant.key.id, edits);
        selection->clearSelection();
        selection->select(model->index(1,0), QItemSelectionModel::Select);
        selection->select(model->index(2,0), QItemSelectionModel::Select);
        answerDialog(pasteEdits, "pasteEditsReview", false);
        check(library->variant(thirdVariant.key.id).recipe == thirdVariant.recipe,
            "Cancelled edit paste changed a target.");
        answerDialog(pasteEdits, "pasteEditsReview", true);
        check(library->variant(thirdVariant.key.id).recipe.exposure.tenths() == 17,
            "Pasted edit did not use the copied committed snapshot.");
        check(library->variant(virtualCopy.key.id).recipe == virtualCopy.recipe,
            "Batch paste changed an unrelated virtual copy.");
        check(library->variant(firstVariant.key.id).recipe == edits,
            "Batch paste changed an unselected source.");
        const auto pastedTile = loadEditedThumbnail(nativePath(catalog), third,
            thumbnailNamespace, thumbnailCache, &previousTile);
        check(pastedTile.outcome == EditedThumbnailOutcome::Rendered && pastedTile.key
            && pastedTile.variant && pastedTile.variant->recipe == library->variant(thirdVariant.key.id).recipe,
            "Edited-thumbnail request reused a stale pre-paste recipe.");
        auto* undo = window.findChild<QAction*>("undoEdit");
        auto* redo = window.findChild<QAction*>("redoEdit");
        check(undo && redo && undo->isEnabled() && undo->text().contains("2 Variants"),"Batch history action unavailable.");
        const auto confirmHistory = [&](QAction* action, bool confirm) {
            bool visited = false;
            QTimer timer;
            QObject::connect(&timer,&QTimer::timeout,&window,[&] {
                if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                    visited = true;
                    dialog->button(confirm ? QMessageBox::Yes : QMessageBox::Cancel)->click();
                }
            });
            timer.start(10); action->trigger(); timer.stop();
            check(visited,"Batch undo/redo did not request confirmation.");
        };
        confirmHistory(undo,false);
        check(library->variant(thirdVariant.key.id).recipe.exposure.tenths()==17,"Cancelled undo changed the target.");
        confirmHistory(undo,true);
        check(library->variant(thirdVariant.key.id).recipe==thirdVariant.recipe && redo->isEnabled(),"Batch undo failed.");
        const auto undoneTile=loadEditedThumbnail(nativePath(catalog),third,thumbnailNamespace,thumbnailCache,&pastedTile);
        check(undoneTile.outcome==EditedThumbnailOutcome::SourceOnly,"Undo retained an edited tile for an identity recipe.");
        confirmHistory(redo,true);
        check(library->variant(thirdVariant.key.id).recipe.exposure.tenths()==17,"Batch redo failed.");
        check(library->variant(virtualCopy.key.id).recipe==virtualCopy.recipe,"Batch history modified an unrelated copy.");
        scope->setCurrentIndex(0);
        check(model->rowCount()==4 && sort->isEnabled(),"Leaving roll did not restore All Photos.");
        window.closeCatalog();
    }

    void checkUndoRedo(afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto catalog=root.filePath("undo.db"), file=root.filePath("undo.jpg");
        QImage fixture(48,32,QImage::Format_RGB32);
        fixture.fill(QColor(70,120,180));
        check(fixture.save(file,"JPEG"),"Could not create undo JPEG.");
        auto library=LibrarySession::create(nativePath(catalog));
        const auto photo=library->importPlan(library->previewImport({nativePath(file)})).imported.front().result.photoId;
        const auto variant=library->variantsForPhoto(photo).front();
        const auto digest=Sha256FileHasher{}.hashFile(nativePath(file));
        checkSuccess(window.openCatalog(catalog),"Open undo fixture");
        auto* undo=window.findChild<QAction*>("undoEdit");
        auto* redo=window.findChild<QAction*>("redoEdit");
        auto* exposure=window.findChild<QDoubleSpinBox*>("photoExposure");
        auto* slider=window.findChild<QSlider*>("highlightsSlider");
        auto* exportButton=window.findChild<QPushButton*>("exportJpeg");
        auto* crop=window.findChild<QPushButton*>("beginCrop");
        auto* search=window.findChild<QLineEdit*>("descriptiveMetadataSearch");
        check(undo && redo && exposure && slider && exportButton && search && crop,"Undo controls unavailable.");
        check(undo->shortcuts().contains(QKeySequence(Qt::CTRL | Qt::Key_Z)) && !redo->shortcuts().empty(),
            "Standard history keyboard shortcuts are unavailable.");
        waitFor([&]{return exportButton->isEnabled();},"Undo fixture preview unavailable.");
        check(!undo->isEnabled() && !redo->isEnabled(),"New catalog inherited history.");
        exposure->setValue(0.7);
        waitFor([&]{return undo->isEnabled() && exportButton->isEnabled();},"Exposure commit did not enter history.");
        const auto edited=library->variant(variant.key.id).recipe;
        check(edited.exposure.tenths()==7,"Exposure did not persist.");
        search->setFocus();search->insert("test");
        QKeyEvent textUndo(QEvent::KeyPress,Qt::Key_Z,Qt::ControlModifier);
        QApplication::sendEvent(search,&textUndo);
        check(search->text().isEmpty() && library->variant(variant.key.id).recipe==edited,"Text undo changed the recipe.");
        slider->setSliderDown(true);
        slider->setValue(10);slider->setValue(20);slider->setValue(35);
        check(!undo->isEnabled() && library->variant(variant.key.id).recipe==edited,"Tonal draft entered history before release.");
        slider->setSliderDown(false);
        waitFor([&]{return undo->isEnabled() && exportButton->isEnabled();},"Slider gesture did not commit.");
        const auto tonal=library->variant(variant.key.id).recipe;
        check(tonal.highlightsShadows.highlights()==35,"Slider gesture did not save final value.");
        undo->trigger();
        waitFor([&]{return exportButton->isEnabled();},"Undo preview unavailable.");
        check(library->variant(variant.key.id).recipe==edited && slider->value()==0,"Gesture undo did not restore exact prior recipe.");
        redo->trigger();
        waitFor([&]{return exportButton->isEnabled();},"Redo preview unavailable.");
        check(library->variant(variant.key.id).recipe==tonal && slider->value()==35,"Redo did not restore final gesture.");
        undo->trigger();
        undo->trigger();
        waitFor([&]{return exportButton->isEnabled();},"Initial undo preview unavailable.");
        check(library->variant(variant.key.id).recipe==variant.recipe && !undo->isEnabled(),"Gesture produced multiple history entries.");
        exposure->setValue(-0.5);
        waitFor([&]{return undo->isEnabled() && exportButton->isEnabled();},"Branch edit did not commit.");
        check(!redo->isEnabled(),"New edit did not clear redo.");
        crop->click();
        auto* cancel=window.findChild<QPushButton*>("cancelCrop");
        check(cancel && !undo->isEnabled(),"Crop draft did not block history.");
        cancel->click();
        check(undo->isEnabled() && !redo->isEnabled(),"Cancelled crop changed the history branch.");
        check(Sha256FileHasher{}.hashFile(nativePath(file))==digest,"Undo/redo modified the original.");
        window.closeCatalog();
        check(!undo->isEnabled() && !redo->isEnabled(),"Closed catalog retained history actions.");
        checkSuccess(window.openCatalog(catalog),"Reopen undo fixture");
        check(!undo->isEnabled() && !redo->isEnabled(),"Reopened catalog retained session history.");
        window.closeCatalog();
    }

    void checkManualCollections(afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto catalog = root.filePath(QStringLiteral("collections.db"));
        auto library = LibrarySession::create(nativePath(catalog));
        std::vector<std::filesystem::path> paths;
        for (int i = 0; i < 3; ++i) {
            const auto path = root.filePath(QStringLiteral("collection-image-%1.jpg").arg(i));
            QImage image(12, 8, QImage::Format_RGB32);
            image.fill(QColor(35 * i, 40, 90));
            check(image.save(path, "JPEG"), "Could not create collection fixture JPEG.");
            paths.push_back(nativePath(path));
        }
        check(library->importPlan(library->previewImport(paths)).imported.size() == 3,
            "Collection fixtures did not import.");
        checkSuccess(window.openCatalog(catalog), "Opening collection fixture");
        auto* scope = window.findChild<QComboBox*>(QStringLiteral("collectionScope"));
        auto* sort = window.findChild<QComboBox*>(QStringLiteral("librarySort"));
        auto* load = window.findChild<QPushButton*>(QStringLiteral("loadMorePhotos"));
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        auto* model = dynamic_cast<CatalogPhotoModel*>(list->model());
        auto* preview = dynamic_cast<PhotoPreviewView*>(
            window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        auto* exportButton = window.findChild<QPushButton*>(QStringLiteral("exportJpeg"));
        check(scope && sort && load && model && preview && exportButton && scope->count() == 1
                && model->rowCount() == 3,
            "All Photos did not expose the collection fixture.");
        waitFor([&] { return exportButton->isEnabled(); }, "Collection fixture did not preview.");
        const auto photo = model->photoAt(list->currentIndex())->photo.id();
        const auto variant = library->variantsForPhoto(photo).front();
        const auto originalPreview = preview->image();
        const auto originalWorking = preview->workingPreview();
        check(originalWorking && !originalWorking->pixels.empty(),
            "The collection fixture had no canonical working pixels.");
        const auto action = [&](const char* name) {
            auto* found = window.findChild<QAction*>(QString::fromLatin1(name));
            check(found && found->isEnabled(), "A collection action was unavailable.");
            return found;
        };
        const auto input = [&](const char* actionName, const QString& value, bool item = false) {
            auto* command = action(actionName);
            bool handled = false;
            QTimer::singleShot(0, &window, [&] {
                if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                    if (item)
                        dialog->setComboBoxItems({ value });
                    dialog->setTextValue(value);
                    dialog->accept();
                    handled = true;
                }
            });
            command->trigger();
            check(handled, "The collection dialog did not accept its input.");
        };
        input("createCollection", QStringLiteral("Portfolio"));
        check(scope->count() == 2 && scope->currentIndex() == 0,
            "Creating a collection switched away from the current selection.");
        const auto id = library->listCollections().front().id;
        auto* selection = list->selectionModel();
        selection->select(model->index(1, 0), QItemSelectionModel::Select);
        check(selection->selectedIndexes().size() == 2,
            "Library did not retain two selected Photos.");
        input("addCollectionPhotos", QStringLiteral("Portfolio"), true);
        check(library->collectionPhotoCount(id) == 2 && exportButton->isEnabled(),
            "Adding selected Photos did not preserve membership or authorization.");
        scope->setCurrentIndex(1);
        check(model->rowCount() == 2 && selection->selectedIndexes().size() == 2
                && model->photoAt(list->currentIndex())->photo.id() == photo
                && exportButton->isEnabled() && preview->image() == originalPreview
                && preview->workingPreview() == originalWorking,
            "Switching scope changed surviving selection, preview pixels, or authorization.");
        for (int row = 0; row < model->rowCount(); ++row) {
            const auto member = model->photoAt(model->index(row, 0))->photo.id();
            const auto asset = library->assetsForPhoto(member).front();
            library->saveAssetMetadata(asset,
                { asset.id(), asset.fingerprint().contentHash, metadataDiscoveryVersion,
                    { MetadataStatus::Ready,
                        { { MetadataField::Captured,
                            member == photo ? "2026-12-04T09:00:00-08:00"
                                            : "2026-12-04T11:00:00+05:00",
                            { MetadataStandard::Exif, MetadataLocation::Embedded,
                                "DateTimeOriginal" },
                            false, { } } } } });
        }
        sort->setCurrentIndex(1);
        check(list->currentIndex().row() == 0, "Oldest-first lost the local-time order.");
        sort->setCurrentIndex(2);
        check(list->currentIndex().row() == 1 && selection->selectedIndexes().size() == 2
                && model->photoAt(list->currentIndex())->photo.id() == photo
                && preview->workingPreview() == originalWorking && exportButton->isEnabled(),
            "Newest-first changed the selected Photo, render, or export authorization.");
        input("renameCollection", QStringLiteral("Travel"));
        check(library->listCollections().front().id == id
                && scope->currentText() == QStringLiteral("Travel") && exportButton->isEnabled(),
            "Renaming changed collection identity or preview authorization.");
        action("removeCollectionPhotos")->trigger();
        check(model->rowCount() == 0 && library->collectionPhotoCount(id) == 0
                && !exportButton->isEnabled(),
            "Removed members stayed visible in their collection.");
        auto* deletion = action("deleteCollection");
        QTimer::singleShot(0, &window, [] {
            if (auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                dialog->button(QMessageBox::Yes)->click();
        });
        deletion->trigger();
        check(scope->count() == 1 && model->rowCount() == 3 && library->listCollections().empty()
                && library->variant(variant.key.id).recipe == variant.recipe,
            "Collection deletion changed a Photo or Variant.");
        for (int row = 0; row < model->rowCount(); ++row) {
            const auto index = model->index(row, 0);
            if (model->photoAt(index)->photo.id() == photo) {
                list->setCurrentIndex(index);
                break;
            }
        }
        waitFor([&] { return exportButton->isEnabled(); },
            "Reselected Photo did not authorize export.");
        const auto rerendered = preview->workingPreview();
        check(preview->image() == originalPreview && rerendered
                && std::equal(originalWorking->pixels.begin(), originalWorking->pixels.end(),
                    rerendered->pixels.begin(), rerendered->pixels.end(),
                    [](const auto& a, const auto& b) {
                        return a.red == b.red && a.green == b.green && a.blue == b.blue;
                    }),
            "Collection changes altered the canonical or displayed rerendered pixels.");
        const auto source = library->assetsForPhoto(photo).front();
        const auto hash = Sha256FileHasher { }.hashFile(source.path());
        {
            SqliteCatalogRepository repo(nativePath(catalog));
            for (int i = 0; i < 100; ++i) {
                const Photo undated { PhotoId::generate() };
                repo.addPhotoWithAssets(undated,
                    { Asset { AssetId::generate(), undated.id(), source.path(), AssetRole::Primary,
                        source.fingerprint() } });
            }
        }
        sort->setCurrentIndex(1);
        check(model->rowCount() == 100 && load->isEnabled(), "Sorted Library did not page.");
        load->click();
        check(model->rowCount() == 103 && !load->isEnabled() && exportButton->isEnabled()
                && model->photoAt(list->currentIndex())->photo.id() == photo
                && preview->workingPreview() == rerendered
                && Sha256FileHasher { }.hashFile(source.path()) == hash
                && library->variant(variant.key.id).recipe == variant.recipe,
            "Capture-date paging changed selection, source bytes, or the current render.");
        window.closeCatalog();
    }

    void checkBatchMetadata(afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto catalog = root.filePath(QStringLiteral("batch-metadata.db"));
        auto library = LibrarySession::create(nativePath(catalog));
        SqliteCatalogRepository repo(nativePath(catalog));
        const Sha256FileHasher hasher;
        std::vector<Asset> assets;
        for (int n = 1; n <= 3; ++n) {
            const auto path = root.filePath(QStringLiteral("batch-photo-%1.jpg").arg(n));
            QImage image(12, 8, QImage::Format_RGB32);
            image.fill(QColor(40 * n, 70, 90));
            check(image.save(path, "JPEG"), "Could not create batch metadata JPEG.");
            const auto app = test::metadataXmp("<tiff:Model>Batch camera</tiff:Model>"
                "<exif:DateTimeOriginal>2026-12-04T09:00:00-08:00</exif:DateTimeOriginal>"
                "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">Winter sunset</rdf:li></rdf:Alt></dc:title>");
            auto bytes = readFixture(path);
            bytes.insert(2, QByteArray(app.data(), static_cast<int>(app.size())));
            writeFixture(path, bytes);
            const auto id = *PhotoId::parse("00000000-0000-0000-0000-00000000000" + std::to_string(n));
            assets.emplace_back(AssetId::generate(), id, nativePath(path), AssetRole::Primary,
                FileInspector(hasher).inspect(nativePath(path)));
            repo.addPhotoWithAssets(Photo(id), { assets.back() });
        }
        const auto collection = library->createCollection("Batch scope");
        library->addCollectionPhotos(collection.id, { assets[0].photoId(), assets[2].photoId() });
        checkSuccess(window.openCatalog(catalog), "Opening batch metadata fixture");
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        auto* model = dynamic_cast<CatalogPhotoModel*>(list->model());
        auto* discover = window.findChild<QPushButton*>(QStringLiteral("discoverSelectedMetadata"));
        auto* cancel = window.findChild<QPushButton*>(QStringLiteral("cancelMetadataBatch"));
        auto* status = window.findChild<QLabel*>(QStringLiteral("metadataBatchStatus"));
        auto* scope = window.findChild<QComboBox*>(QStringLiteral("collectionScope"));
        auto* sort = window.findChild<QComboBox*>(QStringLiteral("librarySort"));
        auto* search = window.findChild<QLineEdit*>(QStringLiteral("descriptiveMetadataSearch"));
        auto* exportButton = window.findChild<QPushButton*>(QStringLiteral("exportJpeg"));
        auto* preview = dynamic_cast<PhotoPreviewView*>(window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        check(model && discover && cancel && status && scope && sort && search && preview && exportButton,
            "Library batch metadata controls are missing.");
        waitFor([&] { return exportButton->isEnabled() && library->assetMetadata(assets[0].id()); },
            "Batch fixture did not render and discover its original selection.");
        const auto working = preview->workingPreview();
        const auto variant = library->variantsForPhoto(assets[0].photoId()).front();
        const auto xmp = displayPath(assets[0].path()) + QStringLiteral(".xmp");
        const auto packet = QByteArray::fromStdString(test::xmpPacket(
            "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">Winter coast</rdf:li></rdf:Alt></dc:title>"));
        writeFixture(xmp, packet);
        list->selectionModel()->select(model->index(1, 0), QItemSelectionModel::Select);
        discover->click();
        check(cancel->isVisible() && scope->isEnabled() && search->isEnabled(),
            "Batch discovery locked Library navigation or did not expose cancellation.");
        scope->setCurrentIndex(1);
        sort->setCurrentIndex(2);
        search->setText(QStringLiteral("winter"));
        check(QMetaObject::invokeMethod(search, "returnPressed"), "Could not submit batch scope search.");
        waitFor([&] { return status->text().contains(QStringLiteral("2 of 2 processed"))
                            && !cancel->isVisible(); },
            "Batch metadata did not complete its captured selection.");
        check(scope->currentIndex() == 1 && sort->currentIndex() == 2 && model->rowCount() == 1
                && model->photoAt(list->currentIndex())->photo.id() == assets[0].photoId()
                && library->assetMetadata(assets[1].id()) && !library->assetMetadata(assets[2].id())
                && exportButton->isEnabled() && preview->workingPreview() == working
                && library->variant(variant.key.id).recipe == variant.recipe,
            "Batch refresh changed captured selection, current scope, or preview authorization.");
        const auto values = window.findChild<QTreeWidget*>(QStringLiteral("assetMetadataValues"));
        const auto title = values->findItems(QStringLiteral("Title"), Qt::MatchExactly);
        check(title.size() == 1 && title.front()->text(1) == QStringLiteral("Winter coast"),
            "Library Details and the batch result did not use the same committed metadata.");
        check(hasher.hashFile(assets[0].path()) == assets[0].fingerprint().contentHash
                && readFixture(xmp) == packet,
            "Batch discovery modified a JPEG or sidecar.");
        window.closeCatalog();
    }

    void checkBrowser(afterimage::frontend::MainWindow& window, const QTemporaryDir& root,
        const QString& emptyCatalog)
    {
        using namespace afterimage;
        using afterimage::frontend::nativePath;
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        auto* load = window.findChild<QPushButton*>(QStringLiteral("loadMorePhotos"));
        auto* assets = window.findChild<QTreeWidget*>(QStringLiteral("photoAssets"));
        auto* details = window.findChild<QLabel*>(QStringLiteral("detailsMessage"));
        auto* message = window.findChild<QLabel*>(QStringLiteral("browserMessage"));
        check(
            list && load && assets && details && message, "Catalog browser controls are missing.");

        const auto catalog = root.filePath(QStringLiteral("browse.db"));
        LibrarySession::create(nativePath(catalog)).reset();
        const auto primary = root.filePath(QString::fromUtf8(u8"caf\u00e9.jpg"));
        const auto companion = root.filePath(QStringLiteral("sidecar.xmp"));
        const auto missing = root.filePath(QStringLiteral("missing.jpg"));
        writeFixture(primary);
        writeFixture(companion);
        const FileFingerprint fingerprint { 6, 0, FileHash { HashAlgorithm::Sha256, { } } };
        {
            SqliteCatalogRepository repository { nativePath(catalog) };
            for (int number = 1; number <= 102; ++number) {
                const auto id = PhotoId::parse(QStringLiteral("00000000-0000-0000-0000-%1")
                                                   .arg(number, 12, 10, QLatin1Char('0'))
                                                   .toStdString())
                                    .value();
                std::vector<Asset> fixture { Asset { AssetId::generate(), id,
                    nativePath(number == 1 ? primary : missing), AssetRole::Primary,
                    fingerprint } };
                if (number == 1) {
                    fixture.emplace_back(AssetId::generate(), id, nativePath(companion),
                        AssetRole::Companion, fingerprint);
                }
                repository.addPhotoWithAssets(Photo { id }, fixture);
            }
        }
        {
            // Older or externally modified catalogs can contain photos without assets.
            SqliteDatabase database { nativePath(catalog), SqliteOpenMode::OpenExisting };
            database.execute(
                "DELETE FROM assets WHERE photo_id = '00000000-0000-0000-0000-000000000101'");
        }

        checkSuccess(window.openCatalog(catalog), "Opening the populated catalog");
        auto* model = list->model();
        check(
            model->rowCount() == 100 && load->isEnabled(), "The initial photo page is incorrect.");
        check(list->currentIndex().row() == 0, "The first photo should be selected on open.");
        check(model->index(0, 0).data().toString() == QString::fromUtf8(u8"caf\u00e9.jpg"),
            "The photo list lost the Unicode filename.");
        check(assets->topLevelItemCount() == 2
                && nativePath(assets->topLevelItem(0)->text(2)) == nativePath(primary)
                && nativePath(assets->topLevelItem(1)->text(2)) == nativePath(companion),
            "The selected photo should show its primary and companion paths.");
        load->click();
        check(model->rowCount() == 102 && !load->isEnabled(),
            "The final page did not exhaust the catalog.");
        check(list->currentIndex().row() == 0 && assets->topLevelItemCount() == 2
                && nativePath(assets->topLevelItem(0)->text(2)) == nativePath(primary),
            "Appending photos changed the selection or its details.");

        list->setCurrentIndex(model->index(100, 0));
        check(model->index(100, 0).data().toString().contains(QStringLiteral("000000000101"))
                && assets->topLevelItemCount() == 0 && details->isVisible()
                && details->text().contains(QStringLiteral("No primary")),
            "The next page lost the photo without a recorded primary.");
        list->setCurrentIndex(model->index(101, 0));
        waitFor(
            [&] {
                return assets->topLevelItemCount() == 1
                    && nativePath(assets->topLevelItem(0)->text(2)) == nativePath(missing)
                    && assets->topLevelItem(0)->text(1).contains(QStringLiteral("Missing"));
            },
            "The browser did not show the missing primary file.");
        check(QDir { }.mkdir(missing), "Cannot create a directory at the missing asset path.");
        list->setCurrentIndex(model->index(100, 0));
        list->setCurrentIndex(model->index(101, 0));
        waitFor(
            [&] {
                return assets->topLevelItemCount() == 1
                    && assets->topLevelItem(0)->text(1) == QStringLiteral("Unavailable");
            },
            "The browser marked a directory as an available photo.");
        check(!window.openCatalog(root.filePath(QStringLiteral("invalid.db"))).isEmpty()
                && model->rowCount() == 102 && list->currentIndex().row() == 101
                && assets->topLevelItemCount() == 1,
            "A failed switch disturbed the populated browser.");

        checkSuccess(window.openCatalog(emptyCatalog), "Switching to the empty catalog");
        check(model->rowCount() == 0 && !list->currentIndex().isValid()
                && assets->topLevelItemCount() == 0 && message->isVisible() && !load->isEnabled(),
            "The empty catalog retained data from the previous catalog.");
        window.closeCatalog();
        check(!list->isVisible() && !list->currentIndex().isValid(),
            "Closing the catalog left the browser visible or selected.");
    }

    template <typename Open, typename Inspect>
    void checkPreviewDialog(Open open, Inspect inspect, bool confirm = false,
        const QString& action = QStringLiteral("executeImportPlan"), const QStringList& paths = {})
    {
        bool checked = false;
        bool choseFiles = false;
        QTimer timer;
        QObject::connect(&timer, &QTimer::timeout, &timer, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog || !dialog->isVisible()) {
                return;
            }
            if (!paths.isEmpty()) {
                if (auto* picker = qobject_cast<QFileDialog*>(dialog)) {
                    if (choseFiles) {
                        return;
                    }
                    auto* name = picker->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"));
                    if (name && picker->fileMode() == QFileDialog::ExistingFiles) {
                        picker->setDirectory(QFileInfo(paths.front()).absolutePath());
                        QStringList names;
                        for (const auto& path : paths) {
                            names << QStringLiteral("\"%1\"").arg(QFileInfo(path).fileName());
                        }
                        name->setText(names.join(QLatin1Char(' ')));
                        choseFiles = true;
                        dialog->accept();
                    }
                    if (dialog->isVisible()) {
                        dialog->reject();
                    }
                    return;
                }
            }
            timer.stop();
            auto* tree = dialog->findChild<QTreeWidget*>(QStringLiteral("importPreviewFiles"));
            auto* button = dialog->findChild<QPushButton*>(action);
            checked = dialog->objectName() == QStringLiteral("importPreviewDialog")
                && tree && inspect(*tree, button);
            if (checked && confirm && button && button->isEnabled()) {
                button->click();
            }
            else {
                dialog->reject();
            }
        });
        timer.start(5);
        open();
        check(checked && (paths.isEmpty() || choseFiles),
            "Import preview did not show the expected picker, plan or controls.");
    }

    std::pair<QString, QString> awaitImportResults()
    {
        QEventLoop completion;
        QTimer poll;
        QTimer watchdog;
        watchdog.setSingleShot(true);
        std::pair<QString, QString> report;
        QObject::connect(&poll, &QTimer::timeout, &completion, [&] {
            auto* result = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (result) {
                if (result->objectName() == QStringLiteral("importResults")) {
                    report = { result->text(), result->detailedText() };
                }
                result->accept();
                completion.quit();
            }
        });
        QObject::connect(&watchdog, &QTimer::timeout, &completion, &QEventLoop::quit);
        poll.start(10);
        watchdog.start(10000);
        completion.exec();
        check(!report.first.isEmpty(), "The import did not show a results dialog.");
        return report;
    }

    void checkImportExecution(
        afterimage::frontend::MainWindow& window, const QTemporaryDir& root, const QString& catalog)
    {
        using afterimage::LibrarySession;
        using afterimage::frontend::nativePath;
        auto selectedCatalog = catalog;
#ifdef __linux__
        const auto replacement = root.filePath(QStringLiteral("redirected.db"));
        checkSuccess(
            window.createCatalog(replacement), "Creating the catalog link's second target");
        selectedCatalog = root.filePath(QStringLiteral("selected.db"));
        check(QFile::link(catalog, selectedCatalog),
            "Cannot link to the catalog selected for review.");
#endif
        checkSuccess(window.openCatalog(selectedCatalog), "Opening catalog for import execution");
        const auto first = root.filePath(QStringLiteral("execute-a.jpg"));
        const auto duplicate = root.filePath(QStringLiteral("execute-b.jpg"));
        const auto missing = root.filePath(QStringLiteral("execute-c.jpg"));
        for (const auto& path : { first, duplicate, missing }) {
            writeFixture(path);
        }
        const auto validPlan = [](const QTreeWidget&, const QPushButton* confirm) {
            return confirm && confirm->isEnabled();
        };
        auto* review = window.findChild<QAction*>(QStringLiteral("reviewImportAction"));
        auto* cancel = window.findChild<QPushButton*>(QStringLiteral("cancelImport"));
        auto* recovery = window.findChild<QAction*>(QStringLiteral("reviewImportRecoveryAction"));
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        auto* all = window.findChild<QPushButton*>(QStringLiteral("showAllPhotos"));
        check(review && cancel && recovery && list && all, "Missing import execution controls.");
        checkPreviewDialog([&] { window.previewImport({ missing, duplicate, first }); },
            [&](const QTreeWidget& plan, const QPushButton* confirm) {
                // Execution must keep the reviewed group and report that its file is missing.
                if (!validPlan(plan, confirm) || plan.topLevelItem(0)->childCount() != 3
                    || !QFile::remove(missing)) {
                    return false;
                }
#ifdef __linux__
                // Retarget the displayed catalog path while the confirmation is open.
                if (!QFile::remove(selectedCatalog) || !QFile::link(replacement, selectedCatalog)) {
                    return false;
                }
#endif
                return true;
            },
            true, QStringLiteral("executeImportPlan"));
        check(cancel->isVisible() && !review->isEnabled(),
            "An active import should offer cancellation.");
        check(!recovery->isEnabled(), "Recovery review became available during an active import.");
        window.closeCatalog();
        check(!window.catalogPath().isEmpty(), "The catalog closed during an active import.");

        const auto [summary, details] = awaitImportResults();
        check(summary.contains(QStringLiteral("Imported 1"))
                && summary.contains(QStringLiteral("Duplicates 1"))
                && summary.contains(QStringLiteral("Failed 1"))
                && details.contains(QStringLiteral("execute-c.jpg")),
            "Import results did not distinguish the three group outcomes.");
        check(list->model()->rowCount() == 1
                && list->model()->index(0, 0).data().toString() == QStringLiteral("execute-a.jpg")
                && all->isVisible(),
            "The committed photo did not appear in the import results view.");
        all->click();
        check(!all->isVisible() && list->model()->rowCount() == 1,
            "Returning to the catalog did not show the committed photo.");
        checkPreviewDialog([&] { review->trigger(); },
            [&](const QTreeWidget& tree, const QPushButton* confirm) {
                return confirm && confirm->isEnabled() && tree.topLevelItemCount() == 1
                    && tree.topLevelItem(0)->childCount() == 1
                    && nativePath(tree.topLevelItem(0)->child(0)->text(1)) == nativePath(missing);
            },
            false, QStringLiteral("executeImportPlan"));
        const auto session = LibrarySession::open(nativePath(catalog));
        const auto photos = session->listPhotos();
        check(photos.size() == 1 && photos[0].primaryAsset
                && photos[0].primaryAsset->path() == nativePath(first),
            "The catalog should reference the untouched original in place.");
#ifdef __linux__
        check(LibrarySession::open(nativePath(replacement))->listPhotos().empty(),
            "Import wrote to the catalog that replaced the reviewed link target.");
#endif
        for (const auto& path : { first, duplicate }) {
            QFile file { path };
            check(file.open(QIODevice::ReadOnly) && file.readAll() == "sample",
                "Import changed or removed an original.");
        }
    }

    void checkManagedCopy(afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using afterimage::LibrarySession;
        using afterimage::frontend::displayPath;
        using afterimage::frontend::nativePath;
        const auto catalog = root.filePath(QStringLiteral("copy.db"));
        const auto destination = root.filePath(QString::fromUtf8(u8"copies-caf\u00e9"));
        const auto retryDestination = root.filePath(QStringLiteral("retry-copies"));
        check(QDir { }.mkdir(destination), "Cannot create the first copy destination.");
        checkSuccess(window.createCatalog(catalog), "Creating the managed copy catalog");
        const auto first = QStringLiteral("copy-a.nef");
        const auto firstCompanion = QStringLiteral("copy-a.jpg");
        const auto second = QStringLiteral("copy-b.nef");
        const auto occupied = QStringLiteral("copy-b.jpg");
        const auto copyOf = [&](const QString& name) { return QDir(destination).filePath(name); };
        const QStringList sources { root.filePath(first), root.filePath(firstCompanion),
            root.filePath(second), root.filePath(occupied) };
        for (int index = 0; index < sources.size(); ++index) {
            writeFixture(sources.at(index), QByteArray::number(index));
        }
        writeFixture(copyOf(occupied), "occupied");
        const auto xmp = QStringLiteral("copy-a.xmp");
        writeFixture(root.filePath(xmp), "opaque XMP");
        auto* review = window.findChild<QAction*>(QStringLiteral("reviewImportAction"));
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        auto* assets = window.findChild<QTreeWidget*>(QStringLiteral("photoAssets"));
        check(review && list && assets, "Managed copy controls are missing.");
        const auto selectCopy = [&](const QTreeWidget& tree, const QPushButton* confirm) {
            auto* dialog = tree.window();
            auto* copy = dialog->findChild<QCheckBox*>(QStringLiteral("copyImportFiles"));
            auto* folder = dialog->findChild<QLineEdit*>(QStringLiteral("importDestination"));
            if (tree.topLevelItemCount() != 1 || tree.topLevelItem(0)->childCount() != 2
                || !confirm || !confirm->isEnabled() || !copy || copy->isChecked() || !folder
                || folder->isVisible()) {
                return false;
            }
            copy->setChecked(true);
            if (confirm->isEnabled() || !folder->isVisible()) {
                return false;
            }
            folder->setText(QStringLiteral("relative-folder"));
            if (confirm->isEnabled()) {
                return false;
            }
            folder->setText(destination);
            const auto rows = tree.findItems(
                QStringLiteral("Confirmed XMP sidecar"), Qt::MatchExactly | Qt::MatchRecursive);
            return confirm->isEnabled() && rows.size() == 1 && rows.front()->childCount() == 1
                && nativePath(rows.front()->child(0)->text(1)) == nativePath(copyOf(xmp));
        };
        const auto execute = QStringLiteral("executeImportPlan");
        checkPreviewDialog([&] { window.previewImport(sources); }, selectCopy);
        const auto session = LibrarySession::open(nativePath(catalog));
        check(session->listPhotos().empty() && !QFile::exists(copyOf(first)),
            "Canceling the copy confirmation changed the catalog or destination.");

        checkPreviewDialog([&] { window.previewImport(sources); }, selectCopy, true);
        const auto [summary, details] = awaitImportResults();
        auto* notice = window.findChild<QPushButton*>(QStringLiteral("importRecoveryNotice"));
        check(notice && notice->isVisible(), "The failed copy left no recovery notice.");
        check(summary.contains(QStringLiteral("Imported 1"))
                && summary.contains(QStringLiteral("Failed 1"))
                && details.contains(displayPath(nativePath(copyOf(first))))
                && details.contains(QStringLiteral("Cannot publish managed import file")),
            "Copy results did not identify the stored primary and the collision.");
        const auto photo = list->model()->index(0, 0);
        check(list->model()->rowCount() == 1
                && nativePath(photo.data(Qt::ToolTipRole).toString()) == nativePath(copyOf(first))
                && assets->topLevelItemCount() == 2
                && nativePath(assets->topLevelItem(1)->text(2))
                    == nativePath(copyOf(firstCompanion)),
            "Imported results did not show the cataloged copy paths.");
        check(readFixture(copyOf(first)) == "0" && readFixture(copyOf(firstCompanion)) == "1"
                && !QFile::exists(copyOf(second)) && readFixture(copyOf(occupied)) == "occupied",
            "Managed placement did not preserve the successful or occupied files.");
        check(readFixture(copyOf(xmp)) == "opaque XMP"
                && readFixture(root.filePath(xmp)) == "opaque XMP",
            "Managed Copy did not preserve the confirmed XMP bytes.");

        checkPreviewDialog([&] { review->trigger(); },
            [&](const QTreeWidget& tree, const QPushButton* confirm) {
                auto* dialog = tree.window();
                auto* copy = dialog->findChild<QCheckBox*>(QStringLiteral("copyImportFiles"));
                auto* folder = dialog->findChild<QLineEdit*>(QStringLiteral("importDestination"));
                if (!confirm || !copy || !copy->isChecked() || !folder
                    || nativePath(folder->text()) != nativePath(destination)
                    || tree.topLevelItem(0)->childCount() != 1
                    || nativePath(tree.topLevelItem(0)->child(0)->text(1))
                        != nativePath(sources.at(2))) {
                    return false;
                }
                folder->setText(retryDestination);
                return confirm->isEnabled();
            },
            true, execute);
        const auto retry = awaitImportResults();
        check(retry.first.contains(QStringLiteral("Imported 1"))
                && retry.first.contains(QStringLiteral("Failed 0"))
                && session->listPhotos().size() == 2
                && readFixture(QDir(retryDestination).filePath(second)) == "2"
                && readFixture(QDir(retryDestination).filePath(occupied)) == "3",
            "The failed group did not copy successfully to its retry folder.");
        for (int index = 0; index < sources.size(); ++index) {
            check(readFixture(sources.at(index)) == QByteArray::number(index),
                "A managed copy changed or removed an original.");
        }
    }

    template <typename Inspect> void checkRecoveryDialog(QAction& review, Inspect inspect)
    {
        bool ran = false;
        std::exception_ptr error;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &timer, [&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            try {
                check(dialog && dialog->objectName() == QStringLiteral("importRecoveryDialog"),
                    "Expected the import recovery dialog.");
                inspect(*dialog);
                ran = true;
            }
            catch (...) {
                error = std::current_exception();
            }
            if (dialog) {
                dialog->reject();
            }
        });
        timer.start(0);
        review.trigger();
        if (error) {
            std::rethrow_exception(error);
        }
        check(ran, "Import recovery did not open.");
    }

    void answerRecoveryConfirmation(
        QDialog& dialog, QPushButton& button, QMessageBox::StandardButton answer)
    {
        bool confirmed = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &dialog, [&] {
            auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (message) {
                confirmed = message->objectName() == QStringLiteral("confirmImportRecovery")
                    && message->defaultButton() == message->button(QMessageBox::No);
                message->done(confirmed ? answer : QMessageBox::No);
            }
        });
        timer.start(0);
        button.click();
        check(confirmed, "Acknowledgement did not offer a confirmation with a safe default.");
    }

    void checkImportRecovery(afterimage::frontend::MainWindow& window, const QTemporaryDir& root,
        const QString& otherCatalog)
    {
        using namespace afterimage;
        using afterimage::frontend::nativePath;
        const auto catalog = root.filePath(QStringLiteral("recovery.db"));
        checkSuccess(window.createCatalog(catalog), "Creating the recovery catalog");
        auto* review = window.findChild<QAction*>(QStringLiteral("reviewImportRecoveryAction"));
        auto* notice = window.findChild<QPushButton*>(QStringLiteral("importRecoveryNotice"));
        check(review && review->isEnabled() && notice && !notice->isVisible(),
            "A new catalog should allow recovery review without showing a notice.");

        const auto source = root.filePath(QString::fromUtf8(u8"caf\u00e9-recovery.jpg"));
        const auto destination = root.filePath(QStringLiteral("occupied-recovery.jpg"));
        const auto committedCopy = root.filePath(QStringLiteral("committed-recovery.jpg"));
        const auto staged = root.filePath(QStringLiteral("retained-staging.jpg"));
        const auto missing = root.filePath(QStringLiteral("missing-recovery.jpg"));
        const auto retainedSource = root.filePath(QStringLiteral("retained-source.jpg"));
        writeFixture(source, "original");
        writeFixture(destination, "occupied");
        writeFixture(committedCopy, "copied");
        writeFixture(staged, "staged");
        writeFixture(retainedSource, "retained");
        auto rollbackPath = nativePath(missing);
#ifdef __linux__
        const auto loop = nativePath(root.filePath(QStringLiteral("dangling-loop")));
        std::filesystem::create_symlink(loop.filename(), loop);
        rollbackPath = loop / "file.jpg";
#endif
        const Photo committed { PhotoId::generate() };
        const auto pending = PhotoId::generate();
        {
            SqliteCatalogRepository repository { nativePath(catalog) };
            repository.beginManagedImport({ pending, nativePath(staged), false, false,
                { { nativePath(source), nativePath(destination), { }, rollbackPath } } });
            repository.beginManagedImport({ committed.id(), nativePath(missing), true, false,
                { { nativePath(missing), nativePath(committedCopy), nativePath(retainedSource),
                    { } } } });
            repository.addPhotoWithAssets(committed,
                { Asset { AssetId::generate(), committed.id(), nativePath(committedCopy),
                    AssetRole::Primary, { 6, 0, FileHash { HashAlgorithm::Sha256, { } } } } });
        }

        checkSuccess(window.openCatalog(catalog), "Reopening the recovery catalog");
        check(notice->isVisible(), "Reopening did not reveal pending recovery records.");
        check(!window.openCatalog(missing).isEmpty() && notice->isVisible(),
            "A failed switch lost the active catalog's recovery notice.");
        checkRecoveryDialog(*review, [&](QDialog& dialog) {
            check(!review->isEnabled() && !window.openCatalog(otherCatalog).isEmpty(),
                "The active catalog could change while its recovery records were being reviewed.");
            window.closeCatalog();
            check(nativePath(window.catalogPath()) == nativePath(catalog),
                "Recovery review released its active catalog.");
            auto* tree = dialog.findChild<QTreeWidget*>(QStringLiteral("importRecoveryRecords"));
            auto* acknowledge
                = dialog.findChild<QPushButton*>(QStringLiteral("acknowledgeImportRecovery"));
            check(tree && acknowledge && tree->topLevelItemCount() == 2,
                "The recovery dialog did not show both attempts.");
            auto* copy = tree->topLevelItem(0);
            auto* move = tree->topLevelItem(1);
            if (copy->text(1) == QStringLiteral("Catalog committed")) {
                std::swap(copy, move);
            }
            const auto hasPath = [&](QTreeWidgetItem* group, const QString& role,
                                     const QString& state, const std::filesystem::path& path) {
                for (int index = 0; index < group->childCount(); ++index) {
                    const auto* row = group->child(index);
                    if (row->text(0) == role && row->text(1) == state
                        && nativePath(row->text(2)) == path) {
                        return true;
                    }
                }
                return false;
            };
            check(copy->text(1) == QStringLiteral("Catalog not committed")
                    && hasPath(copy, QStringLiteral("Source"), QStringLiteral("Present"),
                        nativePath(source))
                    && hasPath(copy, QStringLiteral("Destination"), QStringLiteral("Present"),
                        nativePath(destination))
                    && hasPath(copy, QStringLiteral("Staging file"), QStringLiteral("Present"),
                        nativePath(staged)),
                "The uncommitted record lost its status or file paths.");
            check(move->text(1) == QStringLiteral("Catalog committed")
                    && hasPath(move, QStringLiteral("Source"), QStringLiteral("Missing"),
                        nativePath(missing))
                    && hasPath(move, QStringLiteral("Source recovery"), QStringLiteral("Present"),
                        nativePath(retainedSource)),
                "The committed record lost its missing or retained source status.");
#ifdef __linux__
            check(hasPath(copy, QStringLiteral("Destination recovery"),
                      QStringLiteral("Unavailable"), rollbackPath),
                "An inaccessible recovery path was not distinguished from a missing file.");
#endif
            tree->setCurrentItem(copy->child(0));
            answerRecoveryConfirmation(dialog, *acknowledge, QMessageBox::No);
            check(tree->topLevelItemCount() == 2, "Declining acknowledgement removed a record.");
            answerRecoveryConfirmation(dialog, *acknowledge, QMessageBox::Yes);
            check(tree->topLevelItemCount() == 1 && tree->topLevelItem(0) == move,
                "Acknowledgement removed the wrong recovery record.");
        });

        const auto session = LibrarySession::open(nativePath(catalog));
        const auto remaining = session->inspectImportRecovery();
        check(notice->isVisible() && remaining.size() == 1
                && remaining[0].record.photoId == committed.id(),
            "Acknowledgement did not persist for the selected record.");
        checkSuccess(window.openCatalog(otherCatalog), "Switching away from the recovery catalog");
        check(!notice->isVisible(), "A catalog switch retained the previous recovery notice.");
        checkSuccess(window.openCatalog(catalog), "Returning to the recovery catalog");
        checkRecoveryDialog(*review, [&](QDialog& dialog) {
            auto* acknowledge
                = dialog.findChild<QPushButton*>(QStringLiteral("acknowledgeImportRecovery"));
            check(acknowledge && acknowledge->isEnabled(),
                "The remaining record cannot be selected.");
            answerRecoveryConfirmation(dialog, *acknowledge, QMessageBox::Yes);
            check(!acknowledge->isEnabled(), "Acknowledgement remained enabled in the empty view.");
        });
        const auto photos = session->listPhotos();
        check(!notice->isVisible() && !session->hasPendingImportRecovery() && photos.size() == 1
                && photos[0].photo.id() == committed.id() && photos[0].primaryAsset
                && photos[0].primaryAsset->path() == nativePath(committedCopy),
            "Acknowledgement changed the cataloged photo or left a journal record.");
        check(readFixture(source) == "original" && readFixture(destination) == "occupied"
                && readFixture(committedCopy) == "copied" && readFixture(staged) == "staged"
                && readFixture(retainedSource) == "retained" && !QFile::exists(missing),
            "Acknowledgement changed a file on disk.");
        window.closeCatalog();
        check(!review->isEnabled() && !notice->isVisible(),
            "Recovery controls survived catalog close.");
    }

    void checkImportPreview(afterimage::frontend::MainWindow& window, const QTemporaryDir& root,
        const QString& replacement)
    {
        using afterimage::LibrarySession;
        using afterimage::frontend::nativePath;
        auto* preview = window.findChild<QAction*>(QStringLiteral("previewImportAction"));
        auto* previewButton = window.findChild<QPushButton*>(QStringLiteral("previewImportButton"));
        auto* review = window.findChild<QAction*>(QStringLiteral("reviewImportAction"));
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        check(preview && previewButton && review && list && !preview->isEnabled()
                && !previewButton->isEnabled() && !review->isEnabled(),
            "Import actions should be disabled with no catalog.");
        const auto catalog = root.filePath(QStringLiteral("preview-import.db"));
        checkSuccess(window.createCatalog(catalog), "Creating the catalog for import preview");
        check(preview->isEnabled() && previewButton->isEnabled() && !review->isEnabled(),
            "Incorrect initial preview action state.");
        const auto primary = root.filePath(QString::fromUtf8(u8"pr\u00e9view.nef"));
        const auto companion = root.filePath(QString::fromUtf8(u8"pr\u00e9view.jpg"));
        const auto thumbnail = root.filePath(QString::fromUtf8(u8"pr\u00e9view.thm"));
        const auto ignored = root.filePath(QStringLiteral("notes.txt"));
        const auto conflictA = root.filePath(QStringLiteral("conflict.cr2"));
        const auto conflictB = root.filePath(QStringLiteral("conflict.nef"));
        const auto conflictJpeg = root.filePath(QStringLiteral("conflict.jpg"));
        const QStringList selected { companion, conflictB, ignored, primary, conflictA,
            conflictJpeg, thumbnail };
        for (int index = 0; index < selected.size(); ++index) {
            writeFixture(selected.at(index), QByteArray::number(index));
        }
        const auto readCatalog = [&] {
            QFile database { catalog };
            check(database.open(QIODevice::ReadOnly), "Cannot read the preview catalog fixture.");
            return database.readAll();
        };
        const auto original = readCatalog();

        const auto showMixedPlan = [&] { window.previewImport(selected); };
        const auto matchesMixedPlan = [&](const QTreeWidget& tree) {
            if (tree.topLevelItemCount() != 3) {
                return false;
            }
            const auto* planned = tree.topLevelItem(0);
            const auto* ignoredItems = tree.topLevelItem(1);
            const auto* conflicts = tree.topLevelItem(2);
            if (planned->childCount() != 1 || ignoredItems->childCount() != 1
                || conflicts->childCount() != 1) {
                return false;
            }
            const auto* photo = planned->child(0);
            const auto* group = conflicts->child(0);
            return photo->childCount() == 2 && group->childCount() == 3
                && nativePath(photo->text(1)) == nativePath(primary)
                && nativePath(photo->child(0)->text(1)) == nativePath(companion)
                && nativePath(photo->child(1)->text(1)) == nativePath(thumbnail)
                && nativePath(ignoredItems->child(0)->text(1)) == nativePath(ignored)
                && nativePath(group->child(0)->text(1)) == nativePath(conflictA)
                && nativePath(group->child(1)->text(1)) == nativePath(conflictJpeg)
                && nativePath(group->child(2)->text(1)) == nativePath(conflictB);
        };
        const auto inspectDraft = [&](const QTreeWidget& tree, const QPushButton* button) {
            return button && button->isEnabled() && matchesMixedPlan(tree);
        };
        const auto clickPreview = [&] { previewButton->click(); };
        const auto import = QStringLiteral("executeImportPlan");
        const auto keep = QStringLiteral("keepImportPlan");
        checkPreviewDialog(clickPreview, inspectDraft, false, import, selected);
        check(preview->isEnabled() && !review->isEnabled() && list->model()->rowCount() == 0
                && readCatalog() == original,
            "Cancel retained or wrote a plan.");
        checkPreviewDialog(clickPreview, inspectDraft, true, import, selected);
        const auto [summary, details] = awaitImportResults();
        check(summary.contains(QStringLiteral("Imported 1"))
                && summary.contains(QStringLiteral("Ignored files 1"))
                && summary.contains(QStringLiteral("Ambiguous files 3"))
                && details.contains(QStringLiteral("notes.txt"))
                && details.contains(QStringLiteral("conflict.cr2"))
                && list->model()->rowCount() == 1 && !review->isEnabled(),
            "The main-window preview did not import and display the approved group.");
        for (int index = 0; index < selected.size(); ++index) {
            check(readFixture(selected.at(index)) == QByteArray::number(index),
                "Import changed or removed a selected file.");
        }

        window.closeCatalog();
        checkSuccess(window.openCatalog(catalog), "Reopening the populated import catalog");
        const auto session = LibrarySession::open(nativePath(catalog));
        const auto photos = session->listPhotos();
        check(photos.size() == 1 && photos.front().primaryAsset
                && photos.front().primaryAsset->path() == nativePath(primary)
                && photos.front().companions.size() == 2
                && session->assetsForPhoto(photos.front().photo.id()).size() == 3
                && list->model()->rowCount() == 1,
            "The reopened catalog did not show the approved RAW and companions.");
        const auto variants = session->variantsForPhoto(photos.front().photo.id());
        check(variants.size() == 1 && variants.front().isDefault(),
            "The imported photo did not persist its default variant.");

        const auto followup = root.filePath(QStringLiteral("preview-followup.jpg"));
        writeFixture(followup, "new photo");
        const auto triggerPreview = [&] { preview->trigger(); };
        const auto twoGroups = [](const QTreeWidget& tree, const QPushButton* button) {
            return button && button->isEnabled() && tree.topLevelItemCount() == 1
                && tree.topLevelItem(0)->childCount() == 2;
        };
        checkPreviewDialog(triggerPreview, twoGroups, true, import, { primary, followup });
        const auto followupResult = awaitImportResults();
        check(followupResult.first.contains(QStringLiteral("Imported 1"))
                && followupResult.first.contains(QStringLiteral("Duplicates 1"))
                && session->listPhotos().size() == 2 && list->model()->rowCount() == 1
                && nativePath(list->model()->index(0, 0).data(Qt::ToolTipRole).toString())
                    == nativePath(followup),
            "File > Preview Import did not complete from the reopened catalog.");

        checkPreviewDialog(triggerPreview,
            [](const QTreeWidget& tree, const QPushButton* button) {
                return button && button->isEnabled() && tree.topLevelItemCount() == 1
                    && tree.topLevelItem(0)->childCount() == 1;
            },
            true, import, { followup });
        const auto duplicateResult = awaitImportResults();
        check(duplicateResult.first.contains(QStringLiteral("Imported 0"))
                && duplicateResult.first.contains(QStringLiteral("Duplicates 1"))
                && session->listPhotos().size() == 2,
            "Preview Import did not report a duplicate after a successful import.");

        const auto beforeKeep = readCatalog();
        checkPreviewDialog(showMixedPlan, inspectDraft, true, keep);
        check(preview->isEnabled() && review->isEnabled() && readCatalog() == beforeKeep,
            "Keep should retain a read-only plan.");
        checkPreviewDialog([&] { window.previewImport({ ignored }); },
            [](const QTreeWidget& tree, const QPushButton* button) {
                return tree.topLevelItemCount() == 1 && button && !button->isEnabled();
            });
        check(!window.openCatalog(root.filePath(QStringLiteral("invalid-preview.db"))).isEmpty(),
            "Opening a missing catalog should fail.");
        checkPreviewDialog([&] { review->trigger(); }, inspectDraft);
        check(readCatalog() == beforeKeep,
            "Review or a failed catalog switch changed the catalog.");
        checkSuccess(window.openCatalog(replacement), "Switching away from the preview catalog");
        check(!review->isEnabled() && preview->isEnabled(),
            "The retained plan survived a catalog switch.");
        window.closeCatalog();
        check(!preview->isEnabled() && !review->isEnabled(),
            "Import actions stayed active after close.");
    }

    void chooseRelinkFile(QPushButton& relink, const QString& path)
    {
        bool selected = false;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &timer, [&] {
            auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            if (dialog) {
                dialog->selectFile(path);
                selected = QMetaObject::invokeMethod(dialog, "accept", Qt::DirectConnection);
            }
        });
        timer.start(0);
        relink.click();
        check(selected, "The relink action did not open a file chooser.");
    }

    void checkAssetRelink(afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using afterimage::LibrarySession;
        using afterimage::frontend::nativePath;
        const auto catalog = root.filePath(QStringLiteral("relink.db"));
        const auto original = root.filePath(QStringLiteral("old-photo.jpg"));
        const auto replacement = root.filePath(QString::fromUtf8(u8"relocated-caf\u00e9.jpg"));
        const auto mismatch = root.filePath(QStringLiteral("different.jpg"));
        writeFixture(original, "source");
        writeFixture(mismatch, "reject");
        const auto session = LibrarySession::create(nativePath(catalog));
        const auto plan = session->previewImport({ nativePath(original) });
        const auto photo = session->importPlan(plan).imported.at(0).result.photoId;
        const auto id = session->assetsForPhoto(photo).at(0).id();
        check(QFile::rename(original, replacement), "Cannot move the relink fixture.");
        checkSuccess(window.openCatalog(catalog), "Opening the relink catalog");

        auto* relink = window.findChild<QPushButton*>(QStringLiteral("relinkAsset"));
        auto* assets = window.findChild<QTreeWidget*>(QStringLiteral("photoAssets"));
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        check(relink && assets && list && assets->topLevelItemCount() == 1,
            "The relink catalog did not show its missing asset.");
        assets->setCurrentItem(assets->topLevelItem(0));
        waitFor([&] { return relink->isEnabled(); },
            "Missing asset could not be selected for relinking.");

        chooseRelinkFile(*relink, mismatch);
        check(!window.openCatalog(catalog).isEmpty(),
            "The catalog could switch during verification.");
        QEventLoop completed;
        QTimer poll;
        QTimer watchdog;
        watchdog.setSingleShot(true);
        poll.setInterval(10);
        QString error;
        QObject::connect(&poll, &QTimer::timeout, &completed, [&] {
            auto* warning = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (warning) {
                error = warning->text();
                warning->accept();
                completed.quit();
            }
        });
        QObject::connect(&watchdog, &QTimer::timeout, &completed, &QEventLoop::quit);
        watchdog.start(5000);
        poll.start();
        completed.exec();
        watchdog.stop();
        poll.stop();
        check(error.contains(QStringLiteral("SHA-256"))
                && session->assetsForPhoto(photo).at(0).path() == nativePath(original),
            "A same-size file with different content changed the asset or showed no explanation.");

        assets->setCurrentItem(assets->topLevelItem(0));
        waitFor([&] { return relink->isEnabled(); }, "A rejected replacement did not allow retry.");
        chooseRelinkFile(*relink, replacement);
        QObject::disconnect(&poll, nullptr, &completed, nullptr);
        QObject::connect(&poll, &QTimer::timeout, &completed, [&] {
            if (assets->topLevelItemCount() == 1
                && nativePath(assets->topLevelItem(0)->text(2)) == nativePath(replacement)) {
                completed.quit();
            }
            else if (auto* warning
                = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                warning->accept();
                completed.quit();
            }
        });
        watchdog.start(5000);
        poll.start();
        completed.exec();
        const auto stored = session->assetsForPhoto(photo).at(0);
        check(stored.id() == id && stored.path() == nativePath(replacement)
                && assets->topLevelItemCount() == 1
                && nativePath(assets->topLevelItem(0)->text(2)) == nativePath(replacement)
                && nativePath(list->currentIndex().data(Qt::ToolTipRole).toString())
                    == nativePath(replacement)
                && !relink->isEnabled() && readFixture(replacement) == "source",
            "Relink did not preserve the asset or refresh its browser and details paths.");
    }

    void checkJpegPreviews(afterimage::frontend::MainWindow& window, const QTemporaryDir& root,
        const QString& emptyCatalog)
    {
        using namespace afterimage;
        using afterimage::frontend::nativePath;
        const auto catalog = root.filePath(QStringLiteral("jpeg-preview.db"));
        const auto primary = root.filePath(QString::fromUtf8(u8"preview-caf\u00e9.jpg"));
        const auto companion = root.filePath(QStringLiteral("preview-companion.jpeg"));
        const auto broken = root.filePath(QStringLiteral("broken.jpg"));
        const auto missing = root.filePath(QStringLiteral("missing-preview.jpg"));
        const auto raw = root.filePath(QStringLiteral("raw-only.nef"));
        const auto encodedLimit = root.filePath(QStringLiteral("large-encoded.jpg"));
        const auto pixelLimit = root.filePath(QStringLiteral("large-pixels.jpg"));

        QImage red { 2048, 1024, QImage::Format_RGB32 };
        red.fill(Qt::red);
        const auto saveFixedSize = [&](const QString& path) {
            QByteArray encoded;
            QBuffer buffer(&encoded);
            constexpr int fixtureBytes = 128 * 1024;
            check(buffer.open(QIODevice::WriteOnly) && red.save(&buffer, "JPEG")
                    && encoded.size() < fixtureBytes,
                "Cannot encode the equal-size thumbnail fixture.");
            encoded.append(QByteArray(fixtureBytes - encoded.size(), '\0'));
            writeFixture(path, encoded);
        };
        QImage blue { 40, 60, QImage::Format_RGB32 };
        blue.fill(Qt::blue);
        saveFixedSize(primary);
        check(blue.save(companion, "JPEG"),
            "Cannot write JPEG fixtures with the Qt JPEG plugin.");
        writeFixture(raw);
        writeFixture(broken, "invalid JPEG contents");
        {
            QFile oversized { encodedLimit };
            check(oversized.open(QIODevice::WriteOnly) && oversized.resize(32 * 1024 * 1024 + 1),
                "Cannot create the oversized encoded fixture.");
        }
        auto oversizedHeader = readFixture(companion);
        const auto frame = oversizedHeader.indexOf(QByteArray::fromHex("ffc0"));
        check(frame >= 0 && frame + 8 < oversizedHeader.size(),
            "Cannot locate the JPEG size fields.");
        // Keep the small encoded body and advertise 8000 by 8000 pixels in the frame header.
        oversizedHeader[frame + 5] = oversizedHeader[frame + 7] = '\x1f';
        oversizedHeader[frame + 6] = oversizedHeader[frame + 8] = '\x40';
        writeFixture(pixelLimit, oversizedHeader);

        LibrarySession::create(nativePath(catalog)).reset();
        {
            SqliteCatalogRepository repository { nativePath(catalog) };
            const FileFingerprint fingerprint { 1, 0, FileHash { HashAlgorithm::Sha256, { } } };
            const auto idText = [](int number) {
                return QStringLiteral("00000000-0000-0000-0000-%1")
                    .arg(number, 12, 10, QLatin1Char('0'))
                    .toStdString();
            };
            const auto addPhoto = [&](int number, const QStringList& paths) {
                const auto id = PhotoId::parse(idText(number)).value();
                std::vector<Asset> assets;
                for (int index = 0; index < paths.size(); ++index) {
                    assets.emplace_back(AssetId::parse(idText(number * 10 + index)).value(), id,
                        nativePath(paths[index]),
                        index == 0 ? AssetRole::Primary : AssetRole::Companion, fingerprint);
                }
                repository.addPhotoWithAssets(Photo { id }, assets);
            };
            addPhoto(1, { primary });
            addPhoto(2, { root.filePath(QStringLiteral("offline.nef")), broken, companion });
            addPhoto(3, { raw });
            addPhoto(4, { missing });
            addPhoto(5, { broken });
            addPhoto(6, { encodedLimit });
            addPhoto(7, { pixelLimit });
            for (int number = 8; number <= 110; ++number) {
                addPhoto(number, { primary });
            }
        }

        makeSchemaNineFixture(catalog);
        checkSuccess(window.openCatalog(catalog), "Opening the JPEG preview catalog");
        auto* preview = dynamic_cast<frontend::PhotoPreviewView*>(
            window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        check(preview && list && list->model()->rowCount() == 100, "Preview controls are missing.");
        const auto select = [&](int row) { list->setCurrentIndex(list->model()->index(row, 0)); };
        waitFor([&] { return !preview->image().isNull(); }, "The primary JPEG did not decode.");
        check(preview->image().size() == QSize { 1024, 512 }
                && preview->image().pixelColor(0, 0).red() > 240,
            "The primary JPEG lost its aspect ratio, color, or output limit.");

        select(2);
        select(0);
        select(1);
        check(preview->image().isNull(), "The earlier image remained visible on selection change.");
        waitFor([&] { return !preview->image().isNull(); },
            "The RAW companion fallback did not decode.");
        check(preview->image().size() == QSize { 40, 60 }
                && preview->image().pixelColor(0, 0).blue() > 240,
            "A superseded request or undecodable companion displaced the selected JPEG.");

        const auto expectPlaceholder = [&](int row, const QString& reason) {
            select(row);
            waitFor(
                [&] { return preview->text().contains(reason); }, "A JPEG fallback was not shown.");
            check(preview->image().isNull(), "A rejected JPEG left an image behind.");
        };
        expectPlaceholder(2, QStringLiteral("RAW"));
        expectPlaceholder(3, QStringLiteral("missing"));
        expectPlaceholder(4, QStringLiteral("Could not read"));
        expectPlaceholder(5, QStringLiteral("too large"));
        expectPlaceholder(6, QStringLiteral("too large"));

        auto* toggle = window.findChild<QPushButton*>(QStringLiteral("thumbnailGridToggle"));
        auto* loadMore = window.findChild<QPushButton*>(QStringLiteral("loadMorePhotos"));
        auto* thumbnails = dynamic_cast<frontend::ThumbnailDelegate*>(list->itemDelegate());
        check(toggle && loadMore && thumbnails, "Thumbnail grid controls are missing.");
        select(1);
        const auto selected = list->currentIndex();
        toggle->click();
        check(list->viewMode() == QListView::IconMode && list->currentIndex() == selected,
            "Switching to the grid lost the selected photo.");
        waitFor(
            [&] {
                return !thumbnails->cachedThumbnail(0).isNull()
                    && !thumbnails->cachedThumbnail(1).isNull();
            },
            "The visible JPEG and RAW companion thumbnails did not load.");
        check(thumbnails->cachedThumbnail(99).isNull(),
            "An offscreen thumbnail was eagerly decoded.");
        check(
            thumbnails->cachedThumbnail(1).pixmap(128, 128).toImage().pixelColor(0, 0).blue() > 240,
            "The thumbnail grid did not use the available JPEG companion.");
        toggle->click();
        check(list->viewMode() == QListView::ListMode && list->currentIndex() == selected,
            "Returning to the list lost the selected photo.");
        toggle->click();
        loadMore->click();
        check(list->model()->rowCount() == 110 && list->currentIndex() == selected,
            "Grid paging disturbed the selected photo.");

        const auto originalPath = nativePath(primary);
        const auto lastWrite = std::filesystem::last_write_time(originalPath);
        const auto replacement = root.filePath(QStringLiteral("new-thumbnail.jpg"));
        red.fill(Qt::green);
        saveFixedSize(replacement);
        check(QFileInfo(replacement).size() == QFileInfo(primary).size()
                && QFile::remove(primary) && QFile::rename(replacement, primary),
            "Cannot replace the thumbnail fixture.");
        std::filesystem::last_write_time(originalPath, lastWrite);
        waitFor(
            [&] {
                const auto icon = thumbnails->cachedThumbnail(0);
                return !icon.isNull()
                    && icon.pixmap(128, 128).toImage().pixelColor(0, 0).green() > 240;
            },
            "The cached thumbnail was not invalidated after the source was replaced.");

        list->scrollTo(list->model()->index(109, 0), QAbstractItemView::PositionAtBottom);
        waitFor([&] { return !thumbnails->cachedThumbnail(109).isNull(); },
            "Scrolling did not request a thumbnail from the newly loaded page.");
        select(0);
        checkSuccess(window.openCatalog(emptyCatalog), "Switching catalogs while decoding");
        check(
            preview->image().isNull() && preview->text().contains(QStringLiteral("Select a photo")),
            "A catalog switch kept the previous preview.");
        check(thumbnails->cachedThumbnail(0).isNull() && thumbnails->cachedThumbnail(109).isNull(),
            "A catalog switch kept thumbnails keyed by the previous catalog's rows.");
        window.closeCatalog();
    }

    struct RawExifFixtureTag {
        quint16 id;
        QByteArray text;
        quint16 type = 2;
        std::optional<quint32> count;
        bool canonLensNote = false;
    };

    RawExifFixtureTag rawNumber(
        quint16 tag, quint16 type, quint32 numerator, quint32 denominator = 1, quint32 count = 1)
    {
        QByteArray bytes;
        QDataStream stream { &bytes, QIODevice::WriteOnly };
        stream.setByteOrder(QDataStream::LittleEndian);
        if (type == 3)
            stream << static_cast<quint16>(numerator);
        else {
            stream << numerator;
            if (type == 5 || type == 10)
                stream << denominator;
        }
        return { tag, bytes, type, count };
    }

    QByteArray makeRawPreviewFixture(bool calibrated = false, quint32 cfa = 0x02010100,
        quint16 orientation = 1, const std::function<quint16(int, int)>& sample = { },
        quint32 white = 4095, const QByteArray& embedded = { },
        const std::vector<RawExifFixtureTag>& exif = { }, const QByteArray& cameraMake = "Afterimage",
        const QByteArray& cameraModel = "Synthetic", quint16 width = 162, quint16 height = 96)
    {
        const quint32 sensorBytes = static_cast<quint32>(width) * height * 2;
        const auto make = cameraMake + '\0';
        const auto model = cameraModel + '\0';
        const auto uniqueModel = cameraMake + ' ' + cameraModel + '\0';
        struct Field {
            quint16 tag;
            quint16 type;
            quint32 count;
            quint32 value;
            bool offset = false;
        };
        // A little-endian TIFF IFD describes a single uncompressed Bayer DNG strip.
        const auto matrixOffset
            = static_cast<quint32>(make.size() + model.size() + uniqueModel.size());
        const auto blackOffset = matrixOffset + 9 * 8;
        const auto neutralOffset = blackOffset + 4 * 8;
        auto fields = std::vector { Field { 256, 3, 1, width }, Field { 257, 3, 1, height },
            Field { 258, 3, 1, 16 }, Field { 259, 3, 1, 1 }, Field { 262, 3, 1, 32803 },
            Field { 271, 2, static_cast<quint32>(make.size()), 0, true },
            Field { 272, 2, static_cast<quint32>(model.size()), static_cast<quint32>(make.size()),
                true },
            Field { 273, 4, 1, calibrated ? neutralOffset + 3 * 8 : blackOffset, true },
            Field { 274, 3, 1, orientation }, Field { 277, 3, 1, 1 }, Field { 278, 4, 1, height },
            Field { 279, 4, 1, sensorBytes }, Field { 284, 3, 1, 1 },
            Field { 33421, 3, 2, 0x00020002 }, Field { 33422, 1, 4, cfa },
            Field { 50706, 1, 4, 0x00000401 }, Field { 50707, 1, 4, 0x00000101 },
            Field { 50708, 2, static_cast<quint32>(uniqueModel.size()),
                static_cast<quint32>(make.size() + model.size()), true },
            Field { 50710, 1, 3, 0x00020100 }, Field { 50711, 3, 1, 1 },
            Field { 50717, 4, 1, white }, Field { 50721, 10, 9, matrixOffset, true },
            Field { 50778, 3, 1, 21 } };
        if (calibrated) {
            fields.push_back({ 50713, 3, 2, 0x00020002 });
            fields.push_back({ 50714, 5, 4, blackOffset, true });
            fields.push_back({ 50728, 5, 3, neutralOffset, true });
            std::sort(fields.begin(), fields.end(),
                [](const Field& a, const Field& b) { return a.tag < b.tag; });
        }
        if (!exif.empty()) {
            check(embedded.isEmpty(), "The EXIF fixture does not need a thumbnail IFD.");
            fields.push_back({ 34665, 4, 1,
                (calibrated ? neutralOffset + 3 * 8 : blackOffset) + sensorBytes, true });
            std::sort(fields.begin(), fields.end(),
                [](const auto& a, const auto& b) { return a.tag < b.tag; });
        }
        const auto dataOffset = static_cast<quint32>(8 + 2 + fields.size() * 12 + 4);
        QByteArray bytes;
        QDataStream stream { &bytes, QIODevice::WriteOnly };
        stream.setByteOrder(QDataStream::LittleEndian);
        stream.writeRawData("II", 2);
        stream << quint16 { 42 } << quint32 { 8 } << static_cast<quint16>(fields.size());
        for (const auto& field : fields) {
            stream << field.tag << field.type << field.count
                   << (field.offset ? dataOffset + field.value : field.value);
        }
        const quint32 thumbnailIfd
            = dataOffset + (calibrated ? neutralOffset + 3 * 8 : blackOffset) + sensorBytes;
        stream << (embedded.isEmpty() ? quint32 { 0 } : thumbnailIfd);
        stream.writeRawData(make.constData(), make.size());
        stream.writeRawData(model.constData(), model.size());
        stream.writeRawData(uniqueModel.constData(), uniqueModel.size());
        for (int entry = 0; entry < 9; ++entry) {
            stream << qint32 { entry % 4 == 0 ? 1 : 0 } << qint32 { 1 };
        }
        if (calibrated) {
            for (quint32 black = 64; black <= 112; black += 16) {
                stream << black << quint32 { 1 };
            }
            stream << quint32 { 1 } << quint32 { 2 } << quint32 { 1 } << quint32 { 1 }
                   << quint32 { 1 } << quint32 { 4 };
        }
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                stream << (sample ? sample(x, y) : static_cast<quint16>(128 + 10 * x + 17 * y));
            }
        }
        if (!exif.empty()) {
            QByteArray payload;
            const auto start = thumbnailIfd + static_cast<quint32>(6 + 12 * exif.size());
            stream << static_cast<quint16>(exif.size());
            for (const auto& tag : exif) {
                if (tag.canonLensNote) {
                    const auto base = start + static_cast<quint32>(payload.size());
                    QByteArray note;
                    QDataStream maker { &note, QIODevice::WriteOnly };
                    maker.setByteOrder(QDataStream::LittleEndian);
                    maker << quint16 { 1 } << quint16 { 0x0095 } << quint16 { 2 } << quint32 { 64 }
                          << base + 18 << quint32 { 0 };
                    const auto name = tag.text.leftJustified(64, '\0', true);
                    maker.writeRawData(name.constData(), name.size());
                    stream << tag.id << quint16 { 7 } << static_cast<quint32>(note.size()) << base;
                    payload += note;
                    continue;
                }
                auto text = tag.count ? tag.text : tag.text + '\0';
                stream << tag.id << tag.type
                       << tag.count.value_or(static_cast<quint32>(text.size()));
                if (text.size() <= 4) {
                    text.append(QByteArray(4 - text.size(), '\0'));
                    stream.writeRawData(text.constData(), 4);
                }
                else {
                    stream << start + static_cast<quint32>(payload.size());
                    payload += text;
                }
            }
            stream << quint32 { 0 };
            stream.writeRawData(payload.constData(), payload.size());
        }
        if (!embedded.isEmpty()) {
            const auto dimensions = QImage::fromData(embedded, "jpeg").size();
            constexpr quint32 count = 9;
            const auto payload = thumbnailIfd + 2 + 12 * count + 4;
            const auto previewFields = std::array { Field { 254, 4, 1, 1 },
                Field { 256, 3, 1, static_cast<quint32>(dimensions.width()) },
                Field { 257, 3, 1, static_cast<quint32>(dimensions.height()) },
                Field { 259, 3, 1, 6 }, Field { 262, 3, 1, 6 }, Field { 274, 3, 1, 1 },
                Field { 277, 3, 1, 3 }, Field { 513, 4, 1, payload },
                Field { 514, 4, 1, static_cast<quint32>(embedded.size()) } };
            stream << static_cast<quint16>(count);
            for (const auto& field : previewFields) {
                stream << field.tag << field.type << field.count << field.value;
            }
            stream << quint32 { 0 };
            stream.writeRawData(embedded.constData(), embedded.size());
        }
        check(stream.status() == QDataStream::Ok, "Cannot encode the synthetic RAW fixture.");
        return bytes;
    }

    void checkRawMetadataTimestamps()
    {
        using namespace afterimage;
        const auto originalZone = qgetenv("TZ");
        const auto zone = [](const QByteArray& value) {
            if (value.isNull())
                qunsetenv("TZ");
            else
                qputenv("TZ", value);
#ifdef _WIN32
            _tzset();
#else
            tzset();
#endif
        };
        const RawExifFixtureTag date { 0x9003, "2026:11:27 14:32:17" };
        const RawExifFixtureTag fraction { 0x9291, "0123" };
        const RawExifFixtureTag offset { 0x9011, "-04:30" };
        struct Case {
            std::vector<RawExifFixtureTag> tags;
            std::string time;
            MetadataStatus status = MetadataStatus::Ready;
        };
        const std::vector<Case> cases { { { date }, "2026-11-27T14:32:17" },
            { { date, fraction }, "2026-11-27T14:32:17.0123" },
            { { date, offset }, "2026-11-27T14:32:17-04:30" },
            { { date, fraction, offset }, "2026-11-27T14:32:17.0123-04:30" },
            { { offset, fraction, date }, "2026-11-27T14:32:17.0123-04:30" },
            { { date, { 0x9010, "+10:00" }, { 0x9012, "+09:00" } }, "2026-11-27T14:32:17" },
            { { date, { 0x9291, "12x" } }, "2026-11-27T14:32:17", MetadataStatus::Malformed },
            { { date, { 0x9011, "+24:30" } }, "2026-11-27T14:32:17", MetadataStatus::Malformed },
            { { date, { 0x9011, QByteArray(80, '1') } }, "2026-11-27T14:32:17",
                MetadataStatus::Malformed },
            { { date, { 0x9011, "+05:45", 7 } }, "2026-11-27T14:32:17", MetadataStatus::Malformed },
            { { { 0x9003, "2026:02:31 14:32:17" } }, { }, MetadataStatus::Malformed },
            { { }, { } } };
        for (const auto& test : cases) {
            auto bytes = makeRawPreviewFixture(false, 0x02010100, 1, { }, 4095, { }, test.tags);
            for (const auto* tz : { "UTC0", "PST8PDT", "JST-9" }) {
                zone(tz);
                const auto result = imaging::readRawAssetMetadata(
                    bytes.data(), static_cast<std::size_t>(bytes.size()));
                zone(originalZone);
                check(result.status == test.status, "Unexpected synthetic RAW metadata status.");
                const auto capture = std::find_if(
                    result.values.begin(), result.values.end(), [](const MetadataValue& value) {
                        return value.field == MetadataField::Captured;
                    });
                if (test.time.empty()) {
                    check(capture == result.values.end(),
                        "Synthetic RAW acquired a fabricated timestamp.");
                }
                else {
                    check(capture != result.values.end() && capture->value == test.time
                            && capture->winner.standard == MetadataStandard::Exif,
                        "Synthetic RAW lost original capture time or provenance.");
                }
            }
        }
    }

    void checkRawMetadataBranding()
    {
        using namespace afterimage;
        auto alias
            = makeRawPreviewFixture(false, 0x02010100, 1, { }, 4095, { }, { }, "FUJIFILM", "S9500");
        const auto identity
            = imaging::readRawAssetMetadata(alias.data(), static_cast<std::size_t>(alias.size()));
        const auto model = std::find_if(identity.values.begin(), identity.values.end(),
            [](const MetadataValue& value) { return value.field == MetadataField::CameraModel; });
        check(model != identity.values.end() && model->value == "S9500"
                && model->winner.property == "imgdata.idata.model",
            "A rebadged Fuji source model was replaced by its S9000 normalized alias.");
    }

    void checkRawCaptureSettings()
    {
        using namespace afterimage;
        using Field = MetadataField;
        const auto discover = [](const std::vector<RawExifFixtureTag>& tags) {
            auto bytes = makeRawPreviewFixture(true, 0x02010100, 1, { }, 4095, { }, tags);
            return imaging::readRawAssetMetadata(
                bytes.data(), static_cast<std::size_t>(bytes.size()));
        };
        const auto verify = [](const DiscoveredMetadata& metadata, Field field, const char* value,
                                const char* tag = nullptr, int kind = 0) {
            const auto row = std::find_if(metadata.values.begin(), metadata.values.end(),
                [field](const auto& entry) { return entry.field == field; });
            if (!value) {
                check(row == metadata.values.end(), "An unavailable RAW setting was inferred.");
                return;
            }
            check(row != metadata.values.end() && row->value == value && tag
                    && row->winner.property == std::string("ExifIFD:") + tag
                    && static_cast<int>(row->sensitivityKind) == kind,
                "RAW capture-setting value, sensitivity kind, or provenance differs.");
        };
        const auto direct = discover({ rawNumber(0x9202, 5, 4), rawNumber(0x829d, 5, 28, 10),
            rawNumber(0x829a, 5, 1, 257), rawNumber(0x9201, 10, 8), rawNumber(0x920a, 5, 503, 10),
            rawNumber(0xa405, 3, 85), rawNumber(0x8827, 3, 400) });
        verify(direct, Field::ExposureTime, "1/257", "ExposureTime");
        verify(direct, Field::Aperture, "14/5", "FNumber");
        verify(direct, Field::FocalLength, "503/10", "FocalLength");
        verify(direct, Field::Iso, "400", "PhotographicSensitivity");
        const auto derived = discover({ rawNumber(0x9201, 10, 0xffffffff), rawNumber(0x9202, 5, 0),
            rawNumber(0x829a, 5, 1, 0), rawNumber(0x829d, 5, 0, 2), rawNumber(0x9205, 5, 6),
            rawNumber(0xa405, 3, 85) });
        verify(derived, Field::ExposureTime, "2", "ShutterSpeedValue (APEX)");
        verify(derived, Field::Aperture, "1", "ApertureValue (APEX)");
        verify(derived, Field::FocalLength, nullptr);
        check(derived.status == MetadataStatus::Ready && derived.captureSettingsMalformed,
            "Invalid capture-setting rationals were accepted or tainted camera discovery.");
        const auto narrow = discover({ rawNumber(0x9202, 5, 8) });
        verify(narrow, Field::Aperture, "16", "ApertureValue (APEX)");
        const auto unusable
            = discover({ rawNumber(0x829a, 10, 0xffffffff), rawNumber(0x9201, 10, 0x80000000),
                rawNumber(0x9202, 5, 0xffffffff), rawNumber(0x829d, 5, 28, 10, 2),
                rawNumber(0x8827, 3, 0), rawNumber(0x9205, 5, 4), rawNumber(0xa405, 3, 85) });
        for (const auto field :
            { Field::ExposureTime, Field::Aperture, Field::FocalLength, Field::Iso })
            verify(unusable, field, nullptr);
        check(unusable.status == MetadataStatus::Ready && unusable.captureSettingsMalformed,
            "Extreme or malformed capture-setting tags were accepted or tainted camera discovery.");
        const auto wide = discover(
            { rawNumber(0x829d, 5, 7, 10), rawNumber(0x920a, 5, 0xffffffff, 0xffffffff) });
        verify(wide, Field::Aperture, "7/10", "FNumber");
        verify(wide, Field::FocalLength, "1", "FocalLength");
        for (const auto type : { 1u, 2u, 3u }) {
            const std::array names { "StandardOutputSensitivity", "RecommendedExposureIndex",
                "ISOSpeed" };
            const auto kind = 1 << (type - 1);
            const auto ordinary
                = discover({ rawNumber(0x8830, 3, type), rawNumber(0x8827, 3, 640) });
            verify(ordinary, Field::Iso, "640", "PhotographicSensitivity", kind);
            const auto extended
                = discover({ rawNumber(static_cast<quint16>(0x8830 + type), 4, 0xffffffff),
                    rawNumber(0x8830, 3, type), rawNumber(0x8827, 3, 65535) });
            verify(extended, Field::Iso, "4294967295", names[type - 1], kind);
        }
        const auto combined = discover({ rawNumber(0x8830, 3, 5), rawNumber(0x8827, 3, 100) });
        verify(combined, Field::Iso, "100", "PhotographicSensitivity", 5);
        const auto sentinel = discover(
            { rawNumber(0x8827, 3, 65535), rawNumber(0x8830, 3, 2), rawNumber(0x8831, 4, 80000) });
        verify(sentinel, Field::Iso, nullptr);
        const auto absent = discover({ rawNumber(0x9205, 5, 4), rawNumber(0xa405, 3, 85) });
        verify(absent, Field::ExposureTime, nullptr);
        verify(absent, Field::Aperture, nullptr);
        verify(absent, Field::FocalLength, nullptr);
    }

    void checkRawLensMetadata()
    {
        using namespace afterimage;
        using Field = MetadataField;
        const auto discover = [](const std::vector<RawExifFixtureTag>& tags, bool canon = false) {
            auto bytes = makeRawPreviewFixture(true, 0x02010100, 1, { }, 4095, { }, tags,
                canon ? "Canon" : "Afterimage", canon ? "EOS M50" : "Synthetic");
            auto result = imaging::readRawAssetMetadata(
                bytes.data(), static_cast<std::size_t>(bytes.size()));
            check(result.lens.has_value(), "Lens evidence was not collected.");
            return result;
        };
        const auto field = [](const DiscoveredMetadata& data, Field type) -> const MetadataValue* {
            const auto it = std::find_if(data.values.begin(), data.values.end(),
                [type](const auto& value) { return value.field == type; });
            return it == data.values.end() ? nullptr : &*it;
        };
        QByteArray spec;
        QDataStream stream { &spec, QIODevice::WriteOnly };
        stream.setByteOrder(QDataStream::LittleEndian);
        stream << quint32 { 24 } << quint32 { 1 } << quint32 { 70 } << quint32 { 1 }
               << quint32 { 28 } << quint32 { 10 } << quint32 { 56 } << quint32 { 10 };
        const RawExifFixtureTag maker { 0x927c, "EF35mm Test", 7, { }, true };
        const auto exact = discover(
            { { 0xa433, u8"Original M\u00E4k\u00EB", 129 }, { 0xa434, "24-70 Model" },
                { 0xa432, spec, 5, 4 }, maker, rawNumber(0x920a, 5, 50), rawNumber(0x829d, 5, 8) },
            true);
        const auto make = field(exact, Field::LensMake);
        const auto model = field(exact, Field::LensModel);
        const auto aperture = field(exact, Field::Aperture);
        const auto focal = field(exact, Field::FocalLength);
        check(exact.lens->identity == LensIdentity::Standard && make && model && aperture && focal
                && make->value == u8"Original M\u00E4k\u00EB" && model->value == "24-70 Model"
                && model->winner.property == "ExifIFD:LensModel" && aperture->value == "8"
                && focal->value == "50",
            "The direct lens identity and actual capture settings were conflated.");
        const auto& observations = exact.lens->observations;
        check(std::find(observations.begin(), observations.end(),
                  std::pair<LensEvidenceKey, std::string> {
                      LensEvidenceKey::MaxApertureAtMin, "14/5" })
                != observations.end(),
            "Lens specification did not retain its exact components.");
        const auto fallback = discover({ maker }, true);
        const auto makerModel = field(fallback, Field::LensModel);
        check(fallback.lens->identity == LensIdentity::MakerNote && makerModel
                && makerModel->value == "EF 35mm Test"
                && makerModel->winner.standard == MetadataStandard::LibRaw
                && !field(fallback, Field::LensMake),
            "The explicit Canon maker-note lens string was not used with its own provenance.");
        const auto manual = discover({ { 0xa432, spec, 5, 4 }, rawNumber(0x920a, 5, 50) });
        check(manual.lens->identity == LensIdentity::Unknown && !field(manual, Field::LensModel),
            "A lens was inferred from specifications or actual focal length.");
        const auto bad = discover({ { 0xa434, QByteArray("\xff", 1) },
            { 0xa433, QByteArray(600, 'X') }, rawNumber(0xa432, 5, 24, 0) });
        check(bad.status == MetadataStatus::Ready && bad.lens->malformed
                && !field(bad, Field::LensModel),
            "Malformed lens data affected other metadata or yielded a model.");
        const auto ambiguous = discover({ { 0xa434, "Model A" }, { 0xa434, "Model B" } });
        check(ambiguous.lens->identity == LensIdentity::Ambiguous
                && !field(ambiguous, Field::LensModel),
            "An arbitrary model was selected from conflicting standard tags.");
    }

    void checkRawMetadataPersistence(
        afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::imaging;
        using afterimage::frontend::nativePath;
        const auto path = root.filePath(QStringLiteral("metadata-camera.DNG"));
        const auto catalogPath = root.filePath(QStringLiteral("raw-camera-metadata.db"));
        const auto fixture = [](const char* date, quint32 shutter) {
            return makeRawPreviewFixture(true, 0x02010100, 1, { }, 4095, { },
                { { 0x9003, date }, { 0x9291, "05" }, rawNumber(0x829a, 5, 1, shutter),
                    rawNumber(0x829d, 5, 28, 10), rawNumber(0x8827, 3, 400),
                    rawNumber(0x8830, 3, 2), rawNumber(0x920a, 5, 500, 10),
                    { 0xa434, shutter == 257 ? "Original Lens" : "Revised Lens" } });
        };
        const auto original = fixture("2026:11:27 14:32:17", 257);
        writeFixture(path, original);
        const auto sidecar = root.filePath(QStringLiteral("metadata-camera.xmp"));
        const auto packet = QByteArray::fromStdString(test::xmpPacket(
            "<dc:subject><rdf:Bag><rdf:li>RAW sidecar</rdf:li></rdf:Bag></dc:subject>"
            "<exif:FNumber>64/1</exif:FNumber>"));
        writeFixture(sidecar, packet);
        const auto source = nativePath(path);
        const auto catalog = nativePath(catalogPath);
        auto session = LibrarySession::create(catalog);
        const auto imported = session->importPlan(session->previewImport({ source }));
        check(imported.imported.size() == 1, "Could not import the camera metadata DNG.");
        const auto photo = imported.imported.front().result.photoId;
        const auto asset = session->assetsForPhoto(photo).front();
        const auto beforeVariant = session->variantsForPhoto(photo).front();
        const auto before = processRawSource(source, RawSourceRequest::Native);
        check(before.image.has_value(), "Could not render the RAW metadata fixture.");
        QElapsedTimer metadataBatchTimer;
        metadataBatchTimer.start();
        const auto batch = discoverSelectedMetadata(*session, { photo });
        check(batch.rawParses == 1 && batch.sidecarParses == 1 && batch.refreshed == 1,
            "Batch discovery did not identify the native RAW source and parse its sidecar.");
        std::cout << "Native RAW + XMP batch: " << metadataBatchTimer.nsecsElapsed() / 1000000.0
                  << " ms, 1 RAW parse, 1 XMP parse\n";
        const auto mixedCatalog = nativePath(root.filePath(QStringLiteral("mixed-metadata.db")));
        auto mixedSession = LibrarySession::create(mixedCatalog);
        SqliteCatalogRepository mixedRepository(mixedCatalog);
        const Sha256FileHasher hasher;
        const auto jpegTemplate = root.filePath(QStringLiteral("mixed-jpeg-template.jpg"));
        QImage jpegImage(12, 8, QImage::Format_RGB32);
        jpegImage.fill(Qt::darkGreen);
        check(jpegImage.save(jpegTemplate, "JPEG"), "Could not create mixed batch JPEG.");
        auto jpegBytes = readFixture(jpegTemplate);
        const auto app = test::metadataXmp("<tiff:Model>Mixed camera</tiff:Model>");
        jpegBytes.insert(2, QByteArray(app.data(), static_cast<int>(app.size())));
        check(QDir(root.path()).mkdir(QStringLiteral("mixed-metadata")),
            "Could not create mixed batch fixture folder.");
        std::vector<PhotoId> mixedSelection;
        for (int i = 0; i < 100; ++i) {
            const auto stem = root.filePath(QStringLiteral("mixed-metadata/photo-%1").arg(i));
            const auto id = PhotoId::generate();
            std::vector<Asset> assets;
            const auto add = [&](const QString& filename, const QByteArray& bytes, AssetRole role) {
                writeFixture(filename, bytes);
                const auto sourcePath = nativePath(filename);
                assets.emplace_back(
                    AssetId::generate(), id, sourcePath, role, FileInspector(hasher).inspect(sourcePath));
            };
            if (i < 50) {
                add(stem + QStringLiteral(".dng"), original, AssetRole::Primary);
                if (i < 25) {
                    add(stem + QStringLiteral(".jpg"), jpegBytes, AssetRole::Companion);
                    writeFixture(stem + QStringLiteral(".xmp"), packet);
                }
            }
            else {
                add(stem + QStringLiteral(".jpg"), jpegBytes, AssetRole::Primary);
            }
            mixedRepository.addPhotoWithAssets(Photo(id), assets);
            mixedSelection.push_back(id);
        }
        auto mixedFilter = CatalogPhotoFilter { };
        mixedFilter.order = LibraryPhotoOrder::CaptureNewestFirst;
        mixedFilter.metadata.flatKeyword = "RAW sidecar";
        for (const bool current : { false, true }) {
            metadataBatchTimer.restart();
            const auto mixed = discoverSelectedMetadata(*mixedSession, mixedSelection);
            const auto batchMs = metadataBatchTimer.nsecsElapsed() / 1000000.0;
            metadataBatchTimer.restart();
            const auto page = mixedSession->listPhotos(101, { }, mixedFilter);
            const auto counts = mixedSession->metadataFilterCounts(mixedFilter);
            const auto refreshMs = metadataBatchTimer.nsecsElapsed() / 1000000.0;
            check(mixed.fatalError.empty() && mixed.processed() == 100 && mixed.failed == 0
                    && mixed.rawParses == (current ? 0u : 50u)
                    && mixed.jpegParses == (current ? 0u : 75u)
                    && mixed.sidecarParses == (current ? 0u : 25u)
                    && mixed.snapshotsReused == (current ? 150u : 0u)
                    && page.size() == 25 && counts.matched == 25,
                "Mixed RAW/JPEG/XMP batch results or parser reuse differed from the resolver plan.");
            std::cout << "Batch metadata [" << (current ? "mixed current" : "mixed cold")
                      << "], 100 photos: " << batchMs << " ms, " << mixed.snapshotsReused
                      << " reused, " << mixed.jpegParses << '/' << mixed.rawParses << '/'
                      << mixed.sidecarParses << " JPEG/RAW/XMP parses, final query " << refreshMs << " ms\n";
        }
        checkSuccess(window.openCatalog(catalogPath), "Opening the RAW metadata fixture catalog");
        const auto* values = window.findChild<QTreeWidget*>(QStringLiteral("assetMetadataValues"));
        check(values != nullptr, "Library Details missing in RAW metadata test.");
        waitFor(
            [&] {
                const auto matches
                    = values->findItems(QStringLiteral("Captured"), Qt::MatchExactly);
                return !matches.isEmpty()
                    && matches.front()->text(1).startsWith(QStringLiteral("2026-11-27"));
            },
            "RAW capture time was not shown in Library Details.");
        for (const auto& item :
            { std::pair { "Exposure", "1/257 s" }, std::pair { "Aperture", "f/2.8" },
                std::pair { "ISO", "400 (REI)" }, std::pair { "Focal length", "50 mm" } }) {
            const auto rows = values->findItems(QString::fromLatin1(item.first), Qt::MatchExactly);
            check(rows.size() == 1 && rows.front()->text(1) == QString::fromLatin1(item.second),
                "Library Details did not show the resolved RAW capture setting.");
        }
        const auto after = processRawSource(source, RawSourceRequest::Native);
        const auto equal = [](const LinearRgb& a, const LinearRgb& b) {
            return a.red == b.red && a.green == b.green && a.blue == b.blue;
        };
        check(after.image && before.image->pixels.size() == after.image->pixels.size()
                && std::equal(before.image->pixels.begin(), before.image->pixels.end(),
                    after.image->pixels.begin(), equal),
            "RAW metadata discovery changed render output.");
        check(readFixture(path) == original, "RAW metadata discovery modified the original.");
        const auto keywords = values->findItems(QStringLiteral("Keywords"), Qt::MatchExactly);
        check(keywords.size() == 1 && keywords.front()->text(1) == QStringLiteral("RAW sidecar")
                && readFixture(sidecar) == packet,
            "RAW sidecar discovery failed or modified the source sidecar.");
        const auto lensRows = values->findItems(QStringLiteral("Lens model"), Qt::MatchExactly);
        check(lensRows.size() == 1 && lensRows.front()->text(1) == QStringLiteral("Original Lens"),
            "Library Details did not display the source lens name.");
        window.closeCatalog();
        session = LibrarySession::open(catalog);
        const auto saved = session->assetMetadata(asset.id());
        check(saved && saved->container == MetadataContainer::Raw
                && saved->discoveryVersion == rawMetadataDiscoveryVersion
                && saved->contentHash == asset.fingerprint().contentHash,
            "RAW snapshot did not survive reopen.");
        CatalogPhotoFilter filter;
        filter.metadata.fromDate = "2026-11-27";
        filter.metadata.throughDate = "2026-11-27";
        check(session->listPhotos(5, { }, filter).size() == 1,
            "Reopened RAW metadata did not match its date.");
        const auto variant = session->variantsForPhoto(photo).front();
        check(variant.key.id == beforeVariant.key.id && variant.recipe == beforeVariant.recipe,
            "RAW lens discovery changed the default Variant.");
        auto copy = session->createVirtualCopy(variant.key.id);
        copy.recipe.exposure = ExposureAdjustment { 10 };
        session->setVariantRecipe(copy.key.id, copy.recipe);
        check(session->listPhotos(5, { }, filter).size() == 1,
            "A variant edit changed RAW filter membership.");
        const auto exposure = [&](const char* expected) {
            const auto fields = session->resolvedCaptureMetadata(photo);
            const auto found = std::find_if(fields.begin(), fields.end(), [](const auto& field) {
                return field.selected.value.field == afterimage::MetadataField::ExposureTime;
            });
            return found != fields.end() && found->selected.value.value == expected;
        };
        check(
            exposure("1/257"), "The RAW exposure setting was lost on reopen or variant creation.");
        writeFixture(path, fixture("2026:11:28 14:32:17", 333));
        check(discoverAssetMetadata(catalog, asset, false).status == MetadataStatus::Ready,
            "Could not discover the revised DNG metadata.");
        const auto revised = session->assetMetadata(asset.id());
        const auto lens = session->resolvedLensMetadata(photo);
        check(lens.raw && lens.raw->metadata.lens
                && lens.raw->metadata.lens->identity == LensIdentity::Standard
                && lens.fields.size() == 1
                && lens.fields.front().selected.value.value == "Revised Lens",
            "The RAW lens identity did not refresh with its source revision.");
        check(revised && revised->contentHash != saved->contentHash
                && session->listPhotos(5, { }, filter).empty(),
            "Source revision did not update the RAW filter.");
        filter.metadata.throughDate = "2026-11-28";
        check(session->listPhotos(5, { }, filter).size() == 1,
            "Revised RAW date did not enter its range.");
        check(exposure("1/333"),
            "The RAW exposure setting did not refresh with its source revision.");
    }

    void exportWithDialog(afterimage::frontend::MainWindow& window, const QString& path,
        const QString& expectedMessage, const std::function<void()>& beforeAccept = {})
    {
        auto* button = window.findChild<QPushButton*>(QStringLiteral("exportJpeg"));
        check(button, "The export button is missing.");
        waitFor([&] { return button->isEnabled(); }, "A rendered photo could not be exported.");
        QTimer poll;
        bool submitted = false;
        QObject::connect(&poll, &QTimer::timeout, &poll, [&] {
            if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
                poll.stop();
                const QFileInfo file { path };
                dialog->setDirectory(file.absolutePath());
                dialog->selectFile(file.fileName());
                if (beforeAccept) {
                    beforeAccept();
                }
                static_cast<QDialog*>(dialog)->accept();
                submitted = !dialog->isVisible();
                if (!submitted) {
                    dialog->reject();
                }
            }
        });
        poll.start(5);
        button->click();
        check(submitted, "The export save dialog did not accept the selected path.");
        waitFor([&] { return window.statusBar()->currentMessage().contains(expectedMessage); },
            "The JPEG export did not report the expected result.");
    }

    void checkRawPreviews(afterimage::frontend::MainWindow& window, const QTemporaryDir& root,
        const QString& nextCatalog)
    {
        using namespace afterimage;
        using frontend::nativePath;
        const auto file
            = [&](const char* name) { return root.filePath(QString::fromLatin1(name)); };
        const auto catalog = file("raw-preview.db");
        const auto raw = root.filePath(QString::fromUtf8(u8"raw-caf\u00e9.dng"));
        const auto companion = file("raw-companion.jpg");
        const auto brokenJpeg = file("raw-broken.jpg");
        const auto unsupported = file("raw-unsupported.nef");
        const auto oversized = file("raw-oversized.dng");
        const auto missing = file("raw-missing.dng");
        const auto fixture = makeRawPreviewFixture();
        writeFixture(raw, fixture);
        writeFixture(brokenJpeg);
        writeFixture(unsupported, QByteArray { 8192, '\0' });
        {
            QFile large { oversized };
            check(large.open(QIODevice::WriteOnly) && large.resize(128 * 1024 * 1024 + 1),
                "Cannot make the oversized RAW fixture.");
        }
        QImage blue { 20, 30, QImage::Format_RGB32 };
        blue.fill(Qt::blue);
        check(blue.save(companion, "JPEG"), "Cannot write the RAW JPEG companion.");

        const auto metadataOnly
            = imaging::inspectRaw(nativePath(raw), imaging::RawRequest::Metadata);
        check(metadataOnly.status == imaging::RawStatus::Ready && metadataOnly.metadata
                && !metadataOnly.image,
            "RAW metadata inspection did not finish without returning a bitmap.");
        check(imaging::inspectRaw(nativePath(raw), imaging::RawRequest::Preview,
                  [] {
                      return true;
                  }).status
                == imaging::RawStatus::Cancelled,
            "A cancelled RAW request reached the decoder.");

        LibrarySession::create(nativePath(catalog)).reset();
        {
            SqliteCatalogRepository repository { nativePath(catalog) };
            const FileFingerprint fingerprint { 1, 0, FileHash { HashAlgorithm::Sha256, { } } };
            const auto idText = [](int value) {
                return QStringLiteral("00000000-0000-0000-0000-%1")
                    .arg(value, 12, 10, QLatin1Char('0'))
                    .toStdString();
            };
            const auto add = [&](int row, const QString& path, const QString& jpeg = { }) {
                const auto id = PhotoId::parse(idText(row)).value();
                std::vector<Asset> assets;
                assets.emplace_back(AssetId::parse(idText(row * 2)).value(), id, nativePath(path),
                    AssetRole::Primary, fingerprint);
                if (!jpeg.isEmpty()) {
                    assets.emplace_back(AssetId::parse(idText(row * 2 + 1)).value(), id,
                        nativePath(jpeg), AssetRole::Companion, fingerprint);
                }
                repository.addPhotoWithAssets(Photo { id }, assets);
            };
            add(1, raw);
            add(2, raw, companion);
            add(3, raw, brokenJpeg);
            add(4, unsupported);
            add(5, oversized);
            add(6, missing);
            add(7, raw);
            const auto variants = repository.findVariantsForPhoto(PhotoId::parse(idText(7)).value());
            check(repository.setVariantRecipe(variants.at(0).key.id,
                      { ExposureAdjustment { 13 }, RecipeVersion::Legacy }),
                "Could not save the legacy RAW recipe fixture.");
        }
        makeSchemaNineFixture(catalog);

        checkSuccess(window.openCatalog(catalog), "Opening the RAW preview catalog");
        {
            const auto library = LibrarySession::open(nativePath(catalog));
            const auto assets = library->assetsForPhoto(library->listPhotos().front().photo.id());
            const EditRecipe old { ExposureAdjustment {}, RecipeVersion::LinearRgb };
            const SourceInterpretation interpretation { SourceInterpretationVersion::LegacyLinearRgb };
            const auto oldSource = frontend::readPhotoForExport(assets, old, interpretation);
            const auto newSource = frontend::readPhotoForExport(assets, {}, interpretation);
            check(oldSource.linearInput && newSource.linearInput && oldSource.source
                    && oldSource.source == newSource.source && oldSource.raster == newSource.raster,
                "Recipe 4 changed the decoded RAW raster or source revision.");
        }
        auto* preview = dynamic_cast<frontend::PhotoPreviewView*>(
            window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        auto* metadata = window.findChild<QLabel*>(QStringLiteral("rawMetadata"));
        auto* histogram = dynamic_cast<frontend::PhotoHistogramView*>(
            window.findChild<QWidget*>(QStringLiteral("photoHistogram")));
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        check(preview && metadata && histogram && list && list->model()->rowCount() == 7,
            "RAW preview controls are missing.");
        const auto select = [&](int row) { list->setCurrentIndex(list->model()->index(row, 0)); };
        const auto expectRawImage = [&] {
            waitFor([&] { return !preview->image().isNull(); }, "A RAW preview did not load.");
            const auto& image = preview->image();
            check(image.size() == QSize { 81, 48 }
                    && image.pixelColor(0, 0) != image.pixelColor(80, 47)
                    && metadata->text().contains(QStringLiteral("Synthetic"), Qt::CaseInsensitive)
                    && metadata->text().contains(QStringLiteral("162 x 96")),
                "RAW preview pixels or camera metadata were wrong.");
        };
        expectRawImage();
        const auto rawExport = file("raw-render.jpg");
        exportWithDialog(window, rawExport, QStringLiteral("JPEG exported"));
        check(QImage { rawExport }.size() == QSize { 81, 48 },
            "RAW export did not use the decoded RAW dimensions.");
        select(1);
        waitFor([&] { return !preview->image().isNull() && !metadata->text().isEmpty(); },
            "The companion JPEG or RAW metadata was lost.");
        check(preview->image().size() == QSize { 20, 30 }
                && preview->image().pixelColor(0, 0).blue() > 240,
            "RAW decoding displaced the readable JPEG companion.");
        select(2);
        expectRawImage();
        check(blue.save(brokenJpeg, "JPEG"), "Cannot restore the RAW JPEG companion.");
        const auto changedExport = file("changed-companion.jpg");
        exportWithDialog(window, changedExport, QStringLiteral("selected source asset changed"));
        check(
            !QFileInfo::exists(changedExport), "Export used a companion the preview never showed.");
        waitFor(
            [&] {
                return preview->image().size() == QSize { 20, 30 };
            },
            "A newly available companion did not refresh the preview.");
        exportWithDialog(window, changedExport, QStringLiteral("JPEG exported"));
        check(QImage { changedExport }.size() == QSize { 20, 30 },
            "Export did not use the refreshed companion.");

        const auto expectFailure = [&](int row, const QString& reason) {
            select(row);
            waitFor(
                [&] { return preview->text().contains(reason); }, "A RAW fallback was not shown.");
            check(preview->image().isNull() && metadata->text().isEmpty(),
                "A failed RAW selection retained the previous image or metadata.");
        };
        select(0);
        expectFailure(3, QStringLiteral("not supported"));
        expectFailure(4, QStringLiteral("too large"));
        expectFailure(5, QStringLiteral("missing"));
        select(6);
        expectRawImage();
        check(preview->image().pixelColor(17, 11) == QColor { 213, 196, 191 },
            "The saved legacy RAW recipe changed its fixed reference pixel.");
        const auto* legacyGain
            = window.findChild<QDoubleSpinBox*>(QStringLiteral("renderedRgbGainRed"));
        check(legacyGain && !legacyGain->isEnabled() && legacyGain->value() == 1.0,
            "Legacy RAW must retain its identity rendered-RGB gains.");
        const auto* legacyCurve = window.findChild<QPushButton*>(QStringLiteral("masterToneCurve"));
        check(legacyCurve && !legacyCurve->isEnabled(), "The curve could replace a legacy recipe.");
        check(histogram->histogram().totalPixels == 81u * 48u
                && histogram->histogram().red.nonFinite == 0
                && histogram->histogram().green.nonFinite == 0
                && histogram->histogram().blue.nonFinite == 0,
            "The replayed RAW recipe did not display a complete finite histogram.");
        select(0);
        checkSuccess(window.openCatalog(nextCatalog), "Switching catalogs while decoding RAW");
        QApplication::processEvents();
        check(preview->image().isNull() && metadata->text().isEmpty()
                && histogram->isHidden() && histogram->histogram().totalPixels == 0
                && preview->text().contains(QStringLiteral("Select a photo")),
            "A stale RAW image or metadata crossed a catalog switch.");
        check(readFixture(raw) == fixture, "The RAW source changed during preview.");
    }

    void checkExposureAndJpegExport(
        afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using namespace afterimage;
        using frontend::nativePath;
        const auto catalog = root.filePath(QStringLiteral("exposure.db"));
        const auto original = root.filePath(QStringLiteral("exposure-original.jpg"));
        const auto first = root.filePath(QString::fromUtf8(u8"export-caf\u00e9.jpg"));
        const auto second = root.filePath(QStringLiteral("export-repeat.jpeg"));
        const auto existing = root.filePath(QStringLiteral("export-occupied.jpg"));
        const auto failed = root.filePath(QStringLiteral("export-failed.jpg"));
        QImage grey { 1280, 640, QImage::Format_RGB32 };
        grey.fill(QColor { 64, 64, 64 });
        check(grey.save(original, "JPEG"), "Cannot create the exposure fixture.");
        const auto originalBytes = readFixture(original);
        writeFixture(existing, "occupied destination");
        {
            const auto library = LibrarySession::create(nativePath(catalog));
            const auto result
                = library->importPlan(library->previewImport({ nativePath(original) }));
            check(result.imported.size() == 1, "Could not catalog the exposure fixture.");
        }

        makeSchemaTenFixture(catalog);
        checkSuccess(window.openCatalog(catalog), "Opening the exposure catalog");
        auto* preview = dynamic_cast<frontend::PhotoPreviewView*>(
            window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        auto* exposure = window.findChild<QDoubleSpinBox*>(QStringLiteral("photoExposure"));
        auto* histogram = dynamic_cast<frontend::PhotoHistogramView*>(
            window.findChild<QWidget*>(QStringLiteral("photoHistogram")));
        check(preview && exposure && histogram && exposure->isEnabled() && exposure->value() == 0.0,
            "Exposure did not start at zero for an existing photo.");
        waitFor([&] { return !preview->image().isNull(); }, "The exposure preview did not load.");
        const QImage base = preview->image();
        const auto previewLevel = [&] { return preview->image().pixelColor(0, 0).red(); };
        check(base.size() == QSize { 1024, 512 } && previewLevel() == 64,
            "Neutral exposure did not preserve the gray level in the scaled preview.");
        const auto pixels = 1024u * 512u;
        const auto& bins = histogram->histogram();
        check(!histogram->isHidden() && bins.totalPixels == pixels && bins.red.bins[13] == pixels
                && bins.green.bins[13] == pixels && bins.blue.bins[13] == pixels,
            "The histogram widget did not show the neutral preview's linear RGB bins.");

        // For an sRGB sample of 64, multiplying linear light by 4, 0.5, and 2
        // gives rounded sRGB levels of 125, 44, and 90 respectively.
        exposure->setValue(2.0);
        waitFor(
            [&] { return previewLevel() == 125; }, "Two stops did not quadruple linear intensity.");
        check(bins.red.bins[52] == pixels, "The histogram did not follow the exposure render.");
        exposure->setValue(-1.0);
        waitFor(
            [&] { return previewLevel() == 44; }, "Minus one stop did not halve linear intensity.");
        exposure->setValue(0.0);
        waitFor([&] { return preview->image() == base; },
            "Resetting exposure did not reproduce the neutral preview.");
        check(bins.red.bins[13] == pixels && bins.red.bins[52] == 0,
            "Rerendering accumulated stale histogram values.");
        exposure->setValue(5.0);
        waitFor([&] { return previewLevel() == 255; },
            "The display preview did not clip an over-range value.");
        check(bins.pixelsWithAnyChannelOverRange == pixels && bins.red.overRange == pixels
                && bins.green.overRange == pixels && bins.blue.overRange == pixels
                && bins.red.bins.back() == 0 && bins.green.bins.back() == 0
                && bins.blue.bins.back() == 0,
            "The widget measured clipped display bytes instead of the linear preview.");
        exposure->setValue(1.0);
        waitFor([&] { return previewLevel() == 90; },
            "One stop did not double the original linear intensity.");
        const auto bright = previewLevel();
        check(readFixture(original) == originalBytes, "Exposure changed the source JPEG bytes.");

        const auto* exportButton = window.findChild<QPushButton*>(QStringLiteral("exportJpeg"));
        check(exportButton, "The export button is missing.");
        waitFor([&] { return exportButton->isEnabled(); },
            "The previous exposure edit did not finish saving before the lock test.");
        {
            SqliteDatabase blocker { nativePath(catalog) };
            SqliteTransaction lock { blocker };
            exposure->setValue(2.0);
            exposure->setValue(-1.0);
            waitFor([&] { return previewLevel() == 44; },
                "A pending catalog write blocked the latest exposure preview.");
            check(!exportButton->isEnabled(), "Export was enabled while exposure was still saving.");
            exposure->setValue(1.0);
            waitFor([&] { return previewLevel() == bright; },
                "A superseded exposure replaced the latest preview.");
            lock.commit();
        }

        exportWithDialog(window, first, QStringLiteral("JPEG exported"));
        const QImage decoded { first };
        check(decoded.size() == grey.size() && std::abs(decoded.pixelColor(0, 0).red() - bright) <= 2,
            "Export did not use the saved exposure and full JPEG dimensions.");
        check(decoded.colorSpace().isValid()
                && readJpegProfile(first).bytes == imaging::canonicalSrgbProfile(),
            "The exported JPEG did not decode with its sRGB profile.");
        check(readFixture(original) == originalBytes,
            "Successful export changed the source JPEG bytes.");
        window.closeCatalog();
        checkSuccess(window.openCatalog(catalog), "Reopening the edited exposure catalog");
        waitFor([&] { return !preview->image().isNull(); }, "The saved exposure did not render.");
        check(exposure->value() == 1.0 && preview->image().pixelColor(0, 0).red() == bright,
            "Reopening the catalog did not restore its exposure and preview.");
        exportWithDialog(window, second, QStringLiteral("JPEG exported"));
        check(readFixture(first) == readFixture(second),
            "Two exports from the same source and saved edit produced different bytes.");
        exportWithDialog(window, existing, QStringLiteral("already exists"));
        exportWithDialog(window, original, QStringLiteral("already exists"));
        check(readFixture(existing) == "occupied destination"
                && readFixture(original) == originalBytes,
            "An export collision changed an existing destination or original.");

        const auto resized = root.filePath(QStringLiteral("export-resized.jpg"));
        auto* quality = window.findChild<QSpinBox*>(QStringLiteral("jpegQuality"));
        auto* resize = window.findChild<QSpinBox*>(QStringLiteral("jpegResizeEdge"));
        check(quality && resize && quality->value() == 92 && resize->value() == 0,
            "JPEG export defaults were incorrect.");
        quality->setValue(75);
        resize->setValue(320);
        exportWithDialog(window, resized, QStringLiteral("JPEG exported"));
        check(QImage { resized }.size() == QSize { 320, 160 },
            "JPEG resize changed the aspect ratio.");
        quality->setValue(92);
        resize->setValue(0);

        const auto changed = root.filePath(QStringLiteral("export-changed.jpg"));
        const auto stamp = std::filesystem::last_write_time(nativePath(original));
        grey.fill(QColor { 96, 96, 96 });
        check(grey.save(original, "JPEG"), "Cannot replace the temporary JPEG source fixture.");
        std::filesystem::last_write_time(nativePath(original), stamp);
        exportWithDialog(window, changed, QStringLiteral("Source changed on disk"));
        check(!QFileInfo::exists(changed), "Export published bytes the user had not previewed.");
        waitFor([&] { return !preview->image().isNull() && previewLevel() > bright; },
            "The replaced JPEG did not refresh the preview.");
        exportWithDialog(window, changed, QStringLiteral("JPEG exported"));
        check(QImage { changed }.pixelColor(0, 0).red() > bright,
            "Export after refresh did not use the new source.");

        const auto unavailable = root.filePath(QStringLiteral("exposure-unavailable.jpg"));
        const auto changedBytes = readFixture(original);
        // A thumbnail refresh can briefly hold the changed fixture open on Windows.
        bool moved = false;
        waitFor([&] {
            moved = moved || QFile::rename(original, unavailable);
            return moved;
        }, "Could not move the temporary source fixture.");
        exportWithDialog(window, failed, QStringLiteral("Could not decode"));
        check(!QFile::exists(failed) && readFixture(unavailable) == changedBytes
                && QDir { root.path() }
                       .entryList({ QStringLiteral(".afterimage-export-*") },
                           QDir::Files | QDir::Dirs | QDir::Hidden)
                       .isEmpty(),
            "A failed export left an incomplete output, staging directory, or changed source.");
        waitFor(
            [&] { return preview->image().isNull(); }, "A missing source left a stale preview.");
        auto* refresh = window.findChild<QPushButton*>(QStringLiteral("refreshPreview"));
        waitFor([&] { return refresh && refresh->isEnabled(); },
            "Missing-source refresh was unavailable.");
        check(!exportButton->isEnabled(), "The invalid preview still allowed exporting.");
        // Keep the source missing until the automatic preview refresh has completed.
        check(QFile::rename(unavailable, original),
            "Could not restore the temporary source fixture.");
        refresh->click();
        exportWithDialog(window, failed, QStringLiteral("JPEG exported"));
        window.closeCatalog();
    }

    void checkRenderedWhiteBalance(
        afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto catalog = root.filePath(QStringLiteral("rendered-white-balance.db"));
        const auto original = root.filePath(QStringLiteral("rendered-white-balance.jpg"));
        const auto exported = root.filePath(QStringLiteral("white-balanced.jpg"));
        const auto rejected = root.filePath(QStringLiteral("stale-white-balance.jpg"));
        QImage fixture { 80, 40, QImage::Format_RGB32 };
        fixture.fill(QColor { 64, 90, 124 });
        check(fixture.save(original, "JPEG", 100), "Could not create the white-balance fixture.");
        const auto sourceBytes = readFixture(original);
        const auto id = [&] {
            const auto library = LibrarySession::create(nativePath(catalog));
            const auto result = library->importPlan(library->previewImport({ nativePath(original) }));
            const auto id = result.imported.at(0).result.photoId;
            library->setVariantRecipe(library->variantsForPhoto(id).at(0).key.id,
                { ExposureAdjustment {}, RecipeVersion::LinearRgb });
            return id;
        }();

        makeSchemaTenFixture(catalog);
        checkSuccess(window.openCatalog(catalog), "Opening the white-balance catalog");
        auto* preview = dynamic_cast<PhotoPreviewView*>(
            window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        auto* histogram = dynamic_cast<PhotoHistogramView*>(
            window.findChild<QWidget*>(QStringLiteral("photoHistogram")));
        auto* red = window.findChild<QDoubleSpinBox*>(QStringLiteral("renderedRgbGainRed"));
        auto* green = window.findChild<QDoubleSpinBox*>(QStringLiteral("renderedRgbGainGreen"));
        auto* blue = window.findChild<QDoubleSpinBox*>(QStringLiteral("renderedRgbGainBlue"));
        check(preview && histogram && red && green && blue && red->isEnabled()
                && red->value() == 1.0 && green->value() == 1.0 && blue->value() == 1.0,
            "Recipe 2 did not open with editable identity gains.");
        waitFor([&] { return !preview->image().isNull(); }, "The tinted source did not render.");
        const auto baseline = preview->image();
        const auto baselineHistogram = histogram->histogram();
        const auto applyCorrection = [&] {
            red->setValue(2.0);
            blue->setValue(0.5);
        };
        const auto isNeutralized = [&] {
            if (preview->image().isNull()) {
                return false;
            }
            const auto color = preview->image().pixelColor(40, 20);
            return std::abs(color.red() - 90) <= 2 && std::abs(color.green() - 90) <= 2
                && std::abs(color.blue() - 90) <= 2;
        };
        applyCorrection();
        waitFor(isNeutralized, "Rendered RGB gains did not neutralize the tinted preview.");
        const auto neutral = preview->image();
        const auto correctedHistogram = histogram->histogram();
        check(correctedHistogram.totalPixels == 80u * 40u
                && correctedHistogram.red.bins != baselineHistogram.red.bins
                && correctedHistogram.green.bins == baselineHistogram.green.bins
                && correctedHistogram.blue.bins != baselineHistogram.blue.bins,
            "The histogram did not follow the corrected channels.");

        red->setValue(3.0);
        green->setValue(0.7);
        blue->setValue(1.8);
        red->setValue(1.0);
        green->setValue(1.0);
        blue->setValue(1.0);
        waitFor([&] { return preview->image() == baseline; },
            "Resetting the gains did not restore the exact recipe 2 image.");
        applyCorrection();
        waitFor([&] { return preview->image() == neutral; },
            "Repeated white-balance adjustments degraded the render.");
        check(histogram->histogram().red.bins == correctedHistogram.red.bins
                && histogram->histogram().blue.bins == correctedHistogram.blue.bins,
            "The repeated white-balance render changed its histogram.");

        exportWithDialog(window, exported, QStringLiteral("JPEG exported"));
        const QImage jpeg { exported };
        const auto beforeEncoding = neutral.pixelColor(40, 20);
        const auto afterEncoding = jpeg.pixelColor(40, 20);
        check(jpeg.size() == neutral.size() && std::abs(afterEncoding.red() - beforeEncoding.red()) <= 2
                && std::abs(afterEncoding.green() - beforeEncoding.green()) <= 2
                && std::abs(afterEncoding.blue() - beforeEncoding.blue()) <= 2,
            "The native-size JPEG did not match the white-balanced preview.");
        exportWithDialog(window, original, QStringLiteral("already exists"));
        check(readFixture(original) == sourceBytes, "White balance or export modified the original.");

        window.closeCatalog();
        const EditRecipe saved { ExposureAdjustment {}, RecipeVersion::RenderedRgbWhiteBalance,
            RenderedRgbGains { 2000, 1000, 500 } };
        check(LibrarySession::open(nativePath(catalog))->variantsForPhoto(id).at(0).recipe == saved,
            "The white-balance controls did not save recipe 3.");
        checkSuccess(window.openCatalog(catalog), "Reopening the white-balance catalog");
        waitFor([&] { return preview->image() == neutral; },
            "The persisted white balance changed after reopening.");

        const auto timestamp = std::filesystem::last_write_time(nativePath(original));
        fixture.fill(Qt::yellow);
        check(fixture.save(original, "JPEG"), "Could not replace the white-balance source fixture.");
        const auto replacement = readFixture(original);
        std::filesystem::last_write_time(nativePath(original), timestamp);
        exportWithDialog(window, rejected, QStringLiteral("Source changed on disk"));
        check(!QFileInfo::exists(rejected) && readFixture(original) == replacement,
            "White balance bypassed the source-revision export check.");
        waitFor([&] { return !preview->image().isNull() && preview->image() != neutral; },
            "The new source did not refresh the white-balanced preview.");
        check(red->value() == 2.0 && blue->value() == 0.5, "Refreshing lost saved gains.");
        window.closeCatalog();
    }

    void checkMasterToneCurve(afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto catalog = root.filePath(QStringLiteral("master-tone-curve.db"));
        const auto original = root.filePath(QStringLiteral("master-tone-curve.jpg"));
        const auto exported = root.filePath(QStringLiteral("curved.jpg"));
        QImage fixture { 80, 40, QImage::Format_RGB32 };
        fixture.fill(QColor { 128, 128, 128 });
        check(fixture.save(original, "JPEG", 100), "Could not create the tone-curve fixture.");
        const auto originalBytes = readFixture(original);
        const EditRecipe prior { ExposureAdjustment {}, RecipeVersion::RenderedRgbWhiteBalance };
        const auto id = [&] {
            const auto library = LibrarySession::create(nativePath(catalog));
            const auto result
                = library->importPlan(library->previewImport({ nativePath(original) }));
            const auto id = result.imported.at(0).result.photoId;
            library->setVariantRecipe(library->variantsForPhoto(id).at(0).key.id, prior);
            return id;
        }();
        check(renderPhoto(fixture, false, prior) == renderPhoto(fixture, false, {})
                && renderPhoto(fixture, false, { ExposureAdjustment {}, RecipeVersion::LinearRgb })
                    == renderPhoto(fixture, false, {}),
            "The default tone curve changed a pre-curve linear rendition.");

        makeSchemaTenFixture(catalog);
        checkSuccess(window.openCatalog(catalog), "Opening the tone-curve catalog");
        auto* preview = dynamic_cast<PhotoPreviewView*>(
            window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        auto* histogram = dynamic_cast<PhotoHistogramView*>(
            window.findChild<QWidget*>(QStringLiteral("photoHistogram")));
        auto* button = window.findChild<QPushButton*>(QStringLiteral("masterToneCurve"));
        auto* exposure = window.findChild<QDoubleSpinBox*>(QStringLiteral("photoExposure"));
        auto* redGain = window.findChild<QDoubleSpinBox*>(QStringLiteral("renderedRgbGainRed"));
        check(preview && histogram && button && exposure && redGain && button->isEnabled(),
            "The master tone curve could not edit recipe 3.");
        waitFor([&] { return !preview->image().isNull(); }, "The tone-curve source did not render.");
        const auto baseline = preview->image();
        constexpr unsigned pixels = 80u * 40u;
        check(histogram->histogram().red.bins[55] == pixels, "The baseline histogram was wrong.");
        const auto edit = [&](const QString& text) {
            QTimer poll;
            bool submitted = false;
            QObject::connect(&poll, &QTimer::timeout, &poll, [&] {
                if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                    poll.stop();
                    dialog->setTextValue(text);
                    dialog->accept();
                    submitted = true;
                }
            });
            poll.start(5);
            button->click();
            check(submitted, "The tone-curve dialog did not accept its point list.");
        };
        const auto darkCurve = QStringLiteral("0,0;0.5,0.25;1,1");
        edit(darkCurve);
        const auto pixel = [&] { return preview->image().pixelColor(40, 20); };
        waitFor([&] { return pixel() == QColor { 69, 69, 69 }; },
            "The authored curve did not map the known source level.");
        const auto dark = preview->image();
        check(histogram->histogram().red.bins[15] == pixels
                && histogram->histogram().green.bins[15] == pixels
                && histogram->histogram().blue.bins[15] == pixels,
            "The histogram did not measure the high-precision post-curve values.");
        edit(QStringLiteral("0,0;0.5,0.2;0.5,0.8;1,1"));
        check(window.statusBar()->currentMessage().contains(QStringLiteral("Could not apply"))
                && preview->image() == dark,
            "An invalid curve was applied or failed silently.");
        edit(QStringLiteral("0,0;0.5,0.75;1,1"));
        waitFor([&] { return pixel().red() > 128; }, "The second curve did not brighten the source.");
        edit(QStringLiteral("0,0;1,1"));
        waitFor([&] { return preview->image() == baseline; }, "Default curve did not restore the source render.");
        edit(darkCurve);
        waitFor([&] { return preview->image() == dark; }, "Repeated curve edits changed the render.");

        exposure->setValue(3.0);
        waitFor([&] { return histogram->histogram().pixelsWithAnyChannelOverRange == pixels; },
            "The curve clipped above-white exposure values before histogram analysis.");
        exposure->setValue(0.0);
        waitFor([&] { return preview->image() == dark; }, "Resetting exposure changed the saved curve.");
        redGain->setValue(1.25);
        waitFor([&] { return pixel().red() > 69 && pixel().blue() == 69; },
            "Changing white balance discarded the saved master curve.");
        const auto expected = pixel();
        exportWithDialog(window, exported, QStringLiteral("JPEG exported"));
        const QImage jpeg { exported };
        const auto encoded = jpeg.pixelColor(40, 20);
        check(jpeg.size() == fixture.size() && std::abs(encoded.red() - expected.red()) <= 2
                && std::abs(encoded.green() - expected.green()) <= 2
                && std::abs(encoded.blue() - expected.blue()) <= 2
                && readFixture(original) == originalBytes,
            "JPEG export changed the source or disagreed with the curve preview.");
        window.closeCatalog();
        const EditRecipe saved { ExposureAdjustment {}, RecipeVersion::MasterPointCurve,
            RenderedRgbGains { 1250, 1000, 1000 }, MasterToneCurve::fromText(darkCurve.toStdString()) };
        check(LibrarySession::open(nativePath(catalog))->variantsForPhoto(id).at(0).recipe == saved,
            "The tone curve or white balance did not persist as recipe 4.");
        checkSuccess(window.openCatalog(catalog), "Reopening the tone-curve catalog");
        waitFor([&] { return !preview->image().isNull() && pixel() == expected; },
            "The reopened curve did not reproduce the preview.");
        window.closeCatalog();
    }

    void checkEditVariants(afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto file = [&](const char* name) { return root.filePath(QString::fromLatin1(name)); };
        const auto catalog = file("edit-variants.db");
        const auto original = file("edit-variants-original.jpg");
        QImage fixture { 80, 40, QImage::Format_RGB32 };
        fixture.fill(QColor { 64, 64, 64 });
        check(fixture.save(original, "JPEG", 100), "Cannot create the variants source fixture.");
        const auto sourceBytes = readFixture(original);
        {
            const auto library = LibrarySession::create(nativePath(catalog));
            const auto result = library->importPlan(library->previewImport({ nativePath(original) }));
            check(result.imported.size() == 1, "Could not catalog the variants fixture.");
        }

        checkSuccess(window.openCatalog(catalog), "Opening the variants catalog");
        auto* preview = dynamic_cast<PhotoPreviewView*>(
            window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        auto* selector = window.findChild<QComboBox*>(QStringLiteral("photoVariant"));
        auto* createCopy = window.findChild<QPushButton*>(QStringLiteral("createVirtualCopy"));
        auto* exposure = window.findChild<QDoubleSpinBox*>(QStringLiteral("photoExposure"));
        auto* exportButton = window.findChild<QPushButton*>(QStringLiteral("exportJpeg"));
        check(preview && selector && createCopy && exposure && exportButton,
            "The variant controls are missing.");
        const auto readyAt = [&](int level) {
            return exportButton->isEnabled() && !preview->image().isNull()
                && preview->image().pixelColor(0, 0).red() == level;
        };
        const auto expectExport = [&](const QString& path, int level) {
            exportWithDialog(window, path, QStringLiteral("JPEG exported"));
            const QImage output { path };
            check(!output.isNull() && std::abs(output.pixelColor(0, 0).red() - level) <= 1,
                "The exported JPEG did not use the selected variant recipe.");
        };
        waitFor([&] { return readyAt(64); }, "The default variant did not load.");
        check(selector->count() == 1 && selector->currentText() == QStringLiteral("Default"),
            "A new photo did not start with one default variant.");
        const auto defaultId = selector->currentData();
        exposure->setValue(1);
        check(!exportButton->isEnabled(), "Export allowed the previous recipe's preview.");
        waitFor([&] { return readyAt(90); }, "The edited default variant did not render.");
        expectExport(file("edit-variants-default.jpg"), 90);

        createCopy->click();
        check(!exportButton->isEnabled(),
            "The default preview authorized export of a copy with an identical recipe.");
        waitFor([&] { return selector->count() == 2; }, "The virtual copy was not listed.");
        check(selector->currentText() == QStringLiteral("Copy 1")
                && selector->currentData() != defaultId,
            "The newly created virtual copy was not independently selected.");
        const auto copyId = selector->currentData();
        waitFor([&] { return readyAt(90); }, "The copy did not snapshot the default recipe.");
        exposure->setValue(-1);
        check(!exportButton->isEnabled(), "Export allowed the copy's previous recipe preview.");
        waitFor([&] { return readyAt(44); }, "The edited copy did not render independently.");
        selector->setCurrentIndex(0);
        check(!exportButton->isEnabled(), "A copy preview authorized export of the default.");
        waitFor([&] { return readyAt(90); }, "Editing a copy changed the default recipe.");
        selector->setCurrentIndex(1);
        check(!exportButton->isEnabled(), "A default preview authorized export of the copy.");
        waitFor([&] { return readyAt(44); }, "Returning to the copy lost its edit.");

        window.closeCatalog();
        checkSuccess(window.openCatalog(catalog), "Reopening the variants catalog");
        waitFor([&] { return readyAt(90); }, "Reopening did not render the saved default.");
        check(selector->count() == 2 && selector->currentData() == defaultId,
            "Reopening lost a variant or changed the default identity.");
        selector->setCurrentIndex(1);
        waitFor([&] { return readyAt(44); }, "Reopening lost the saved copy recipe.");
        check(selector->currentData() == copyId, "Reopening changed the copy identity.");
        expectExport(file("edit-variants-copy.jpg"), 44);
        check(readFixture(original) == sourceBytes, "Copying or editing altered the source.");

        const auto staleSource = file("edit-variants-stale-source.jpg");
        const auto stamp = std::filesystem::last_write_time(nativePath(original));
        fixture.fill(QColor { 96, 96, 96 });
        check(fixture.save(original, "JPEG", 100), "Cannot replace the variants source fixture.");
        std::filesystem::last_write_time(nativePath(original), stamp);
        exportWithDialog(window, staleSource, QStringLiteral("Source changed on disk"));
        check(!QFileInfo::exists(staleSource), "The variant published an unpreviewed source.");
        waitFor([&] { return readyAt(68); }, "The selected copy did not refresh its changed source.");
        check(selector->currentData() == copyId, "Source refresh lost the selected variant.");
        expectExport(staleSource, 68);

        const auto staleRecipe = file("edit-variants-stale-recipe.jpg");
        const auto writer = LibrarySession::open(nativePath(catalog));
        const auto copyKey = VariantId::parse(copyId.toString().toStdString()).value();
        exportWithDialog(window, staleRecipe, QStringLiteral("Variant recipe changed"), [&] {
            writer->setVariantRecipe(copyKey, {});
        });
        check(!QFileInfo::exists(staleRecipe), "The variant published an unpreviewed recipe.");
        waitFor([&] { return readyAt(96); }, "The changed catalog recipe did not refresh the copy.");
        expectExport(staleRecipe, 96);
        window.closeCatalog();
    }

    quint16 calibratedSample(quint32 pattern, int x, int y, double value)
    {
        const int site = 2 * (y % 2) + x % 2;
        const auto channel = (pattern >> (8 * site)) & 255;
        constexpr std::array<double, 3> gain { 2, 1, 4 };
        const int black = 64 + 16 * site;
        return static_cast<quint16>(std::lround(black + value * (4095 - black) / gain.at(channel)));
    }

    double qualityTarget(int x, int y)
    {
        if (y < 32) return x < 48 ? (x % 4 < 2 ? 0.08 : 0.24)
                                 : (x - y * 2 < 62 ? 0.20 : 0.72);
        if (y < 64) return x < 78 ? 0.012 + (x % 5) * 0.003
                                 : (x + y) % 7 < 3 ? 0.45 : 0.7;
        return x < 70 ? 0.04 + 0.005 * x : 1.15;
    }

    int qualifyRawMetadata(const QString& corpus)
    {
        using namespace afterimage;
        using afterimage::frontend::nativePath;
        const QDir images(corpus);
        const auto files = images.entryInfoList(
            { "*.CR2", "*.CR3", "*.DNG", "*.NEF", "*.ARW", "*.RAF", "*.MRW" }, QDir::Files);
        check(files.size() == 8, "Expected all eight qualified RAW files.");
        QTemporaryDir temporary;
        check(temporary.isValid(), "Could not create the qualification catalog directory.");
        const auto catalog = nativePath(temporary.filePath(QStringLiteral("metadata.db")));
        auto library = LibrarySession::create(catalog);
        SqliteCatalogRepository repository(catalog);
        const Sha256FileHasher hasher;
        struct Expected {
            const char* make;
            const char* model;
            const char* time;
        };
        const std::array expected { Expected { "Canon", "EOS 350D", "2008-05-23T14:51:02" },
            Expected { "Canon", "EOS M50", "2018-07-01T11:07:39.46+02:00" },
            Expected { "Canon", "PowerShot SX100 IS", "1980-01-01T00:04:45.04" },
            Expected { "Fujifilm", "X-T1", "2017-12-29T11:09:16" },
            Expected { "Leica", "M9", "2017-01-03T16:47:22" },
            Expected { "Minolta", "DiMAGE A2", "2021-03-09T12:14:27" },
            Expected { "Nikon", "D40", "2019-12-25T11:50:21.50" },
            Expected { "Sony", "ILCE-6000", "2017-10-14T12:47:29" } };
        struct Settings {
            const char* exposure;
            const char* aperture;
            const char* sensitivity;
            const char* focalLength;
            int sensitivityKind = 0;
        };
        const std::array settings { Settings { "1/30", "9/2", "100", "160" },
            Settings { "1/60", "4", "1000", "15", 2 },
            Settings { "59419/1000000", "7/2", "800", "72/5" },
            Settings { "1/750", "28/5", "200", "23", 1 }, Settings { "1/45", nullptr, "640", "50" },
            Settings { "1/125", "28/5", "64", "2681/256" },
            Settings { "1/80", "63/10", "200", "30" }, Settings { "1/160", "5", "100", "39", 2 } };
        std::size_t sample = 0;
        const std::array<const char*, 8> lensNames { nullptr, "EF-M15-45mm f/3.5-6.3 IS STM",
            nullptr, "XF23mmF1.4 R", nullptr, nullptr, nullptr, "E 18-55mm F3.5-5.6 OSS" };
        const std::array lensStates { LensIdentity::UnqualifiedId, LensIdentity::Standard,
            LensIdentity::Unknown, LensIdentity::Standard, LensIdentity::UnqualifiedId,
            LensIdentity::Unknown, LensIdentity::UnqualifiedId, LensIdentity::Standard };
        for (const auto& file : files) {
            const auto& reference = expected[sample];
            const auto lensName = lensNames[sample];
            const auto lensState = lensStates[sample];
            const auto& capture = settings[sample++];
            const auto path = nativePath(file.absoluteFilePath());
            const auto fingerprint = FileInspector { hasher }.inspect(path);
            const Photo photo { PhotoId::generate() };
            const Asset raw { AssetId::generate(), photo.id(), path, AssetRole::Primary,
                fingerprint };
            const Asset jpeg { AssetId::generate(), photo.id(), "qualification-companion.jpg",
                AssetRole::Companion, fingerprint };
            repository.addPhotoWithAssets(photo, { raw, jpeg });
            const MetadataOrigin exif { MetadataStandard::Exif, MetadataLocation::Embedded,
                "Synthetic companion" };
            library->saveAssetMetadata(jpeg,
                { jpeg.id(), fingerprint.contentHash, metadataDiscoveryVersion,
                    { MetadataStatus::Ready,
                        { { MetadataField::CameraMake, "Companion", exif, false, { } },
                            { MetadataField::CameraModel, "Companion model", exif, false, { } },
                            { MetadataField::Captured, "2000-01-01T00:00:00", exif, false, { } },
                            { MetadataField::ExposureTime, "2", exif, false, { } },
                            { MetadataField::Aperture, "8", exif, false, { } },
                            { MetadataField::Iso, "1600", exif, false, { } },
                            { MetadataField::FocalLength, "300", exif, false, { } } } } });
            const auto discovered = discoverAssetMetadata(catalog, raw, false);
            const auto saved = library->assetMetadata(raw.id());
            check(saved && saved->container == MetadataContainer::Raw
                    && saved->contentHash == fingerprint.contentHash,
                "RAW metadata was not persisted.");
            check(discovered.status == MetadataStatus::Ready
                    || discovered.status == MetadataStatus::Malformed,
                "RAW metadata identification failed.");
            const auto resolved = library->resolvedCaptureMetadata(photo.id());
            check(resolved.size() == 7, "Expected seven resolved capture fields.");
            std::cout << file.fileName().toStdString()
                      << " | status=" << static_cast<int>(discovered.status);
            unsigned nativeIdentityFields = 0;
            for (const auto& field : resolved) {
                using Field = MetadataField;
                const auto kind = field.selected.value.field;
                const char* expectedValue = nullptr;
                switch (kind) {
                case Field::Captured:
                    expectedValue = reference.time;
                    break;
                case Field::CameraMake:
                    expectedValue = reference.make;
                    break;
                case Field::CameraModel:
                    expectedValue = reference.model;
                    break;
                case Field::ExposureTime:
                    expectedValue = capture.exposure;
                    break;
                case Field::Aperture:
                    expectedValue = capture.aperture;
                    break;
                case Field::Iso:
                    expectedValue = capture.sensitivity;
                    break;
                case Field::FocalLength:
                    expectedValue = capture.focalLength;
                    break;
                default:
                    throw std::logic_error("Unexpected resolved corpus field.");
                }
                std::cout << " | " << static_cast<int>(kind) << '=' << field.selected.value.value
                          << " [" << field.selected.value.winner.property << ']' << std::flush;
                check(field.selected.value.value == (expectedValue ? expectedValue : "8"),
                    "A corpus capture metadata value differed from the reference.");
                const auto native = std::find_if(discovered.values.begin(), discovered.values.end(),
                    [&](const auto& value) { return value.field == field.selected.value.field; });
                const bool usesRaw = native != discovered.values.end();
                check(usesRaw == (expectedValue != nullptr),
                    "Unexpected native setting availability.");
                check(field.selected.asset == (usesRaw ? raw.id() : jpeg.id()),
                    "Incorrect RAW metadata precedence.");
                if (usesRaw) {
                    check(field.selected.value.value == native->value && field.companion
                            && field.companion->asset == jpeg.id() && field.selected.value.conflict,
                        "RAW metadata provenance or conflict was lost.");
                    if (kind == Field::CameraMake || kind == Field::CameraModel) {
                        check(native->winner.standard == MetadataStandard::LibRaw,
                            "RAW camera identity has incorrect extraction provenance.");
                        ++nativeIdentityFields;
                    }
                    else {
                        check(native->winner.standard == MetadataStandard::Exif,
                            "Native capture settings must use direct EXIF on this corpus.");
                    }
                    if (kind == Field::Iso)
                        check(static_cast<int>(native->sensitivityKind) == capture.sensitivityKind,
                            "Incorrect corpus sensitivity kind.");
                }
                std::cout << (usesRaw ? " RAW" : " JPEG fallback");
            }
            check(
                nativeIdentityFields == 2, "A corpus camera did not report source make and model.");
            const auto lens = library->resolvedLensMetadata(photo.id());
            check(lens.raw && lens.raw->metadata.lens
                    && lens.raw->metadata.lens->identity == lensState,
                "Unexpected corpus lens identity confidence.");
            const auto& evidence = *lens.raw->metadata.lens;
            const auto lensModel
                = std::find_if(lens.fields.begin(), lens.fields.end(), [](const auto& item) {
                      return item.selected.value.field == afterimage::MetadataField::LensModel;
                  });
            if (lensName) {
                check(lensModel != lens.fields.end() && lensModel->selected.value.value == lensName
                        && lensModel->selected.value.winner.property == "ExifIFD:LensModel",
                    "A corpus RAW lens model did not match the independently reported EXIF tag.");
            }
            else {
                check(lensModel == lens.fields.end(), "An unqualified corpus lens was named.");
            }
            std::cout << " | lens " << static_cast<int>(evidence.identity);
            for (const auto& field : lens.fields)
                std::cout << " [" << field.selected.value.winner.property << '='
                          << field.selected.value.value << ']';
            for (const auto& item : evidence.observations)
                std::cout << " [" << static_cast<int>(item.first) << '=' << item.second << ']';
            check(Sha256FileHasher { }.hashFile(path) == fingerprint.contentHash,
                "RAW original was changed.");
            std::cout << '\n';
        }
        return 0;
    }

    int qualifyRaw(const QString& corpus, const QString& output, bool compare)
    {
        using namespace afterimage::frontend;
        using namespace afterimage::imaging;
        const QDir images { corpus };
        const QDir results { output };
        check(images.exists() && results.exists(), "Qualification needs corpus and output folders.");
        QTemporaryDir temp;
        check(temp.isValid(), "Could not create a synthetic fixture folder.");
        constexpr auto pattern = 0x02010100u;
        const auto synthetic = temp.filePath(QStringLiteral("synthetic-quality.dng"));
        writeFixture(synthetic, makeRawPreviewFixture(true, pattern, 1,
            [pattern](int x, int y) { return calibratedSample(pattern, x, y, qualityTarget(x, y)); }));
        const std::array names { "AHD", "Modified-AHD", "DCB", "DCB-enhanced" };
        const std::array algorithms { RawDemosaic::Ahd, RawDemosaic::ModifiedAhd,
            RawDemosaic::Dcb, RawDemosaic::DcbEnhanced };
        auto files = images.entryInfoList({ QStringLiteral("*.CR2"), QStringLiteral("*.CR3"),
            QStringLiteral("*.DNG"), QStringLiteral("*.NEF"), QStringLiteral("*.ARW"),
            QStringLiteral("*.RAF"), QStringLiteral("*.MRW") }, QDir::Files);
        files.push_front(QFileInfo { synthetic });
        for (const auto& file : files) {
            const auto path = nativePath(file.absoluteFilePath());
            const auto meta = processRawSource(path, RawSourceRequest::Identify);
            const auto embedded = processRawSource(path, RawSourceRequest::Embedded);
            std::cout << file.fileName().toStdString() << " probe=" << static_cast<int>(meta.status)
                      << " JPEG bytes=" << embedded.embeddedJpeg.size();
            if (meta.metadata) {
                const auto& m = *meta.metadata;
                std::cout << " CFA=" << static_cast<int>(m.cfa) << " raw=" << m.rawWidth << 'x'
                          << m.rawHeight << " visible=" << m.camera.width << 'x' << m.camera.height
                          << " ISO=" << m.iso;
            }
            std::cout << std::endl;
            const bool xtrans = meta.metadata && meta.metadata->cfa == RawCfa::XTrans;
            const auto count = xtrans || !compare ? 1u : names.size();
            for (std::size_t trial = 0; trial < count; ++trial) {
                const auto result = processRawSource(path, RawSourceRequest::Native, {}, algorithms[trial]);
                const auto* name = xtrans ? "XTrans-3" : names[trial];
                std::cout << "  " << name << " status=" << static_cast<int>(result.status);
                if (result.image) {
                    const auto& image = *result.image;
                    double chroma = 0;
                    std::array<double, 3> sqError {};
                    std::array<std::uint64_t, 3> counts {};
                    std::uint64_t nonFinite = 0;
                    std::uint64_t hot = 0;
                    for (int y = 0; y < image.height; ++y) {
                        for (int x = 0; x < image.width; ++x) {
                            const auto p = image.pixels[static_cast<std::size_t>(y) * image.width + x];
                            nonFinite += !std::isfinite(p.red) || !std::isfinite(p.green)
                                || !std::isfinite(p.blue);
                            hot += std::max({p.red, p.green, p.blue}) > 1;
                            if (file.absoluteFilePath() != synthetic || x < 8 || y < 8
                                || x >= image.width - 8 || y >= image.height - 8) continue;
                            const auto expected = qualityTarget(x, y);
                            const auto mean = (p.red + p.green + p.blue) / 3.0;
                            const std::size_t region = y < 32 ? 0 : y < 64 ? 1 : 2;
                            sqError[region] += (mean - expected) * (mean - expected);
                            ++counts[region];
                            chroma += std::max({p.red, p.green, p.blue})
                                - std::min({p.red, p.green, p.blue});
                        }
                    }
                    std::cout << " output=" << image.width << 'x' << image.height << " WB="
                              << static_cast<int>(image.balance) << " headroom=" << hot
                              << " nonfinite=" << nonFinite;
                    if (file.absoluteFilePath() == synthetic) {
                        std::cout << " region RMSE=" << std::sqrt(sqError[0] / counts[0]) << ','
                                  << std::sqrt(sqError[1] / counts[1]) << ','
                                  << std::sqrt(sqError[2] / counts[2]) << " chroma="
                                  << chroma / (counts[0] + counts[1] + counts[2]);
                    }
                    const auto rendition = renderRawPhoto(image, {});
                    const auto outputPath = results.filePath(file.completeBaseName()
                        + QStringLiteral("-") + QString::fromLatin1(name));
                    check(!rendition.isNull()
                            && rendition.scaled(800, 600, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                                   .save(outputPath + QStringLiteral("-overview.png"), "PNG")
                            && rendition.copy(rendition.width() / 2 - 96, rendition.height() / 2 - 48,
                                   192, 96).save(outputPath + QStringLiteral("-detail.png"), "PNG"),
                        "Could not record the RAW demosaic comparison.");
                }
                std::cout << std::endl;
            }
        }
        return 0;
    }

    void checkNativeRaw(afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        using namespace afterimage::imaging;
        const auto file = [&](const char* name) { return root.filePath(QString::fromLatin1(name)); };
        constexpr auto rggb = 0x02010100u;
        constexpr auto bggr = 0x00010102u;
        const auto raw = file("native-raw.dng");
        const auto rotated = file("native-rotated.dng");
        const auto invalid = file("native-invalid.dng");
        const auto daylight = file("native-daylight.dng");
        const auto catalog = file("native-raw.db");
        const auto companion = file("native-raw.jpg");
        const auto jpeg = file("native-export.jpg");
        const auto stale = file("native-stale.jpg");
        const auto sample = [](quint32 pattern) {
            return [pattern](int x, int y) {
                return calibratedSample(pattern, x, y, x < 80 ? 0.20 : 1.2);
            };
        };
        const auto sourceBytes = makeRawPreviewFixture(true, rggb, 1, sample(rggb));
        writeFixture(raw, sourceBytes);
        writeFixture(rotated, makeRawPreviewFixture(true, bggr, 6, sample(bggr)));
        writeFixture(invalid, makeRawPreviewFixture(true, rggb, 1, sample(rggb), 64));
        writeFixture(daylight, makeRawPreviewFixture());
        QImage proxy { 36, 24, QImage::Format_RGB32 };
        proxy.fill(Qt::blue);
        check(proxy.save(companion, "JPEG"), "Could not write the RAW companion fixture.");
        const auto metadata = processRawSource(nativePath(raw), RawSourceRequest::Identify);
        check(metadata.status == RawStatus::Ready && metadata.metadata && !metadata.image
                && metadata.metadata->rawWidth == 162 && metadata.metadata->rawHeight == 96
                && metadata.metadata->cfa == RawCfa::Bayer && metadata.metadata->pattern[0] == 0
                && metadata.metadata->bits == 16 && metadata.metadata->white[0] == 4095,
            "Native RAW identification did not preserve CFA geometry and levels.");
        const auto decoded = processRawSource(nativePath(raw), RawSourceRequest::Native);
        const auto repeat = processRawSource(nativePath(raw), RawSourceRequest::Native);
        const auto turned = processRawSource(nativePath(rotated), RawSourceRequest::Native);
        check(decoded.image && repeat.image && turned.image
                && decoded.image->balance == RawCameraBalance::AsShot
                && turned.image->width == 96 && turned.image->height == 162
                && turned.metadata->pattern[0] == 2,
            "Native RAW did not decode both CFA arrangements with the requested orientation.");
        const auto& box = decoded.image->pixels;
        const auto dark = box.at(42 * 162 + 40);
        const auto bright = box.at(42 * 162 + 120);
        const auto rotatedDark = turned.image->pixels.at(40 * 96 + 53);
        const auto close = [](LinearRgb p, double value) {
            return std::abs(p.red - value) < 0.002 && std::abs(p.green - value) < 0.002
                && std::abs(p.blue - value) < 0.002;
        };
        check(close(dark, 0.20) && close(bright, 1.2) && close(rotatedDark, 0.20),
            "RAW black levels, camera WB, orientation or highlight headroom were incorrect.");
        check(std::equal(box.begin(), box.end(), repeat.image->pixels.begin(),
                  [](LinearRgb a, LinearRgb b) {
                      return a.red == b.red && a.green == b.green && a.blue == b.blue
                          && std::isfinite(a.red) && std::isfinite(a.green) && std::isfinite(a.blue);
                  }), "Native RAW was non-finite or changed between repeated evaluations.");
        check(!processRawSource(nativePath(invalid), RawSourceRequest::Native).image,
            "A malformed black and white span was rendered.");
        const auto daylightRender = processRawSource(nativePath(daylight), RawSourceRequest::Native);
        check(daylightRender.image && daylightRender.image->balance == RawCameraBalance::Daylight,
            "Missing as-shot RAW white balance did not use the fixed daylight coefficients.");
        check(!rawMemoryFits(6000, 4000, 6000, 4000, 24 * 1024 * 1024, true)
                && rawMemoryFits(6000, 4000, 6000, 4000, 24 * 1024 * 1024, false)
                && !rawMemoryFits(0, 4000, 6000, 4000, 10, true)
                && !rawMemoryFits(0xffffffffu, 0xffffffffu, 1, 1, 10, false),
            "RAW peak planning did not enforce x86 and invalid-dimension limits.");

        const auto reduced
            = processRawSource(nativePath(rotated), RawSourceRequest::HalfSizeQualification);
        const auto reducedAgain
            = processRawSource(nativePath(rotated), RawSourceRequest::HalfSizeQualification);
        check(reduced.image && reducedAgain.image && reduced.image->width == 48
                && reduced.image->height == 81 && reduced.contentHash == turned.contentHash
                && close(reduced.image->pixels.at(20 * 48 + 26), 0.20)
                && std::equal(reduced.image->pixels.begin(), reduced.image->pixels.end(),
                    reducedAgain.image->pixels.begin(),
                    [](LinearRgb a, LinearRgb b) {
                        return a.red == b.red && a.green == b.green && a.blue == b.blue;
                    }),
            "Half-size qualification did not preserve rotated geometry, balance or repeatability.");
        check(processRawSource(nativePath(raw), RawSourceRequest::HalfSizeQualification,
                  [] {
                      return true;
                  }).status
                == RawStatus::Cancelled,
            "The half-size qualification did not honor cancellation.");
        EditRecipe streamedRecipe;
        streamedRecipe.exposure = ExposureAdjustment(15);
        streamedRecipe.whiteBalance = RenderedRgbGains(1320, 850, 1200);
        streamedRecipe.masterCurve = MasterToneCurve::fromText("0,0;0.21,0.095;0.58,0.73;1,1");
        const auto reference = renderManagedPhoto({}, {}, &*turned.image, streamedRecipe, 71,
            false, OutputTransformVersion::IccV1).image;
        const auto consume = [&](int width, int height, const QualificationRowReader& rows) {
            check(width == turned.image->width && height == turned.image->height,
                "AHD row qualification changed oriented dimensions.");
            check(qualifyAhdThumbnailRows({width, height}, rows, streamedRecipe, 71) == reference,
                "AHD row qualification changed an edited or fractionally weighted pixel.");
            check(qualifyAhdThumbnailRows({width, height}, rows, streamedRecipe, 71) == reference,
                "AHD row qualification changed pixels on repeat.");
            return true;
        };
        const auto streamed = qualifyAhdThumbnailSource(nativePath(rotated), consume, {});
        check(streamed.status == RawStatus::Ready && !streamed.image
                && streamed.contentHash == turned.contentHash
                && Sha256FileHasher{}.hashFile(nativePath(rotated)) == turned.contentHash,
            "AHD row qualification did not retain source identity without a full working raster.");
        bool startRows = false;
        const auto cancelledRows = qualifyAhdThumbnailSource(nativePath(rotated),
            [&](int width, int, const QualificationRowReader& rows) {
                std::vector<LinearRgb> row(width);
                startRows = true;
                return rows(0, row.data(), row.size());
            }, {}, [&] { return startRows; });
        check(cancelledRows.status == RawStatus::Cancelled && !cancelledRows.contentHash,
            "Cancelled AHD row stream returned usable source state.");
        const auto m50Budget
            = halfSizeQualificationEstimate(6080, 4056, 6024, 4020, 21 * 1024 * 1024);
        const auto excessive
            = halfSizeQualificationEstimate(8000, 6000, 8000, 6000, maxRawFileBytes);
        check(m50Budget && *m50Budget <= halfSizeQualificationLimit && excessive
                && *excessive > halfSizeQualificationLimit
                && !halfSizeQualificationEstimate(0xffffffffu, 0xffffffffu, 1, 1, 1),
            "The half-size qualification did not bound its allocation estimate.");

        const auto id = [&] {
            const auto library = LibrarySession::create(nativePath(catalog));
            const auto plan = library->previewImport({ nativePath(raw), nativePath(companion) });
            const auto result = library->importPlan(plan);
            check(result.imported.size() == 1, "Could not import the new RAW and its companion.");
            const auto photo = result.imported.at(0).result.photoId;
            const auto variant = library->variantsForPhoto(photo).front();
            bool sawProxy = false;
            bool canonicalReady = false;
            PhotoPreviewLoader loader { [&](PhotoPreviewResult result) {
                if (result.proxy) sawProxy = !result.source && !result.complete;
                if (result.complete) canonicalReady = result.source && result.rawRaster;
            }, nullptr };
            loader.request(library->assetsForPhoto(photo), variant);
            waitFor([&] { return canonicalReady; }, "The native RAW preview loader did not finish.");
            check(sawProxy, "A temporary companion preview carried export authorization.");
            return variant.key.id;
        }();
        checkSuccess(window.openCatalog(catalog), "Opening native RAW catalog");
        auto* status = window.findChild<QLabel*>(QStringLiteral("rawSourceStatus"));
        auto* preview = dynamic_cast<PhotoPreviewView*>(
            window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        auto* histogram = dynamic_cast<PhotoHistogramView*>(
            window.findChild<QWidget*>(QStringLiteral("photoHistogram")));
        auto* fallback = window.findChild<QPushButton*>(QStringLiteral("companionFallback"));
        auto* exportButton = window.findChild<QPushButton*>(QStringLiteral("exportJpeg"));
        auto* userGain = window.findChild<QDoubleSpinBox*>(QStringLiteral("renderedRgbGainRed"));
        check(status && preview && fallback && exportButton && histogram && userGain,
            "RAW controls are missing.");
        waitFor([&] { return exportButton->isEnabled(); }, "Native RAW did not authorize export.");
        check(status->text().contains(QStringLiteral("RAW sensor render"))
                && preview->image().size() == QSize { 162, 96 }
                && histogram->histogram().totalPixels == 162 * 96
                && histogram->histogram().pixelsWithAnyChannelOverRange > 0,
            "A companion displaced native RAW, or analysis lost full-resolution headroom.");
        const auto previewPixel = preview->image().pixelColor(40, 42);
        userGain->setValue(1.5);
        check(!exportButton->isEnabled(), "Old RAW edits authorized export after a user gain change.");
        waitFor([&] { return exportButton->isEnabled()
                && preview->image().pixelColor(40, 42).red() > previewPixel.red(); },
            "Rendered-RGB white balance did not edit the RAW working pixels.");
        userGain->setValue(1.0);
        waitFor([&] { return exportButton->isEnabled()
                && preview->image().pixelColor(40, 42) == previewPixel; },
            "Repeated RAW edits accumulated or changed camera white balance.");
        exportWithDialog(window, jpeg, QStringLiteral("JPEG exported"));
        const QImage exported { jpeg };
        check(exported.size() == preview->image().size()
                && std::abs(exported.pixelColor(40, 42).red() - previewPixel.red()) <= 2
                && readFixture(raw) == sourceBytes,
            "RAW preview and export disagreed or export changed its source.");

        writeFixture(raw, QByteArray(8192, '\0'));
        exportWithDialog(window, stale, QStringLiteral("Source changed on disk"));
        check(!QFileInfo::exists(stale), "RAW export published after a source revision changed.");
        waitFor([&] { return !fallback->isHidden(); }, "No explicit companion fallback was offered.");
        check(!exportButton->isEnabled(), "Failed RAW silently authorized a companion export.");
        fallback->click();
        check(!exportButton->isEnabled(), "Switching source mode reused an earlier preview.");
        waitFor([&] { return exportButton->isEnabled(); }, "Explicit companion did not render.");
        check(preview->image().size() == proxy.size()
                && status->text() == QStringLiteral("Companion file fallback")
                && LibrarySession::open(nativePath(catalog))->variant(id).source.mode
                    == RawSourceMode::Companion,
            "The fallback was not identified and persisted independently of RAW-native rendering.");
        exportWithDialog(window, stale, QStringLiteral("JPEG exported"));
        check(QImage { stale }.size() == proxy.size(), "Explicit companion export was not eligible.");
        window.closeCatalog();

        QByteArray embedded;
        QBuffer thumb { &embedded };
        QImage thumbImage { 80, 60, QImage::Format_RGB32 };
        thumbImage.fill(Qt::red);
        check(thumb.open(QIODevice::WriteOnly) && thumbImage.save(&thumb, "JPEG"),
            "Could not encode the embedded preview fixture.");
        const auto embeddedRaw = file("embedded-only.dng");
        writeFixture(embeddedRaw, makeRawPreviewFixture(true, rggb, 1, sample(rggb), 64, embedded));
        const auto embeddedResult
            = processRawSource(nativePath(embeddedRaw), RawSourceRequest::Embedded);
        check(embeddedResult.contentHash && !embeddedResult.embeddedJpeg.empty()
                && !embeddedResult.image,
            "Could not extract the DNG's JPEG from its linked preview IFD.");
        const auto embeddedCatalog = file("native-embedded.db");
        {
            auto library = LibrarySession::create(nativePath(embeddedCatalog));
            const auto plan = library->previewImport({ nativePath(embeddedRaw) });
            check(library->importPlan(plan).imported.size() == 1, "Could not catalog embedded fixture.");
        }
        checkSuccess(window.openCatalog(embeddedCatalog), "Opening embedded-fallback catalog");
        auto* embeddedButton = window.findChild<QPushButton*>(QStringLiteral("embeddedFallback"));
        waitFor([&] { return embeddedButton && !embeddedButton->isHidden(); },
            "Failed RAW did not surface its separate embedded preview fallback.");
        check(!exportButton->isEnabled(), "An embedded proxy authorized export.");
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        auto* grid = window.findChild<QPushButton*>(QStringLiteral("thumbnailGridToggle"));
        const auto* thumbnails
            = list ? dynamic_cast<const ThumbnailDelegate*>(list->itemDelegate()) : nullptr;
        check(grid && thumbnails, "RAW thumbnail controls are missing.");
        if (!grid->isChecked()) {
            grid->click();
        }
        waitFor([&] { return !thumbnails->cachedThumbnail(0).isNull(); },
            "The grid did not show the RAW embedded JPEG.");
        check(!exportButton->isEnabled(), "A Library thumbnail authorized export.");
        grid->click();
        embeddedButton->click();
        waitFor([&] { return exportButton->isEnabled(); }, "The selected embedded fallback did not render.");
        const auto embeddedExport = file("embedded-export.jpg");
        exportWithDialog(window, embeddedExport, QStringLiteral("JPEG exported"));
        const QImage embeddedJpeg { embeddedExport };
        check(embeddedJpeg.size() == thumbImage.size() && embeddedJpeg.pixelColor(20, 20).red() > 240
                && status->text() == QStringLiteral("Embedded JPEG fallback"),
            "Embedded fallback was not identified and exported with its own dimensions.");
        window.closeCatalog();
    }

    void checkLegacyHistogram()
    {
        using namespace afterimage;
        QImage source { 1, 1, QImage::Format_RGB32 };
        source.fill(QColor { 64, 128, 192 });
        const EditRecipe recipe { ExposureAdjustment { 10 }, RecipeVersion::Legacy };
        imaging::RgbHistogram histogram;
        const auto output = frontend::renderPhoto(source, false, recipe, &histogram);
        check(output.pixelColor(0, 0) == QColor { 90, 176, 255 }
                && output == frontend::renderPhoto(source, false, recipe),
            "Analyzing the legacy recipe changed its encoded output.");
        check(histogram.totalPixels == 1 && histogram.red.bins[26] == 1
                && histogram.green.bins[110] == 1 && histogram.blue.overRange == 1
                && histogram.blue.bins.back() == 0 && histogram.pixelsWithAnyChannelOverRange == 1,
            "The legacy histogram did not measure the exposed linear values before encoding.");
        const EditRecipe neutral { ExposureAdjustment {}, RecipeVersion::Legacy };
        imaging::RgbHistogram neutralHistogram;
        check(frontend::renderPhoto(source, false, neutral, &neutralHistogram) == source
                && neutralHistogram.totalPixels == 1 && neutralHistogram.red.bins[13] == 1,
            "Legacy neutral analysis changed the image or skipped measurement.");
    }

    void checkJpegExportPublication(const QTemporaryDir& root)
    {
        using namespace afterimage::frontend;
        const auto output = root.filePath(QStringLiteral("export-publication.jpg"));
        const auto destination = nativePath(output);
        QString temporary;
        const auto writePartial = [&](QFile& file) {
            temporary = file.fileName();
            check(QFileInfo { temporary }.absolutePath() == root.path(),
                "The export staging file was outside the destination directory.");
            check(file.write("partial") == 7, "Could not write the simulated export.");
        };
        try {
            publishExportFile(
                destination,
                [&](QFile& file) {
                    writePartial(file);
                    throw std::runtime_error("simulated encoder failure");
                },
                [](const QString&) {});
            check(false, "An incomplete export was published.");
        }
        catch (const std::runtime_error& failure) {
            check(std::string { failure.what() } == "simulated encoder failure",
                "The staged encoder failure was reported incorrectly.");
        }
        check(!temporary.isEmpty() && !QFileInfo::exists(temporary) && !QFileInfo::exists(output),
            "Encoder failure left a partial file.");

        try {
            publishExportFile(
                destination,
                [&](QFile& file) {
                    writePartial(file);
                    writeFixture(output, "occupied during encode");
                },
                [](const QString&) {});
            check(false, "A late destination collision was accepted.");
        }
        catch (const std::filesystem::filesystem_error& failure) {
            check(failure.code() == std::errc::file_exists,
                "The late destination collision was reported incorrectly.");
        }
        check(!QFileInfo::exists(temporary) && readFixture(output) == "occupied during encode",
            "Publication changed an occupied destination or left a staging file.");

        const auto blocked = nativePath(root.filePath(QStringLiteral("export-cleanup-failure.jpg")));
        try {
            publishExportFile(blocked, writePartial, [&](const QString& file) {
                check(QFile::remove(file) && QDir { }.mkdir(file),
                    "Could not simulate a staging cleanup failure.");
                writeFixture(QDir { file }.filePath(QStringLiteral("retained")));
                throw std::runtime_error("simulated validation failure");
            });
            check(false, "A failed validation was accepted.");
        }
        catch (const std::runtime_error& failure) {
            const auto message = QString::fromUtf8(failure.what());
            check(message.contains(QStringLiteral("Temporary export cleanup failed"))
                    && message.contains(temporary) && message.contains(QStringLiteral("validation failure")),
                "The cleanup failure did not identify the retained path and original error.");
        }
        check(QFileInfo::exists(temporary) && !std::filesystem::exists(blocked),
            "The simulated cleanup failure did not preserve the recoverable staging path.");
    }

    void checkOrientedJpegExport(const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto original = root.filePath(QStringLiteral("oriented-source.jpg"));
        const auto output = root.filePath(QStringLiteral("oriented-export.jpg"));
        QImage fixture { 37, 23, QImage::Format_RGB32 };
        for (int y = 0; y < fixture.height(); ++y) {
            for (int x = 0; x < fixture.width(); ++x) {
                fixture.setPixelColor(x, y, x < 18 ? Qt::red : Qt::blue);
            }
        }
        fixture.setText(QStringLiteral("Description"), QStringLiteral("private-source-comment"));
        check(fixture.save(original, "JPEG"), "Could not encode the orientation fixture.");
        auto bytes = readFixture(original);
        // APP1 contains one little-endian EXIF Orientation entry with value 6.
        bytes.insert(2,
            QByteArray::fromHex(
                "ffe1002245786966000049492a0008000000010012010300010000000600000000000000"));
        writeFixture(original, bytes);

        auto library
            = LibrarySession::create(nativePath(root.filePath(QStringLiteral("oriented.db"))));
        const auto imported = library->importPlan(library->previewImport({ nativePath(original) }));
        const auto assets = library->assetsForPhoto(imported.imported.at(0).result.photoId);
        const auto decoded = readPhotoForExport(assets, {});
        check(decoded.source && decoded.raster.size() == QSize { 23, 37 },
            "The EXIF orientation fixture did not rotate.");
        check(exportPhotoJpeg(assets, {}, *decoded.source, nativePath(output))
                == JpegExportResult::Published,
            "The upright JPEG could not be exported.");
        const QImage exported { output };
        const auto exportBytes = readFixture(output);
        check(exported.size() == QSize { 23, 37 } && exported.pixelColor(10, 4).red() > 240
                && exported.pixelColor(10, 32).blue() > 240 && exported.colorSpace().isValid()
                && readJpegProfile(output).bytes == imaging::canonicalSrgbProfile(),
            "Export did not bake orientation into profiled pixels.");
        check(bytes.contains("private-source-comment")
                && !exportBytes.contains("private-source-comment")
                && !exportBytes.contains(QByteArray("Exif\0\0", 6))
                && readFixture(original) == bytes,
            "Export retained private metadata or modified the oriented source.");
    }

    void checkMaximumJpegExport(const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto original = root.filePath(QStringLiteral("maximum-size.jpg"));
        const auto output = root.filePath(QStringLiteral("maximum-size-export.jpg"));
        const QSize dimensions { 8000, 4000 };
        {
            QImage fixture { dimensions, QImage::Format_RGB888 };
            fixture.fill(QColor { 64, 64, 64 });
            check(fixture.save(original, "JPEG"), "Could not encode the maximum-size fixture.");
        }
        auto library
            = LibrarySession::create(nativePath(root.filePath(QStringLiteral("maximum-size.db"))));
        const auto imported = library->importPlan(library->previewImport({ nativePath(original) }));
        const auto assets = library->assetsForPhoto(imported.imported.at(0).result.photoId);
        const auto revision = SourceRevision { assets.front().id(),
            assets.front().fingerprint().contentHash, PhotoFileType::Jpeg,
            { SourceInterpretationVersion::RawNativeV1, RawSourceMode::Canonical,
                EncodedColorVersion::Legacy } };
        check(exportPhotoJpeg(assets, { ExposureAdjustment { 10 } }, revision, nativePath(output))
                    == JpegExportResult::Published
                && QImageReader { output }.size() == dimensions,
            "A maximum-size JPEG did not export at its full dimensions.");
    }

    void checkColorManagement(afterimage::frontend::MainWindow& window, const QTemporaryDir& root,
        bool readinessOnly = false, const QString& previousCatalog = {})
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        using namespace afterimage::imaging;
        class SimulatedMonitor final : public MonitorProfileProvider {
        public:
            ProfileInput selected;
            ProfileInput profile(const QScreen&) const override { return selected; }
        };

        const auto catalog = root.filePath(QStringLiteral("color-managed.db"));
        const auto original = root.filePath(QStringLiteral("linear-romm-input.jpg"));
        const auto output = root.filePath(QStringLiteral("canonical-icc-output.jpg"));
        QImage fixture { 1260, 620, QImage::Format_RGB888 };
        fixture.fill(QColor { 64, 64, 64 });
        check(fixture.save(original, "JPEG", 100), "Could not create the managed JPEG fixture.");
        auto originalBytes = readFixture(original);
        const auto& working = workingRommProfile();
        const auto length = working.size() + 16;
        QByteArray segment("\xff\xe2", 2);
        segment.append(static_cast<char>(length >> 8));
        segment.append(static_cast<char>(length & 255));
        segment.append("ICC_PROFILE\0\x01\x01", 14);
        segment.append(
            reinterpret_cast<const char*>(working.data()), static_cast<int>(working.size()));
        originalBytes.insert(2, segment);
        writeFixture(original, originalBytes);
        const auto photo = [&] {
            const auto library = LibrarySession::create(nativePath(catalog));
            const auto result
                = library->importPlan(library->previewImport({ nativePath(original) }));
            return result.imported.at(0).result.photoId;
        }();

        auto* view = dynamic_cast<PhotoPreviewView*>(
            window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        auto* exportButton = window.findChild<QPushButton*>(QStringLiteral("exportJpeg"));
        auto* histogram = dynamic_cast<PhotoHistogramView*>(
            window.findChild<QWidget*>(QStringLiteral("photoHistogram")));
        auto* loader = dynamic_cast<PhotoPreviewLoader*>(
            window.findChild<QObject*>(QStringLiteral("photoPreviewLoader")));
        check(view && exportButton && histogram && loader,
            "The color integration test needs the preview controls.");
        if (!previousCatalog.isEmpty()) {
            checkSuccess(window.openCatalog(previousCatalog), "Opening the previous source catalog");
            check(loader->loading(), "Expected an in-flight previous source request.");
        }
        auto monitor = std::make_unique<SimulatedMonitor>();
        auto* simulated = monitor.get();
        view->setMonitorProfileProvider(std::move(monitor));
        const auto sourceLoads = loader->sourceLoadCount();
        checkSuccess(window.openCatalog(catalog), "Opening the color-managed catalog");
        QElapsedTimer readiness;
        readiness.start();
        bool authorizedDuringPreparation = false;
        // Bound asynchronous preparation in this fixture, then check authority immediately.
        // The x86 Debug worker can correctly finish after the generic five-second test wait.
        waitFor([&] {
            const bool loading = loader->loading();
            if (loading && exportButton->isEnabled())
                authorizedDuringPreparation = true;
            return !loading;
        }, "The ICC source preparation did not finish.", 10000);
        check(!authorizedDuringPreparation && loader->sourceLoadCount() == sourceLoads + 1
                && exportButton->isEnabled(),
            "The ICC source did not become authoritative.");
        std::cout << "ICC source authority ready in " << readiness.elapsed()
                  << " ms, one source load\n";
        const auto canonical = view->workingPreview();
        check(canonical && canonical->size.width() == 1024 && !canonical->pixels.empty()
                && std::abs(canonical->pixels.front().red - 64.0f / 255.0f) < .00005f
                && histogram->histogram().totalPixels == 1260u * 620u,
            "ICC or display scaling altered the linear source measurements.");
        const auto fallback = view->image();
        check(fallback.pixelColor(16, 16).red() >= 136 && fallback.pixelColor(16, 16).red() <= 138
                && view->displayProfileFingerprint() == canonicalSrgbFingerprint()
                && view->toolTip().contains(QStringLiteral("Embedded ICC")),
            "The view did not use the embedded ROMM input and sRGB destination.");
        if (readinessOnly) {
            check(readFixture(original) == originalBytes, "ICC source preparation modified the original.");
            window.closeCatalog();
            view->setMonitorProfileProvider(systemMonitorProfiles());
            return;
        }
        auto* grid = window.findChild<QPushButton*>(QStringLiteral("thumbnailGridToggle"));
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        auto* thumbnails = list ? dynamic_cast<ThumbnailDelegate*>(list->itemDelegate()) : nullptr;
        check(grid && thumbnails, "The monitor test needs the Library grid.");
        if (!grid->isChecked()) {
            grid->click();
        }
        auto libraryMonitor = std::make_unique<SimulatedMonitor>();
        auto* gridMonitor = libraryMonitor.get();
        thumbnails->setMonitorProfileProvider(std::move(libraryMonitor));
        waitFor([&] { return !thumbnails->cachedThumbnail(0).isNull(); },
            "The managed Library thumbnail did not load.");
        const auto gridRed = [&] {
            return thumbnails->cachedThumbnail(0).pixmap(128, 128).toImage().pixelColor(0, 0).red();
        };
        const auto thumbnailRoot = root.filePath(QStringLiteral("grid-cache"));
        const QDir entries(QDir(thumbnailRoot).filePath(ThumbnailCache::catalogNamespace(catalog)));
        waitFor([&] { return !thumbnails->sourceThumbnailWorkActive(); },
            "The Library grid did not finish publishing the source thumbnail.");
        const auto files = entries.entryList({ QStringLiteral("*.png") }, QDir::Files);
        check(files.size() == 1, "The Library grid did not persist exactly one source thumbnail.");
        check(gridRed() >= 136 && gridRed() <= 138,
            qPrintable(QStringLiteral("The grid's sRGB source red value was %1.").arg(gridRed())));
        const auto thumbnailFile = entries.filePath(files.front());
        const auto thumbnailBytes = readFixture(thumbnailFile);
        const auto thumbnailTime = QFileInfo(thumbnailFile).lastModified();
        gridMonitor->selected = { true, workingRommProfile() };
        thumbnails->refreshDisplayProfile();
        check(gridRed() == 64 && QFileInfo(thumbnailFile).lastModified() == thumbnailTime
                && readFixture(thumbnailFile) == thumbnailBytes
                && entries.entryList({ QStringLiteral("*.png") }, QDir::Files) == files,
            "Changing the Library monitor did not remap only the display icon.");
        thumbnails->setMonitorProfileProvider(systemMonitorProfiles());
        const auto snapshot = canonical->pixels.front();
        auto* compare = window.findChild<QPushButton*>(QStringLiteral("comparePreview"));
        check(compare && compare->isEnabled(), "Committed comparison action unavailable.");
        compare->click();
        check(view->comparing() && view->comparisonBeforeImage() == view->image()
                && exportButton->isEnabled() && histogram->histogram().totalPixels == 1260u*620u,
            "Comparison changed the authoritative identity render or export eligibility.");
        simulated->selected = { true, workingRommProfile() };
        view->refreshDisplayProfile();
        check(view->displayProfileFingerprint() == workingRommFingerprint()
                && view->image().pixelColor(16, 16).red() == 64
                && view->workingPreview() == canonical && exportButton->isEnabled()
                && view->comparisonBeforeImage() == view->image(),
            "A simulated monitor change reused the previous transform or invalidated the render.");
        simulated->selected = { true, { 1, 2, 3 } };
        view->refreshDisplayProfile();
        check(view->displayProfileFingerprint() == canonicalSrgbFingerprint()
                && view->image() == fallback && view->workingPreview() == canonical
                && view->comparisonBeforeImage() == fallback,
            "An invalid monitor profile did not restore the sRGB fallback.");
        exportWithDialog(window, output, QStringLiteral("JPEG exported"));
        const auto exported = QImage(output);
        check(exported.size() == fixture.size() && exported.colorSpace().isValid()
                && std::abs(exported.pixelColor(16, 16).red() - fallback.pixelColor(16, 16).red())
                    <= 1
                && readJpegProfile(output).bytes == canonicalSrgbProfile(),
            "Export did not encode and embed the canonical destination profile.");
        check(canonical->pixels.front().red == snapshot.red && view->workingPreview() == canonical
                && histogram->histogram().totalPixels == 1260u * 620u
                && readFixture(original) == originalBytes,
            "An output operation mutated the original, float preview, or histogram.");
        compare->click();
        check(!view->comparing(), "Comparison exit did not return to ordinary preview.");
        window.closeCatalog();
        makeSchemaTenFixture(catalog);
        const auto legacy
            = LibrarySession::open(nativePath(catalog))->variantsForPhoto(photo).front();
        check(legacy.source.encodedColor == EncodedColorVersion::Legacy,
            "An existing schema-10 variant was reinterpreted during migration.");
        view->setMonitorProfileProvider(systemMonitorProfiles());
    }

    void checkThumbnailCache(const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto source = root.filePath(QStringLiteral("thumbnail-source.jpg"));
        QImage fixture(2048, 1024, QImage::Format_RGB888);
        fixture.fill(QColor(34, 120, 198));
        check(fixture.save(source, "JPEG", 95), "Could not create the thumbnail source.");
        const auto original = readFixture(source);
        const auto directory = root.filePath(QStringLiteral("t"));
        const auto catalog = root.filePath(QStringLiteral("thumbnail-cache.db"));
        const auto library = LibrarySession::create(nativePath(catalog));
        const auto imported = library->importPlan(library->previewImport({ nativePath(source) }));
        const auto& importedPhoto = imported.imported.at(0).result;
        const auto asset = importedPhoto.primaryAssetId;
        const auto nameSpace = ThumbnailCache::catalogNamespace(catalog);
        const auto other
            = ThumbnailCache::catalogNamespace(root.filePath(QStringLiteral("another.db")));
        const auto entry = [&](const FileHash& key, const QString& ns) {
            return QDir(directory).filePath(
                ns + '/' + QString::fromStdString(key.toHex()) + ".png");
        };
        const auto generate
            = [&](const ThumbnailCache& cache, const QString& ns, SourceThumbnailSpec spec = { }) {
                  return loadSourceThumbnail(
                      cache, ns, asset, nativePath(source), PhotoFileType::Jpeg, spec);
              };
        QElapsedTimer timer;
        timer.start();
        const auto created = generate(ThumbnailCache(directory), nameSpace);
        const auto missUs = timer.nsecsElapsed() / 1000;
        check(!created.diskHit && created.key && created.image.size() == QSize(128, 64),
            "The first request did not generate the expected source thumbnail.");
        const auto file = entry(*created.key, nameSpace);
        const auto png = readFixture(file);
        const auto& expected = imaging::canonicalSrgbProfile();
        const QByteArray pinned(
            reinterpret_cast<const char*>(expected.data()), static_cast<int>(expected.size()));
        check(png.startsWith(QByteArray::fromHex("89504e470d0a1a0a"))
                && QImage(file).colorSpace().iccProfile() == pinned,
            "The cached PNG did not embed the exact pinned sRGB profile.");
        timer.restart();
        const auto reopened = generate(ThumbnailCache(directory), nameSpace);
        const auto hitUs = timer.nsecsElapsed() / 1000;
        check(reopened.diskHit && reopened.key == created.key && reopened.image == created.image,
            "A fresh cache object failed to reuse the lossless thumbnail before source decode.");
        std::cout << "Library thumbnail fixture miss " << missUs << " us, disk hit " << hitUs
                  << " us\n";
        check(!generate(ThumbnailCache(directory), other).diskHit
                && QFile::exists(entry(*created.key, other)),
            "Catalog namespaces reused one another's entries.");

        SourceThumbnailSpec spec;
        spec.edge = 64;
        const auto smaller = generate(ThumbnailCache(directory), nameSpace, spec);
        check(
            !smaller.diskHit && smaller.key != created.key && smaller.image.size() == QSize(64, 32),
            "Thumbnail size did not participate in the identity.");
        spec.edge = sourceThumbnailEdge;
        spec.interpretation.version = SourceInterpretationVersion::LegacyLinearRgb;
        check(!generate(ThumbnailCache(directory), nameSpace, spec).diskHit,
            "Source interpretation did not participate in the identity.");
        spec = { };
        spec.generation++;
        check(!generate(ThumbnailCache(directory), nameSpace, spec).diskHit,
            "Thumbnail generation did not participate in the identity.");
        spec = { };
        spec.colorVersion++;
        check(!generate(ThumbnailCache(directory), nameSpace, spec).diskHit,
            "Thumbnail color interpretation did not participate in the identity.");
        spec = { };
        spec.interpretation.mode = RawSourceMode::Companion;
        check(!generate(ThumbnailCache(directory), nameSpace, spec).diskHit,
            "Source selection mode did not participate in the identity.");
        const auto hash = hashBytes(original.constData(), original.size());
        check(
            sourceThumbnailKey(AssetId::generate(), hash, PhotoFileType::Jpeg, { }) != created.key,
            "Resolved AssetId did not participate in thumbnail identity.");

        const auto saved = library->variantsForPhoto(importedPhoto.photoId).front();
        library->setVariantRecipe(saved.key.id, EditRecipe { ExposureAdjustment(10) });
        const auto copy = library->createVirtualCopy(saved.key.id);
        library->setVariantRecipe(copy.key.id, EditRecipe { ExposureAdjustment(20) });
        check(generate(ThumbnailCache(directory), nameSpace).diskHit && readFixture(file) == png,
            "Editing or copying a Variant invalidated the source thumbnail.");

        const auto lastWrite = std::filesystem::last_write_time(nativePath(source));
        fixture.fill(Qt::yellow);
        check(fixture.save(source, "JPEG", 95), "Could not replace the thumbnail source.");
        std::filesystem::last_write_time(nativePath(source), lastWrite);
        const auto changed = generate(ThumbnailCache(directory), nameSpace);
        check(!changed.diskHit && changed.key != created.key && QFile::exists(file),
            "A byte revision reused or overwrote the previous semantic entry.");
        writeFixture(source, original);

        auto cache = ThumbnailCache(directory);
        writeFixture(file, png.left(png.size() / 2));
        check(!generate(cache, nameSpace).diskHit && generate(cache, nameSpace).diskHit,
            "A truncated PNG was not repaired.");
        QImage wrong(2, 3, QImage::Format_RGB888);
        wrong.fill(Qt::red);
        wrong.setColorSpace(sourceThumbnailColorSpace());
        check(wrong.save(file, "PNG"), "Could not create the invalid cache metadata fixture.");
        check(!generate(cache, nameSpace).diskHit && generate(cache, nameSpace).diskHit,
            "A PNG with invalid cache metadata was not repaired.");
        QImage oversized(129, 64, QImage::Format_RGB888);
        oversized.fill(Qt::red);
        oversized.setColorSpace(sourceThumbnailColorSpace());
        oversized.setText(QStringLiteral("DarkroomSourceThumbnail"),
            QString::fromStdString(created.key->toHex()) + QStringLiteral(":129x64"));
        check(oversized.save(file, "PNG") && !generate(cache, nameSpace).diskHit
                && generate(cache, nameSpace).diskHit,
            "A PNG outside the requested dimensions was reused.");
        check(QFile::remove(file), "Could not remove the cached PNG.");
        const auto partial = QFileInfo(file).absolutePath() + QStringLiteral("/stage-recovery.tmp");
        writeFixture(partial, png);
        check(!generate(cache, nameSpace).diskHit && !QFile::exists(partial)
                && generate(cache, nameSpace).diskHit,
            "Orphaned staging bytes were reused or were not cleaned up.");
        const auto orphan = hashBytes("orphan", 6);
        writeFixture(entry(orphan, nameSpace), png);
        check(cache.load(nameSpace, orphan, sourceThumbnailEdge).isNull(),
            "A PNG copied to the wrong key was accepted.");
        check(QFile::remove(file), "Could not prepare the concurrent cache fixture.");
        QLockFile publicationLock(QDir(directory).filePath(QStringLiteral("publish.lock")));
        check(publicationLock.tryLock(0) && !generate(cache, nameSpace).image.isNull()
                && !QFile::exists(file),
            "A competing publisher interrupted thumbnail generation or was bypassed.");
        publicationLock.unlock();
        check(!generate(cache, nameSpace).diskHit && generate(cache, nameSpace).diskHit,
            "A cache miss was not published after the competing writer unlocked.");

        const auto blocked = root.filePath(QStringLiteral("blocked-cache"));
        writeFixture(blocked, "occupied");
        check(!generate(ThumbnailCache(blocked), nameSpace).image.isNull()
                && readFixture(blocked) == "occupied",
            "A cache write failure interrupted source thumbnail generation.");
        check(QDir(directory).removeRecursively() && !generate(cache, nameSpace).diskHit
                && generate(cache, nameSpace).diskHit && readFixture(source) == original,
            "Deleting the cache affected catalog data or prevented regeneration.");
        const auto variants = library->variantsForPhoto(importedPhoto.photoId);
        check(variants.size() == 2 && variants.front().recipe.exposure.tenths() == 10
                && variants.back().recipe.exposure.tenths() == 20
                && library->assetsForPhoto(importedPhoto.photoId).size() == 1,
            "A cache failure or deletion changed saved catalog state.");

        const auto limitedDirectory = root.filePath(QStringLiteral("lru"));
        const auto path = [&](const QString& ns, const FileHash& key) {
            return QDir(limitedDirectory)
                .filePath(ns + '/' + QString::fromStdString(key.toHex()) + ".png");
        };
        const auto a = hashBytes("a", 1);
        const auto b = hashBytes("b", 1);
        const auto c = hashBytes("c", 1);
        const ThumbnailCache unboundedFixture(limitedDirectory);
        unboundedFixture.store(nameSpace, a, sourceThumbnailEdge, created.image);
        unboundedFixture.store(other, b, sourceThumbnailEdge, created.image);
        unboundedFixture.store(other, c, sourceThumbnailEdge, created.image);
        const auto bytesA = QFileInfo(path(nameSpace, a)).size();
        const auto bytesB = QFileInfo(path(other, b)).size();
        const auto bytesC = QFileInfo(path(other, c)).size();
        check(bytesA > 0 && bytesB > 0 && bytesC > 0 && QFile::remove(path(other, c)),
            "Could not calculate the fixture's shared cache budget.");
        const auto budget = bytesA + std::max(bytesB, bytesC);
        const ThumbnailCache limited(limitedDirectory, budget);
        const auto age = [&](const QString& filePath, int seconds) {
            QFile handle(filePath);
            return handle.open(QIODevice::ReadWrite)
                && handle.setFileTime(QDateTime::currentDateTimeUtc().addSecs(-seconds),
                    QFileDevice::FileModificationTime);
        };
        check(age(path(nameSpace, a), 7200) && age(path(other, b), 3600),
            "Could not set the cache timestamps across both catalog namespaces.");
        check(!limited.load(nameSpace, a, sourceThumbnailEdge).isNull(),
            "Could not read the cache entry used to update recency.");
        limited.store(other, c, sourceThumbnailEdge, created.image);
        check(QFile::exists(path(nameSpace, a)) && !QFile::exists(path(other, b))
                && QFile::exists(path(other, c))
                && QFileInfo(path(nameSpace, a)).size() + QFileInfo(path(other, c)).size()
                    <= budget,
            "The shared budget did not evict the least-recently-used entry.");
    }

    void checkPhotoCulling(afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using namespace afterimage;
        using afterimage::frontend::nativePath;
        const auto path = root.filePath(QStringLiteral("culling.db"));
        LibrarySession::create(nativePath(path)).reset();
        const auto id = [](int row) {
            return PhotoId::parse(QStringLiteral("00000000-0000-0000-0000-%1")
                                      .arg(row, 12, 10, QLatin1Char('0'))
                                      .toStdString())
                .value();
        };
        const auto filename = [](int row) { return QStringLiteral("culling-%1.jpg").arg(row); };
        {
            SqliteCatalogRepository repository { nativePath(path) };
            const FileFingerprint fingerprint { 1, 0, FileHash { HashAlgorithm::Sha256, { } } };
            for (int row = 1; row <= 112; ++row) {
                Photo photo { id(row) };
                if (row != 1) {
                    photo.setRating(row % 11 == 0 && row % 2 == 0 ? 3 : 4);
                    photo.setFavourite(row % 11 != 0);
                    photo.setPickState(row % 11 != 0 ? PickState::Picked : PickState::None);
                }
                repository.addPhotoWithAssets(photo,
                    { Asset { AssetId::generate(), photo.id(),
                        nativePath(root.filePath(filename(row))), AssetRole::Primary,
                        fingerprint } });
            }
        }
        checkSuccess(window.openCatalog(path), "Opening the culling catalog");
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        auto* rating = window.findChild<QComboBox*>(QStringLiteral("photoRating"));
        auto* favourite = window.findChild<QCheckBox*>(QStringLiteral("photoFavourite"));
        auto* flag = window.findChild<QComboBox*>(QStringLiteral("photoPickState"));
        auto* filterRating = window.findChild<QComboBox*>(QStringLiteral("filterRating"));
        auto* filterFavourites = window.findChild<QCheckBox*>(QStringLiteral("filterFavourites"));
        auto* filterFlag = window.findChild<QComboBox*>(QStringLiteral("filterPickState"));
        auto* more = window.findChild<QPushButton*>(QStringLiteral("loadMorePhotos"));
        check(list && rating && favourite && flag && filterRating && filterFavourites && filterFlag
                && more,
            "The culling and filter controls are missing.");
        window.activateWindow();
        list->setFocus();
        QApplication::processEvents();
        const auto press = [&](int key, const QString& text) {
            QKeyEvent down { QEvent::KeyPress, key, Qt::NoModifier, text };
            QKeyEvent up { QEvent::KeyRelease, key, Qt::NoModifier, text };
            QApplication::sendEvent(list, &down);
            QApplication::sendEvent(list, &up);
        };
        press(Qt::Key_5, QStringLiteral("5"));
        press(Qt::Key_F, QStringLiteral("f"));
        press(Qt::Key_P, QStringLiteral("p"));
        check(rating->currentIndex() == 5 && favourite->isChecked() && flag->currentIndex() == 1,
            "Photo shortcuts did not rate, favourite, and pick the current photo.");
        press(Qt::Key_U, QStringLiteral("u"));
        check(flag->currentIndex() == 0, "The clear flag shortcut did not clear the pick.");
        press(Qt::Key_X, QStringLiteral("x"));
        check(flag->currentIndex() == 2, "The reject shortcut did not update the pick state.");

        filterRating->setCurrentIndex(5);
        filterFavourites->setChecked(true);
        filterFlag->setCurrentIndex(2);
        check(list->model()->rowCount() == 100 && more->isEnabled(),
            "The filtered first page was incorrect.");
        more->click();
        check(list->model()->rowCount() == 101 && !more->isEnabled(),
            "The filtered final page was incorrect.");
        int index = 0;
        for (int row = 2; row <= 112; ++row) {
            if (row % 11 != 0) {
                check(list->model()->index(index++, 0).data().toString() == filename(row),
                    "The filtered pages skipped, duplicated, or reordered a photo.");
            }
        }
        list->setCurrentIndex(list->model()->index(100, 0));
        filterRating->setCurrentIndex(0);
        filterFavourites->setChecked(false);
        filterFlag->setCurrentIndex(0);
        check(list->model()->rowCount() == 112
                && list->currentIndex().data().toString() == filename(112),
            "Broadening the filters lost a selection beyond the first page.");
        filterRating->setCurrentIndex(5);
        filterFavourites->setChecked(true);
        filterFlag->setCurrentIndex(2);
        rating->setCurrentIndex(2);
        check(list->model()->rowCount() == 100
                && list->currentIndex().data().toString() == filename(111),
            "Culling a photo out of the filter did not select its neighbour.");

        checkSuccess(window.openCatalog(path), "Reopening the edited culling catalog");
        check(rating->currentIndex() == 5 && favourite->isChecked() && flag->currentIndex() == 2
                && filterRating->currentIndex() == 0 && !filterFavourites->isChecked()
                && filterFlag->currentIndex() == 0,
            "Reopening did not restore the culling edits and reset the browsing filters.");
        SqliteCatalogRepository repository { nativePath(path) };
        const auto last = repository.findPhoto(id(112));
        check(last && last->rating() == 2 && last->favourite()
                && last->pickState() == PickState::Picked,
            "A rating edit changed another field or failed to persist.");
        window.closeCatalog();
    }

    double peakWorkingSetMiB()
    {
#ifdef _WIN32
        PROCESS_MEMORY_COUNTERS memory { };
        if (GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
            return memory.PeakWorkingSetSize / 1048576.0;
#else
        rusage usage { };
        if (getrusage(RUSAGE_SELF, &usage) == 0)
            return usage.ru_maxrss / 1024.0;
#endif
        return 0;
    }

    void checkBatchJpegExport(afterimage::frontend::MainWindow& window, const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto catalog = root.filePath("batch-export.db");
        const auto destination = root.filePath("batch-export-output");
        const auto individual = root.filePath("batch-export-reference");
        const auto guiOutput = root.filePath("batch-export-gui");
        check(QDir().mkpath(destination) && QDir().mkpath(individual) && QDir().mkpath(guiOutput),
            "Batch export directories unavailable.");
        auto library = LibrarySession::create(nativePath(catalog));
        std::vector<std::filesystem::path> files;
        for (int i = 0; i < 35; ++i) {
            QString path = root.filePath(QStringLiteral("batch-frame-%1.jpg").arg(i));
            if (i < 2) {
                const auto folder = root.filePath(QStringLiteral("batch-source-%1").arg(i));
                check(QDir().mkpath(folder),
                    "Could not create duplicate-basename fixture directory.");
                path = QDir(folder).filePath(
                    i ? QStringLiteral("shared.JPG") : QStringLiteral("Shared.jpg"));
            }
            QImage image(97, 67, QImage::Format_RGB888);
            image.fill(QColor(210, 160, 95));
            for (int y = 16; y < image.height(); ++y)
                for (int x = 16; x < image.width(); ++x)
                    image.setPixelColor(x, y, QColor(35 + x + i, 30 + y, 25 + (x + y) % 60));
            check(image.save(path, "JPEG", 100), "Could not create batch JPEG fixture.");
            files.push_back(nativePath(path));
        }
        const auto rawPath = root.filePath("batch-camera.dng");
        writeFixture(rawPath, makeRawPreviewFixture(true));
        files.push_back(nativePath(rawPath));
        const auto imported = library->importPlan(library->previewImport(files));
        check(imported.imported.size() == 36, "36-frame batch import failed.");
        const auto roll
            = library->createFilmRoll({ u8"Caf\u00e9 / roll", "Test film", "35 mm", 400, {} });
        std::vector<PhotoId> photos;
        std::vector<FrameAssignment> frames;
        for (const auto& entry : imported.imported) {
            const auto photo = entry.result.photoId;
            photos.push_back(photo);
            frames.push_back({ photo, {}, int(photos.size()) });
        }
        library->assignFilmRoll(roll.id, photos, false);
        library->setFilmRollFrames(roll.id, frames);
        const auto editablePhoto
            = std::find_if(photos.begin(), photos.end(), [&](const PhotoId& photo) {
                  return classifyPhotoFile(library->assetsForPhoto(photo).front().path())
                      == PhotoFileType::Jpeg;
              });
        check(editablePhoto != photos.end(), "Batch JPEG source missing.");
        const auto edited = library->variantsForPhoto(*editablePhoto).front();
        const auto editedAssets = library->assetsForPhoto(edited.key.photoId);
        auto decoded = readPhotoForExport(editedAssets, edited.recipe, edited.source);
        check(decoded.source && decoded.hasManagedRgb(), "Batch negative source unavailable.");
        const auto size = decoded.fullRasterSize();
        auto recipe = edited.recipe;
        const CropEdges patch { 0, 0, 4, 4 };
        recipe.negative.emplace(NegativeMode::Color, sampleFilmBase(decoded, patch),
            FilmNegative::Stops { 0, 1000, 2000 }, FilmNegative::Stops { 30000, 40000, 50000 },
            patch, size.width(), size.height(), decoded.source->asset, decoded.source->contentHash,
            edited.source,
            negativeProfileKey(decoded.source->inputProfile, bool(decoded.rawRaster)));
        recipe.crop = Crop::forSource({ 4, 4, size.width() - 3, size.height() - 5 }, size.width(),
            size.height(), decoded.source->asset, decoded.source->contentHash, edited.source);
        recipe.rotation = UserRotation::Clockwise90;
        recipe.straightening = StraighteningAngle(123);
        recipe.exposure = ExposureAdjustment(3);
        library->setVariantRecipe(edited.key.id, recipe);
        const auto virtualCopy = library->createVirtualCopy(edited.key.id);
        auto copyRecipe = recipe;
        copyRecipe.exposure = ExposureAdjustment(-8);
        library->setVariantRecipe(virtualCopy.key.id, copyRecipe);
        decoded = {};
        check(safeExportBasename(QStringLiteral("CON.txt")) == QStringLiteral("_CON.txt")
                && safeExportBasename(QStringLiteral("../a:b ")) == QStringLiteral(".._a_b")
                && safeExportBasename(QStringLiteral("Caf\u00e9")) == QStringLiteral("Caf\u00e9"),
            "Portable filename sanitation failed.");
        const JpegExportOptions options { 91, 80 };
        QElapsedTimer timer;
        timer.start();
        const auto plan = planBatchExport(*library, photos, nativePath(destination), options,
            BatchExportNaming::RollFrame, BatchExportCollision::Skip);
        const auto planningMs = timer.nsecsElapsed() / 1000000.0;
        check(plan.items.size() == 36
                && std::all_of(plan.items.begin(), plan.items.end(),
                    [](const auto& item) {
                        return item.issue.isEmpty() && item.variant && item.variant->isDefault();
                    }),
            "Valid roll plan incorrectly skipped a target.");
        for (const auto& target : plan.items) {
            const auto frame = library->filmRollMember(target.photo)->frame;
            const auto expectedName
                = QStringLiteral("Caf\u00e9 _ roll-%1.jpg").arg(*frame, 3, 10, QLatin1Char('0'));
            if (displayPath(target.destination.filename()) != expectedName)
                std::cout
                    << "Expected roll name " << expectedName.toUtf8().toHex().toStdString()
                    << " actual "
                    << displayPath(target.destination.filename()).toUtf8().toHex().toStdString()
                    << '\n';
            check(displayPath(target.destination.filename()) == expectedName,
                "Roll frame filename did not preserve Unicode and numbering.");
        }
        const auto basenamePlan = planBatchExport(*library, photos, nativePath(individual), options,
            BatchExportNaming::SourceBasename, BatchExportCollision::Skip);
        check(std::count_if(basenamePlan.items.begin(), basenamePlan.items.end(),
                  [](const auto& item) { return !item.issue.isEmpty(); })
                == 1,
            "Case-equivalent planned basename collision was not detected.");
        const auto basenameSuffix = planBatchExport(*library, photos, nativePath(individual),
            options, BatchExportNaming::SourceBasename, BatchExportCollision::Suffix);
        check(std::count_if(basenameSuffix.items.begin(), basenameSuffix.items.end(),
                  [](const auto& item) { return item.disambiguated; })
                == 1,
            "Planned basename collision was not disambiguated.");
        const auto sourceFolder = planBatchExport(*library, photos, nativePath(root.path()),
            options, BatchExportNaming::SourceBasename, BatchExportCollision::Skip);
        check(std::count_if(sourceFolder.items.begin(), sourceFolder.items.end(),
                  [](const auto& item) { return !item.issue.isEmpty(); })
                >= 33,
            "Existing original JPEG paths were not reserved.");
        timer.restart();
        const auto results = executeBatchExport(plan);
        const auto exportMs = timer.nsecsElapsed() / 1000000.0;
        for (const auto& item : results)
            if (item.status != BatchExportStatus::Exported)
                std::cout << "Batch failure: " << item.detail.toStdString() << '\n';
        check(results.size() == 36
                && std::all_of(results.begin(), results.end(),
                    [](const auto& item) { return item.status == BatchExportStatus::Exported; }),
            "36-frame batch failed.");
        std::cout << "Batch export 36 mixed synthetic frames: plan " << planningMs << " ms, export "
                  << exportMs << " ms, process peak working set " << peakWorkingSetMiB()
                  << " MiB\n";
        for (const auto& target : plan.items) {
            const auto reference = nativePath(individual) / target.destination.filename();
            auto source
                = readPhotoForExport(target.assets, target.variant->recipe, target.variant->source);
            check(source.source
                    && exportPhotoJpeg(target.assets, target.variant->recipe, *source.source,
                           reference, options, source.rawRaster)
                        == JpegExportResult::Published,
                "Individual reference JPEG export failed.");
            check(
                readFixture(displayPath(reference)) == readFixture(displayPath(target.destination)),
                "Batch and individual JPEG bytes differ.");
            check(readJpegProfile(displayPath(target.destination)).bytes
                    == afterimage::imaging::canonicalSrgbProfile(),
                "Batch output lost pinned ICC.");
        }
        const auto skipped = planBatchExport(*library, photos, nativePath(destination), options,
            BatchExportNaming::RollFrame, BatchExportCollision::Skip);
        check(std::all_of(skipped.items.begin(), skipped.items.end(),
                  [](const auto& item) { return !item.issue.isEmpty(); }),
            "Occupied exports were not skipped.");
        const auto suffix = planBatchExport(*library, photos, nativePath(destination), options,
            BatchExportNaming::RollFrame, BatchExportCollision::Suffix);
        const auto suffixAgain = planBatchExport(*library, photos, nativePath(destination), options,
            BatchExportNaming::RollFrame, BatchExportCollision::Suffix);
        for (std::size_t i = 0; i < suffix.items.size(); ++i)
            check(suffix.items[i].disambiguated
                    && suffix.items[i].destination == suffixAgain.items[i].destination,
                "Suffix allocation is nondeterministic.");
        writeFixture(displayPath(suffix.items[0].destination), "new occupant");
        auto staleRecipe = suffix.items[1].variant->recipe;
        staleRecipe.exposure = ExposureAdjustment(-17);
        library->setVariantRecipe(suffix.items[1].variant->key.id, staleRecipe);
        const auto staleSource = suffix.items[2].sources.front().asset.path();
        const auto originalBytes = readFixture(displayPath(staleSource));
        const auto originalStamp = std::filesystem::last_write_time(staleSource);
        auto changed = originalBytes;
        changed[changed.size() - 1] = char(changed.at(changed.size() - 1) ^ 1);
        writeFixture(displayPath(staleSource), changed);
        std::filesystem::last_write_time(staleSource, originalStamp);
        bool stop = false;
        const auto partial = executeBatchExport(
            suffix, [&] { return stop; },
            [&](const auto& item) {
                if (item.status == BatchExportStatus::Exported)
                    stop = true;
            });
        check(partial[0].status == BatchExportStatus::Failed
                && partial[1].status == BatchExportStatus::Failed
                && partial[2].status == BatchExportStatus::Failed
                && partial[3].status == BatchExportStatus::Exported
                && partial[4].status == BatchExportStatus::Cancelled,
            "Batch stale review or cancellation did not isolate per-item failures.");
        check(readFixture(displayPath(suffix.items[0].destination)) == "new occupant",
            "A late destination was overwritten.");
        check(!std::filesystem::exists(suffix.items[1].destination)
                && !std::filesystem::exists(suffix.items[2].destination),
            "Stale source or recipe was published.");
        writeFixture(displayPath(staleSource), originalBytes);
        std::filesystem::last_write_time(staleSource, originalStamp);
        library->setVariantRecipe(suffix.items[1].variant->key.id, suffix.items[1].variant->recipe);
        for (const auto& target : plan.items)
            for (const auto& asset : target.assets)
                check(Sha256FileHasher {}.hashFile(asset.path()) == asset.fingerprint().contentHash,
                    "Batch export modified a source.");
        check(library->variant(virtualCopy.key.id).recipe == copyRecipe,
            "Batch changed an independent Variant.");
        const auto vanished = root.filePath("vanishing-batch-output");
        check(QDir().mkpath(vanished), "Could not create shared failure fixture.");
        const auto unavailable = planBatchExport(*library, photos, nativePath(vanished), options,
            BatchExportNaming::RollFrame, BatchExportCollision::Skip);
        check(QDir().rmdir(vanished), "Could not remove empty reviewed destination fixture.");
        const auto failed = executeBatchExport(unavailable);
        check(failed.size() == 36
                && std::all_of(failed.begin(), failed.end(),
                    [](const auto& item) { return item.status == BatchExportStatus::Failed; }),
            "Missing shared destination did not stop exports safely.");
        const auto latePath = nativePath(individual) / "late-publication.jpg";
        auto lateSource = readPhotoForExport(editedAssets, recipe, edited.source);
        bool rejected = false;
        try {
            (void)exportDecodedPhotoJpeg(std::move(lateSource), latePath, options,
                [&] { writeFixture(displayPath(latePath), "late atomic occupant"); });
        }
        catch (const std::exception&) {
            rejected = true;
        }
        check(rejected && readFixture(displayPath(latePath)) == "late atomic occupant"
                && QDir(individual)
                       .entryList({ ".afterimage-export-*.tmp" }, QDir::Files | QDir::Hidden)
                       .isEmpty(),
            "Late publication collision replaced an occupant or leaked a staging file.");
        // Exercise the actual asynchronous Library command and event-loop progress.
        checkSuccess(window.openCatalog(catalog), "Open batch export fixture");
        auto* list = window.findChild<QListView*>("photoList");
        auto* action = window.findChild<QAction*>("batchJpegExport");
        check(list && action, "Batch Library action unavailable.");
        list->selectionModel()->clearSelection();
        for(int row=0;row<list->model()->rowCount();++row)
            list->selectionModel()->select(list->model()->index(row, 0), QItemSelectionModel::Select);
        QTimer ui;
        ui.setInterval(15);
        int stage = 0, pulses = 0;
        QElapsedTimer uiClock; uiClock.start();
        qint64 lastPulse=0, maximumGap=0, acceptedAt=0;
        QObject::connect(&ui, &QTimer::timeout, &window, [&] {
            auto* modal = QApplication::activeModalWidget();
            if (stage == 0 && modal && modal->objectName() == "batchExportReview") {
                auto* destination=modal->findChild<QLineEdit*>("batchExportDestination");
                if(destination) { destination->setText(guiOutput); QMetaObject::invokeMethod(destination,"editingFinished",Qt::DirectConnection); }
                if(auto* naming=modal->findChild<QComboBox*>("batchExportNaming")) naming->setCurrentIndex(1);
                auto* box = modal->findChild<QDialogButtonBox*>();
                auto* apply = box ? box->button(QDialogButtonBox::Apply) : nullptr;
                const bool correctDestination=destination && nativePath(destination->text())==nativePath(guiOutput);
                if (apply && apply->isEnabled() && correctDestination) {
                    stage = 2;
                    acceptedAt=lastPulse=uiClock.elapsed();
                    apply->click();
                } else {
                    for (const auto* label : modal->findChildren<QLabel*>()) std::cout << "Review: " << label->text().toStdString() << '\n';
                    stage = -1;
                    qobject_cast<QDialog*>(modal)->reject();
                }
            }
            else if (stage == 2) {
                const auto now=uiClock.elapsed();
                maximumGap=std::max(maximumGap,now-lastPulse);
                lastPulse=now;
                ++pulses;
                if (auto* report = qobject_cast<QMessageBox*>(modal)) {
                    report->accept();
                    stage = 3;
                }
            }
        });
        ui.start();
        action->trigger();
        check(stage != -1,"Review did not contain an eligible target for the chosen directory.");
        try {
            waitFor([&] { return stage == 3; }, "Batch export UI did not complete.", 20000);
        }
        catch (...) {
            std::cout << "Batch UI stage=" << stage << " pulses=" << pulses
                      << " output=" << QDir(guiOutput).entryList({ "*.jpg" }, QDir::Files).size()
                      << " status=" << window.statusBar()->currentMessage().toStdString()
                      << " active modal="
                      << (QApplication::activeModalWidget()
                                 ? QApplication::activeModalWidget()->objectName().toStdString()
                                 : "none")
                      << '\n';
            throw;
        }
        ui.stop();
        check(QDir(guiOutput).entryList({ "*.jpg" }, QDir::Files).size() == 36 && pulses > 0,
            "Batch worker did not publish all selected Photos or deliver UI events.");
        std::cout << "Batch export UI 36 frames: " << uiClock.elapsed()-acceptedAt << " ms, " << pulses
                  << " progress ticks, max event-loop gap " << maximumGap << " ms\n";
        window.closeCatalog();
    }

    void studyBatchJpegExport(const QString& jpeg, const QString& raw)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        QTemporaryDir root;
        check(root.isValid(), "Could not create batch study directory.");
        const auto output = root.filePath("output");
        check(QDir().mkpath(output), "Could not create batch study output.");
        auto library = LibrarySession::create(nativePath(root.filePath("study.db")));
        const auto imported
            = library->importPlan(library->previewImport({ nativePath(jpeg), nativePath(raw) }));
        check(imported.imported.size() == 2, "Real batch study import failed.");
        std::vector<PhotoId> photos;
        for (const auto& entry : imported.imported) {
            const auto photo = entry.result.photoId;
            photos.push_back(photo);
            const auto variant = library->variantsForPhoto(photo).front();
            const auto assets = library->assetsForPhoto(photo);
            auto recipe = variant.recipe;
            recipe.exposure = ExposureAdjustment(3);
            recipe.highlightsShadows = HighlightsShadows(-10, 15);
            if (assets.front().fingerprint().contentHash.toHex()
                == "81c418e851728447c4a7ba1945c1bb6fb9335b84d47828183271f304b062a526") {
                auto decoded = readPhotoForExport(assets, recipe, variant.source);
                check(
                    decoded.source && decoded.hasManagedRgb(), "Real negative source unavailable.");
                const auto size = decoded.fullRasterSize();
                const CropEdges patch { 1770, 1450, 1790, 1550 };
                recipe.negative.emplace(NegativeMode::Color, sampleFilmBase(decoded, patch),
                    FilmNegative::Stops { -944, 482, 377 },
                    FilmNegative::Stops { 26222, 40825, 79930 }, patch, size.width(), size.height(),
                    decoded.source->asset, decoded.source->contentHash, variant.source,
                    negativeProfileKey(decoded.source->inputProfile, false));
                recipe.crop
                    = Crop::forSource({ 1825, 1165, 3585, 2315 }, size.width(), size.height(),
                        decoded.source->asset, decoded.source->contentHash, variant.source);
            }
            library->setVariantRecipe(variant.key.id, recipe);
        }
        QElapsedTimer timer;
        timer.start();
        const auto plan = planBatchExport(*library, photos, nativePath(output), {},
            BatchExportNaming::SourceBasename, BatchExportCollision::Skip);
        std::cout << "Real mixed batch review " << timer.nsecsElapsed() / 1000000.0 << " ms\n";
        timer.restart();
        qint64 previous = 0;
        const auto results = executeBatchExport(plan, {}, [&](const auto& item) {
            const auto now = timer.nsecsElapsed();
            std::cout << "Real batch " << displayPath(item.destination.filename()).toStdString()
                      << " " << (now - previous) / 1000000.0 << " ms, peak working set "
                      << peakWorkingSetMiB() << " MiB, outcome " << int(item.status) << " "
                      << item.detail.toStdString() << '\n';
            previous = now;
        });
        check(results.size() == 2
                && std::all_of(results.begin(), results.end(),
                    [](const auto& item) { return item.status == BatchExportStatus::Exported; }),
            "Real mixed batch export failed.");
        for (const auto& item : plan.items)
            for (const auto& asset : item.assets)
                check(Sha256FileHasher {}.hashFile(asset.path()) == asset.fingerprint().contentHash,
                    "Real batch source changed.");
        const auto referenceDirectory = root.filePath("reference");
        check(QDir().mkpath(referenceDirectory),"Could not create real reference directory.");
        for (const auto& item : plan.items) {
            auto decoded=readPhotoForExport(item.assets,item.variant->recipe,item.variant->source);
            const auto reference=nativePath(referenceDirectory)/item.destination.filename();
            check(decoded.source && exportPhotoJpeg(item.assets,item.variant->recipe,*decoded.source,reference,{},decoded.rawRaster)==JpegExportResult::Published,
                "Real individual reference export failed.");
            check(readFixture(displayPath(reference))==readFixture(displayPath(item.destination)),"Real batch export differs from individual export.");
            const auto dimensions=QImageReader(displayPath(item.destination)).size();
            std::cout<<"Real batch reference match "<<displayPath(item.destination.filename()).toStdString()<<" "<<dimensions.width()<<"x"<<dimensions.height()<<'\n';
        }
    }

    void studyBatchRollExport(const QString& sourceDirectory)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        QTemporaryDir root;
        check(root.isValid(), "Could not create real roll study directory.");
        const auto output=root.filePath("output");
        check(QDir().mkpath(output),"Could not prepare roll output.");
        const QDir directory(sourceDirectory);
        std::vector<std::filesystem::path> files;
        for (const auto& name:directory.entryList({"*.jpg","*.jpeg","*.JPG","*.JPEG"},QDir::Files,QDir::Name))
            files.push_back(nativePath(directory.absoluteFilePath(name)));
        check(files.size()==36,"Real roll study requires 36 distinct JPEG files.");
        auto library=LibrarySession::create(nativePath(root.filePath("roll-study.db")));
        const auto imported=library->importPlan(library->previewImport(files));
        check(imported.imported.size()==36,"Real roll study did not import 36 distinct Photos.");
        std::vector<std::pair<std::filesystem::path,PhotoId>> ordered;
        for (const auto& entry:imported.imported) {
            const auto photo=entry.result.photoId;
            const auto variant=library->variantsForPhoto(photo).front();
            auto recipe=variant.recipe;
            recipe.exposure=ExposureAdjustment(3);
            recipe.highlightsShadows=HighlightsShadows(-10,15);
            library->setVariantRecipe(variant.key.id,recipe);
            ordered.emplace_back(library->assetsForPhoto(photo).front().path(),photo);
        }
        std::sort(ordered.begin(),ordered.end(),[](const auto& a,const auto& b){return a.first<b.first;});
        std::vector<PhotoId> photos;
        std::vector<FrameAssignment> frames;
        for(const auto& entry:ordered){photos.push_back(entry.second);frames.push_back({entry.second,{},int(photos.size())});}
        const auto roll=library->createFilmRoll({"Qualification roll",{},{},{},{}});
        library->assignFilmRoll(roll.id,photos,false);
        library->setFilmRollFrames(roll.id,frames);
        QElapsedTimer timer; timer.start();
        const auto plan=planBatchExport(*library,photos,nativePath(output),{},BatchExportNaming::RollFrame,BatchExportCollision::Skip);
        const auto planMs=timer.nsecsElapsed()/1000000.0;
        std::vector<BatchExportItemResult> results;
        std::vector<double> serviceMs;
        std::exception_ptr failure;
        QEventLoop loop;
        QTimer heartbeat; heartbeat.setInterval(15);
        qint64 lastPulse=0, maximumGap=0;
        int pulses=0;
        QObject::connect(&heartbeat,&QTimer::timeout,&loop,[&]{const auto now=timer.elapsed();maximumGap=std::max(maximumGap,now-lastPulse);lastPulse=now;++pulses;});
        auto worker=std::unique_ptr<QThread>(QThread::create([&]{
            try {
                qint64 last=0;
                results=executeBatchExport(plan,{},[&](const auto&){const auto now=timer.nsecsElapsed();serviceMs.push_back((now-last)/1000000.0);last=now;});
            }catch(...){failure=std::current_exception();}
        }));
        QObject::connect(worker.get(),&QThread::finished,&loop,&QEventLoop::quit);
        timer.restart();heartbeat.start();worker->start();loop.exec();worker->wait();heartbeat.stop();
        const auto total=timer.elapsed();
        if(failure)std::rethrow_exception(failure);
        for(const auto& result:results)if(result.status!=BatchExportStatus::Exported)
            std::cout<<"Real roll item "<<int(result.status)<<" "<<result.detail.toStdString()<<'\n';
        check(results.size()==36 && std::all_of(results.begin(),results.end(),[](const auto& item){return item.status==BatchExportStatus::Exported;}),"Real roll did not export all 36 frames.");
        std::sort(serviceMs.begin(),serviceMs.end());
        std::cout<<"Real roll 36 native JPEGs: review "<<planMs<<" ms, total "<<total<<" ms, item median "
            <<(serviceMs[17]+serviceMs[18])/2<<" ms, p95 "<<serviceMs[34]<<" ms, worst "<<serviceMs.back()
            <<" ms, peak working set "<<peakWorkingSetMiB()<<" MiB, event pulses "<<pulses<<", max gap "<<maximumGap<<" ms\n";
        for(const auto& item:plan.items)for(const auto& asset:item.assets)
            check(Sha256FileHasher{}.hashFile(asset.path())==asset.fingerprint().contentHash,"Real roll source changed.");
    }

    void checkFilmNegativeProduction(const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        using namespace afterimage::imaging;
        const auto filename=root.filePath("production-negative.jpg");
        QImage image(97,67,QImage::Format_RGB888);
        image.fill(QColor(220,160,95));
        for(int y=16;y<image.height();++y) for(int x=16;x<image.width();++x)
            image.setPixelColor(x,y,QColor(40+x,35+y,25+(x+y)%60));
        check(image.save(filename,"JPEG",100),"Could not create production negative fixture.");
        const auto path=nativePath(filename);
        const auto digest=Sha256FileHasher{}.hashFile(path);
        auto library=LibrarySession::create(nativePath(root.filePath("production-negative.db")));
        const auto imported=library->importPlan(library->previewImport({path}));
        const auto photo=imported.imported.at(0).result.photoId;
        const auto variant=library->variantsForPhoto(photo).at(0);
        const auto assets=library->assetsForPhoto(photo);
        const auto decoded=readPhotoForExport(assets,variant.recipe,variant.source);
        check(decoded.source && decoded.hasManagedRgb() && decoded.fullRasterSize()==image.size(),"Production source unavailable.");
        auto recipe=variant.recipe;
        recipe.crop=Crop::forSource({16,16,90,60},97,67,decoded.source->asset,digest,decoded.interpretation);
        recipe.rotation=UserRotation::Clockwise90;
        recipe.exposure=ExposureAdjustment(1);
        const CropEdges patch{0,0,8,8};
        const auto base=sampleFilmBase(decoded,patch);
        QTimer control;control.setInterval(15);int stage=0;QElapsedTimer deadline;deadline.start();
        QObject::connect(&control,&QTimer::timeout,[&]{
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!dialog)return;
            if(deadline.elapsed()>15000){dialog->reject();return;}
            auto* sample=dialog->findChild<QPushButton*>("sampleFilmBase");
            auto* apply=dialog->findChild<QPushButton*>("applyNegative");
            if(stage==0 && sample && sample->isEnabled()) {
                dialog->findChild<QSpinBox*>("negativeEdge2")->setValue(8);
                dialog->findChild<QSpinBox*>("negativeEdge3")->setValue(8);
                sample->click();stage=1;
            } else if(stage==1 && apply && apply->isEnabled()) {apply->click();stage=2;}
        });
        control.start();const auto chosen=editFilmNegative(nullptr,decoded,recipe);control.stop();
        check(stage==2 && chosen && chosen->negative,"Keyboard-addressable negative sampling and Apply failed.");
        check(chosen->negative->patch()==patch && chosen->negative->base()==base,"Dialog sample differs from source reference.");
        check(chosen->crop==recipe.crop && chosen->rotation==recipe.rotation && chosen->exposure.tenths()==1,"Conversion altered existing edits.");
        check(hasEffectiveEdit(*chosen) && thumbnailRecipeFingerprint(*chosen)!=thumbnailRecipeFingerprint(recipe),"Negative cache identity missing.");
        auto source=decoded;source.recipe=*chosen;
        source.recipe.sharpening=Sharpening(125,13,3);
        const auto result=renderManagedPhoto(decoded.raster,*decoded.embeddedProfile,nullptr,source.recipe,0,true,OutputTransformVersion::IccV1);
        check(result.image.size()==QSize(44,74) && result.histogram.totalPixels==44u*74u,"Negative geometry or histogram mismatch.");
        check(!renderTonalDraft(source).image.isNull() && !renderEditedThumbnail(source,128).isNull(),"Negative draft or thumbnail unavailable.");
        const auto destination=nativePath(root.filePath("production-positive.jpg"));
        check(exportPhotoJpeg(assets,source.recipe,*decoded.source,destination)==JpegExportResult::Published,"Negative native export failed.");
        check(QImage(displayPath(destination)).size()==result.image.size(),"Negative native export dimensions differ.");
        auto stale=source;stale.source->contentHash=hashBytes("stale",5);
        check(!stale.negativeMatches() && renderEditedThumbnail(stale,128).isNull(),"Stale film-base binding was accepted.");
        QTimer::singleShot(0,[] { if(auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget()))dialog->reject(); });
        check(!editFilmNegative(nullptr,decoded,*chosen),"Cancel unexpectedly returned an edit.");
        check(Sha256FileHasher{}.hashFile(path)==digest,"Negative workflow modified source.");
    }

    int studyFilmNegative(const QString& filename, const QString& directory,
        const QStringList& arguments, bool production = false)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        using namespace afterimage::imaging;
        using namespace afterimage::qualification;
        const QDir output(directory);
        check(output.exists(), "Create the film qualification output directory first.");
        QTemporaryDir temporary;
        check(temporary.isValid(), "Could not create qualification catalog.");
        const auto path = nativePath(filename);
        const auto digest = Sha256FileHasher {}.hashFile(path);
        auto library = LibrarySession::create(nativePath(temporary.filePath("study.db")));
        const auto imported = library->importPlan(library->previewImport({path}));
        const auto photo = imported.imported.at(0).result.photoId;
        const auto variant = library->variantsForPhoto(photo).front();
        QElapsedTimer timer;
        timer.start();
        const auto source = readPhotoForExport(library->assetsForPhoto(photo), variant.recipe, variant.source);
        std::cout << "Source decode ms=" << timer.nsecsElapsed()/1e6 << " peakMiB=" << peakWorkingSetMiB() << '\n';
        if (!source.source || !source.hasRaster() || source.proxy) {
            std::cout << "Source unavailable; RAW status=" << (source.rawStatus ? int(*source.rawStatus) : -1) << '\n';
            return 2;
        }
        check(source.source->contentHash == digest, "Qualification source revision mismatch.");
        const auto size = source.fullRasterSize();
        std::cout << "Upright source=" << size.width() << 'x' << size.height() << " SHA256=" << digest.toHex() << '\n';
        std::optional<SourceColorConversion> input;
        if (!source.rawRaster) input.emplace(sourceColorConversion(source.embeddedProfile ? *source.embeddedProfile : ProfileInput {}));
        const auto readRow = [&](int y, int x, std::vector<LinearRgb>& row) {
            if (source.rawRaster) {
                std::copy_n(source.rawRaster->pixels.data() + std::size_t(y)*size.width()+x, row.size(), row.data());
                return;
            }
            for (std::size_t i=0; i<row.size(); ++i) {
                const auto code = source.raster.pixel(x+int(i),y);
                row[i] = {qRed(code)/255.f,qGreen(code)/255.f,qBlue(code)/255.f};
            }
            check(input->transform.apply(row.data(),row.size()), "Source ICC transform failed; study cannot silently change interpretation.");
        };
        const auto parseRect = [&](const QString& value) {
            const auto parts = value.split(',');
            check(parts.size()==4,"Rectangle needs x,y,width,height.");
            std::array<int,4> n{};
            for (int i=0;i<4;++i) { bool ok=false; n[i]=parts[i].toInt(&ok); check(ok,"Invalid rectangle coordinate."); }
            check(n[0]>=0 && n[1]>=0 && n[2]>0 && n[3]>0 && n[0]<=size.width()-n[2]
                && n[1]<=size.height()-n[3],"Rectangle outside upright source.");
            return QRect(n[0],n[1],n[2],n[3]);
        };
        const auto parseStops = [&](const QString& value) {
            const auto parts=value.split(',');
            check(parts.size()==3,"Density endpoints need three comma-separated stops.");
            std::array<double,3> n{};
            for (int i=0;i<3;++i) { bool ok=false; n[i]=parts[i].toDouble(&ok); check(ok,"Invalid endpoint."); }
            return n;
        };
        check(arguments.isEmpty() || arguments.size()==5 || arguments.size()==6,
            "Invalid film study arguments.");
        const QRect frame = arguments.isEmpty() ? QRect(QPoint{},size) : parseRect(arguments[2]);
        NegativeSettings settings;
        if (!arguments.isEmpty()) {
            check(arguments[0]=="mono" || arguments[0]=="color","Invalid film study mode.");
            settings.mode=arguments[0]=="mono" ? afterimage::qualification::NegativeMode::Monochrome : afterimage::qualification::NegativeMode::Color;
            settings.black=parseStops(arguments[3]); settings.white=parseStops(arguments[4]);
            const auto patch=parseRect(arguments[1]);
            FilmBaseSample sample;
            std::vector<LinearRgb> row(patch.width());
            for (int y=patch.top();y<=patch.bottom();++y) {
                readRow(y,patch.left(),row);
                for (const auto pixel:row) check(sample.add(pixel),"Invalid film-base sample.");
            }
            settings.base=sample.mean();
            std::cout << "Base ROMM=" << settings.base[0] << ',' << settings.base[1] << ',' << settings.base[2]
                << " sample pixels=" << qint64(patch.width())*patch.height() << '\n';
            if (arguments.size()==6) {
                const auto neutral=parseRect(arguments[5]);
                FilmBaseSample neutralSample;
                row.resize(neutral.width());
                for(int y=neutral.top();y<=neutral.bottom();++y) {
                    readRow(y,neutral.left(),row);
                    for(const auto pixel:row) check(neutralSample.add(pixel),"Invalid neutral reference patch.");
                }
                const auto values=neutralSample.mean();
                std::cout << "Neutral patch relative density=" << relativeDensity(values[0]/settings.base[0]) << ','
                    << relativeDensity(values[1]/settings.base[1]) << ',' << relativeDensity(values[2]/settings.base[2]) << '\n';
            }
        }
        if (production) {
            check(!arguments.isEmpty(), "Production study requires explicit sample coordinates.");
            const auto edges = [](QRect r) { return CropEdges{r.left(),r.top(),r.right()+1,r.bottom()+1}; };
            const auto patch = edges(parseRect(arguments[1]));
            timer.restart();
            const auto sampled = sampleFilmBase(source,patch);
            const auto sourceRevision = *source.source;
            FilmNegative::Stops black{},white{};
            for(std::size_t c=0;c<3;++c) {
                check(std::abs(sampled[c]-settings.base[c])<1e-9,"Production sampling differs from independent reference.");
                black[c]=qRound(settings.black[c]*10000);white[c]=qRound(settings.white[c]*10000);
            }
            std::cout << "Sampling ms=" << timer.nsecsElapsed()/1e6 << '\n';
            auto recipe=variant.recipe;
            recipe.negative.emplace(settings.mode==afterimage::qualification::NegativeMode::Monochrome
                    ? afterimage::NegativeMode::Monochrome : afterimage::NegativeMode::Color,
                sampled,black,white,patch,size.width(),size.height(),sourceRevision.asset,sourceRevision.contentHash,
                source.interpretation,negativeProfileKey(sourceRevision.inputProfile,bool(source.rawRaster)));
            recipe.crop=Crop::forSource(edges(frame),size.width(),size.height(),sourceRevision.asset,sourceRevision.contentHash,source.interpretation);
            library->setVariantRecipe(variant.key.id,recipe);
            check(library->variant(variant.key.id).recipe==recipe,"Production negative persistence mismatch.");
            auto decoded=source;decoded.recipe=recipe;
            std::vector<double> drafts;
            for(int i=0;i<12;++i) {
                timer.restart();const auto draft=renderTonalDraft(decoded);
                check(!draft.image.isNull(),"Production negative draft failed.");
                drafts.push_back(timer.nsecsElapsed()/1e6);
            }
            std::sort(drafts.begin(),drafts.end());
            std::cout << "Draft median ms=" << drafts[6] << " p95 ms=" << drafts.back() << '\n';
            timer.restart();
            const auto result=renderManagedPhoto(source.raster,source.embeddedProfile ? *source.embeddedProfile : ProfileInput{},
                source.rawRaster.get(),recipe,1024,true,outputVersion(source.interpretation));
            check(!result.image.isNull() && result.canonical,"Production negative render failed.");
            std::cout << "Committed ms=" << timer.nsecsElapsed()/1e6 << " peakMiB=" << peakWorkingSetMiB() << '\n';
            check(result.image.save(output.filePath("production-positive.png")),"Could not save production positive.");
            timer.restart();const auto thumbnail=renderEditedThumbnail(decoded,128);
            check(!thumbnail.isNull() && thumbnail.save(output.filePath("production-thumbnail.png")),"Production negative thumbnail failed.");
            std::cout << "Thumbnail ms=" << timer.nsecsElapsed()/1e6 << " peakMiB=" << peakWorkingSetMiB() << '\n';
            check(comparisonBaseline(recipe).negative==recipe.negative,"Comparison lost conversion.");
            check(Sha256FileHasher{}.hashFile(path)==digest,"Production study modified original.");
            return 0;
        }
        // Bounded display-only box bins. Every frame pixel is evaluated at native
        // resolution and observed before output conversion. No full float copy.
        const auto render = [&](const char* label, const NegativeCandidate* candidate) {
            const auto target=frame.size().scaled(1024,1024,Qt::KeepAspectRatio).boundedTo(frame.size()).expandedTo({1,1});
            WorkingPreview preview {target,std::vector<LinearRgb>(std::size_t(target.width())*target.height())};
            std::vector<LinearRgb> row(frame.width());
            std::vector<std::array<double,3>> sums(target.width());
            std::vector<unsigned> counts(target.width());
            NegativeDiagnostics diagnostics;
            std::array<double,3> lowest,highest;
            lowest.fill(std::numeric_limits<double>::infinity()); highest.fill(-lowest[0]);
            qint64 sourceNs=0, operatorNs=0;
            int outputY=0;
            const auto flush=[&] {
                for (int x=0;x<target.width();++x) {
                    check(counts[x]!=0,"Empty display bin.");
                    preview.pixels[std::size_t(outputY)*target.width()+x]={float(sums[x][0]/counts[x]),float(sums[x][1]/counts[x]),float(sums[x][2]/counts[x])};
                    sums[x]={};counts[x]=0;
                }
                ++outputY;
            };
            timer.restart();
            for (int y=0;y<frame.height();++y) {
                if (y*target.height()/frame.height()!=outputY) flush();
                auto start=timer.nsecsElapsed();
                readRow(frame.top()+y,frame.left(),row);
                sourceNs+=timer.nsecsElapsed()-start;
                start=timer.nsecsElapsed();
                if(candidate) for(auto& pixel:row) {
                    LinearRgb converted{};
                    check(candidate->convert(pixel,converted,diagnostics),"Invalid conversion sample.");
                    pixel=converted;
                }
                operatorNs+=timer.nsecsElapsed()-start;
                for (int x=0;x<frame.width();++x) {
                    const auto bin=x*target.width()/frame.width();
                    const auto rgb=components(row[x]);
                    for (std::size_t c=0;c<3;++c) {
                        sums[bin][c]+=rgb[c];
                        lowest[c]=std::min(lowest[c],rgb[c]);highest[c]=std::max(highest[c],rgb[c]);
                    }
                    ++counts[bin];
                }
            }
            flush();
            check(outputY==target.height(),"Incomplete display bins.");
            auto transform=monitorColorConversion({});
            auto image=transformDisplay(preview,transform.transform);
            std::array<std::uint64_t,3> encodedBoundary{};
            for(int y=0;y<image.height();++y) for(int x=0;x<image.width();++x) {
                const auto color=image.pixel(x,y);
                const std::array<int,3> code {qRed(color),qGreen(color),qBlue(color)};
                for(std::size_t c=0;c<3;++c) encodedBoundary[c]+=code[c]==0 || code[c]==255;
            }
            const auto elapsed=timer.nsecsElapsed()/1e6;
            // Inspect the same destination transform before quantization. An
            // ICC profile can itself bound channels, so endpoint codes alone
            // are not proof of out-of-gamut clipping.
            std::array<std::uint64_t,3> destinationOutside{};
            for (int y=0;y<target.height();++y) {
                auto* pixels=preview.pixels.data()+std::size_t(y)*target.width();
                check(transform.transform.apply(pixels,target.width()),"Destination diagnostic transform failed.");
                for(int x=0;x<target.width();++x) {
                    const auto rgb=components(pixels[x]);
                    for(std::size_t c=0;c<3;++c) destinationOutside[c]+=rgb[c]<0 || rgb[c]>1;
                }
            }
            check(!image.isNull() && image.save(output.filePath(QString::fromLatin1(label)+".png")),"Could not save qualification image.");
            std::cout << label << " pixels=" << qint64(frame.width())*frame.height() << " totalMs=" << elapsed
                << " inputMs=" << sourceNs/1e6 << " operatorMs=" << operatorNs/1e6 << " peakMiB=" << peakWorkingSetMiB()
                << " range=" << lowest[0] << ':' << highest[0] << ',' << lowest[1] << ':' << highest[1]
                << ',' << lowest[2] << ':' << highest[2] << " nonpositive=" << diagnostics.nonpositive
                << " aboveBase=" << diagnostics.aboveBase << " extended=" << diagnostics.extended
                << " belowBlack=" << diagnostics.belowBlack << " aboveWhite=" << diagnostics.aboveWhite
                << " destinationOutsideRGB=" << destinationOutside[0] << ',' << destinationOutside[1] << ',' << destinationOutside[2]
                << " outputBoundaryRGB=" << encodedBoundary[0] << ',' << encodedBoundary[1] << ',' << encodedBoundary[2]
                << '/' << qint64(image.width())*image.height() << '\n';
        };
        render("negative",nullptr);
        if(!arguments.isEmpty()) {
            NegativeCandidate linear(NegativeModel::Linear,settings), density(NegativeModel::Density,settings);
            NegativeCandidate soft(NegativeModel::SoftDensity,settings);
            render("linear",&linear); render("density",&density); render("soft-density",&soft);
        }
        check(Sha256FileHasher {}.hashFile(path)==digest,"Qualification modified original bytes.");
        return 0;
    }

    int studySyntheticFilmNegative(const QString& directory)
    {
        const QDir output(directory);
        check(output.exists(), "Create the synthetic qualification directory first.");
        const auto filename=output.filePath("synthetic-negative.dng");
        constexpr int width=2048,height=1280;
        constexpr quint32 pattern=0x02010100;
        writeFixture(filename,makeRawPreviewFixture(true,pattern,6,[width,height,pattern](int x,int y) {
            const auto border=x<64 || y<64 || x>=width-64 || y>=height-64;
            const double density=border ? 0.0 : 1.0+5.0*(x-64)/double(width-128);
            return calibratedSample(pattern,x,y,.7*std::exp2(-density));
        },4095,{}, {},"Afterimage","Synthetic negative",width,height));
        return studyFilmNegative(filename,directory,{"mono","16,16,32,32","64,64,1152,1920","0,0,0","6,6,6"});
    }

    int runHalfSizeQualification(const QString& input, const QString& directory, const QString& mode)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        using namespace afterimage::imaging;
        const QDir output(directory);
        check(output.exists(), "Create the RAW qualification output directory first.");
        auto path = nativePath(input);
        if (input == QStringLiteral("synthetic")) {
            constexpr quint32 pattern = 0x02010100;
            const auto filename = output.filePath(QStringLiteral("synthetic.dng"));
            writeFixture(filename,
                makeRawPreviewFixture(
                    true, pattern, 6,
                    [&](int x, int y) {
                        auto value = qualityTarget(x % 162, y % 96);
                        if (y >= 288) {
                            const auto c = (pattern >> (8 * (2 * (y % 2) + x % 2))) & 255;
                            value *= c == ((x / 64) % 3) ? 1.0 : 0.06;
                        }
                        return calibratedSample(pattern, x, y, value);
                    },
                    4095, { }, { }, "Afterimage", "Synthetic", 512, 384));
            path = nativePath(filename);
        }
        const auto original = Sha256FileHasher { }.hashFile(path);
        QElapsedTimer timer;
        timer.start();
        const auto stem = displayPath(path.stem()) + QStringLiteral("-") + mode;
        std::array<EditRecipe, 4> recipes;
        recipes[0].exposure = ExposureAdjustment(10);
        recipes[1].exposure = ExposureAdjustment(-15);
        recipes[2].exposure = ExposureAdjustment(15);
        recipes[2].whiteBalance = RenderedRgbGains(1320, 850, 1200);
        recipes[2].masterCurve = MasterToneCurve::fromText("0,0;0.21,0.095;0.58,0.73;1,1");
        recipes[3].version = RecipeVersion::LinearRgb;
        recipes[3].exposure = ExposureAdjustment(7);
        const auto save = [&](std::size_t i, QImage image, double renderMs) {
            const auto name = output.filePath(stem + QStringLiteral("-%1.png").arg(i));
            image.setColorSpace({ });
            image.setColorSpace(sourceThumbnailColorSpace());
            check(
                !image.isNull() && image.save(name, "PNG"), "Could not write a qualification PNG.");
            std::cout << "edit" << i << "Ms=" << renderMs << " edit" << i
                      << "Png=" << QFileInfo(name).size() << '\n';
        };
        const auto checkpoint = [&](const char* stage) {
            std::cout << "stage=" << stage << " elapsedMs=" << timer.nsecsElapsed() / 1000000.0
                      << " peakMiB=" << peakWorkingSetMiB();
#ifdef _WIN32
            PROCESS_MEMORY_COUNTERS_EX memory { };
            if (GetProcessMemoryInfo(GetCurrentProcess(),
                    reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) {
                std::cout << " workingMiB=" << memory.WorkingSetSize / 1048576.0
                          << " privateMiB=" << memory.PrivateUsage / 1048576.0
                          << " peakCommitMiB=" << memory.PeakPagefileUsage / 1048576.0;
            }
#endif
            std::cout << '\n';
        };
        const bool rows = mode == QStringLiteral("rows");
        const auto decoded = mode == QStringLiteral("half")
            ? processRawSource(path, RawSourceRequest::HalfSizeQualification)
            : qualifyAhdThumbnailSource(path,
                rows ? QualificationRowConsumer { [&](int width, int height,
                                                        const QualificationRowReader& read) {
                    for (std::size_t i = 0; i < recipes.size(); ++i) {
                        const auto start = timer.nsecsElapsed();
                        auto image = qualifyAhdThumbnailRows({width, height}, read, recipes[i], 128);
                        save(i, std::move(image), (timer.nsecsElapsed() - start) / 1000000.0);
                        checkpoint("row-thumbnail");
                    }
                    return true;
                } } : QualificationRowConsumer {}, checkpoint);
        std::cout << stem.toStdString() << " status=" << static_cast<int>(decoded.status)
                  << " elapsedMs=" << timer.nsecsElapsed() / 1000000.0
                  << " unpackMs=" << decoded.qualificationMilliseconds[0]
                  << " packMs=" << decoded.qualificationMilliseconds[1]
                  << " orientMs=" << decoded.qualificationMilliseconds[2]
                  << " estimateMiB=" << decoded.qualificationEstimate / 1048576.0
                  << " encodedMiB=" << std::filesystem::file_size(path) / 1048576.0 << '\n';
        if (decoded.status == RawStatus::Ready)
            check(decoded.contentHash == original, "Qualification used a different source revision.");
        if (decoded.image) {
            for (std::size_t i = 0; i < recipes.size(); ++i) {
                const auto start = timer.nsecsElapsed();
                auto image = renderManagedPhoto({}, {}, &*decoded.image, recipes[i], 128, false,
                    OutputTransformVersion::IccV1).image;
                save(i, std::move(image), (timer.nsecsElapsed() - start) / 1000000.0);
                checkpoint("reference-thumbnail");
            }
        }
        std::cout << " processPeakMiB=" << peakWorkingSetMiB() << '\n';
        check(Sha256FileHasher { }.hashFile(path) == original, "Qualification changed a source.");
        return 0;
    }

    void compareHalfSizeQualification(const QString& reference, const QString& candidate)
    {
        const auto full = QImage(reference).convertToFormat(QImage::Format_RGB888);
        const auto half = QImage(candidate).convertToFormat(QImage::Format_RGB888);
        check(!full.isNull() && !half.isNull(), "Could not load qualification images.");
        std::cout << QFileInfo(candidate).fileName().toStdString();
        if (full.size() != half.size()) {
            std::cout << " geometryMismatch=" << full.width() << 'x' << full.height() << '/'
                      << half.width() << 'x' << half.height() << '\n';
            return;
        }
        std::array<int, 256> counts { };
        std::array<double, 3> signedDifferences { };
        double absolute = 0;
        for (int y = 0; y < full.height(); ++y) {
            for (int x = 0; x < full.width() * 3; ++x) {
                const auto diff
                    = static_cast<int>(half.constScanLine(y)[x]) - full.constScanLine(y)[x];
                signedDifferences[x % 3] += diff;
                absolute += std::abs(diff);
                ++counts[std::abs(diff)];
            }
        }
        const auto pixels = full.width() * full.height();
        int accumulated = 0;
        int p99 = 0;
        for (; p99 < 255; ++p99) {
            accumulated += counts[p99];
            if (accumulated * 100 >= 99 * pixels * 3)
                break;
        }
        std::array<double, 11> weights;
        double total = 0;
        for (int n = 0; n < 11; ++n) {
            weights[n] = std::exp(-(n - 5) * (n - 5) / 4.5);
            total += weights[n];
        }
        for (auto& value : weights)
            value /= total;
        double ssim = 0;
        int windows = 0;
        constexpr double c1 = 6.5025; // (0.01 * 255)^2
        constexpr double c2 = 58.5225; // (0.03 * 255)^2
        for (int y = 5; y < full.height() - 5; ++y) {
            for (int x = 5; x < full.width() - 5; ++x) {
                for (int channel = 0; channel < 3; ++channel) {
                    double a = 0, b = 0, aa = 0, bb = 0, ab = 0;
                    for (int j = 0; j < 11; ++j) {
                        const auto* referenceRow = full.constScanLine(y + j - 5);
                        const auto* candidateRow = half.constScanLine(y + j - 5);
                        for (int i = 0; i < 11; ++i) {
                            const auto offset = (x + i - 5) * 3 + channel;
                            const double u = referenceRow[offset];
                            const double v = candidateRow[offset];
                            const double w = weights[i] * weights[j];
                            a += w * u;
                            b += w * v;
                            aa += w * u * u;
                            bb += w * v * v;
                            ab += w * u * v;
                        }
                    }
                    ssim += (2 * a * b + c1) * (2 * (ab - a * b) + c2)
                        / ((a * a + b * b + c1) * (aa - a * a + bb - b * b + c2));
                    ++windows;
                }
            }
        }
        check(windows > 0, "The qualification image is too small for SSIM.");
        const auto bias = std::max({ std::abs(signedDifferences[0]), std::abs(signedDifferences[1]),
                              std::abs(signedDifferences[2]) })
            / pixels;
        const double mae = absolute / (3 * pixels);
        ssim /= windows;
        std::cout << " MAE=" << mae << " p99=" << p99 << " SSIM=" << ssim << " bias=" << bias
                  << " pass=" << (mae <= 1 && p99 <= 4 && ssim >= .995 && bias <= .5) << '\n';
    }

    void measureEditedThumbnail(const QString& filename)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const QTemporaryDir root;
        check(root.isValid(), "Cannot create edited thumbnail measurement directory.");
        const auto catalog = root.filePath(QStringLiteral("measure.db"));
        const auto path = nativePath(catalog);
        const auto original = nativePath(filename);
        auto session = LibrarySession::create(path);
        SqliteCatalogRepository repository(path);
        const auto photo = PhotoId::generate();
        const Sha256FileHasher hasher;
        const Asset asset(AssetId::generate(), photo, original, AssetRole::Primary,
            FileInspector(hasher).inspect(original));
        std::vector<Asset> assets { asset };
        if (classifyPhotoFile(original) == PhotoFileType::Raw) {
            const auto path = root.filePath(QStringLiteral("fallback.jpg"));
            QImage fallback(128, 96, QImage::Format_RGB888);
            fallback.fill(Qt::darkCyan);
            check(fallback.save(path, "JPEG"), "Cannot prepare the RAW benchmark fallback.");
            const auto companion = nativePath(path);
            assets.emplace_back(AssetId::generate(), photo, companion, AssetRole::Companion,
                FileInspector(hasher).inspect(companion));
        }
        repository.addPhotoWithAssets(Photo(photo), assets);
        auto recipe = EditRecipe { };
        recipe.exposure = ExposureAdjustment(10);
        session->setVariantRecipe(session->variantsForPhoto(photo).front().key.id, recipe);
        const auto ns = ThumbnailCache::catalogNamespace(catalog);
        const auto cacheRoot = root.filePath(QStringLiteral("cache"));
        const ThumbnailCache cache(cacheRoot, editedThumbnailBudget);
        QElapsedTimer timer;
        if (assets.size() > 1) {
            const auto& companion = assets.back();
            timer.start();
            const auto fallback
                = loadSourceThumbnail(ThumbnailCache(root.filePath(QStringLiteral("source-cache"))),
                    ns, companion.id(), companion.path(), PhotoFileType::Jpeg,
                    { { SourceInterpretationVersion::RawNativeV1, RawSourceMode::Companion,
                        EncodedColorVersion::IccV1 } });
            check(!fallback.image.isNull(), "RAW benchmark fallback was unavailable.");
            std::cout << "RAW benchmark source fallback " << timer.nsecsElapsed() / 1000000.0
                      << " ms\n";
        }
        timer.start();
        const auto rendered = loadEditedThumbnail(path, photo, ns, cache, nullptr, { }, true);
        const auto wallMs = timer.nsecsElapsed() / 1000000.0;
        const auto peak = peakWorkingSetMiB();
        std::cout << "Edited thumbnail " << QFileInfo(filename).fileName().toStdString() << ", "
                  << sizeof(void*) * 8 << "-bit, outcome " << static_cast<int>(rendered.outcome)
                  << ", total " << wallMs << " ms, source " << rendered.decodeNs / 1000000.0
                  << " ms, full edit " << (rendered.renderNs - rendered.areaAndOutputNs) / 1000000.0
                  << " ms, area and color " << rendered.areaAndOutputNs / 1000000.0
                  << " ms, PNG publication " << rendered.publishNs / 1000000.0 << " ms, peak RSS "
                  << peak << " MiB";
        if (rendered.key) {
            const auto entry = QDir(cacheRoot).filePath(ns + QLatin1Char('/')
                + QString::fromStdString(rendered.key->toHex()) + QStringLiteral(".png"));
            const auto pngBytes = QFileInfo(entry).size();
            const bool readable = !cache.load(ns, *rendered.key, 128).isNull();
            timer.restart();
            const auto disk = loadEditedThumbnail(path, photo, ns, cache);
            const auto diskMs = timer.nsecsElapsed() / 1000000.0;
            std::cout << ", disk " << diskMs << " ms, PNG " << pngBytes << " bytes, cache readable "
                      << readable << ", second outcome " << static_cast<int>(disk.outcome);
        }
        std::cout << '\n';
        check(hasher.hashFile(original) == asset.fingerprint().contentHash,
            "Edited thumbnail measurement changed source bytes.");
    }

    constexpr afterimage::frontend::SourceHashBackend thumbnailHashBackends[] {
        afterimage::frontend::SourceHashBackend::Portable,
        afterimage::frontend::SourceHashBackend::Qt,
#ifdef _WIN32
        afterimage::frontend::SourceHashBackend::Windows,
#endif
    };

    void checkThumbnailVerification(const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto path = nativePath(root.filePath(QStringLiteral("verification-vector.bin")));
        const auto checkVector = [&](const QByteArray& bytes, const char* expected) {
            writeFixture(displayPath(path), bytes);
            std::vector<char> prefix;
            for (const auto backend : thumbnailHashBackends) {
                for (const auto size : { 64u * 1024, 1024u * 1024 }) {
                    const auto hash = verifyThumbnailSource(path, 65, prefix, {}, backend, nullptr, size);
                    check(hash && hash->toHex() == expected,
                        "Qualification verifier returned a different SHA-256.");
                    const auto count = static_cast<std::size_t>(std::min(bytes.size(), 65));
                    check(prefix.size() == count
                            && std::equal(prefix.begin(), prefix.end(), bytes.constData()),
                        "Qualification verifier retained different bytes.");
                }
            }
        };
        checkVector({}, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        checkVector("abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        checkVector(QByteArray(1000000, 'a'),
            "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
        for (const auto backend : thumbnailHashBackends) {
            std::vector<char> prefix;
            check(!verifyThumbnailSource(path, 0, prefix, [] { return true; }, backend),
                "Cancelled verification produced a digest.");
            bool failed = false;
            try {
                (void)verifyThumbnailSource(path.parent_path() / "missing-verification-vector.bin",
                    0, prefix, {}, backend);
            }
            catch (const std::runtime_error&) {
                failed = true;
            }
            check(failed, "A missing source produced a digest.");
        }
    }

    void measureThumbnailVerification(const QString& input)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        QFile file(input);
        check(file.open(QIODevice::ReadOnly) && file.size() <= 128 * 1024 * 1024,
            "The verification benchmark needs a readable source up to 128 MiB.");
        QElapsedTimer timer;
        timer.start();
        const auto bytes = file.readAll();
        check(file.error() == QFileDevice::NoError && bytes.size() == file.size(),
            "Could not load the verification benchmark source.");
        std::cout << "bytes=" << bytes.size() << " initialReadMs=" << timer.nsecsElapsed()/1e6
                  << '\n';
        const auto expected = hashBytes(bytes.constData(), bytes.size());
        for (int sample = 0; sample < 5; ++sample) {
            for (const auto backend : thumbnailHashBackends) {
                const auto* name = backend == SourceHashBackend::Portable ? "core"
                    : backend == SourceHashBackend::Qt ? "qt" : "cng";
                timer.start();
                check(hashThumbnailBytes(bytes, backend) == expected, "Unexpected in-memory digest.");
                std::cout << "hash backend=" << name
                          << " ms=" << timer.nsecsElapsed()/1e6 << '\n';
                for (const auto block : { 64u * 1024, 256u * 1024, 1024u * 1024 }) {
                    FileHashTiming timing;
                    std::vector<char> prefix;
                    timer.start();
                    const auto hash = verifyThumbnailSource(nativePath(input), 0, prefix,
                        {}, backend, &timing, block);
                    const auto elapsed = timer.nsecsElapsed();
                    check(hash == expected, "Unexpected benchmark file digest.");
                    std::cout << "file backend=" << name << " block=" << block
                              << " ms=" << elapsed/1e6 << " readMs=" << timing.readNs/1e6
                              << " shaMs=" << timing.shaNs/1e6 << '\n';
                }
            }
        }
        if (classifyPhotoFile(nativePath(input)) == PhotoFileType::Raw
            && bytes.size() <= imaging::maxRawThumbnailFileBytes) {
            QTemporaryDir directory;
            check(directory.isValid(), "Could not stage the embedded source cache.");
            const ThumbnailCache cache(directory.path());
            const auto nameSpace = ThumbnailCache::catalogNamespace(directory.filePath("embedded.db"));
            const auto asset = AssetId::generate();
            const SourceThumbnailSpec spec {{SourceInterpretationVersion::RawNativeV1,
                RawSourceMode::Embedded, EncodedColorVersion::IccV1}};
            for (const char* mode : {"cold", "warm"}) {
                SourceThumbnailTiming timing;
                timer.start();
                const auto result = loadSourceThumbnail(cache, nameSpace, asset, nativePath(input),
                    PhotoFileType::Raw, spec, &timing);
                std::cout << "embedded mode=" << mode << " usable=" << !result.image.isNull()
                          << " hit=" << result.diskHit << " totalMs=" << timer.nsecsElapsed()/1e6
                          << " verifyMs=" << timing.hashReadNs/1e6 << " decodeMs="
                          << timing.decodeNs/1e6 << " storeMs=" << timing.storeNs/1e6 << '\n';
            }
            check(Sha256FileHasher{}.hashFile(nativePath(input)) == expected,
                "The embedded fallback benchmark changed a source.");
        }
    }

    void checkEditedThumbnails(afterimage::frontend::MainWindow& window, const QTemporaryDir& root,
        bool measureFallbacks = false, bool realisticFallbacks = false,
        const QString& study = {}, bool idle = false)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto catalog = root.filePath(QStringLiteral("edited-grid.db"));
        const auto nameSpace = ThumbnailCache::catalogNamespace(catalog);
        const auto cacheRoot = root.filePath(QStringLiteral("edited-cache"));
        const ThumbnailCache cache(cacheRoot, editedThumbnailBudget);
        auto session = LibrarySession::create(nativePath(catalog));
        SqliteCatalogRepository repository(nativePath(catalog));
        const Sha256FileHasher hasher;
        const auto addAsset = [&](PhotoId id, const QString& path, AssetRole role) {
            return Asset(AssetId::generate(), id, nativePath(path), role,
                FileInspector(hasher).inspect(nativePath(path)));
        };
        auto* view = window.findChild<QListView*>(QStringLiteral("photoList"));
        auto* delegate = dynamic_cast<ThumbnailDelegate*>(view->itemDelegate());
        auto* grid = window.findChild<QPushButton*>(QStringLiteral("thumbnailGridToggle"));
        auto* variants = window.findChild<QComboBox*>(QStringLiteral("photoVariant"));
        check(delegate && grid && variants, "Missing edited thumbnail UI controls.");
        const auto photo = *PhotoId::parse("00000000-0000-0000-0000-000000000001");
        const auto path = root.filePath(QStringLiteral("edited-jpeg.jpg"));
        const auto sidecar = root.filePath(QStringLiteral("edited-jpeg.jpg.xmp"));
        writeFixture(sidecar, QByteArray("sidecar bytes"));
        QImage pixels(256, 128, QImage::Format_RGB32);
        for (int y = 0; y < pixels.height(); ++y)
            for (int x = 0; x < pixels.width(); ++x)
                pixels.setPixel(x, y, qRgb(32 + x / 2, 54 + y / 2, 94));
        check(pixels.save(path, "JPEG", 96), "Could not prepare edited JPEG fixture.");
        const auto jpeg = addAsset(photo, path, AssetRole::Primary);
        repository.addPhotoWithAssets(Photo(photo), { jpeg });
        const auto primary = session->variantsForPhoto(photo).front();
        const auto exposure = [](int value) {
            EditRecipe recipe;
            recipe.exposure = ExposureAdjustment(value);
            return recipe;
        };
        auto recipe = exposure(10);
        recipe.whiteBalance = RenderedRgbGains(1320, 850, 1200);
        recipe.masterCurve = MasterToneCurve::fromText("0,0;0.5,0.4;1,1");
        check(hasEffectiveEdit(recipe) && !hasEffectiveEdit(EditRecipe { }),
            "Edit eligibility failed.");
        auto diagonal = EditRecipe { };
        diagonal.masterCurve = MasterToneCurve::fromText("0,0;0.5,0.5;1,1");
        check(!hasEffectiveEdit(diagonal)
                && thumbnailRecipeFingerprint(diagonal)
                    == thumbnailRecipeFingerprint(EditRecipe { }),
            "Diagonal identity curve created a distinct semantic fingerprint.");
        auto legacy = recipe;
        legacy.version = RecipeVersion::Legacy;
        legacy.exposure = ExposureAdjustment { };
        check(!hasEffectiveEdit(legacy), "Inactive legacy fields were treated as effective edits.");
        legacy.exposure = ExposureAdjustment(-10);
        check(hasEffectiveEdit(legacy), "Legacy exposure was ignored.");
        constexpr char serialized[] = "recipe:1:4:10:1320:850:1200:0,0;0.500,0.400;1,1";
        check(thumbnailRecipeFingerprint(recipe) == hashBytes(serialized, sizeof(serialized) - 1),
            "Recipe fingerprint differs from the canonical serialization fixture.");
        const auto copy = session->createVirtualCopy(primary.key.id);
        auto rotationOnly = EditRecipe {};
        rotationOnly.rotation = UserRotation::Clockwise90;
        check(hasEffectiveEdit(rotationOnly) && thumbnailRecipeFingerprint(rotationOnly)
                != thumbnailRecipeFingerprint(EditRecipe {}), "Rotation-only edit lacked its own semantic key.");
        session->setVariantRecipe(copy.key.id, rotationOnly);
        check(loadEditedThumbnail(nativePath(catalog), photo, nameSpace, cache).outcome
                == EditedThumbnailOutcome::SourceOnly,
            "An edited virtual copy caused an identity default to render.");
        session->setVariantRecipe(primary.key.id, recipe);

        QElapsedTimer timer;
        timer.start();
        const auto cold = loadEditedThumbnail(nativePath(catalog), photo, nameSpace, cache);
        const auto coldMs = timer.nsecsElapsed() / 1000000.0;
        check(cold.outcome == EditedThumbnailOutcome::Rendered && cold.key
                && cold.image.size() == QSize(128, 64),
            "Edited JPEG did not render to the expected geometry.");
        const auto source = readPhotoForExport({ jpeg }, recipe, primary.source);
        const auto saved = session->variant(primary.key.id);
        const auto spec = EditedThumbnailSpec { 128, 1, 1, imaging::canonicalSrgbFingerprint() };
        const auto key = editedThumbnailKey(saved, *source.source, spec);
        check(key == cold.key, "Edited key differs from source and saved recipe.");
        const auto different = [&](const Variant& variant, const SourceRevision& revision,
                                   const EditedThumbnailSpec& settings) {
            check(editedThumbnailKey(variant, revision, settings) != key,
                "An edited-thumbnail identity component was ignored.");
        };
        auto changedVariant = saved;
        changedVariant.key.id = copy.key.id;
        different(changedVariant, *source.source, spec);
        changedVariant = saved;
        changedVariant.recipe.version = RecipeVersion::RenderedRgbWhiteBalance;
        different(changedVariant, *source.source, spec);
        changedVariant.recipe = exposure(-10);
        different(changedVariant, *source.source, spec);
        changedVariant = saved;
        changedVariant.recipe.rotation = UserRotation::Clockwise270;
        different(changedVariant, *source.source, spec);
        auto changedSource = *source.source;
        changedSource.asset = AssetId::generate();
        different(saved, changedSource, spec);
        changedSource = *source.source;
        changedSource.contentHash = hashBytes("changed", 7);
        different(saved, changedSource, spec);
        changedSource = *source.source;
        changedSource.interpretation.mode = RawSourceMode::Embedded;
        different(saved, changedSource, spec);
        changedSource = *source.source;
        changedSource.interpretation.version = SourceInterpretationVersion::LegacyLinearRgb;
        different(saved, changedSource, spec);
        different(saved, *source.source, { 64, 1, 1, spec.outputProfile });
        different(saved, *source.source, { 128, 2, 1, spec.outputProfile });
        different(saved, *source.source, { 128, 1, 2, spec.outputProfile });
        different(saved, *source.source, { 128, 1, 1, hashBytes("profile", 7) });
        const auto full = renderManagedPhoto(source.raster, *source.embeddedProfile, nullptr,
            recipe, 0, true, imaging::OutputTransformVersion::IccV1);
        WorkingPreview independent { QSize(128, 64), { } };
        for (int y = 0; y < 128; y += 2) {
            for (int x = 0; x < 256; x += 2) {
                const auto a = full.canonical->pixels[y * 256 + x];
                const auto b = full.canonical->pixels[y * 256 + x + 1];
                const auto c = full.canonical->pixels[(y + 1) * 256 + x];
                const auto d = full.canonical->pixels[(y + 1) * 256 + x + 1];
                const auto average = [](float a, float b, float c, float d) {
                    const auto top = static_cast<float>((static_cast<double>(a) + b) / 2);
                    const auto bottom = static_cast<float>((static_cast<double>(c) + d) / 2);
                    return static_cast<float>((static_cast<double>(top) + bottom) / 2);
                };
                independent.pixels.push_back({ average(a.red, b.red, c.red, d.red),
                    average(a.green, b.green, c.green, d.green),
                    average(a.blue, b.blue, c.blue, d.blue) });
            }
        }
        const auto color = imaging::IccTransform::create(
            imaging::workingRommProfile(), imaging::canonicalSrgbProfile(), true);
        const auto reference = transformDisplay(independent, *color);
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 128; ++x)
                check(cold.image.pixel(x, y) == reference.pixel(x, y),
                    "Independent area sample differs.");
        const auto entry = QDir(cacheRoot).filePath(nameSpace + QLatin1Char('/')
            + QString::fromStdString(cold.key->toHex()) + QStringLiteral(".png"));
        const auto bytes = QFileInfo(entry).size();
        timer.restart();
        const auto disk = loadEditedThumbnail(nativePath(catalog), photo, nameSpace, cache);
        const auto diskMs = timer.nsecsElapsed() / 1000000.0;
        check(disk.outcome == EditedThumbnailOutcome::Disk && disk.key == cold.key
                && disk.image.colorSpace().iccProfile() == sourceThumbnailColorSpace().iccProfile(),
            "Reopen missed the edited disk entry or lost its profile.");
        timer.restart();
        const auto memory
            = loadEditedThumbnail(nativePath(catalog), photo, nameSpace, cache, &disk);
        const auto memoryMs = timer.nsecsElapsed() / 1000000.0;
        check(memory.outcome == EditedThumbnailOutcome::Memory, "Current memory entry missed.");
        writeFixture(entry, QByteArray("\x89PNG"));
        check(loadEditedThumbnail(nativePath(catalog), photo, nameSpace, cache).outcome
                == EditedThumbnailOutcome::Rendered,
            "Corrupt edited PNG failed to regenerate.");
        const auto smallEditedRoot = root.filePath(QStringLiteral("edited-budget"));
        const auto smallSourceRoot = root.filePath(QStringLiteral("source-budget"));
        const ThumbnailCache smallEdited(smallEditedRoot, bytes + bytes / 2);
        const ThumbnailCache smallSource(smallSourceRoot, ThumbnailCache::defaultBudget);
        const auto secondKey = hashBytes("next", 4);
        smallSource.store(nameSpace, key, 128, cold.image);
        smallEdited.store(nameSpace, key, 128, cold.image);
        smallEdited.store(nameSpace, secondKey, 128, cold.image);
        check(smallEdited.load(nameSpace, key, 128).isNull()
                && !smallEdited.load(nameSpace, secondKey, 128).isNull()
                && !smallSource.load(nameSpace, key, 128).isNull(),
            "Edited eviction exceeded its budget or touched the Source cache.");

        const auto rawPhoto = *PhotoId::parse("00000000-0000-0000-0000-000000000002");
        const auto rawPath = root.filePath(QStringLiteral("edited-raw.dng"));
        const auto companionPath = root.filePath(QStringLiteral("edited-raw.jpg"));
        writeFixture(rawPath, makeRawPreviewFixture(true));
        pixels.fill(Qt::blue);
        check(pixels.save(companionPath, "JPEG"), "Could not prepare a companion.");
        const auto raw = addAsset(rawPhoto, rawPath, AssetRole::Primary);
        const auto companion = addAsset(rawPhoto, companionPath, AssetRole::Companion);
        repository.addPhotoWithAssets(Photo(rawPhoto), { raw, companion });
        const auto rawVariant = session->variantsForPhoto(rawPhoto).front();
        const auto rawRecipe = exposure(-10);
        session->setVariantRecipe(rawVariant.key.id, rawRecipe);
        const auto native = loadEditedThumbnail(nativePath(catalog), rawPhoto, nameSpace, cache);
        const auto rawSource
            = imaging::processRawSource(nativePath(rawPath), imaging::RawSourceRequest::Native);
        check(rawSource.image.has_value() && native.outcome == EditedThumbnailOutcome::Rendered,
            "Native RAW fixture did not produce edited pixels.");
        const auto nativeReference = renderManagedPhoto({ }, { }, &*rawSource.image, rawRecipe, 128,
            false, imaging::OutputTransformVersion::IccV1)
                                         .image;
        check(native.image == nativeReference && native.image.pixelColor(0, 0) != QColor(Qt::blue),
            "Edited RAW pixels did not come from the RAW-native renderer.");
        const auto unavailable = *PhotoId::parse("00000000-0000-0000-0000-000000000003");
        const auto failedPath = root.filePath(QStringLiteral("edited-unsupported.dng"));
        const auto failedCompanion = root.filePath(QStringLiteral("edited-unsupported.jpg"));
        writeFixture(failedPath, QByteArray("unsupported RAW"));
        check(QFile::copy(companionPath, failedCompanion), "Could not seed failure fallback.");
        repository.addPhotoWithAssets(Photo(unavailable),
            { addAsset(unavailable, failedPath, AssetRole::Primary),
                addAsset(unavailable, failedCompanion, AssetRole::Companion) });
        session->setVariantRecipe(session->variantsForPhoto(unavailable).front().key.id, rawRecipe);
        const auto failed = loadEditedThumbnail(nativePath(catalog), unavailable, nameSpace, cache);
        check(failed.outcome == EditedThumbnailOutcome::Failed && failed.image.isNull()
                && loadEditedThumbnail(nativePath(catalog), unavailable, nameSpace, cache, &failed)
                        .decodeNs
                    == failed.decodeNs,
            "Failed native RAW thumbnail was replaced by an edited companion or retried.");
        auto viewportJpeg = path;
        if (realisticFallbacks) {
            viewportJpeg = root.filePath(QStringLiteral("viewport-12mp.jpg"));
            QImage larger(4000, 3000, QImage::Format_RGB32);
            for (int y = 0; y < larger.height(); ++y) {
                auto* row = reinterpret_cast<QRgb*>(larger.scanLine(y));
                for (int x = 0; x < larger.width(); ++x) {
                    const auto grain = ((x * 71 + y * 137) ^ ((x * y) >> 5)) & 63;
                    row[x] = qRgb((x / 20 + grain) & 255, (y / 13 + grain) & 255,
                        ((x + y) / 26 + grain) & 255);
                }
            }
            check(larger.save(viewportJpeg, "JPEG", 94), "Could not seed a 12 MP scroll fixture.");
            std::cout << "Scroll JPEG bytes=" << QFileInfo(viewportJpeg).size() << '\n';
            if (study == "micro") {
                measureThumbnailVerification(viewportJpeg);
                return;
            }
        }
        for (int i = 10; i < 46; ++i) {
            const auto id
                = *PhotoId::parse("00000000-0000-0000-0000-0000000000" + std::to_string(i));
            const auto file = root.filePath(QStringLiteral("edited-viewport-%1.jpg").arg(i));
            check(QFile::copy(viewportJpeg, file), "Could not seed an edited viewport.");
            repository.addPhotoWithAssets(Photo(id), { addAsset(id, file, AssetRole::Primary) });
            session->setVariantRecipe(session->variantsForPhoto(id).front().key.id, rawRecipe);
        }
        for (const auto& asset : { jpeg, raw, companion })
            check(hasher.hashFile(asset.path()) == asset.fingerprint().contentHash,
                "Edited thumbnail generation changed an original.");
        check(readFixture(sidecar) == QByteArray("sidecar bytes"), "Edited thumbnail changed XMP.");
        std::cout << "Edited thumbnail fixture: JPEG " << coldMs << " ms (source "
                  << cold.decodeNs / 1000000.0 << ", finish " << cold.finishNs / 1000000.0
                  << "), disk " << diskMs << " ms, memory revalidation " << memoryMs
                  << " ms, RAW source " << native.decodeNs / 1000000.0 << " ms, RAW finish "
                  << native.finishNs / 1000000.0 << " ms, PNG " << bytes << " bytes\n";

        const auto collection = session->createCollection("Edited scope");
        session->addCollectionPhotos(collection.id, { photo });
        class EditedMonitor final : public MonitorProfileProvider {
        public:
            imaging::ProfileInput selected;
            imaging::ProfileInput profile(const QScreen&) const override { return selected; }
        };
        auto monitor = std::make_unique<EditedMonitor>();
        auto* simulated = monitor.get();
        delegate->setMonitorProfileProvider(std::move(monitor));
        delegate->setEditedPersistentCache(cache);
        checkSuccess(window.openCatalog(catalog), "Opening the edited thumbnail catalog");
        if (grid->isChecked())
            grid->click();
        QApplication::processEvents();
        check(delegate->cachedThumbnail(0).isNull(), "List view loaded thumbnails for the pilot.");
        delegate->setEditedEnabled(false);
        timer.restart();
        grid->click();
        waitFor(
            [&] { return !delegate->cachedThumbnail(0).isNull(); }, "Source fallback unavailable.");
        const auto fallbackMs = timer.nsecsElapsed() / 1000000.0;
        const auto fallback = delegate->cachedThumbnail(0).pixmap(128, 128).toImage();
        delegate->setEditedEnabled(true);
        const auto tile = [&] { return delegate->cachedThumbnail(0).pixmap(128, 128).toImage(); };
        waitFor([&] { return !tile().isNull() && tile() != fallback; },
            "Edited tile did not replace fallback.");
        const auto defaultTile = tile();
        const auto editedBytes = readFixture(entry);
        simulated->selected = { true, imaging::workingRommProfile() };
        delegate->refreshDisplayProfile();
        check(tile() != defaultTile && readFixture(entry) == editedBytes,
            "A monitor change did not remap only the edited tile.");
        simulated->selected = { };
        delegate->refreshDisplayProfile();
        variants->setCurrentIndex(
            variants->findData(QString::fromStdString(copy.key.id.toString())));
        QApplication::processEvents();
        check(tile() == defaultTile, "Selecting a virtual copy changed Grid appearance.");
        auto* scope = window.findChild<QComboBox*>(QStringLiteral("collectionScope"));
        scope->setCurrentIndex(scope->findText(QStringLiteral("Edited scope")));
        check(view->model()->rowCount() == 1 && tile() == defaultTile,
            "Collection view did not reuse the default tile.");
        session->setVariantRecipe(primary.key.id, exposure(20));
        const auto stale = loadEditedThumbnail(nativePath(catalog), photo, nameSpace, cache, &disk,
            [&] { auto rotated = exposure(30); rotated.rotation = UserRotation::Clockwise90;
                session->setVariantRecipe(primary.key.id, rotated); });
        check(stale.outcome == EditedThumbnailOutcome::Stale && stale.image.isNull(),
            "A changed recipe escaped the stale-result check.");
        delegate->setEditedRecipeSaving(photo, true);
        check(tile() != defaultTile, "Changed default left an older edited tile visible.");
        waitFor([&] { return tile() == fallback; },
            "Source fallback after a scope change was unavailable.");
        delegate->setEditedRecipeSaving(photo, false);
        waitFor([&] { return !tile().isNull() && tile() != fallback && tile() != defaultTile; },
            "Updated default tile never appeared.");
        std::cout << "Edited thumbnail source fallback available in " << fallbackMs << " ms\n";
        scope->setCurrentIndex(0);
        auto ticks = 0;
        QTimer heartbeat;
        QObject::connect(&heartbeat, &QTimer::timeout, [&] { ++ticks; });
        heartbeat.start(5);
        timer.restart();
        for (const int row : { 12, 22, 32, 38 }) {
            view->scrollTo(view->model()->index(row, 0), QAbstractItemView::PositionAtCenter);
            QApplication::processEvents();
        }
        const auto target = view->model()->index(38, 0);
        waitFor([&] {
            // In batched mode a scroll request can precede layout of the last rows.
            if (!view->visualRect(target).intersects(view->viewport()->rect())) {
                view->scrollTo(target, QAbstractItemView::PositionAtCenter);
                return false;
            }
            return !delegate->cachedThumbnail(38).isNull() && ticks > 0;
        },
            "Rapidly scrolling the Grid starved the visible source fallback or the UI timer.");
        const auto pngCount = QDir(QDir(cacheRoot).filePath(nameSpace))
                                  .entryList({ QStringLiteral("*.png") }, QDir::Files)
                                  .size();
        check(pngCount < view->model()->rowCount(),
            "Opening and scrolling generated every edited tile.");
        std::cout << "Edited viewport final fallback after " << timer.nsecsElapsed() / 1000000.0
                  << " ms, " << ticks << " UI ticks, " << pngCount << " cache entries\n";
        if (!measureFallbacks) {
            delegate->setEditedEnabled(false);
            scope->setCurrentIndex(scope->findText(QStringLiteral("Edited scope")));
            const auto exercisePublication = [&](const QString& path, bool writable, bool switchCatalog = false) {
                const ThumbnailCache sourceCache(path);
                view->setUpdatesEnabled(false);
                delegate->setPersistentCache(sourceCache);
                waitFor([&] { return !delegate->sourceThumbnailWorkActive(); },
                    "The earlier source request did not drain.");
                const auto gate = std::make_shared<QSemaphore>();
                const auto publications = std::make_shared<int>(0);
                delegate->setBeforeSourcePublication([gate, publications] {
                    ++*publications;
                    gate->tryAcquire(1, 5000);
                });
                view->setUpdatesEnabled(true);
                view->scrollTo(view->model()->index(0, 0));
                waitFor([&] { return delegate->hasSourceThumbnail(0); },
                    "Verified source pixels did not arrive while publication was blocked.");
                const auto sourceKey = sourceThumbnailKey(jpeg.id(),
                    jpeg.fingerprint().contentHash, PhotoFileType::Jpeg,
                    {{SourceInterpretationVersion::RawNativeV1, RawSourceMode::Canonical,
                        EncodedColorVersion::IccV1}});
                check(delegate->sourceThumbnailWorkActive()
                        && sourceCache.load(nameSpace, sourceKey, 128).isNull(),
                    "The UI did not receive the source before persistent publication.");
                view->viewport()->repaint();
                view->viewport()->repaint();
                if (switchCatalog)
                    delegate->setCatalog(QString());
                gate->release();
                view->setUpdatesEnabled(false);
                waitFor([&] { return !delegate->sourceThumbnailWorkActive(); },
                    "Source publication did not finish.");
                delegate->setBeforeSourcePublication({});
                check(*publications == 1, "Repeated paints duplicated an active source publication.");
                check(writable == !sourceCache.load(nameSpace, sourceKey, 128).isNull()
                        && delegate->hasSourceThumbnail(0) != switchCatalog,
                    "Publication or stale handoff did not respect the active catalog and cache.");
                view->setUpdatesEnabled(true);
            };
            exercisePublication(root.filePath(QStringLiteral("early-source-cache")), true);
            const auto blocked = root.filePath(QStringLiteral("blocked-source-cache"));
            writeFixture(blocked, "occupied cache root");
            exercisePublication(blocked, false);
            exercisePublication(blocked, false, true);
        }
        if (measureFallbacks) {
            class FallbackMeasurement final : public QStyledItemDelegate {
            public:
                FallbackMeasurement(QListView& view, ThumbnailDelegate& delegate)
                    : view_(view), delegate_(delegate)
                {
                    clock_.start();
                    delegate_.setSourceThumbnailTrace(
                        [this](int row, const SourceThumbnailTiming& stages, qint64 queue, qint64 gui) {
                            if (row >= 0 && row < static_cast<int>(delivered_.size())) {
                                delivered_[row] = { stages, queue, gui, clock_.nsecsElapsed(),
                                    delegate_.editedThumbnailWorkActive() };
                            }
                        });
                }
                ~FallbackMeasurement() override
                {
                    delegate_.setSourceThumbnailTrace({});
                    delegate_.setSourcePublicationTrace({});
                }

                QSize sizeHint(
                    const QStyleOptionViewItem& option, const QModelIndex& index) const override
                {
                    return delegate_.sizeHint(option, index);
                }

                void paint(QPainter* painter, const QStyleOptionViewItem& option,
                    const QModelIndex& index) const override
                {
                    if (option.rect.intersects(view_.viewport()->rect())) {
                        const auto row = index.row();
                        const auto now = clock_.nsecsElapsed();
                        const bool available = delegate_.hasSourceThumbnail(row);
                        if (row >= 0 && static_cast<std::size_t>(row) < requests_.size()) {
                            auto& request = requests_[row];
                            if (!available && !request)
                                request = now;
                            if (available && request && delivered_[row]) {
                                const auto& delivered = *delivered_[row];
                                const auto& s = delivered.stages;
                                samples.push_back((now - *request) / 1000000.0);
                                const auto ms = [](qint64 ns) { return ns / 1000000.0; };
                                std::cout << "visible row=" << row << " totalMs=" << samples.back()
                                          << " queueMs=" << ms(delivered.queue)
                                          << " verifyMs=" << ms(s.verificationNs)
                                          << " hashReadMs=" << ms(s.hashReadNs)
                                          << " fileReadMs=" << ms(s.fileHash.readNs)
                                          << " shaMs=" << ms(s.fileHash.shaNs)
                                          << " serviceMs=" << ms(s.serviceNs)
                                          << " diskMs=" << ms(s.diskLookupNs)
                                          << " pngMs=" << ms(s.pngLoadNs)
                                          << " jpegReadMs=" << ms(s.jpegReadNs)
                                          << " decodeMs=" << ms(s.decodeNs)
                                          << " colorMs=" << ms(s.colorNs)
                                          << " storeMs=" << ms(s.storeNs)
                                          << " lockMs=" << ms(s.publicationLockNs)
                                          << " evictionMs=" << ms(s.evictionNs)
                                          << " lockMisses=" << s.lockMisses
                                          << " deliverMs=" << ms(delivered.gui)
                                          << " repaintMs=" << ms(now - delivered.at)
                                          << " editedActive=" << delivered.editedActive << '\n';
                                editedOverlap += delivered.editedActive;
                                request.reset();
                            }
                        }
                    }
                    delegate_.paint(painter, option, index);
                }

                void nextViewport()
                {
                    for (const auto& request : requests_) {
                        if (request) {
                            ++obsoleted;
                            std::cout << "unpainted lowerBoundMs="
                                      << (clock_.nsecsElapsed() - *request) / 1000000.0 << '\n';
                        }
                    }
                    requests_.fill(std::nullopt);
                    delivered_.fill(std::nullopt);
                }
                mutable std::vector<double> samples;
                mutable int editedOverlap { };
                int obsoleted { };

            private:
                struct Delivery {
                    SourceThumbnailTiming stages;
                    qint64 queue, gui, at;
                    bool editedActive;
                };
                QListView& view_;
                ThumbnailDelegate& delegate_;
                QElapsedTimer clock_;
                mutable std::array<std::optional<qint64>, 39> requests_;
                std::array<std::optional<Delivery>, 39> delivered_;
            };

            const ThumbnailCache fallbackCache(
                root.filePath(QStringLiteral("latency-source-cache")));
            for (const bool warm : { false, true }) {
                if (warm) {
                    for (const auto& row : session->listPhotos(100)) {
                        const auto contributors = session->assetsForPhoto(row.photo.id());
                        const auto jpeg = std::find_if(
                            contributors.begin(), contributors.end(), [](const auto& asset) {
                                return classifyPhotoFile(asset.path()) == PhotoFileType::Jpeg;
                            });
                        check(jpeg != contributors.end(),
                            "The fallback fixture needs a JPEG source.");
                        const auto mode = jpeg->role() == AssetRole::Primary
                            ? RawSourceMode::Canonical
                            : RawSourceMode::Companion;
                        const auto source = loadSourceThumbnail(fallbackCache, nameSpace,
                            jpeg->id(), jpeg->path(), PhotoFileType::Jpeg,
                            { { SourceInterpretationVersion::RawNativeV1, mode,
                                EncodedColorVersion::IccV1 } });
                        check(
                            source.key && !fallbackCache.load(nameSpace, *source.key, 128).isNull(),
                            "The warm timing run needs a published fallback.");
                    }
                }
                // Measure from the visible paint that queues the source through
                // the first subsequent paint with usable fallback pixels.
                view->setUpdatesEnabled(false);
                delegate->setPersistentCache(fallbackCache);
                delegate->setEditedPersistentCache(
                    ThumbnailCache(root.filePath(QStringLiteral("latency-edited-%1").arg(warm)),
                        editedThumbnailBudget));
                delegate->setEditedEnabled(!idle);
                waitFor([&] { return !delegate->sourceThumbnailWorkActive()
                                     && (!idle || !delegate->editedThumbnailWorkActive()); },
                    "The preceding thumbnail work did not drain.", 15000);
                const auto backend = (study == "cng" || study == "cng-cancel")
                    ? SourceHashBackend::Windows
                    : (study == "qt" || study == "combined") ? SourceHashBackend::Qt
                                                             : SourceHashBackend::Portable;
                delegate->configureSourceQueueStudy(
                    study == "cancel" || study == "combined" || study == "cng-cancel"
                        || study == "publication-baseline" || study == "early",
                    study == "publication-baseline" || study == "early"
                        ? SourceHashBackend::Windows : backend,
                    study != "publication-baseline");
                FallbackMeasurement measured(*view, *delegate);
                delegate->setSourcePublicationTrace([](int row, qint64 elapsed, qint64 service, bool stored) {
                    std::cout << "publication row=" << row << " totalMs=" << elapsed / 1e6
                              << " storeMs=" << service / 1e6 << " stored=" << stored << '\n';
                });
                QElapsedTimer workload;
                workload.start();
                view->setItemDelegate(&measured);
                view->setUpdatesEnabled(true);
                for (const int row : { 0, 12, 22, 32, 38 }) {
                    measured.nextViewport();
                    const auto index = view->model()->index(row, 0);
                    view->scrollTo(index, QAbstractItemView::PositionAtCenter);
                    waitFor(
                        [&] {
                            if (!view->visualRect(index).intersects(view->viewport()->rect())) {
                                view->scrollTo(index, QAbstractItemView::PositionAtCenter);
                                return false;
                            }
                            return realisticFallbacks || delegate->hasSourceThumbnail(row);
                        },
                        "The timed fallback failed to become visible.");
                    // Let the completion repaint be observed before leaving the viewport.
                    view->viewport()->repaint();
                    if (realisticFallbacks) {
                        QElapsedTimer dwell;
                        dwell.start();
                        while (dwell.elapsed() < (row == 38 ? 1000 : 180)) {
                            QApplication::processEvents();
                            QThread::msleep(2);
                        }
                    }
                }
                view->setUpdatesEnabled(false);
                view->setItemDelegate(delegate);
                measured.nextViewport();
                const auto windowMs = workload.elapsed();
                delegate->setPersistentCache(fallbackCache);
                waitFor([&] { return !delegate->sourceThumbnailWorkActive(); },
                    "The final source request did not drain.", 15000);
                const auto stats = delegate->sourceQueueStudy();
                std::cout << "queue windowMs=" << windowMs << " accepted=" << stats.accepted
                          << " dedup=" << stats.deduplicated << " dropped=" << stats.dropped
                          << " started=" << stats.started << " finished=" << stats.finished
                          << " delivered=" << stats.delivered << " obsolete=" << stats.obsolete
                          << " interrupted=" << stats.interrupted << " peakPending="
                          << stats.peakPending << " serviceMs=" << stats.serviceNs / 1000000.0
                          << " obsoleteServiceMs=" << stats.obsoleteServiceNs / 1000000.0
                          << " peakMiB=" << peakWorkingSetMiB() << '\n';
                auto& samples = measured.samples;
                check(samples.size() >= (realisticFallbacks ? 1 : 5),
                    "The viewport measurement observed too few paints.");
                std::sort(samples.begin(), samples.end());
                const auto percentile = [&](double p) {
                    return samples[static_cast<std::size_t>(std::ceil(samples.size() * p)) - 1];
                };
                std::cout << "Source fallback " << (warm ? "disk-revisit" : "cold")
                          << " samples=" << samples.size() << " medianMs=" << percentile(.5)
                          << " p95Ms=" << percentile(.95) << " worstMs=" << samples.back()
                          << " editedOverlap=" << measured.editedOverlap
                          << " leftBeforePaint=" << measured.obsoleted << '\n';
            }
            view->setUpdatesEnabled(true);
            delegate->configureSourceQueueStudy(false, SourceHashBackend::Portable);
        }
        if (grid->isChecked())
            grid->click();
        window.closeCatalog();
        if (!measureFallbacks) {
            delegate->setPersistentCache(ThumbnailCache(root.filePath(QStringLiteral("grid-cache"))));
            delegate->setEditedEnabled(true);
        }
        delegate->setMonitorProfileProvider(systemMonitorProfiles());
    }

    void sendPreviewMouse(QWidget& view, QEvent::Type type, const QPointF& position, Qt::MouseButton button)
    {
        QMouseEvent event(type, position, type == QEvent::MouseMove ? Qt::NoButton : button,
            type == QEvent::MouseButtonRelease ? Qt::NoButton : button, Qt::NoModifier);
        QApplication::sendEvent(&view, &event);
    }

    void checkProductionSharpening(const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        using namespace afterimage::imaging;
        const auto filename=root.filePath("sharpening-source.jpg");
        QImage synthetic(61,47,QImage::Format_RGB32);
        for(int y=0;y<synthetic.height();++y) for(int x=0;x<synthetic.width();++x)
            synthetic.setPixel(x,y,qRgb((17*x+5*y)%256,(7*x+29*y)%256,(37*x+3*y)%256));
        check(synthetic.save(filename,"JPEG",100),"Cannot save sharpening fixture.");
        const auto path=nativePath(filename), catalog=nativePath(root.filePath("sharpening.db"));
        const auto digest=Sha256FileHasher{}.hashFile(path);
        auto library=LibrarySession::create(catalog);
        const auto photo=library->importPlan(library->previewImport({path})).imported.front().result.photoId;
        const auto variant=library->variantsForPhoto(photo).front();
        const auto assets=library->assetsForPhoto(photo);
        auto source=readPhotoForExport(assets,variant.recipe,variant.source);
        check(source.source && source.hasManagedRgb(),"Sharpening fixture unavailable.");
        auto recipe=variant.recipe;
        recipe.exposure=ExposureAdjustment(6);
        recipe.saturationVibrance=SaturationVibrance(10,-5);
        recipe.crop=Crop::forSource({2,3,59,44},61,47,source.source->asset,digest,source.interpretation);
        recipe.straightening=StraighteningAngle(370);
        recipe.rotation=UserRotation::Clockwise90;
        const auto render=[&](const EditRecipe& edit,int edge=0,bool retain=true){
            return renderManagedPhoto(source.raster,*source.embeddedProfile,nullptr,edit,edge,retain,OutputTransformVersion::IccV1);
        };
        const auto before=render(recipe);
        check(before.canonical!=nullptr,"Unsharpened native composition unavailable.");
        auto dormant=recipe; dormant.sharpening=Sharpening(0,30,0);
        check(dormant!=recipe && thumbnailRecipeFingerprint(dormant)==thumbnailRecipeFingerprint(recipe)
            && before.image==render(dormant).image,"Dormant sharpening changed output identity.");
        recipe.sharpening=Sharpening(140,17,3);
        const auto after=render(recipe);
        check(after.canonical && after.image!=before.image && after.image.size()==before.image.size(),"Native sharpening missing.");
        const auto expected=qualification::sharpeningReference(before.canonical->pixels,before.image.width(),before.image.height(),
            {140,17,3,qualification::SharpenHalo::SoftFivePercent});
        RgbHistogram expectedHistogram;
        for(std::size_t i=0;i<expected.size();++i) {
            const auto a=after.canonical->pixels[i], b=expected[i];
            check(std::abs(a.red-b.red)<3e-6 && std::abs(a.green-b.green)<3e-6 && std::abs(a.blue-b.blue)<3e-6,
                "Production native sharpening differs from the independent reference.");
        }
        expectedHistogram.add(expected.data(),expected.size());
        check(after.histogram.totalPixels==expected.size() && after.histogram.red.bins==expectedHistogram.red.bins
            && after.histogram.green.bins==expectedHistogram.green.bins && after.histogram.blue.bins==expectedHistogram.blue.bins,
            "Sharpened histogram does not match retained reference pixels.");
        source.recipe=recipe;
        source.source->inputProfile=after.input;
        const auto size=after.image.size();
        for(const QRect region : {QRect(0,0,3,4),QRect(size.width()-3,size.height()-4,3,4),QRect(9,10,13,17),QRect(0,0,size.width(),size.height())})
            check(renderPreviewRegion(source,region,{})==after.image.copy(region),"Sharpened native region has a seam or wrong sample.");
        auto narrow=recipe;
        narrow.crop=Crop::forSource({4,3,5,44},61,47,source.source->asset,digest,source.interpretation);
        narrow.straightening=StraighteningAngle {};
        source.recipe=narrow;
        const auto thin=render(narrow);
        check(!thin.image.isNull() && renderPreviewRegion(source,QRect(4,0,3,1),{})==thin.image.copy(4,0,3,1),"Narrow composition boundary failed.");
        source.recipe=recipe;
        check(renderEditedThumbnail(source,16)==render(recipe,16,false).image,"Sharpened edited thumbnail differs from canonical area sampling.");
        check(renderTonalDraft(source).image==after.image,"Small exact native draft differs from committed pixels.");
        check(comparisonBaseline(recipe).sharpening.neutral() && comparisonBaseline(recipe).crop==recipe.crop,
            "Comparison baseline retained sharpening or changed framing.");
        library->setVariantRecipe(variant.key.id,recipe);
        const auto individual=nativePath(root.filePath("sharpened-individual.jpg"));
        check(exportPhotoJpeg(assets,recipe,*source.source,individual,{99,0})==JpegExportResult::Published,"Sharpened JPEG export failed.");
        const auto destination=root.filePath("sharpen-batch");
        check(QDir().mkpath(destination),"Cannot create sharpening batch destination.");
        const auto plan=planBatchExport(*library,{photo},nativePath(destination),{99,0},BatchExportNaming::SourceBasename,BatchExportCollision::Skip);
        const auto batch=executeBatchExport(plan);
        check(batch.size()==1 && batch[0].status==BatchExportStatus::Exported
            && readFixture(displayPath(individual))==readFixture(displayPath(batch[0].destination)),"Sharpened individual and batch exports differ.");

        MainWindow window;
        window.resize(1450,1080); window.show();
        checkSuccess(window.openCatalog(displayPath(catalog)),"Cannot open sharpening fixture catalog.");
        auto* loader=dynamic_cast<PhotoPreviewLoader*>(window.findChild<QObject*>("photoPreviewLoader"));
        auto* view=dynamic_cast<PhotoPreviewView*>(window.findChild<QLabel*>("photoPreview"));
        auto* amount=window.findChild<QSlider*>("sharpenAmountSlider");
        auto* radius=window.findChild<QDoubleSpinBox*>("sharpenRadiusInput");
        auto* threshold=window.findChild<QDoubleSpinBox*>("sharpenThresholdInput");
        auto* reset=window.findChild<QPushButton*>("resetSharpening");
        auto* exportButton=window.findChild<QPushButton*>("exportJpeg");
        check(loader && view && amount && radius && threshold && reset && exportButton,"Sharpening controls missing.");
        waitFor([&]{return exportButton->isEnabled();},"Initial sharpened UI not authoritative.");
        const auto loads=loader->sourceLoadCount();
        check(amount->value()==140 && radius->value()==1.7 && threshold->value()==0.003,"Sharpening controls did not reopen exact values.");
        const auto committed=library->variant(variant.key.id).recipe;
        amount->setSliderDown(true);
        const auto original=view->workingPreview();
        QElapsedTimer timer; timer.start();
        amount->setValue(180);
        waitFor([&]{return !loader->loading() && view->workingPreview()!=original;},"Sharpening draft not delivered.");
        view->repaint();
        std::cout<<"Sharpening fixture draft paint ms="<<timer.nsecsElapsed()/1e6<<'\n';
        check(!exportButton->isEnabled() && !view->canInspect() && library->variant(variant.key.id).recipe==committed,
            "Sharpening draft changed committed state or authorized export.");
        timer.restart(); amount->setSliderDown(false);
        waitFor([&]{return exportButton->isEnabled() && library->variant(variant.key.id).recipe.sharpening.amount()==180;},"Sharpening commit not authoritative.");
        view->repaint(); std::cout<<"Sharpening fixture commit paint ms="<<timer.nsecsElapsed()/1e6<<'\n';
        timer.restart(); view->setNativeZoom(true);
        waitFor([&]{return view->inspectionReady();},"Sharpened native inspection not ready.");
        view->repaint(); std::cout<<"Sharpening fixture inspection paint ms="<<timer.nsecsElapsed()/1e6<<'\n';
        reset->click();
        waitFor([&]{return exportButton->isEnabled() && library->variant(variant.key.id).recipe.sharpening==Sharpening {};},"Sharpening reset failed.");
        check(library->variant(variant.key.id).recipe.crop==recipe.crop && loader->sourceLoadCount()==loads,
            "Sharpening reset altered geometry or reloaded the source.");
        check(Sha256FileHasher{}.hashFile(path)==digest,"Sharpening modified original source.");
    }

    void checkComparisonView()
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        PhotoPreviewView view(nullptr);
        view.resize(640, 400);
        view.show();
        PhotoPreviewResult source;
        source.raster = QImage(457, 301, QImage::Format_RGB32);
        for (int y = 0; y < source.raster.height(); ++y)
            for (int x = 0; x < source.raster.width(); ++x)
                source.raster.setPixel(x, y, qRgb((23*x+y)%256, (3*x+41*y)%256, (x+7*y)%256));
        source.source.emplace(SourceRevision { AssetId::generate(), hashBytes("comparison", 10),
            PhotoFileType::Jpeg, source.interpretation });
        source.embeddedProfile = std::make_shared<imaging::ProfileInput>();
        source.decodedAtNativeSize = true;
        source.recipe.exposure = ExposureAdjustment(5);
        source.recipe.highlightsShadows = HighlightsShadows(22, -35);
        source.recipe.saturationVibrance = SaturationVibrance(31, -21);
        source.recipe.sharpening = Sharpening(125, 17, 3);
        source.recipe.crop = Crop::forSource({ 11, 19, 438, 280 }, 457, 301,
            source.source->asset, source.source->contentHash, source.interpretation);
        source.recipe.straightening = StraighteningAngle(370);
        source.recipe.rotation = UserRotation::Clockwise90;
        const auto render = [&](const EditRecipe& recipe) {
            return renderManagedPhoto(source.raster, {}, nullptr, recipe, 1024, true,
                imaging::OutputTransformVersion::IccV1);
        };
        auto after = render(source.recipe);
        source.image = after.image;
        source.canonical = after.canonical;
        source.source->inputProfile = after.input;
        const auto committed = source.recipe;
        EditRecipe neutral;
        neutral.crop = source.recipe.crop;
        neutral.straightening = source.recipe.straightening;
        neutral.rotation = source.recipe.rotation;
        auto before = render(neutral);
        view.showPreview(source);
        check(view.beginComparison(source), "Comparison refused committed source.");
        waitFor([&] { return !view.comparisonBeforeImage().isNull(); }, "Before did not complete.");
        check(view.comparisonBeforeImage() == before.image, "Before differs from independent neutral render.");
        check(view.image() == after.image && source.recipe == committed, "Comparison changed After or saved recipe.");
        view.setNativeZoom(true);
        waitFor([&] { return view.inspectionReady(); }, "Comparison native panes did not complete.");
        check(view.inspectionCoverage() == 1, "Comparison native coverage incomplete.");
        const auto capture = view.grab().toImage();
        const auto dpr = view.devicePixelRatioF();
        const auto rect = QRectF(view.contentsRect());
        const int left = qCeil(rect.left()*dpr), right = qFloor(rect.right()*dpr);
        const int top = qCeil(rect.top()*dpr) + qCeil((view.fontMetrics().height()+8)*dpr);
        const int bottom = qFloor(rect.bottom()*dpr);
        const int width = (right-left-qCeil(8*dpr))/2;
        const auto origin = [](int first, int last, int size) {
            return size <= last-first ? qFloor((first+last-size)/2.0)
                                      : qRound((first+last-size)/2.0);
        };
        for (bool original : {true, false}) {
            const auto& expected = original ? before.image : after.image;
            const int start = original ? left : right-width;
            const QPoint placed(origin(start,start+width,expected.width()), origin(top,bottom,expected.height()));
            const auto sample = QRect(placed, expected.size()).intersected(QRect(start,top,width,bottom-top)).adjusted(3,3,-3,-3);
            check(!sample.isEmpty(), "No native comparison sample region.");
            for (int y = sample.top(); y <= sample.bottom(); y += 9)
                for (int x = sample.left(); x <= sample.right(); x += 11)
                    if (capture.pixelColor(x,y) != expected.pixelColor(x-placed.x(),y-placed.y())) {
                        std::cerr << "DPR " << dpr << " before " << original << " sample " << x << ',' << y
                                  << " origin " << placed.x() << ',' << placed.y() << " expected "
                                  << expected.pixelColor(x-placed.x(),y-placed.y()).name().toStdString()
                                  << " actual " << capture.pixelColor(x,y).name().toStdString() << '\n';
                        check(false, "Comparison paint differs from native reference.");
                    }
        }
        view.endComparison();
        check(!view.comparing() && view.nativeZoom() && view.image() == after.image,
            "Comparison exit changed viewing state or After pixels.");
        view.showPreview(source);
        check(view.beginComparison(source), "Comparison restart failed.");
        view.endComparison();
        QApplication::processEvents();
        check(view.comparisonBeforeImage().isNull(), "Obsolete Before survived comparison exit.");
        source.recipe = neutral;
        source.image = before.image;
        source.canonical = before.canonical;
        view.showPreview(source);
        check(view.beginComparison(source) && view.comparisonBeforeImage() == view.image(),
            "Identity comparison did not share the committed pixels.");
        view.endComparison();
        source.proxy = RawSourceMode::Embedded;
        view.showPreview(source);
        check(!view.beginComparison(source), "Temporary proxy was admitted to comparison.");
        source.proxy.reset();
        source.recipe = EditRecipe {};
        source.recipe.version = RecipeVersion::Legacy;
        source.recipe.exposure = ExposureAdjustment(4);
        source.embeddedProfile.reset();
        source.source->inputProfile.reset();
        source.decodedAtNativeSize = false;
        source.image = renderPhoto(source.raster, false, source.recipe);
        source.canonical.reset();
        view.showPreview(source);
        check(view.beginComparison(source) && !view.canInspect(), "Scaled historical comparison availability changed.");
        waitFor([&] { return !view.comparisonBeforeImage().isNull(); }, "Historical Before did not complete.");
        EditRecipe legacy;
        legacy.version = RecipeVersion::Legacy;
        check(view.comparisonBeforeImage() == renderPhoto(source.raster, false, legacy),
            "Historical Before changed the encoded replay semantics.");
    }

    void checkNavigationView()
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        PhotoPreviewView view(nullptr);
        view.resize(253, 157);
        view.show();
        QApplication::processEvents();
        PhotoPreviewResult source;
        source.raster = QImage(1001, 631, QImage::Format_RGB32);
        for (int y = 0; y < source.raster.height(); ++y)
            for (int x = 0; x < source.raster.width(); ++x)
                source.raster.setPixel(x, y, qRgb((23 * x + y) % 256,
                    (3 * x + 41 * y) % 256, (x + 7 * y) % 256));
        source.source.emplace(SourceRevision { AssetId::generate(), hashBytes("navigation", 10),
            PhotoFileType::Jpeg, source.interpretation });
        source.embeddedProfile = std::make_shared<imaging::ProfileInput>();
        source.decodedAtNativeSize = true;
        const auto renderFull = [&](const EditRecipe& recipe) {
            return renderManagedPhoto(source.raster, {}, nullptr, recipe, 0, true,
                imaging::OutputTransformVersion::IccV1);
        };
        auto reference = renderFull(source.recipe);
        source.image = reference.image.scaled(331, 331, Qt::KeepAspectRatio);
        source.canonical = reference.canonical;
        view.showPreview(source);
        const auto dpr = view.devicePixelRatioF();
        const auto devicePane = [&] {
            const QRectF pane = view.contentsRect();
            const QPoint top(qCeil(pane.left() * dpr), qCeil(pane.top() * dpr));
            const QPoint end(qFloor(pane.right() * dpr), qFloor(pane.bottom() * dpr));
            return QRect(top, QSize(end.x() - top.x(), end.y() - top.y()));
        };
        int comparison = 0;
        const auto compare = [&](const QImage& expected, bool topLeft, QPoint delta = {}) {
            ++comparison;
            waitFor([&] { return view.inspectionReady(); }, "Native inspection did not become ready.");
            const auto capture = view.grab().toImage();
            const auto pane = devicePane();
            const QPoint centred(topLeft && expected.width() > pane.width() ? pane.x()
                    : pane.x() + (expected.width() > pane.width()
                        ? static_cast<int>(std::round((pane.width() - expected.width()) / 2.0))
                        : qFloor((pane.width() - expected.width()) / 2.0)),
                topLeft && expected.height() > pane.height() ? pane.y()
                    : pane.y() + (expected.height() > pane.height()
                        ? static_cast<int>(std::round((pane.height() - expected.height()) / 2.0))
                        : qFloor((pane.height() - expected.height()) / 2.0)));
            const auto placed = centred + delta;
            const auto sampled = QRect(placed, expected.size()).intersected(pane)
                                     .adjusted(3, 3, -3, -3);
            check(!sampled.isEmpty(), "No shared pixel area for native reference.");
            for (int y = sampled.top(); y <= sampled.bottom(); y += 7)
                for (int x = sampled.left(); x <= sampled.right(); x += 9)
                    if (capture.pixelColor(x, y) != expected.pixelColor(x - placed.x(), y - placed.y())) {
                        std::cerr << "Native reference " << comparison << ", DPR " << dpr
                                  << ", physical position " << x << "," << y << ", expected image origin "
                                  << placed.x() << "," << placed.y() << '\n';
                        for (int dy = -2; dy <= 2; ++dy)
                            for (int dx = -2; dx <= 2; ++dx)
                                if (capture.pixelColor(x, y) == expected.pixelColor(
                                        x - placed.x() + dx, y - placed.y() + dy))
                                    std::cerr << "Nearby source match " << dx << "," << dy << '\n';
                        check(false, "Rendered 100% pixels differ from the reference at this display scale.");
                    }
        };
        view.setNativeZoom(true);
        compare(reference.image, false);
        const auto at = view.contentsRect().center();
        sendPreviewMouse(view, QEvent::MouseButtonPress, at, Qt::MiddleButton);
        sendPreviewMouse(view, QEvent::MouseButtonRelease, at + QPoint(28, 12), Qt::MiddleButton);
        compare(reference.image, false, QPoint(qRound(28 * dpr), qRound(12 * dpr)));
        sendPreviewMouse(view, QEvent::MouseButtonPress, at, Qt::MiddleButton);
        sendPreviewMouse(view, QEvent::MouseMove, at + QPoint(3000, 3000), Qt::MiddleButton);
        sendPreviewMouse(view, QEvent::MouseButtonRelease, at + QPoint(3000, 3000), Qt::MiddleButton);
        compare(reference.image, true);
        view.resize(231, 191);
        sendPreviewMouse(view, QEvent::MouseButtonPress, at, Qt::MiddleButton);
        sendPreviewMouse(view, QEvent::MouseButtonRelease, at + QPoint(3000, 3000), Qt::MiddleButton);
        compare(reference.image, true);

        class NavigationMonitor final : public MonitorProfileProvider {
        public:
            imaging::ProfileInput profile(const QScreen&) const override
            {
                return { true, imaging::workingRommProfile() };
            }
        };
        view.setMonitorProfileProvider(std::make_unique<NavigationMonitor>());
        const auto monitor = imaging::monitorColorConversion({ true, imaging::workingRommProfile() });
        compare(transformDisplay(*reference.canonical, monitor.transform), true);
        view.setMonitorProfileProvider(nullptr);
        auto tonal = source;
        tonal.recipe.exposure = ExposureAdjustment { -3 };
        const auto toned = renderFull(tonal.recipe);
        tonal.image = toned.image.scaled(331, 331, Qt::KeepAspectRatio);
        tonal.canonical = toned.canonical;
        view.showPreview(tonal);
        check(view.nativeZoom(), "A same-geometry edit lost zoom.");
        compare(toned.image, true);
        const auto regionCount = view.inspectionRenderCount();
        view.setNativeZoom(false);
        view.setNativeZoom(true);
        compare(toned.image, true);
        check(view.inspectionRenderCount() == regionCount,
            "Returning to a cached inspection region rendered it again.");

        view.showCrop(source.raster.size(), { 0, 0, 1001, 631 });
        check(!view.nativeZoom(), "Crop mode did not enter Fit.");
        view.setNativeZoom(true);
        const auto edge = view.contentsRect().center();
        sendPreviewMouse(view, QEvent::MouseButtonPress, edge, Qt::MiddleButton);
        sendPreviewMouse(view, QEvent::MouseMove, edge + QPoint(3000, 3000), Qt::MiddleButton);
        sendPreviewMouse(view, QEvent::MouseButtonRelease, edge + QPoint(3000, 3000), Qt::MiddleButton);
        waitFor([&] { return view.inspectionReady(); }, "Panned crop did not become ready.");
        const auto deviceOrigin = QPointF(devicePane().topLeft()) / dpr;
        const auto atEdge = [=](int x, int y) { return deviceOrigin + QPointF(x, y) / dpr; };
        sendPreviewMouse(view, QEvent::MouseButtonPress, atEdge(35, 29), Qt::LeftButton);
        sendPreviewMouse(view, QEvent::MouseButtonRelease, atEdge(91, 103), Qt::LeftButton);
        check(view.draftCrop() == CropEdges { 35, 29, 91, 103 }, "Panned crop creation missed exact pixel edges.");
        sendPreviewMouse(view, QEvent::MouseButtonPress, atEdge(91, 103), Qt::LeftButton);
        sendPreviewMouse(view, QEvent::MouseButtonRelease, atEdge(95, 108), Qt::LeftButton);
        check(view.draftCrop() == CropEdges { 35, 29, 95, 108 }, "Panned crop resize missed exact pixel edges.");
        view.clearCrop();
        check(!view.nativeZoom(), "Ending a crop draft did not return to Fit.");

        auto rotatedSource = source;
        rotatedSource.recipe.crop = Crop::forSource({ 90, 80, 900, 580 }, 1001, 631,
            source.source->asset, source.source->contentHash, source.interpretation);
        rotatedSource.recipe.rotation = UserRotation::Clockwise90;
        const auto rotatedRender = renderFull(rotatedSource.recipe);
        rotatedSource.image = rotatedRender.image.scaled(331, 331, Qt::KeepAspectRatio);
        rotatedSource.canonical = rotatedRender.canonical;
        QImage rotatedExpected(500, 810, QImage::Format_RGB888);
        for (int y = 0; y < 500; ++y)
            for (int x = 0; x < 810; ++x)
                rotatedExpected.setPixel(499 - y, x, reference.image.pixel(90 + x, 80 + y));
        view.showPreview(rotatedSource);
        view.setNativeZoom(true);
        compare(rotatedExpected, false);
        const auto pivot = view.contentsRect().center();
        sendPreviewMouse(view, QEvent::MouseButtonPress, pivot, Qt::MiddleButton);
        sendPreviewMouse(view, QEvent::MouseButtonRelease, pivot + QPoint(3000, 3000), Qt::MiddleButton);
        compare(rotatedExpected, true);

        auto rotatedDraft = source;
        rotatedDraft.recipe.rotation = UserRotation::Clockwise90;
        const auto fullRotated = renderFull(rotatedDraft.recipe);
        rotatedDraft.image = fullRotated.image.scaled(331, 331, Qt::KeepAspectRatio);
        rotatedDraft.canonical = fullRotated.canonical;
        view.showPreview(rotatedDraft);
        view.showCrop({ 631, 1001 }, { 0, 0, 631, 1001 });
        view.setNativeZoom(true);
        sendPreviewMouse(view, QEvent::MouseButtonPress, pivot, Qt::MiddleButton);
        sendPreviewMouse(view, QEvent::MouseButtonRelease, pivot + QPoint(3000, 3000), Qt::MiddleButton);
        waitFor([&] { return view.inspectionReady(); }, "Rotated crop native inspection did not settle.");
        sendPreviewMouse(view, QEvent::MouseButtonPress, atEdge(35, 29), Qt::LeftButton);
        sendPreviewMouse(view, QEvent::MouseButtonRelease, atEdge(91, 103), Qt::LeftButton);
        check(view.draftCrop() == CropEdges { 35, 29, 91, 103 },
            "Mouse crop on a rotated panned image missed displayed pixel edges.");
        view.clearCrop();

        auto straightened = source;
        straightened.recipe.straightening = StraighteningAngle(1234);
        straightened.recipe.rotation = UserRotation::Clockwise90;
        const auto straightenedReference = renderFull(straightened.recipe);
        straightened.image = straightenedReference.image.scaled(331,331,Qt::KeepAspectRatio);
        straightened.canonical = straightenedReference.canonical;
        view.showPreview(straightened);
        view.setNativeZoom(true);
        compare(straightenedReference.image,false);
        sendPreviewMouse(view,QEvent::MouseButtonPress,pivot,Qt::MiddleButton);
        sendPreviewMouse(view,QEvent::MouseButtonRelease,pivot+QPoint(3000,3000),Qt::MiddleButton);
        compare(straightenedReference.image,true);
        view.setNativeZoom(false);

        source.recipe.crop = Crop::forSource({ 90, 80, 122, 101 }, 1001, 631,
            source.source->asset, source.source->contentHash, source.interpretation);
        const auto smallPreview = renderFull(source.recipe);
        source.image = smallPreview.image;
        source.canonical = smallPreview.canonical;
        view.showPreview(source);
        const auto fit = view.grab().toImage();
        view.setNativeZoom(true);
        compare(smallPreview.image, false);
        const auto native = view.grab().toImage();
        const auto centre = devicePane().center();
        check(native.pixelColor(centre) == fit.pixelColor(centre)
                || native.pixelColor(centre + QPoint(1, 1)) == fit.pixelColor(centre),
            "Fit enlarged a composition smaller than the preview pane.");
        view.showPreview(tonal);
        view.setNativeZoom(true);
        view.repaint();
        source.proxy = RawSourceMode::Companion;
        view.showPreview(source);
        view.setNativeZoom(true);
        QApplication::processEvents();
        check(!view.canInspect() && !view.nativeZoom(), "A temporary proxy enabled 100%.");
    }

    void measureNavigation(const QString& path, const QString& screenshots, bool comparison = false)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        QTemporaryDir fixture;
        check(fixture.isValid(), "Could not make the navigation study catalog.");
        const auto catalog = fixture.filePath(QStringLiteral("Navigation study.db"));
        auto library = LibrarySession::create(nativePath(catalog));
        const auto original = Sha256FileHasher {}.hashFile(nativePath(path));
        const auto imported = library->importPlan(library->previewImport({ nativePath(path) }));
        const auto photo = imported.imported.at(0).result.photoId;
        const auto variant = library->variantsForPhoto(photo).front();
        auto edited = variant.recipe;
        edited.exposure = ExposureAdjustment { 4 };
        edited.whiteBalance = RenderedRgbGains { 1030, 1000, 940 };
        library->setVariantRecipe(variant.key.id, edited);
        PhotoPreviewView view(nullptr);
        view.resize(902, 562);
        view.show();
        std::optional<PhotoPreviewResult> prepared;
        PhotoPreviewLoader loader([&](PhotoPreviewResult result) {
            if (result.complete) {
                view.showPreview(result);
                prepared = std::move(result);
            }
        }, nullptr);
        QElapsedTimer timer;
        timer.start();
        loader.request(library->assetsForPhoto(photo), library->variant(variant.key.id));
        waitFor([&] { return prepared.has_value(); }, "The study source did not finish.", 90000);
        const auto initialMs = timer.nsecsElapsed() / 1e6;
        if (!view.canInspect()) {
            std::cout << "100% unavailable after " << initialMs << " ms, RAW status "
                      << (prepared->rawStatus ? static_cast<int>(*prepared->rawStatus) : -1)
                      << ", peak " << peakWorkingSetMiB() << " MiB\n";
            return;
        }
        const auto initialPeak = peakWorkingSetMiB();
        const auto retained = view.workingPreview();
        if (comparison) {
            timer.restart();
            check(view.beginComparison(*prepared), "Study comparison could not start.");
            view.repaint();
            const auto entry = timer.nsecsElapsed() / 1e6;
            waitFor([&] { return !view.comparisonBeforeImage().isNull(); }, "Study Before did not complete.", 90000);
            view.repaint();
            std::cout << "Comparison entry " << entry << " ms, complete Fit paint "
                      << timer.nsecsElapsed()/1e6 << " ms\n";
            if (!screenshots.isEmpty())
                check(view.grab().save(QDir(screenshots).filePath("comparison-fit.png")), "Could not save comparison Fit.");
        }
        timer.restart();
        view.setNativeZoom(true);
        waitFor([&] { return view.inspectionReady(); }, "The study 100% view did not become ready.", 15000);
        view.repaint();
        const auto transitionMs = timer.nsecsElapsed() / 1e6;
        if (comparison && !screenshots.isEmpty())
            check(view.grab().save(QDir(screenshots).filePath("comparison-100.png")), "Could not save comparison 100%.");
        const auto point = view.contentsRect().center();
        const auto startRenders = view.inspectionRenderCount();
        sendPreviewMouse(view, QEvent::MouseButtonPress, point, Qt::MiddleButton);
        std::vector<double> paintMs;
        int ready = 0;
        double coverage = 0;
        double leastCoverage = 1;
        constexpr int steps = 120;
        timer.restart();
        for (int step = 1; step <= steps; ++step) {
            const auto started = timer.nsecsElapsed();
            const auto dx = step < steps / 2 ? step * 12 : (steps - step) * 12;
            sendPreviewMouse(view, QEvent::MouseMove, point + QPoint(dx, dx / 2), Qt::MiddleButton);
            view.repaint();
            paintMs.push_back((timer.nsecsElapsed() - started) / 1e6);
            ready += view.inspectionReady();
            const auto covered = view.inspectionCoverage();
            coverage += covered;
            leastCoverage = std::min(leastCoverage, covered);
            QApplication::processEvents();
            QThread::msleep(8);
        }
        sendPreviewMouse(view, QEvent::MouseButtonRelease, point, Qt::MiddleButton);
        waitFor([&] { return view.inspectionReady(); }, "Pan did not settle.", 15000);
        const auto duration = timer.nsecsElapsed() / 1e6;
        std::sort(paintMs.begin(), paintMs.end());
        check(view.workingPreview() == retained
                && library->variant(variant.key.id).recipe == edited
                && Sha256FileHasher {}.hashFile(nativePath(path)) == original,
            "Navigation changed the saved render, recipe, or original.");
        auto size = prepared->fullRasterSize();
        std::cout << size.width() << "x" << size.height() << ", fit prep " << initialMs
                  << " ms, first 100% " << transitionMs << " ms, pan wall " << duration
                  << " ms, paint median/p95 " << paintMs[59] << "/" << paintMs[113]
                  << " ms, ready " << ready << "/" << steps << ", pan region jobs "
                  << view.inspectionRenderCount() - startRenders
                  << ", mean/min native coverage " << coverage * 100 / steps << "/" << leastCoverage * 100
                  << "%"
                  << ", loader requests initial/navigation 1/0, peak "
                  << initialPeak << "/" << peakWorkingSetMiB() << " MiB\n";
        if (screenshots.isEmpty() || comparison)
            return;
        view.hide();
        MainWindow window;
        window.resize(1300, 1100);
        window.show();
        checkSuccess(window.openCatalog(catalog), "Opening the navigation study");
        auto* preview = dynamic_cast<PhotoPreviewView*>(window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        auto* zoom = window.findChild<QPushButton*>(QStringLiteral("previewNative"));
        auto* crop = window.findChild<QPushButton*>(QStringLiteral("beginCrop"));
        waitFor([&] { return zoom->isEnabled(); }, "Screenshot source was not ready.", 90000);
        zoom->click();
        waitFor([&] { return preview->inspectionReady(); }, "Screenshot 100% was not ready.");
        check(window.grab().save(QDir(screenshots).filePath(QStringLiteral("navigation-100.png"))),
            "Could not save navigator screenshot.");
        crop->click();
        zoom->click();
        waitFor([&] { return preview->inspectionReady(); }, "Screenshot crop 100% was not ready.");
        const auto area = preview->contentsRect();
        const auto middle = area.center();
        sendPreviewMouse(*preview, QEvent::MouseButtonPress, middle, Qt::MiddleButton);
        sendPreviewMouse(*preview, QEvent::MouseButtonRelease, middle + QPoint(140, 63), Qt::MiddleButton);
        waitFor([&] { return preview->inspectionReady(); }, "Screenshot pan was not ready.");
        const auto inset = QPoint(area.width() / 5, area.height() / 5);
        sendPreviewMouse(*preview, QEvent::MouseButtonPress, middle - inset, Qt::LeftButton);
        sendPreviewMouse(*preview, QEvent::MouseButtonRelease, middle + inset, Qt::LeftButton);
        check(window.grab().save(QDir(screenshots).filePath(QStringLiteral("navigation-crop.png"))),
            "Could not save crop navigator screenshot.");
    }

    void measureRotation(const QString& path, const QString& screenshots)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        QTemporaryDir fixture;
        check(fixture.isValid(), "Could not create rotation study catalog.");
        const auto catalog = fixture.filePath(QStringLiteral("Rotation study.db"));
        auto library = LibrarySession::create(nativePath(catalog));
        const auto digest = Sha256FileHasher {}.hashFile(nativePath(path));
        const auto photo = library->importPlan(library->previewImport({ nativePath(path) }))
            .imported.at(0).result.photoId;
        const auto id = library->variantsForPhoto(photo).front().key.id;
        auto recipe = library->variant(id).recipe;
        recipe.exposure = ExposureAdjustment { 4 };
        recipe.whiteBalance = RenderedRgbGains { 1030, 1000, 940 };
        recipe.masterCurve = MasterToneCurve::fromText("0,0;0.5,0.4;1,1");
        library->setVariantRecipe(id, recipe);
        MainWindow window;
        window.resize(screenshots.isEmpty() ? QSize(1230, 900) : QSize(1450, 1080));
        window.show();
        QElapsedTimer timer;
        timer.start();
        checkSuccess(window.openCatalog(catalog), "Could not open rotation study catalog.");
        auto* view = dynamic_cast<PhotoPreviewView*>(window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        auto* loader = dynamic_cast<PhotoPreviewLoader*>(window.findChild<QObject*>(QStringLiteral("photoPreviewLoader")));
        auto* right = window.findChild<QPushButton*>(QStringLiteral("rotateRight"));
        auto* exportButton = window.findChild<QPushButton*>(QStringLiteral("exportJpeg"));
        auto* histogram = dynamic_cast<PhotoHistogramView*>(window.findChild<QWidget*>(QStringLiteral("photoHistogram")));
        check(view && loader && right && exportButton && histogram, "Rotation study controls are missing.");
        waitFor([&] { return !loader->loading() && !view->image().isNull() && right->isEnabled(); },
            "Rotation study preview did not become authoritative.", 90000);
        const auto initialMs = timer.nsecsElapsed() / 1e6;
        const auto peak = peakWorkingSetMiB();
        const auto sourceLoads = loader->sourceLoadCount();
        const auto pixels = histogram->histogram().totalPixels;
        const auto size = view->image().size();
        timer.restart();
        right->click();
        waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe.rotation
                    == UserRotation::Clockwise90; }, "Rotation study did not finish.", 90000);
        view->repaint();
        const auto rotationMs = timer.nsecsElapsed() / 1e6;
        check(loader->sourceLoadCount() == sourceLoads && histogram->histogram().totalPixels == pixels
                && view->image().size() == size.transposed() && !view->nativeZoom(),
            "Rotation study requested source reload or changed composition membership.");
        std::cout << "Rotation study of " << path.toStdString() << ": initial " << initialMs
                  << " ms, rotation " << rotationMs << " ms, source loads initial/rotation "
                  << sourceLoads << "/" << loader->sourceLoadCount() - sourceLoads
                  << ", process peak " << peak << "/" << peakWorkingSetMiB() << " MiB\n";
        if (!screenshots.isEmpty()) {
            auto* begin = window.findChild<QPushButton*>(QStringLiteral("beginCrop"));
            auto* apply = window.findChild<QPushButton*>(QStringLiteral("applyCrop"));
            begin->click();
            waitFor([&] { return apply->isEnabled(); }, "Rotation study crop editor was unavailable.");
            const auto full = view->cropReferenceSize();
            view->setDraftCrop({ full.width() / 8, full.height() / 8,
                full.width() * 7 / 8, full.height() * 3 / 4 });
            QApplication::processEvents();
            check(window.grab().save(QDir(screenshots).filePath(QStringLiteral("rotated-crop-editing.png"))),
                "Could not save rotated crop editor screenshot.");
            apply->click();
            waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe.crop; },
                "Rotation study crop did not become authoritative.", 90000);
            check(window.grab().save(QDir(screenshots).filePath(QStringLiteral("rotated-crop-applied.png"))),
                "Could not save rotated crop screenshot.");
        }
        check(Sha256FileHasher {}.hashFile(nativePath(path)) == digest, "Rotation changed the original source bytes.");
        window.closeCatalog();
    }

    void measureStraightening(const QString& path, const QString& outputDirectory)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        using namespace afterimage::imaging;
        QTemporaryDir fixture;
        check(fixture.isValid(), "Could not create straightening study catalog.");
        const auto catalog = fixture.filePath(QStringLiteral("Straightening study.db"));
        auto library = LibrarySession::create(nativePath(catalog));
        const auto digest = Sha256FileHasher {}.hashFile(nativePath(path));
        const auto photo = library->importPlan(library->previewImport({ nativePath(path) }))
                               .imported.at(0)
                               .result.photoId;
        const auto id = library->variantsForPhoto(photo).front().key.id;
        auto recipe = library->variant(id).recipe;
        recipe.exposure = ExposureAdjustment(4);
        recipe.whiteBalance = RenderedRgbGains(1030, 1000, 940);
        recipe.masterCurve = MasterToneCurve::fromText("0,0;0.5,0.4;1,1");
        library->setVariantRecipe(id, recipe);
        {
            MainWindow window;
            window.resize(1450, 1080);
            window.show();
            QElapsedTimer timer;
            timer.start();
            checkSuccess(window.openCatalog(catalog), "Could not open straightening study");
            auto* loader = dynamic_cast<PhotoPreviewLoader*>(
                window.findChild<QObject*>(QStringLiteral("photoPreviewLoader")));
            auto* view = dynamic_cast<PhotoPreviewView*>(
                window.findChild<QLabel*>(QStringLiteral("photoPreview")));
            auto* begin = window.findChild<QPushButton*>(QStringLiteral("beginStraightening"));
            auto* apply = window.findChild<QPushButton*>(QStringLiteral("applyStraightening"));
            auto* slider = window.findChild<QSlider*>(QStringLiteral("straighteningSlider"));
            auto* exportButton = window.findChild<QPushButton*>(QStringLiteral("exportJpeg"));
            check(loader && view && begin && apply && slider && exportButton,
                "Straightening study controls missing.");
            waitFor([&] { return !loader->loading() && exportButton->isEnabled(); },
                "Straightening study preview unavailable.", 90000);
            const auto initialMs = timer.nsecsElapsed() / 1e6;
            const auto initialPeak = peakWorkingSetMiB();
            const auto loads = loader->sourceLoadCount();
            timer.restart();
            begin->click();
            waitFor([&] { return apply->isEnabled(); }, "Straightening preparation did not finish.",
                90000);
            const auto prepareMs = timer.nsecsElapsed() / 1e6;
            std::vector<double> draftTimes;
            for (int angle : { -100, -200, 300, 400, 500, 600, 700, 800, 900, 1000, 1100, 1234 }) {
                timer.restart();
                slider->setValue(angle);
                waitFor([&] { return apply->isEnabled(); },
                    "Straightening draft update did not finish.", 90000);
                view->repaint();
                draftTimes.push_back(timer.nsecsElapsed() / 1e6);
            }
            check(!exportButton->isEnabled() && !view->canInspect()
                    && library->variant(id).recipe == recipe,
                "Draft study exposed authoritative state.");
            const auto draftPeak = peakWorkingSetMiB();
            check(window.grab().save(
                      QDir(outputDirectory).filePath(QStringLiteral("straightening-draft.png"))),
                "Draft screenshot failed.");
            timer.restart();
            apply->click();
            waitFor(
                [&] {
                    return exportButton->isEnabled()
                        && library->variant(id).recipe.straightening == StraighteningAngle(1234);
                },
                "Straightening commit did not finish.", 90000);
            view->repaint();
            const auto committedMs = timer.nsecsElapsed() / 1e6;
            check(
                loader->sourceLoadCount() == loads, "Straightening reloaded the admitted source.");
            std::sort(draftTimes.begin(), draftTimes.end());
            std::cout << "initial " << initialMs << " ms, draft preparation " << prepareMs
                      << " ms, draft updates n=" << draftTimes.size() << " median/p95 "
                      << draftTimes[6] << "/" << draftTimes.back() << " ms, committed "
                      << committedMs << " ms, source loads initial/straighten " << loads << "/"
                      << loader->sourceLoadCount() - loads << ", peak initial/draft/commit "
                      << initialPeak << "/" << draftPeak << "/" << peakWorkingSetMiB() << " MiB\n";
            check(window.grab().save(
                      QDir(outputDirectory).filePath(QStringLiteral("straightening-applied.png"))),
                "Applied screenshot failed.");
            window.closeCatalog();
        }
        // The three candidates share identical source geometry, pointwise edits, and output
        // transform.
        auto decoded
            = readPhotoForExport(library->assetsForPhoto(photo), library->variant(id).recipe);
        check(decoded.source && decoded.hasManagedRgb(),
            "Straightening comparison source unavailable.");
        const auto full = decoded.fullRasterSize();
        auto detail = decoded;
        const int detailWidth = std::min(640, full.width()),
                  detailHeight = std::min(480, full.height());
        const int detailLeft = (full.width() - detailWidth) / 2,
                  detailTop = (full.height() - detailHeight) / 2;
        detail.recipe.crop = Crop::forSource(
            { detailLeft, detailTop, detailLeft + detailWidth, detailTop + detailHeight },
            full.width(), full.height(), decoded.source->asset, decoded.source->contentHash,
            decoded.interpretation);
        if (decoded.rawRaster) {
            // A native-size JPEG of the same photographic scene allows the
            // encoded-source path to be qualified with reproducible real detail.
            check(exportPhotoJpeg(library->assetsForPhoto(photo), {}, *decoded.source,
                      nativePath(QDir(outputDirectory).filePath(QStringLiteral("photograph.jpg"))),
                      { 99, 0 }, decoded.rawRaster)
                    == JpegExportResult::Published,
                "Could not generate the photographic JPEG qualification input.");
        }
        const std::array<StraighteningKernel, 3> kernels { StraighteningKernel::Bilinear,
            StraighteningKernel::CatmullRom, StraighteningKernel::MitchellNetravali };
        const std::array<QString, 3> names { QStringLiteral("bilinear"),
            QStringLiteral("catmull-rom"), QStringLiteral("mitchell-netravali") };
        PhotoPreviewResult synthetic;
        auto target = std::make_shared<RawLinearImage>();
        target->width = 512;
        target->height = 384;
        target->balance = RawCameraBalance::AsShot;
        for (int y = 0; y < target->height; ++y)
            for (int x = 0; x < target->width; ++x) {
                LinearRgb pixel {};
                if (y < 192 && x < 256) {
                    const auto v = x > y + 25 ? 0.8f : 0.05f;
                    pixel = { v, v, v };
                }
                else if (y < 192) {
                    const auto v = (x + y / 2) % 5 < 2 ? 0.8f : 0.05f;
                    pixel = { v, v, v };
                }
                else if (x < 256) {
                    pixel = x > (y - 192) + 30 ? LinearRgb { 0.95f, 0.02f, 0.1f }
                                               : LinearRgb { 0.02f, 0.8f, 0.95f };
                }
                else {
                    const float ramp = (x - 256) / 255.0f;
                    pixel = { ramp * 1.3f - 0.1f, 0.2f + ramp * 0.6f, 0.8f - ramp * 0.7f };
                }
                target->pixels.push_back(pixel);
            }
        synthetic.rawRaster = std::move(target);
        synthetic.recipe.straightening = StraighteningAngle(1234);
        QSize compared;
        for (std::size_t k = 0; k < kernels.size(); ++k) {
            QElapsedTimer timer;
            timer.start();
            qint64 interpolation = 0;
            const auto image = qualifyStraighteningImage(decoded, 1024, kernels[k], &interpolation);
            const auto renderMs = timer.nsecsElapsed() / 1e6;
            check(!image.isNull() && (k == 0 || image.size() == compared),
                "Candidate geometry differs.");
            compared = image.size();
            check(image.save(QDir(outputDirectory).filePath(names[k] + QStringLiteral(".png"))),
                "Could not save candidate output.");
            const auto detailImage = qualifyStraighteningImage(detail, 1024, kernels[k]);
            check(!detailImage.isNull()
                    && detailImage.save(QDir(outputDirectory)
                                            .filePath(QStringLiteral("detail-") + names[k]
                                                + QStringLiteral(".png"))),
                "Native detail comparison failed.");
            const auto targetImage = qualifyStraighteningImage(synthetic, 1024, kernels[k]);
            check(!targetImage.isNull()
                    && targetImage.save(QDir(outputDirectory)
                                            .filePath(QStringLiteral("synthetic-") + names[k]
                                                + QStringLiteral(".png"))),
                "Synthetic candidate comparison failed.");
            double squared = 0, undershoot = 0, overshoot = 0;
            const auto signal
                = [](double x, double y) { return 0.5 + 0.4 * std::sin(0.45 * x + 0.2 * y); };
            for (int i = 0; i < 1000; ++i) {
                const double x = 5 + i / 1000.0, y = 7 + (i % 173) / 173.0;
                const auto a = sampleStraightened(
                    x, y,
                    [&](int sx, int sy) {
                        auto v = static_cast<float>(signal(sx, sy));
                        return LinearRgb { v, v, v };
                    },
                    kernels[k]);
                const auto error = a.red - signal(x, y);
                squared += error * error;
                const auto step = sampleStraightened(
                    -2 + 4 * i / 1000.0, 0.27,
                    [](int sx, int) {
                        const auto v = sx < 0 ? 0.0f : 1.0f;
                        return LinearRgb { v, v, v };
                    },
                    kernels[k]);
                undershoot = std::max(undershoot, -static_cast<double>(step.red));
                overshoot = std::max(overshoot, static_cast<double>(step.red) - 1);
            }
            std::cout << names[k].toStdString() << " render ms " << renderMs << ", sampling ms "
                      << interpolation / 1e6 << ", analytic ramp-wave RMSE "
                      << std::sqrt(squared / 1000) << ", step under/overshoot " << undershoot << "/"
                      << overshoot << "\n";
        }
        check(Sha256FileHasher {}.hashFile(nativePath(path)) == digest,
            "Straightening study altered a source file.");
    }

    void checkStraightening(const QTemporaryDir& root)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        using namespace afterimage::imaging;
        // An asymmetric signed working raster establishes an independent
        // reference, including the exact output rotation and retained crop.
        RawLinearImage input { 93, 67, RawCameraBalance::AsShot, {} };
        for (int y = 0; y < input.height; ++y)
            for (int x = 0; x < input.width; ++x)
                input.pixels.push_back(
                    { (x - 32) * 0.025f, (y - 12) * 0.032f, ((x + 3 * y) % 17) * 0.09f - 0.3f });
        EditRecipe recipe;
        recipe.exposure = ExposureAdjustment(3);
        recipe.whiteBalance = RenderedRgbGains(1100, 940, 870);
        recipe.masterCurve = MasterToneCurve::fromText("0,0;0.5,0.4;1,1");
        recipe.crop = Crop::forSource(
            { 7, 9, 88, 62 }, 93, 67, AssetId::generate(), hashBytes("straight", 8), {});
        recipe.highlightsShadows = HighlightsShadows(-73, 61);
        recipe.saturationVibrance = SaturationVibrance(25, -32);
        const auto reference
            = renderManagedPhoto({}, {}, &input, recipe, 0, true, OutputTransformVersion::IccV1);
        check(reference.canonical && reference.canonical->size == QSize(81, 53),
            "Straightening reference crop failed.");
        const auto scalar
            = [](long double a, long double b, long double c, long double d, long double t) {
                  const auto t2 = t * t, t3 = t2 * t;
                  return (2 * t3 - 3 * t2 + 1) * b + (t3 - 2 * t2 + t) * (c - a) / 2
                      + (-2 * t3 + 3 * t2) * c + (t3 - t2) * (d - b) / 2;
              };
        double maximumReferenceError = 0;
        for (const int angle : { -4500, -1234, -1, 1, 1234, 4500 }) {
            auto tilted = recipe;
            tilted.straightening = StraighteningAngle(angle);
            const auto geometry = *straighteningGeometry(81, 53, tilted.straightening);
            for (int turns = 0; turns < 4; ++turns) {
                tilted.rotation = static_cast<UserRotation>(turns);
                const auto rendered = renderManagedPhoto(
                    {}, {}, &input, tilted, 0, true, OutputTransformVersion::IccV1);
                const QSize expected = turns % 2 ? QSize(geometry.height, geometry.width)
                                                 : QSize(geometry.width, geometry.height);
                check(rendered.canonical && rendered.image.size() == expected
                        && rendered.histogram.totalPixels
                            == static_cast<std::uint64_t>(geometry.width) * geometry.height,
                    "Straightening output dimensions or histogram are wrong.");
                const long double theta = angle * 3.141592653589793238462643383279502884L / 18000;
                for (int y = 0; y < geometry.height; ++y)
                    for (int x = 0; x < geometry.width; ++x) {
                        const auto dx = x - (geometry.width - 1) * 0.5L,
                                   dy = y - (geometry.height - 1) * 0.5L;
                        const auto sx = std::cos(theta) * dx + std::sin(theta) * dy + 40;
                        const auto sy = -std::sin(theta) * dx + std::cos(theta) * dy + 26;
                        const auto ix = static_cast<int>(std::floor(sx)),
                                   iy = static_cast<int>(std::floor(sy));
                        const auto dest = turns == 1 ? QPoint(geometry.height - 1 - y, x)
                            : turns == 2 ? QPoint(geometry.width - 1 - x, geometry.height - 1 - y)
                            : turns == 3 ? QPoint(y, geometry.width - 1 - x)
                                         : QPoint(x, y);
                        const auto actual
                            = rendered.canonical->pixels[dest.y() * expected.width() + dest.x()];
                        for (const auto component :
                            { &LinearRgb::red, &LinearRgb::green, &LinearRgb::blue }) {
                            std::array<long double, 4> rows {};
                            for (int j = 0; j < 4; ++j) {
                                const auto* row = reference.canonical->pixels.data()
                                    + (iy + j - 1) * 81 + ix - 1;
                                rows[j] = scalar(row[0].*component, row[1].*component,
                                    row[2].*component, row[3].*component, sx - ix);
                            }
                            const auto error = std::abs(actual.*component
                                - scalar(rows[0], rows[1], rows[2], rows[3], sy - iy));
                            maximumReferenceError
                                = std::max(maximumReferenceError, static_cast<double>(error));
                            check(error < 5e-6,
                                "Straightening differs from independent high-precision "
                                "working-pixel reference.");
                        }
                    }
                PhotoPreviewResult inspection;
                inspection.rawRaster = std::make_shared<RawLinearImage>(input);
                inspection.recipe = tilted;
                // This generated test uses the same arbitrary source digest as the bound crop.
                auto unbound = tilted;
                unbound.crop.reset();
                inspection.recipe = unbound;
                inspection.source.emplace(SourceRevision {
                    AssetId::generate(), hashBytes("fixture", 7), PhotoFileType::Raw, {} });
                const auto whole = renderManagedPhoto(
                    {}, {}, &input, unbound, 0, true, OutputTransformVersion::IccV1);
                const QRect region(2, 3, 7, 9);
                check(renderPreviewRegion(inspection, region, {})
                            .convertToFormat(QImage::Format_RGB888)
                        == whole.image.copy(region).convertToFormat(QImage::Format_RGB888),
                    "Straightened native inspection differs from the complete render.");
            }
        }
        std::cout << "Straightening independent scalar maximum working-channel error "
                  << maximumReferenceError << '\n';
        const auto catalog = root.filePath(QStringLiteral("straightening.db"));
        auto library = LibrarySession::create(nativePath(catalog));
        const auto path = root.filePath(QStringLiteral("straightening.jpg"));
        QImage pattern(401, 251, QImage::Format_RGB32);
        for (int y = 0; y < pattern.height(); ++y)
            for (int x = 0; x < pattern.width(); ++x)
                pattern.setPixel(x, y, qRgb((3 * x + y) % 256, (x + 5 * y) % 256, (x + y) % 256));
        check(pattern.save(path, "JPEG", 99), "Could not create straightening JPEG.");
        auto bytes = readFixture(path);
        const auto orientation = QByteArray::fromHex(
            "ffe1002245786966000049492a0008000000010012010300010000000600000000000000");
        bytes.insert(2, orientation);
        writeFixture(path, bytes);
        const auto photo = library->importPlan(library->previewImport({ nativePath(path) }))
                               .imported.at(0)
                               .result.photoId;
        const auto id = library->variantsForPhoto(photo).front().key.id;
        const auto assets = library->assetsForPhoto(photo);
        const auto source = readPhotoForExport(assets, {});
        check(source.source && source.fullRasterSize() == QSize(251, 401),
            "Straightening source orientation fixture failed.");
        auto saved = library->variant(id).recipe;
        saved.crop = Crop::forSource({ 15, 21, 221, 311 }, 251, 401, source.source->asset,
            source.source->contentHash, source.interpretation);
        saved.rotation = UserRotation::Clockwise90;
        library->setVariantRecipe(id, saved);
        MainWindow window;
        window.resize(1230, 900);
        window.show();
        checkSuccess(window.openCatalog(catalog), "Could not open straightening fixture");
        const auto button = [&](const char* name) {
            return window.findChild<QPushButton*>(QString::fromLatin1(name));
        };
        auto* view = dynamic_cast<PhotoPreviewView*>(
            window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        auto* loader = dynamic_cast<PhotoPreviewLoader*>(
            window.findChild<QObject*>(QStringLiteral("photoPreviewLoader")));
        auto* hist = dynamic_cast<PhotoHistogramView*>(
            window.findChild<QWidget*>(QStringLiteral("photoHistogram")));
        auto* slider = window.findChild<QSlider*>(QStringLiteral("straighteningSlider"));
        auto* angleBox = window.findChild<QDoubleSpinBox*>(QStringLiteral("straighteningAngle"));
        auto *begin = button("beginStraightening"), *apply = button("applyStraightening"),
             *cancel = button("cancelStraightening"), *reset = button("resetStraightening"),
             *exportButton = button("exportJpeg");
        check(view && loader && slider && angleBox && begin && apply && cancel && reset
                && exportButton && hist,
            "Straightening controls missing.");
        waitFor([&] { return exportButton->isEnabled(); }, "Straightening fixture not ready.");
        const auto originalCount = hist->histogram().totalPixels;
        const auto loads = loader->sourceLoadCount();
        begin->click();
        waitFor([&] { return apply->isEnabled(); }, "Straightening draft not prepared.");
        for (int value : { 500, -1234, 4500, 678 })
            slider->setValue(value);
        waitFor([&] { return apply->isEnabled(); }, "Latest straightening draft not ready.");
        check(angleBox->value() == 6.78 && !view->canInspect() && !exportButton->isEnabled()
                && !button("beginCrop")->isVisible() && library->variant(id).recipe == saved
                && hist->histogram().totalPixels == originalCount,
            "Draft changed authoritative state.");
        cancel->click();
        waitFor(
            [&] { return exportButton->isEnabled(); }, "Cancel did not restore committed preview.");
        check(library->variant(id).recipe == saved, "Cancelled angle changed the recipe.");
        begin->click();
        waitFor([&] { return apply->isEnabled(); }, "Could not reopen straightening.");
        angleBox->setValue(-12.34);
        waitFor([&] { return apply->isEnabled(); }, "Numerical straightening draft not ready.");
        apply->click();
        waitFor(
            [&] {
                return exportButton->isEnabled()
                    && library->variant(id).recipe.straightening == StraighteningAngle(-1234);
            },
            "Straightening Apply did not commit.");
        auto committed = library->variant(id).recipe;
        const auto geometry = *straighteningGeometry(206, 290, committed.straightening);
        check(committed.crop == saved.crop && committed.rotation == saved.rotation
                && view->image().size() == QSize(geometry.height, geometry.width)
                && hist->histogram().totalPixels
                    == static_cast<std::uint64_t>(geometry.width) * geometry.height
                && loader->sourceLoadCount() == loads,
            "Committed straightening changed source, geometry or loader count.");
        const auto out = root.filePath(QStringLiteral("straightened-native.jpg"));
        check(exportPhotoJpeg(assets, committed, *source.source, nativePath(out))
                    == JpegExportResult::Published
                && QImage(out).size() == QSize(geometry.height, geometry.width)
                && readJpegProfile(out).bytes == canonicalSrgbProfile(),
            "Straightened export dimensions or ICC are incorrect.");
        const auto cache = ThumbnailCache(root.filePath(QStringLiteral("straightened-tiles")));
        const auto tile = loadEditedThumbnail(
            nativePath(catalog), photo, ThumbnailCache::catalogNamespace(catalog), cache);
        check(tile.key && !tile.image.isNull()
                && thumbnailRecipeFingerprint(saved) != thumbnailRecipeFingerprint(committed),
            "Straightening did not render a distinct edited tile.");
        button("previewNative")->click();
        waitFor([&] { return view->inspectionReady(); },
            "Committed straightening native inspection unavailable.");
        button("beginCrop")->click();
        waitFor([&] { return button("applyCrop")->isEnabled(); },
            "Crop editor could not open on straightened source.");
        const auto oldDraft = view->draftCrop();
        check(oldDraft && view->cropReferenceSize() == QSize(401, 251),
            "Crop draft was not full quarter-turned unstraightened source.");
        view->setDraftCrop({ 0, 0, 1, 1 });
        check(
            view->draftCrop() == oldDraft, "Invalid crop and angle combination entered the draft.");
        auto changed = *oldDraft;
        ++changed.left;
        view->setDraftCrop(changed);
        button("applyCrop")->click();
        waitFor(
            [&] {
                return exportButton->isEnabled()
                    && !(library->variant(id).recipe.crop == committed.crop);
            },
            "Crop change on saved angle did not commit.");
        committed = library->variant(id).recipe;
        check(committed.straightening == StraighteningAngle(-1234),
            "Changing crop changed saved angle.");
        {
            SqliteDatabase database(nativePath(catalog));
            database.execute(
                "CREATE TRIGGER reject_straightening BEFORE UPDATE OF straightening_v1 ON "
                "photo_variants BEGIN SELECT RAISE(ABORT,'injected'); END;");
            window.statusBar()->clearMessage();
            reset->click();
            waitFor(
                [&] {
                    return window.statusBar()->currentMessage().contains(
                        QStringLiteral("Could not save edit"));
                },
                "Failed straightening save was not reported.");
            database.execute("DROP TRIGGER reject_straightening;");
        }
        waitFor([&] { return exportButton->isEnabled(); },
            "Failed reset did not restore committed preview.");
        check(
            library->variant(id).recipe == committed, "Failed straightening reset changed recipe.");
        begin->click();
        // Closing during asynchronous base preparation must discard the draft.
        window.closeCatalog();
        checkSuccess(window.openCatalog(catalog), "Could not reopen straightening catalog");
        waitFor([&] { return exportButton->isEnabled(); },
            "Straightened preview not restored on reopen.");
        check(library->variant(id).recipe == committed && !slider->isVisible(),
            "Stale draft escaped a catalog switch.");
        check(pattern.save(path, "JPEG", 99), "Could not replace test source.");
        button("refreshPreview")->click();
        waitFor([&] { return view->text().contains(QStringLiteral("Saved crop")); },
            "Source replacement did not invalidate the straightened crop.");
        check(!exportButton->isEnabled() && library->variant(id).recipe == committed,
            "Changed source authorized a straightened export.");
        writeFixture(path, bytes);
        button("refreshPreview")->click();
        waitFor([&] { return exportButton->isEnabled(); },
            "Restored source did not restore straightened preview.");
        reset->click();
        waitFor(
            [&] {
                return exportButton->isEnabled()
                    && library->variant(id).recipe.straightening == StraighteningAngle {};
            },
            "Reset Straightening failed.");
        const auto resetRecipe = library->variant(id).recipe;
        check(resetRecipe.crop == committed.crop && resetRecipe.rotation == committed.rotation
                && readFixture(path) == bytes,
            "Reset angle changed source crop, rotation or original bytes.");
        window.closeCatalog();

        const auto rawPath = root.filePath(QStringLiteral("straightening-native.dng"));
        const auto rawBytes = makeRawPreviewFixture(
            true, 0x02010100, 6,
            [](int x, int y) {
                return calibratedSample(
                    0x02010100, x, y, 0.14 + (x % 141) * 0.003 + (y % 90) * 0.001);
            },
            4095, {}, {}, "Afterimage", "Synthetic", 162, 96);
        writeFixture(rawPath, rawBytes);
        const auto rawPhoto = library->importPlan(library->previewImport({ nativePath(rawPath) }))
                                  .imported.at(0)
                                  .result.photoId;
        const auto rawAssets = library->assetsForPhoto(rawPhoto);
        const auto raw = readPhotoForExport(rawAssets, {});
        check(raw.source && raw.rawRaster && raw.fullRasterSize() == QSize(96, 162),
            "Oriented RAW fixture failed.");
        auto tiltedRaw = library->variantsForPhoto(rawPhoto).front().recipe;
        tiltedRaw.straightening = StraighteningAngle(4500);
        tiltedRaw.rotation = UserRotation::Clockwise270;
        const auto nativeGeometry = *straighteningGeometry(96, 162, tiltedRaw.straightening);
        const auto rawOut = root.filePath(QStringLiteral("straightening-native-export.jpg"));
        check(exportPhotoJpeg(
                  rawAssets, tiltedRaw, *raw.source, nativePath(rawOut), {}, raw.rawRaster)
                    == JpegExportResult::Published
                && QImage(rawOut).size() == QSize(nativeGeometry.height, nativeGeometry.width)
                && readJpegProfile(rawOut).bytes == canonicalSrgbProfile()
                && readFixture(rawPath) == rawBytes,
            "Oriented RAW straightening export was incorrect.");
    }

    void exerciseTonalControls(const QString& path, const QString& screenshots = {},
        bool withStraightening = true, bool chroma = false)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        using namespace afterimage::imaging;
        QTemporaryDir fixture;
        check(fixture.isValid(), "Could not create tonal fixture.");
        const auto catalog = fixture.filePath(QStringLiteral("tonal.db"));
        auto library = LibrarySession::create(nativePath(catalog));
        const auto digest = Sha256FileHasher {}.hashFile(nativePath(path));
        const auto photo = library->importPlan(library->previewImport({ nativePath(path) }))
                               .imported.at(0)
                               .result.photoId;
        const auto id = library->variantsForPhoto(photo).front().key.id;
        auto recipe = library->variant(id).recipe;
        recipe.exposure = ExposureAdjustment(3);
        recipe.whiteBalance = RenderedRgbGains(1030, 1000, 940);
        recipe.masterCurve = MasterToneCurve::fromText("0,0;0.5,0.4;1,1");
        recipe.straightening = StraighteningAngle(withStraightening ? 750 : 0);
        if (chroma) recipe.highlightsShadows = HighlightsShadows(-35, 32);
        const auto withValues = [&](int first, int second) {
            auto adjusted = recipe;
            if (chroma) adjusted.saturationVibrance = SaturationVibrance(first, second);
            else adjusted.highlightsShadows = HighlightsShadows(first, second);
            return adjusted;
        };
        library->setVariantRecipe(id, recipe);
        const bool study = !screenshots.isEmpty();
        {
            MainWindow window;
            window.resize(1450, 1080);
            window.show();
            QElapsedTimer timer;
            timer.start();
            checkSuccess(window.openCatalog(catalog), "Could not open tonal fixture");
            auto* loader = dynamic_cast<PhotoPreviewLoader*>(
                window.findChild<QObject*>(QStringLiteral("photoPreviewLoader")));
            auto* view = dynamic_cast<PhotoPreviewView*>(
                window.findChild<QLabel*>(QStringLiteral("photoPreview")));
            auto* histogram = dynamic_cast<PhotoHistogramView*>(
                window.findChild<QWidget*>(QStringLiteral("photoHistogram")));
            auto* highlights = window.findChild<QSlider*>(chroma ? QStringLiteral("saturationSlider") : QStringLiteral("highlightsSlider"));
            auto* shadows = window.findChild<QSpinBox*>(chroma ? QStringLiteral("vibranceInput") : QStringLiteral("shadowsInput"));
            auto* resetHighlights
                = window.findChild<QPushButton*>(chroma ? QStringLiteral("saturationReset") : QStringLiteral("highlightsReset"));
            auto* resetShadows = window.findChild<QPushButton*>(chroma ? QStringLiteral("vibranceReset") : QStringLiteral("shadowsReset"));
            auto* exportButton = window.findChild<QPushButton*>(QStringLiteral("exportJpeg"));
            check(loader && view && histogram && highlights && shadows && resetHighlights
                    && resetShadows && exportButton,
                "Highlights/shadows controls missing.");
            waitFor([&] { return exportButton->isEnabled(); }, "Initial tonal fixture not ready.",
                90000);
            const auto initial = timer.nsecsElapsed() / 1e6, initialPeak = peakWorkingSetMiB();
            const auto initialLoads = loader->sourceLoadCount();
            const auto originalHistogram = histogram->histogram();
            const auto original = view->image();
            if (!study) {
                view->setNativeZoom(true);
                waitFor([&] { return view->inspectionReady(); }, "Initial native tonal view not ready.");
            }
            const auto saveScreenshot = [&](const QString& name) {
                if (study) {
                    check(window.grab().save(QDir(screenshots).filePath(name)),
                        "Tonal screenshot failed.");
                    check(view->image().save(
                              QDir(screenshots).filePath(QStringLiteral("image-") + name)),
                        "Tonal image comparison failed.");
                }
            };
            saveScreenshot(QStringLiteral("before.png"));
            highlights->setSliderDown(true);
            std::vector<double> times;
            for (int value : { -10, -30, -50, -80, -60, -100, 10, 30, 60, 100, 50, -75 }) {
                const auto before = view->workingPreview();
                timer.restart();
                highlights->setValue(value);
                waitFor([&] { return !loader->loading() && view->workingPreview() != before; },
                    "Tonal reduced draft did not update.", 90000);
                view->repaint();
                times.push_back(timer.nsecsElapsed() / 1e6);
                check(!exportButton->isEnabled() && !view->canInspect()
                        && histogram->histogram().red.bins == originalHistogram.red.bins
                        && library->variant(id).recipe == recipe,
                    "Tonal draft altered committed state or authorized native output.");
            }
            const auto draftPeak = peakWorkingSetMiB();
            saveScreenshot(QStringLiteral("draft.png"));
            timer.restart();
            highlights->setSliderDown(false);
            waitFor(
                [&] {
                    return exportButton->isEnabled()
                        && library->variant(id).recipe == withValues(-75, 0);
                },
                "Tonal commit did not become authoritative.", 90000);
            const auto commit = timer.nsecsElapsed() / 1e6;
            const auto commitPeak = peakWorkingSetMiB();
            check(view->image() != original && loader->sourceLoadCount() == initialLoads,
                "Tonal commit failed to change pixels or reloaded the source.");
            if (!study)
                check(view->nativeZoom(), "Committed tonal render did not restore native navigation.");
            saveScreenshot(chroma ? QStringLiteral("saturation-reduction.png") : QStringLiteral("highlight-reduction.png"));
            shadows->setValue(70);
            waitFor(
                [&] {
                    return exportButton->isEnabled()
                        && library->variant(id).recipe == withValues(-75, 70);
                },
                "Combined tonal input not committed.", 90000);
            saveScreenshot(QStringLiteral("combined.png"));
            const auto combined = library->variant(id).recipe;
            check(combined.straightening == recipe.straightening
                    && combined.exposure.tenths() == recipe.exposure.tenths()
                    && thumbnailRecipeFingerprint(combined) != thumbnailRecipeFingerprint(recipe)
                    && hasEffectiveEdit(combined),
                "Tonal recipe identity or unrelated edit was lost.");
            const auto assets = library->assetsForPhoto(photo);
            auto decoded = readPhotoForExport(assets, combined);
            check(decoded.source && decoded.hasManagedRgb(), "Tonal source failed to resolve.");
            const auto rendered = renderManagedPhoto(decoded.raster,
                decoded.embeddedProfile ? *decoded.embeddedProfile : ProfileInput {},
                decoded.rawRaster.get(), combined, 1024, true, OutputTransformVersion::IccV1);
            check(rendered.canonical && view->workingPreview()
                    && rendered.canonical->pixels.size() == view->workingPreview()->pixels.size()
                    && rendered.histogram.red.bins == histogram->histogram().red.bins
                    && rendered.histogram.green.bins == histogram->histogram().green.bins
                    && rendered.histogram.blue.bins == histogram->histogram().blue.bins,
                "Tonal preview and canonical histogram differ.");
            check(renderEditedThumbnail(decoded, 128)
                    == renderManagedPhoto(decoded.raster,
                        decoded.embeddedProfile ? *decoded.embeddedProfile : ProfileInput {},
                        decoded.rawRaster.get(), combined, 128, false,
                        OutputTransformVersion::IccV1)
                           .image,
                "Tonal thumbnail differs from canonical rendering.");
            const auto exported = fixture.filePath(QStringLiteral("tonal-export.jpg"));
            check(exportPhotoJpeg(assets, combined, *decoded.source, nativePath(exported),
                      { 99, 0 }, decoded.rawRaster)
                        == JpegExportResult::Published
                    && QImageReader(exported).size() == decoded.compositionSize(),
                "Tonal export geometry or authorization failed.");
            const auto copy = library->createVirtualCopy(id);
            check(copy.recipe == combined, "Virtual copy did not inherit tonal controls.");
            if (!study) {
                SqliteDatabase database(nativePath(catalog));
                database.execute(chroma
                    ? "CREATE TRIGGER fail_tonal_save BEFORE UPDATE OF saturation_v1 ON photo_variants BEGIN SELECT RAISE(ABORT, 'test tonal failure'); END;"
                    : "CREATE TRIGGER fail_tonal_save BEFORE UPDATE OF highlights_v1 ON photo_variants BEGIN SELECT RAISE(ABORT, 'test tonal failure'); END;");
                highlights->setValue(10);
                waitFor([&] { return exportButton->isEnabled() && highlights->value() == -75; },
                    "Failed tonal save did not restore the committed preview.", 90000);
                check(library->variant(id).recipe == combined,
                    "Failed tonal save altered the persisted recipe.");
                database.execute("DROP TRIGGER fail_tonal_save;");
                const auto originalBytes = readFixture(path);
                writeFixture(path, originalBytes + QByteArray("changed"));
                const auto invalidExport = fixture.filePath(QStringLiteral("stale-tonal.jpg"));
                check(exportPhotoJpeg(assets, combined, *decoded.source, nativePath(invalidExport),
                          { 99, 0 }, decoded.rawRaster)
                            == JpegExportResult::SourceChanged
                        && !QFileInfo::exists(invalidExport),
                    "Stale tonal source authorized export.");
                writeFixture(path, originalBytes);
            }
            resetHighlights->click();
            waitFor(
                [&] {
                    return exportButton->isEnabled()
                        && library->variant(id).recipe == withValues(0, 70);
                },
                "Highlights reset affected shadows.", 90000);
            saveScreenshot(chroma ? QStringLiteral("vibrance-positive.png") : QStringLiteral("shadow-lift.png"));
            shadows->setValue(-80);
            waitFor(
                [&] {
                    return exportButton->isEnabled()
                        && library->variant(id).recipe == withValues(0, -80);
                },
                "Shadow darkening not committed.", 90000);
            saveScreenshot(chroma ? QStringLiteral("vibrance-negative.png") : QStringLiteral("shadow-darkening.png"));
            resetShadows->click();
            waitFor(
                [&] { return exportButton->isEnabled() && library->variant(id).recipe == recipe; },
                "Shadows reset changed unrelated edits.", 90000);
            check(view->image() == original && library->variant(copy.key.id).recipe == combined,
                "Neutral reset changed pixels or virtual copy.");
            if (!study) {
                auto* shadowsSlider = window.findChild<QSlider*>(chroma ? QStringLiteral("vibranceSlider") : QStringLiteral("shadowsSlider"));
                check(shadowsSlider, "Keyboard shadow slider missing.");
                shadowsSlider->setFocus();
                QKeyEvent step(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
                QApplication::sendEvent(shadowsSlider, &step);
                waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe == withValues(0, 1); },
                    "Keyboard shadow adjustment did not move one step.");
                resetShadows->click();
                waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe == recipe; }, "Keyboard shadow reset failed.");
                // Releasing a drag at the starting value must restore authorization even
                // if an obsolete reduced worker has not exited yet.
                highlights->setSliderDown(true);
                highlights->setValue(35);
                highlights->setValue(0);
                highlights->setSliderDown(false);
                waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe == recipe; }, "Neutral drag did not restore authorization.");
            }
            highlights->setValue(100);
            waitFor(
                [&] {
                    return exportButton->isEnabled()
                        && library->variant(id).recipe == withValues(100, 0);
                },
                "Highlight brightening not committed.", 90000);
            saveScreenshot(chroma ? QStringLiteral("saturation-maximum.png") : QStringLiteral("highlight-brightening.png"));
            check(loader->sourceLoadCount() == initialLoads,
                "Tonal adjustments reloaded the source.");
            highlights->setSliderDown(true);
            highlights->setValue(-10);
            window.closeCatalog();
            checkSuccess(window.openCatalog(catalog), "Tonal catalog reopen failed");
            waitFor([&] { return exportButton->isEnabled(); }, "Tonal reopen preview unavailable.",
                90000);
            check(library->variant(id).recipe == withValues(100, 0),
                "Obsolete draft was persisted on catalog switch.");
            window.closeCatalog();
            std::sort(times.begin(), times.end());
            std::cout << "Tonal initial " << initial << " ms, draft n=" << times.size()
                      << " median/p95 " << (times[5] + times[6]) / 2 << "/" << times.back()
                      << " ms, commit " << commit << " ms, source loads initial/interaction "
                      << initialLoads << "/0, peak initial/draft/commit " << initialPeak << "/"
                      << draftPeak << "/" << commitPeak << " MiB\n";
            if (study) {
                // Isolate the operator from source conversion, histogram, interpolation and ICC.
                const auto size = decoded.fullRasterSize();
                std::vector<LinearRgb> inputRow(size.width());
                for (int x = 0; x < size.width(); ++x) {
                    const float ramp = std::exp2(-10.f + 14.f * x / std::max(1, size.width() - 1));
                    inputRow[x] = { ramp * .7f, ramp, ramp * 1.3f };
                }
                auto samples = inputRow;
                qint64 operatorNs = 0;
                double checksum = 0;
                for (int y = 0; y < size.height(); ++y) {
                    std::copy(inputRow.begin(), inputRow.end(), samples.begin());
                    timer.restart();
                    if (chroma)
                        applySaturationVibrance(samples.data(), samples.size(), combined.saturationVibrance);
                    else
                        applyHighlightsShadows(samples.data(), samples.size(), combined.highlightsShadows);
                    operatorNs += timer.nsecsElapsed();
                    checksum += samples[y % samples.size()].red;
                }
                std::cout << "Operator-only "
                          << static_cast<std::int64_t>(size.width()) * size.height() << " pixels "
                          << operatorNs / 1e6 << " ms, checksum " << checksum << '\n';
                RawLinearImage patches { 512, 256, RawCameraBalance::AsShot, {} };
                for (int y = 0; y < patches.height; ++y)
                    for (int x = 0; x < patches.width; ++x) {
                        const float v = 0.18f * std::exp2(-8.f + 12.f * x / (patches.width - 1));
                        patches.pixels.push_back(y < 64 ? LinearRgb { v, v, v }
                                : y < 128               ? LinearRgb { v * .3f, v, v * 2.f }
                                : y < 192               ? LinearRgb { v * 1.8f, v * .8f, v * .2f }
                                          : LinearRgb { v - .02f, v * .5f, v * 1.3f });
                    }
                struct Preset { const char* name; int first; int second; };
                const std::array<Preset, 5> chromaPresets { { { "neutral", 0, 0 },
                    { "grayscale", -100, 100 }, { "saturation", 100, 0 },
                    { "vibrance", 0, 100 }, { "combined", 100, 100 } } };
                const std::array<Preset, 5> lightPresets { { { "neutral", 0, 0 },
                    { "shadow-lift", 0, 100 }, { "shadow-dark", 0, -100 },
                    { "highlight-reduce", -100, 0 }, { "highlight-bright", 100, 0 } } };
                for (const auto& preset : chroma ? chromaPresets : lightPresets) {
                    EditRecipe patchRecipe;
                    if (chroma) patchRecipe.saturationVibrance = SaturationVibrance(preset.first, preset.second);
                    else patchRecipe.highlightsShadows = HighlightsShadows(preset.first, preset.second);
                    const auto image = renderManagedPhoto(
                        {}, {}, &patches, patchRecipe, 0, false, OutputTransformVersion::IccV1)
                                           .image;
                    check(image.save(QDir(screenshots)
                                         .filePath(QStringLiteral("patches-")
                                             + QString::fromLatin1(preset.name)
                                             + QStringLiteral(".png"))),
                        "Tonal synthetic qualification output failed.");
                }
            }
        }
        check(Sha256FileHasher {}.hashFile(nativePath(path)) == digest,
            "Tonal discovery/rendering changed original bytes.");
    }

    void checkTonalControls(const QTemporaryDir& root, bool chroma = false)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        using namespace afterimage::imaging;
        PhotoPreviewResult compatibility;
        compatibility.raster = QImage(13, 11, QImage::Format_RGB32);
        const auto code = qRgb(125, 65, 90);
        compatibility.raster.fill(code);
        compatibility.raster.setColorSpace(QColorSpace(QColorSpace::DisplayP3));
        compatibility.source.emplace(SourceRevision { AssetId::generate(), hashBytes("legacy",6), PhotoFileType::Jpeg, {} });
        compatibility.recipe.highlightsShadows = HighlightsShadows(-60, 72);
        if (chroma) compatibility.recipe.saturationVibrance = SaturationVibrance(-45, 71);
        const auto draft = renderTonalDraft(compatibility);
        const auto srgb = compatibility.raster.colorSpace().transformationToColorSpace(QColorSpace(QColorSpace::SRgb)).map(code);
        LinearRgb expected { decodeSrgb(qRed(srgb)/255.0f), decodeSrgb(qGreen(srgb)/255.0f), decodeSrgb(qBlue(srgb)/255.0f) };
        applyHighlightsShadows(&expected,1,compatibility.recipe.highlightsShadows,true);
        applySaturationVibrance(&expected,1,compatibility.recipe.saturationVibrance,true);
        expected = linearSrgbToRomm(expected);
        check(draft.canonical && draft.canonical->size == compatibility.raster.size()
                && std::abs(draft.canonical->pixels.front().red-expected.red)<2e-7
                && std::abs(draft.canonical->pixels.front().green-expected.green)<2e-7
                && std::abs(draft.canonical->pixels.front().blue-expected.blue)<2e-7,
            "Compatibility draft did not transform sampled source colors before the tonal operator.");
        const auto path = root.filePath(chroma ? QStringLiteral("saturation-vibrance.jpg")
                                             : QStringLiteral("highlights-shadows.jpg"));
        QImage target(401, 251, QImage::Format_RGB32);
        for (int y = 0; y < target.height(); ++y)
            for (int x = 0; x < target.width(); ++x)
                target.setPixel(x, y,
                    qRgb(x * 255 / (target.width() - 1), y * 255 / (target.height() - 1),
                        (x + y) % 256));
        check(target.save(path, "JPEG", 99), "Could not save tonal fixture.");
        exerciseTonalControls(path, {}, true, chroma);
    }

    void checkCrop(const QTemporaryDir& root, const QString& screenshots = {}, bool study = false)
    {
        using namespace afterimage;
        using namespace afterimage::frontend;
        const auto catalog = root.filePath(QStringLiteral("crop.db"));
        auto library = LibrarySession::create(nativePath(catalog));
        const auto plain = root.filePath(QStringLiteral("crop-plain.jpg"));
        QImage pattern(401, 251, QImage::Format_RGB32);
        for (int y = 0; y < pattern.height(); ++y)
            for (int x = 0; x < pattern.width(); ++x)
                pattern.setPixelColor(x, y, QColor(25 + x * 205 / pattern.width(),
                    30 + y * 190 / pattern.height(), 60 + ((x / 61 + y / 53) % 4) * 45));
        check(pattern.save(plain, "JPEG", 99), "Could not write the crop reference.");
        const QImage encoded(plain);
        const auto bytes = readFixture(plain);
        const auto import = [&](const QString& path) {
            return library->importPlan(library->previewImport({ nativePath(path) }))
                .imported.at(0).result.photoId;
        };
        EditRecipe edits;
        edits.exposure = ExposureAdjustment { 3 };
        edits.whiteBalance = RenderedRgbGains { 1140, 960, 870 };
        edits.masterCurve = MasterToneCurve::fromText("0,0;0.5,0.4;1,1");
        const auto exactSelection = [](const ManagedRenderResult& whole,
                                       const ManagedRenderResult& cropped, CropEdges edges) {
            const auto width = edges.right - edges.left;
            const auto height = edges.bottom - edges.top;
            check(cropped.canonical && cropped.canonical->size == QSize(width, height)
                    && cropped.histogram.totalPixels == static_cast<std::uint64_t>(width) * height,
                "The crop dimensions or histogram sample count are incorrect.");
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    const auto a = cropped.canonical->pixels.at(y * width + x);
                    const auto b = whole.canonical->pixels.at(
                        (y + edges.top) * whole.canonical->size.width() + edges.left + x);
                    check(a.red == b.red && a.green == b.green && a.blue == b.blue,
                        "Crop changed working pixels or selected the wrong coordinates.");
                }
            }
        };
        const auto exactRotation = [](const ManagedRenderResult& reference,
                                       const ManagedRenderResult& rendered, int turns) {
            const auto width = reference.canonical->size.width();
            const auto height = reference.canonical->size.height();
            const QSize expected = turns % 2 ? QSize(height, width) : QSize(width, height);
            check(rendered.canonical && rendered.canonical->size == expected
                    && rendered.image.size() == expected
                    && rendered.histogram.totalPixels == reference.histogram.totalPixels
                    && rendered.histogram.red.bins == reference.histogram.red.bins
                    && rendered.histogram.green.bins == reference.histogram.green.bins
                    && rendered.histogram.blue.bins == reference.histogram.blue.bins,
                "Rotation changed dimensions or retained-pixel histogram.");
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    const auto dest = turns == 1 ? QPoint(height - 1 - y, x)
                        : turns == 2 ? QPoint(width - 1 - x, height - 1 - y)
                        : turns == 3 ? QPoint(y, width - 1 - x) : QPoint(x, y);
                    const auto a = reference.canonical->pixels[y * width + x];
                    const auto b = rendered.canonical->pixels[dest.y() * expected.width() + dest.x()];
                    check(a.red == b.red && a.green == b.green && a.blue == b.blue
                            && reference.image.pixel(x, y) == rendered.image.pixel(dest),
                        "Quarter-turn changed a reference working pixel or output code.");
                }
            }
        };
        std::optional<PhotoId> uiPhoto;
        std::optional<PhotoId> rotatedPhoto;
        QString uiPath;
        QString rotatedPath;
        for (const int orientation : { 2, 6 }) {
            const auto name = root.filePath(QStringLiteral("crop-orientation-%1.jpg").arg(orientation));
            auto original = bytes;
            auto tag = QByteArray::fromHex(
                "ffe1002245786966000049492a0008000000010012010300010000000600000000000000");
            tag[28] = static_cast<char>(orientation);
            original.insert(2, tag);
            writeFixture(name, original);
            const auto id = import(name);
            const auto assets = library->assetsForPhoto(id);
            const auto source = readPhotoForExport(assets, {});
            const auto size = orientation == 2 ? encoded.size() : encoded.size().transposed();
            check(source.source && source.raster.size() == size, "Crop JPEG orientation was incorrect.");
            QImage upright(size, QImage::Format_RGB32);
            for (int y = 0; y < size.height(); ++y)
                for (int x = 0; x < size.width(); ++x)
                    upright.setPixel(x, y, orientation == 2 ? encoded.pixel(encoded.width() - 1 - x, y)
                        : encoded.pixel(y, encoded.height() - 1 - x));
            const auto render = [&](const QImage& raster, const EditRecipe& recipe) {
                return renderManagedPhoto(raster, {}, nullptr, recipe, 0, true,
                    imaging::OutputTransformVersion::IccV1);
            };
            const auto whole = render(upright, edits);
            const CropEdges edges { 17, 29, size.width(), size.height() - 11 };
            auto recipe = edits;
            recipe.crop = Crop::forSource(edges, size.width(), size.height(), source.source->asset,
                source.source->contentHash, source.interpretation);
            const auto cropped = render(source.raster, recipe);
            exactSelection(whole, cropped, edges);
            for (int turns = 0; turns < 4; ++turns) {
                auto rotated = recipe;
                rotated.rotation = static_cast<UserRotation>(turns);
                const auto result = render(source.raster, rotated);
                exactRotation(cropped, result, turns);
                auto inspection = source;
                inspection.recipe = rotated;
                const QRect region(3, 5, 23, 17);
                check(renderPreviewRegion(inspection, region, {}).convertToFormat(QImage::Format_RGB888)
                        == result.image.copy(region).convertToFormat(QImage::Format_RGB888),
                    "Rotated native inspection did not select the same reference pixels.");
            }
            for (const auto version : { RecipeVersion::Legacy, RecipeVersion::LinearRgb,
                RecipeVersion::RenderedRgbWhiteBalance, RecipeVersion::MasterPointCurve }) {
                auto historical = recipe;
                historical.version = version;
                const auto reference = renderPhoto(source.raster, false, historical);
                historical.rotation = UserRotation::Clockwise270;
                const auto rotated = renderPhoto(source.raster, false, historical);
                check(rotated.size() == reference.size().transposed(), "Historical rotation dimensions are wrong.");
                for (int y = 0; y < reference.height(); ++y)
                    for (int x = 0; x < reference.width(); ++x)
                        check(reference.pixel(x, y) == rotated.pixel(y, reference.width() - 1 - x),
                            "Rotation changed historical rendered RGB codes.");
            }
            const CropEdges pixel { size.width() - 1, size.height() - 1, size.width(), size.height() };
            recipe.crop = Crop::forSource(pixel, size.width(), size.height(), source.source->asset,
                source.source->contentHash, source.interpretation);
            exactSelection(whole, render(source.raster, recipe), pixel);
            recipe.crop = Crop::forSource(edges, size.width(), size.height(), source.source->asset,
                source.source->contentHash, source.interpretation);
            const auto output = root.filePath(QStringLiteral("crop-export-%1.jpg").arg(orientation));
            check(exportPhotoJpeg(assets, recipe, *source.source, nativePath(output), { 99, 0 })
                    == JpegExportResult::Published, "Could not export the reference crop.");
            const QImage exported(output);
            check(exported.size() == cropped.image.size()
                    && readJpegProfile(output).bytes == imaging::canonicalSrgbProfile()
                    && std::abs(exported.pixelColor(50, 45).red() - cropped.image.pixelColor(50, 45).red()) <= 4
                    && readFixture(name) == original, "Cropped JPEG preview, export, or source disagrees.");
            recipe.rotation = UserRotation::Clockwise90;
            const auto rotationOutput = root.filePath(QStringLiteral("rotation-export-%1.jpg").arg(orientation));
            check(exportPhotoJpeg(assets, recipe, *source.source, nativePath(rotationOutput), { 99, 0 })
                    == JpegExportResult::Published
                    && QImage(rotationOutput).size() == cropped.image.size().transposed()
                    && readJpegProfile(rotationOutput).bytes == imaging::canonicalSrgbProfile()
                    && readFixture(name) == original,
                "Rotated export did not preserve source bytes, ICC and exact native dimensions.");
            if (orientation == 2) {
                uiPhoto = id;
                uiPath = name;
                library->setVariantRecipe(library->variantsForPhoto(id).front().key.id, edits);
            }
            else {
                rotatedPhoto = id;
                rotatedPath = name;
            }
        }

        const auto rawPath = root.filePath(QStringLiteral("crop-native.dng"));
        const quint16 rawWidth = study ? 1602 : 162;
        const quint16 rawHeight = study ? 960 : 96;
        const auto rawBytes = makeRawPreviewFixture(true, 0x02010100, 6, [](int x, int y) {
            return calibratedSample(0x02010100, x, y, 0.14 + (x % 141) * 0.003 + (y % 90) * 0.001);
        }, 4095, {}, {}, "Afterimage", "Synthetic", rawWidth, rawHeight);
        writeFixture(rawPath, rawBytes);
        const auto rawPhoto = import(rawPath);
        const auto rawAssets = library->assetsForPhoto(rawPhoto);
        const auto raw = readPhotoForExport(rawAssets, {});
        check(raw.source && raw.rawRaster && raw.fullRasterSize() == QSize(rawHeight, rawWidth),
            "Crop RAW source was not developed upright.");
        auto rawCrop = edits;
        const CropEdges rawEdges { 23, 17, 91, 144 };
        rawCrop.crop = Crop::forSource(rawEdges, rawHeight, rawWidth, raw.source->asset,
            raw.source->contentHash, raw.interpretation);
        const auto renderRaw = [&](const EditRecipe& recipe) {
            return renderManagedPhoto({}, {}, raw.rawRaster.get(), recipe, 0, true,
                imaging::OutputTransformVersion::IccV1);
        };
        const auto nativeCrop = renderRaw(rawCrop);
        exactSelection(renderRaw(edits), nativeCrop, rawEdges);
        for (int turns = 0; turns < 4; ++turns) {
            auto rotated = rawCrop;
            rotated.rotation = static_cast<UserRotation>(turns);
            exactRotation(nativeCrop, renderRaw(rotated), turns);
        }
        const auto rawOut = root.filePath(QStringLiteral("crop-native-export.jpg"));
        check(exportPhotoJpeg(rawAssets, rawCrop, *raw.source, nativePath(rawOut), {}, raw.rawRaster)
                    == JpegExportResult::Published && QImage(rawOut).size() == QSize(68, 127)
                    && readFixture(rawPath) == rawBytes, "Native RAW crop export changed the source or dimensions.");
        auto rotatedRaw = rawCrop;
        rotatedRaw.rotation = UserRotation::Clockwise90;
        const auto rotatedRawOut = root.filePath(QStringLiteral("rotation-native-export.jpg"));
        check(exportPhotoJpeg(rawAssets, rotatedRaw, *raw.source, nativePath(rotatedRawOut), {}, raw.rawRaster)
                    == JpegExportResult::Published && QImage(rotatedRawOut).size() == QSize(127, 68)
                    && readJpegProfile(rotatedRawOut).bytes == imaging::canonicalSrgbProfile(),
            "Native RAW rotation export had incorrect dimensions or ICC.");
        auto alternate = *raw.source;
        alternate.interpretation.mode = RawSourceMode::Embedded;
        check(exportPhotoJpeg(rawAssets, rawCrop, alternate,
                  nativePath(root.filePath(QStringLiteral("invalid-fallback.jpg"))))
                == JpegExportResult::SourceChanged, "A native crop incorrectly authorized a fallback.");

        MainWindow window;
        window.resize(1230, 900);
        window.show();
        checkSuccess(window.openCatalog(catalog), "Opening crop test catalog");
        auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
        auto* model = dynamic_cast<CatalogPhotoModel*>(list->model());
        const auto select = [&](const PhotoId& photo) {
            for (int row = 0; row < model->rowCount(); ++row) {
                const auto index = model->index(row, 0);
                if (model->photoAt(index)->photo.id() == photo)
                    list->setCurrentIndex(index);
            }
            list->setFocus(Qt::OtherFocusReason);
        };
        select(*uiPhoto);
        const auto button = [&](const char* name) { return window.findChild<QPushButton*>(QString::fromLatin1(name)); };
        auto* begin = button("beginCrop");
        auto* apply = button("applyCrop");
        auto* cancel = button("cancelCrop");
        auto* reset = button("resetCrop");
        auto* rotateLeft = button("rotateLeft");
        auto* rotateRight = button("rotateRight");
        auto* resetRotation = button("resetRotation");
        auto* nativeZoom = button("previewNative");
        auto* exportButton = button("exportJpeg");
        auto* view = dynamic_cast<PhotoPreviewView*>(window.findChild<QLabel*>(QStringLiteral("photoPreview")));
        auto* histogram = dynamic_cast<PhotoHistogramView*>(window.findChild<QWidget*>(QStringLiteral("photoHistogram")));
        const std::array<QSpinBox*, 4> precision {
            window.findChild<QSpinBox*>(QStringLiteral("cropLeft")),
            window.findChild<QSpinBox*>(QStringLiteral("cropTop")),
            window.findChild<QSpinBox*>(QStringLiteral("cropRight")),
            window.findChild<QSpinBox*>(QStringLiteral("cropBottom")) };
        auto* dimensions = window.findChild<QLabel*>(QStringLiteral("cropDimensions"));
        auto* fullFrame = button("cropFullFrame");
        check(dimensions && fullFrame && std::all_of(precision.begin(), precision.end(),
            [](auto* input) { return input != nullptr; }), "The crop precision controls are missing.");
        const auto key = [](int code, QString text = {}, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            auto* focused = QApplication::focusWidget();
            if (!focused)
                std::cerr << "No focus before sending key " << code << '\n';
            check(focused, "The keyboard fixture lost focus.");
            QKeyEvent down(QEvent::KeyPress, code, modifiers, text);
            QKeyEvent up(QEvent::KeyRelease, code, modifiers, text);
            QApplication::sendEvent(focused, &down);
            QApplication::sendEvent(focused, &up);
        };
        const auto focusIs = [](QWidget* widget) {
            auto* focused = QApplication::focusWidget();
            return focused == widget || (focused && widget->isAncestorOf(focused));
        };
        const auto tabTo = [&](QWidget* widget) {
            for (int i = 0; i < 100 && !focusIs(widget); ++i) {
                if (!QApplication::focusWidget())
                    std::cerr << "No focus while navigating to " << widget->objectName().toStdString() << '\n';
                key(Qt::Key_Tab);
            }
            check(focusIs(widget), "A crop control was unreachable by Tab.");
        };
        const auto activate = [&](QPushButton* control) {
            tabTo(control);
            key(Qt::Key_Space, QStringLiteral(" "));
        };
        const auto enterEdge = [&](std::size_t index, int value) {
            tabTo(precision[index]);
            key(Qt::Key_A, QStringLiteral("a"), Qt::ControlModifier);
            for (const auto digit : QString::number(value))
                key(Qt::Key_0 + digit.digitValue(), QString(digit));
            key(Qt::Key_Return);
        };
        const auto checkEdges = [&](CropEdges expected) {
            const std::array<int, 4> values { expected.left, expected.top, expected.right, expected.bottom };
            check(view->draftCrop() == expected, "Precision controls selected incorrect source pixel edges.");
            for (std::size_t i = 0; i < values.size(); ++i)
                check(precision[i]->value() == values[i], "Numeric edges drifted from the preview draft.");
            check(dimensions->text() == QStringLiteral("%1 x %2 px")
                .arg(expected.right - expected.left).arg(expected.bottom - expected.top),
                "The displayed crop dimensions are incorrect.");
        };
        const auto original = readFixture(uiPath);
        const auto id = library->variantsForPhoto(*uiPhoto).front().key.id;
        waitFor([&] { return begin->isEnabled(); }, "Crop mode was unavailable.");
        nativeZoom->click();
        waitFor([&] { return view->inspectionReady(); }, "Normal crop fixture did not zoom.");
        const auto fullImage = view->image();
        const auto originalCount = histogram->histogram().totalPixels;
        const auto mouse = [&](QEvent::Type type, QPoint position) {
            const bool moving = type == QEvent::MouseMove;
            const bool releasing = type == QEvent::MouseButtonRelease;
            QMouseEvent event(type, QPointF(position), moving ? Qt::NoButton : Qt::LeftButton,
                releasing ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(view, &event);
        };
        const auto bounds = [&] {
            const QRectF area = view->contentsRect();
            const auto size = view->image().size();
            // The fixture fits without a reduced proxy in the interactive JPEG portion.
            const auto scale = std::min({ area.width() / size.width(), area.height() / size.height(),
                1.0 / view->devicePixelRatioF() });
            const QSizeF fitted(size.width() * scale, size.height() * scale);
            return QRectF(area.center() - QPointF(fitted.width() / 2, fitted.height() / 2), fitted).toRect();
        };
        const auto drag = [&](bool timed) {
            QApplication::processEvents();
            const auto image = bounds();
            const auto start = image.topLeft() + QPoint(image.width() / 5, image.height() / 5);
            const auto end = image.topLeft() + QPoint(image.width() * 4 / 5, image.height() * 4 / 5);
            mouse(QEvent::MouseButtonPress, start);
            QElapsedTimer timer;
            timer.start();
            if (timed) {
                for (int i = 1; i <= 80; ++i) {
                    mouse(QEvent::MouseMove, start + (end - start) * i / 80);
                    view->repaint();
                }
            }
            mouse(QEvent::MouseButtonRelease, end);
            return timer.nsecsElapsed() / 1e6;
        };
        window.activateWindow();
        list->setFocus();
        auto* metadataStatus = window.findChild<QLabel*>(QStringLiteral("assetMetadataStatus"));
        auto* metadata = metadataStatus
            ? dynamic_cast<AssetMetadataView*>(metadataStatus->parentWidget()) : nullptr;
        check(metadata, "The crop fixture did not expose its metadata view.");
        waitFor([&] { return !metadata->discoveryRunning(); },
            "Metadata discovery did not settle before the recipe write audit.");
        SqliteDatabase audit(nativePath(catalog));
        audit.execute("CREATE TABLE precision_writes(count INTEGER NOT NULL);"
                      "INSERT INTO precision_writes VALUES(0);"
                      "CREATE TRIGGER audit_precision AFTER UPDATE OF crop ON photo_variants "
                      "BEGIN UPDATE precision_writes SET count = count + 1; END;");
        activate(begin);
        check(focusIs(precision.front()), "Crop did not focus the first edge.");
        checkEdges({ 0, 0, 401, 251 });
        for (std::size_t i = 0; i < precision.size(); ++i) {
            tabTo(precision[i]);
            key(i < 2 ? Qt::Key_Up : Qt::Key_Down);
        }
        checkEdges({ 1, 1, 400, 250 });
        enterEdge(0, 37);
        enterEdge(1, 19);
        enterEdge(2, 312);
        enterEdge(3, 201);
        checkEdges({ 37, 19, 312, 201 });
        auto* edgeText = precision[3]->findChild<QLineEdit*>();
        check(edgeText, "The standard edge spin box has no text editor.");
        edgeText->setText(QStringLiteral("9999"));
        key(Qt::Key_Return);
        checkEdges({ 37, 19, 312, 201 });
        key(Qt::Key_A, QStringLiteral("a"), Qt::ControlModifier);
        key(Qt::Key_X, QStringLiteral("x"));
        key(Qt::Key_Return);
        checkEdges({ 37, 19, 312, 201 });
        activate(fullFrame);
        checkEdges({ 0, 0, 401, 251 });
        enterEdge(0, 400);
        enterEdge(1, 250);
        checkEdges({ 400, 250, 401, 251 });
        // Each inward adjustment is blocked at the single-pixel limit.
        for (std::size_t i = 0; i < precision.size(); ++i) {
            tabTo(precision[i]);
            key(i < 2 ? Qt::Key_Up : Qt::Key_Down);
            checkEdges({ 400, 250, 401, 251 });
        }
        check(!exportButton->isEnabled() && library->variant(id).recipe == edits
                && histogram->histogram().totalPixels == originalCount,
            "Keyboard draft changes affected saved edits, histogram or export.");
        activate(cancel);
        waitFor([&] { return !view->draftCrop() && !precision.front()->isVisible()
                && exportButton->isEnabled(); }, "Keyboard Cancel did not restore the committed preview.");
        {
            auto writes = audit.prepare("SELECT count FROM precision_writes;");
            check(writes.step() && writes.columnInt(0) == 0,
                "The keyboard draft attempted to persist the recipe.");
        }
        audit.execute("DROP TRIGGER audit_precision; DROP TABLE precision_writes;");

        begin->click();
        check(!view->nativeZoom(), "MainWindow entered a crop draft at 100%.");
        const auto dragMs = drag(true);
        const auto dragEdges = *view->draftCrop();
        checkEdges(dragEdges);
        tabTo(precision[2]);
        key(Qt::Key_Up);
        checkEdges({ dragEdges.left, dragEdges.top, dragEdges.right + 1, dragEdges.bottom });
        key(Qt::Key_Down);
        checkEdges(dragEdges);
        check(!dragEdges.fullFrame(401, 251) && !exportButton->isEnabled()
                && histogram->histogram().totalPixels == originalCount && !library->variant(id).recipe.crop,
            "The draft modified saved state, histogram, or export authorization.");
        cancel->click();
        check(view->image() == fullImage && exportButton->isEnabled() && !view->nativeZoom(),
            "Cancelling crop changed the committed preview or left it zoomed.");
        begin->click();
        drag(false);
        // The viewport can resize while the rest of the lifecycle fixture settles.
        // Apply must preserve the current draft, including its exact numeric edges.
        const auto edges = *view->draftCrop();
        checkEdges(edges);
        const auto capture = [&](const QString& name) {
            if (!screenshots.isEmpty())
                check(window.grab().save(QDir(screenshots).filePath(name)), "Could not save crop screenshot.");
        };
        capture(QStringLiteral("crop-editing.png"));
        QElapsedTimer timer;
        timer.start();
        activate(apply);
        waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe.crop; },
            "The applied crop did not become authoritative.");
        const auto applyMs = timer.nsecsElapsed() / 1e6;
        const auto saved = library->variant(id).recipe;
        check(saved.crop->edges() == edges
                && histogram->histogram().totalPixels == static_cast<std::uint64_t>(
                    (edges.right - edges.left) * (edges.bottom - edges.top)),
            "The applied crop and committed histogram disagree.");
        capture(QStringLiteral("crop-applied.png"));
        const auto edited = loadEditedThumbnail(nativePath(catalog), *uiPhoto,
            ThumbnailCache::catalogNamespace(catalog), ThumbnailCache(root.filePath(QStringLiteral("crop-thumbnails"))));
        check(!edited.image.isNull() && edited.key && hasEffectiveEdit(saved)
                && thumbnailRecipeFingerprint(saved) != thumbnailRecipeFingerprint(edits),
            "The committed crop did not affect the edited thumbnail.");
        const auto croppedSize = view->image().size();
        const auto jpegPeak = peakWorkingSetMiB();
        auto* previewLoader = dynamic_cast<PhotoPreviewLoader*>(window.findChild<QObject*>(QStringLiteral("photoPreviewLoader")));
        check(previewLoader, "Rotation fixture has no preview loader.");
        const auto jpegLoads = previewLoader->sourceLoadCount();
        timer.restart();
        nativeZoom->click();
        rotateRight->click();
        waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe.rotation
                    == UserRotation::Clockwise90; }, "Clockwise rotation did not become authoritative.");
        const auto jpegRotationMs = timer.nsecsElapsed() / 1e6;
        const auto rotatedSaved = library->variant(id).recipe;
        check(rotatedSaved.crop == saved.crop && !view->nativeZoom() && previewLoader->sourceLoadCount() == jpegLoads
                && view->image().size() == croppedSize.transposed()
                && histogram->histogram().totalPixels == static_cast<std::uint64_t>(croppedSize.width()) * croppedSize.height(),
            "Rotation changed the crop or histogram, or failed to reset Fit.");
        capture(QStringLiteral("rotation-applied.png"));
        const auto rotatedTile = loadEditedThumbnail(nativePath(catalog), *uiPhoto,
            ThumbnailCache::catalogNamespace(catalog), ThumbnailCache(root.filePath(QStringLiteral("crop-thumbnails"))));
        check(rotatedTile.key && rotatedTile.key != edited.key && !rotatedTile.image.isNull(),
            "Rotation reused the unrotated edited-thumbnail key.");
        begin->click();
        waitFor([&] { return apply->isEnabled(); }, "Rotated crop draft did not open.");
        const CropEdges rotatedEdges { 251 - edges.bottom, edges.left, 251 - edges.top, edges.right };
        checkEdges(rotatedEdges);
        check(!rotateLeft->isEnabled() && !rotateRight->isEnabled() && !resetRotation->isEnabled(),
            "Rotation actions were available during a crop draft.");
        capture(QStringLiteral("rotation-crop-editing.png"));
        activate(nativeZoom);
        waitFor([&] { return view->inspectionReady(); }, "Rotated crop native inspection was unavailable.");
        enterEdge(0, rotatedEdges.left + 1);
        checkEdges({ rotatedEdges.left + 1, rotatedEdges.top, rotatedEdges.right, rotatedEdges.bottom });
        activate(apply);
        waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe.crop->edges().bottom
                    == edges.bottom - 1; }, "Rotated crop adjustment did not map to the original upright edge.");
        check(library->variant(id).recipe.rotation == UserRotation::Clockwise90,
            "Applying crop changed rotation.");
        begin->click();
        waitFor([&] { return apply->isEnabled(); }, "Rotated crop could not reopen.");
        enterEdge(0, rotatedEdges.left);
        activate(apply);
        waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe == rotatedSaved; },
            "Restoring the rotated draft did not preserve its source rectangle.");
        for (const auto rotation : { UserRotation::Clockwise180, UserRotation::Clockwise270, UserRotation::Identity }) {
            rotateRight->click();
            waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe.rotation == rotation; },
                "Four clockwise turns did not return to identity.");
        }
        check(library->variant(id).recipe == saved, "Four turns changed the saved recipe.");
        rotateLeft->click();
        waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe.rotation == UserRotation::Clockwise270; },
            "Rotate Left did not wrap to 270 degrees.");
        {
            SqliteDatabase database(nativePath(catalog));
            database.execute("CREATE TRIGGER reject_rotation BEFORE UPDATE OF rotation_v1 ON photo_variants "
                             "BEGIN SELECT RAISE(ABORT, 'injected rotation write failure'); END;");
            resetRotation->click();
            waitFor([&] { return window.statusBar()->currentMessage().contains(QStringLiteral("Could not save edit")); },
                "Failed rotation persistence was not reported.");
            database.execute("DROP TRIGGER reject_rotation;");
        }
        waitFor([&] { return exportButton->isEnabled(); }, "Failed rotation save did not restore the committed preview.");
        check(library->variant(id).recipe.rotation == UserRotation::Clockwise270
                && library->variant(id).recipe.crop == saved.crop,
            "Failed rotation persistence changed saved geometry.");
        resetRotation->click();
        waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe == saved; },
            "Reset Rotation did not preserve the saved crop.");
        std::cout << "JPEG rotation through preview ready: " << jpegRotationMs
                  << " ms, process peak before/after rotation fixture: " << jpegPeak << "/"
                  << peakWorkingSetMiB() << " MiB\n";
        begin->click();
        waitFor([&] { return apply->isEnabled(); }, "Reopening crop did not show the full source.");
        check(view->image() == fullImage && view->draftCrop() == saved.crop->edges(),
            "Reopened crop used a reduced or differently framed reference.");
        const auto middle = bounds().center();
        mouse(QEvent::MouseButtonPress, middle);
        mouse(QEvent::MouseButtonRelease, middle + QPoint(12, 8));
        check(!(*view->draftCrop() == edges), "Moving the crop did not change draft geometry.");
        cancel->click();
        begin->click();
        waitFor([&] { return apply->isEnabled(); }, "Could not prepare a crop resize.");
        const auto fullBounds = bounds();
        const QPoint corner = fullBounds.topLeft() + QPoint(
            qRound(edges.left * fullBounds.width() / 401.0),
            qRound(edges.top * fullBounds.height() / 251.0));
        mouse(QEvent::MouseButtonPress, corner);
        mouse(QEvent::MouseButtonRelease, corner + QPoint(14, 7));
        const auto resized = *view->draftCrop();
        checkEdges(resized);
        check(resized.left > edges.left && resized.top > edges.top && resized.right == edges.right
                && resized.bottom == edges.bottom, "Resizing the crop moved the opposite edge.");
        {
            SqliteDatabase database(nativePath(catalog));
            database.execute("CREATE TRIGGER reject_crop BEFORE UPDATE OF crop ON photo_variants "
                             "BEGIN SELECT RAISE(ABORT, 'injected crop write failure'); END;");
            window.statusBar()->clearMessage();
            apply->click();
            waitFor([&] { return window.statusBar()->currentMessage().contains(QStringLiteral("Could not save edit")); },
                "Failed crop persistence was not reported.");
            database.execute("DROP TRIGGER reject_crop;");
        }
        waitFor([&] { return exportButton->isEnabled(); }, "Failed crop persistence did not restore the preview.");
        check(library->variant(id).recipe == saved, "A failed crop save changed the committed recipe.");
        rotateRight->click();
        waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe == rotatedSaved; },
            "Rotation before reopening did not become authoritative.");
        begin->click();
        waitFor([&] { return apply->isEnabled(); }, "Could not start a draft before changing catalogs.");
        window.closeCatalog();
        checkSuccess(window.openCatalog(catalog), "Reopening crop catalog");
        select(*uiPhoto);
        waitFor([&] { return exportButton->isEnabled(); }, "Reopened crop did not become authoritative.");
        check(library->variant(id).recipe == rotatedSaved && !view->draftCrop(),
            "A discarded draft replaced the saved crop on catalog switching.");
        writeFixture(uiPath, bytes);
        button("refreshPreview")->click();
        waitFor([&] { return view->text().contains(QStringLiteral("Saved crop")); },
            "A changed source silently reused the stored crop.");
        check(!exportButton->isEnabled() && library->variant(id).recipe == rotatedSaved,
            "A stale crop became exportable or changed the saved recipe.");
        writeFixture(uiPath, original);
        activate(reset);
        waitFor([&] { return exportButton->isEnabled() && !library->variant(id).recipe.crop; },
            "Reset did not restore an uncropped preview.");
        check(library->variant(id).recipe.rotation == UserRotation::Clockwise90,
            "Reset Crop removed the saved rotation after source replacement.");
        resetRotation->click();
        waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe.rotation == UserRotation::Identity; },
            "Reset Rotation did not restore the source geometry.");
        check(library->variant(id).recipe == edits && readFixture(uiPath) == original,
            "Reset changed other edits or the original.");
        const auto minimum = view->minimumSize();
        const auto maximum = view->maximumSize();
        view->setFixedSize(161, 111);
        begin->click();
        nativeZoom->click();
        waitFor([&] { return view->inspectionReady(); }, "The panned crop fixture did not zoom.");
        const auto pivot = view->contentsRect().center();
        sendPreviewMouse(*view, QEvent::MouseButtonPress, pivot, Qt::MiddleButton);
        sendPreviewMouse(*view, QEvent::MouseButtonRelease, pivot + QPoint(1000, 1000), Qt::MiddleButton);
        waitFor([&] { return view->inspectionReady(); }, "The panned crop fixture did not settle.");
        const auto dpr = view->devicePixelRatioF();
        const auto offset = view->mapTo(&window, QPoint {});
        const auto paneCorner = view->contentsRect().topLeft() + offset;
        const auto sourceOrigin = QPointF(qCeil(paneCorner.x() * dpr), qCeil(paneCorner.y() * dpr)) / dpr
            - QPointF(offset);
        // Both axes overflow throughout the qualified 1x to 2x display scales.
        if (view->contentsRect().width() * dpr < 401 && view->contentsRect().height() * dpr < 251) {
            sendPreviewMouse(*view, QEvent::MouseButtonPress,
                sourceOrigin + QPointF(31, 28) / dpr, Qt::LeftButton);
            sendPreviewMouse(*view, QEvent::MouseButtonRelease,
                sourceOrigin + QPointF(123, 107) / dpr, Qt::LeftButton);
            checkEdges({ 31, 28, 123, 107 });
            const auto inspected = view->inspectionRenderCount();
            tabTo(precision[0]);
            key(Qt::Key_Up);
            tabTo(precision[1]);
            key(Qt::Key_Down);
            tabTo(precision[2]);
            key(Qt::Key_Up);
            tabTo(precision[3]);
            key(Qt::Key_Down);
            checkEdges({ 32, 27, 124, 106 });
            check(view->nativeZoom() && view->inspectionRenderCount() == inspected,
                "Numerical changes at 100% requested a new inspection render.");
            activate(apply);
            waitFor([&] { return exportButton->isEnabled() && library->variant(id).recipe.crop; },
                "The panned crop was not saved.");
            check(library->variant(id).recipe.crop->edges() == CropEdges { 32, 27, 124, 106 }
                    && !view->nativeZoom(), "Apply saved the wrong panned pixel edges or kept 100%.");
            const auto originalVariant = library->variant(id).recipe;
            nativeZoom->click();
            check(view->nativeZoom(), "Could not inspect the committed crop before switching variants.");
            button("createVirtualCopy")->click();
            waitFor([&] { return exportButton->isEnabled() && library->variantsForPhoto(*uiPhoto).size() == 2; },
                "The copied crop did not become authoritative.");
            check(!view->nativeZoom() && readFixture(uiPath) == original,
                "A Variant change kept zoom or navigation changed the original.");
            const auto copyId = library->variantsForPhoto(*uiPhoto).back().key.id;
            activate(begin);
            waitFor([&] { return apply->isEnabled(); }, "The virtual copy precision editor did not open.");
            checkEdges({ 32, 27, 124, 106 });
            enterEdge(0, 33);
            checkEdges({ 33, 27, 124, 106 });
            check(library->variant(copyId).recipe == originalVariant
                    && library->variant(id).recipe == originalVariant,
                "The precision draft changed a committed Variant.");
            activate(apply);
            waitFor([&] { return exportButton->isEnabled()
                    && library->variant(copyId).recipe.crop
                    && library->variant(copyId).recipe.crop->edges().left == 33; },
                "The virtual copy precision crop did not save.");
            check(library->variant(id).recipe == originalVariant,
                "Precision editing a virtual copy changed the default Variant.");
            activate(reset);
            waitFor([&] { return exportButton->isEnabled() && !library->variant(copyId).recipe.crop; },
                "Keyboard Reset did not remove the virtual copy crop.");
            check(library->variant(id).recipe == originalVariant,
                "Keyboard Reset changed the default Variant.");
        }
        else
            cancel->click();
        view->setMinimumSize(minimum);
        view->setMaximumSize(maximum);
        select(*rotatedPhoto);
        waitFor([&] { return begin->isEnabled() && view->image().size() == QSize(251, 401); },
            "The rotated JPEG precision fixture did not load.");
        const auto rotatedOriginal = readFixture(rotatedPath);
        const auto rotatedId = library->variantsForPhoto(*rotatedPhoto).front().key.id;
        activate(begin);
        checkEdges({ 0, 0, 251, 401 });
        enterEdge(0, 17);
        enterEdge(1, 23);
        enterEdge(2, 77);
        enterEdge(3, 84);
        checkEdges({ 17, 23, 77, 84 });
        activate(apply);
        waitFor([&] { return exportButton->isEnabled() && library->variant(rotatedId).recipe.crop; },
            "Keyboard-only crop creation did not save the rotated JPEG.");
        const auto rotatedRecipe = library->variant(rotatedId).recipe;
        const auto rotatedAssets = library->assetsForPhoto(*rotatedPhoto);
        const auto rotatedSource = readPhotoForExport(rotatedAssets, rotatedRecipe);
        const auto rotatedOutput = root.filePath(QStringLiteral("crop-precision-rotated.jpg"));
        check(rotatedRecipe.crop->edges() == CropEdges { 17, 23, 77, 84 }
                && histogram->histogram().totalPixels == 60 * 61
                && rotatedSource.source
                && exportPhotoJpeg(rotatedAssets, rotatedRecipe, *rotatedSource.source,
                       nativePath(rotatedOutput)) == JpegExportResult::Published
                && QImage(rotatedOutput).size() == QSize(60, 61),
            "The keyboard crop did not export the exact upright JPEG dimensions.");
        activate(reset);
        waitFor([&] { return exportButton->isEnabled() && !library->variant(rotatedId).recipe.crop; },
            "Keyboard Reset did not restore the rotated JPEG.");
        check(readFixture(rotatedPath) == rotatedOriginal, "Precision cropping changed the original JPEG.");
        select(rawPhoto);
        waitFor([&] { return begin->isEnabled() && histogram->histogram().totalPixels
                    == static_cast<std::uint64_t>(rawWidth) * rawHeight; },
            "The native crop interaction fixture was not ready.");
        const auto beforeRawCropPeak = peakWorkingSetMiB();
        const auto parked = root.filePath(QStringLiteral("crop-native-parked.dng"));
        check(QFile::rename(rawPath, parked), "Could not temporarily hide the synthetic RAW.");
        activate(begin);
        checkEdges({ 0, 0, rawHeight, rawWidth });
        activate(nativeZoom);
        waitFor([&] { return view->inspectionReady(); }, "The native RAW precision editor did not zoom.");
        const auto draftWorking = view->workingPreview();
        const auto rawInspection = view->inspectionRenderCount();
        const auto rawId = library->variantsForPhoto(rawPhoto).front().key.id;
        const auto rawOriginalRecipe = library->variant(rawId).recipe;
        enterEdge(0, rawEdges.left);
        enterEdge(1, rawEdges.top);
        enterEdge(2, rawEdges.right);
        enterEdge(3, rawEdges.bottom);
        checkEdges(rawEdges);
        tabTo(precision[0]);
        QElapsedTimer precisionTimer;
        const auto beforePrecisionPeak = peakWorkingSetMiB();
        precisionTimer.start();
        for (int nudge = 0; nudge < 100; ++nudge) {
            key(Qt::Key_Up);
            view->repaint();
            key(Qt::Key_Down);
            view->repaint();
        }
        const auto precisionMs = precisionTimer.nsecsElapsed() / 1e6;
        const auto afterPrecisionPeak = peakWorkingSetMiB();
        checkEdges(rawEdges);
        check(view->workingPreview() == draftWorking && view->inspectionRenderCount() == rawInspection
                && library->variant(rawId).recipe == rawOriginalRecipe
                && histogram->histogram().totalPixels == static_cast<std::uint64_t>(rawWidth) * rawHeight
                && !exportButton->isEnabled(),
            "RAW precision adjustments requested rendering or changed the committed composition.");
        timer.restart();
        activate(apply);
        waitFor([&] {
            return exportButton->isEnabled() && library->variantsForPhoto(rawPhoto).front().recipe.crop;
        }, "A crop-only edit tried to redevelop the hidden RAW.");
        const auto rawApplyMs = timer.nsecsElapsed() / 1e6;
        const auto rawRotationPeak = peakWorkingSetMiB();
        const auto rawLoads = previewLoader->sourceLoadCount();
        timer.restart();
        rotateRight->click();
        waitFor([&] { return exportButton->isEnabled() && library->variant(rawId).recipe.rotation == UserRotation::Clockwise90; },
            "Rotation-only edit tried to reload or redevelop the hidden RAW.");
        const auto rawRotationMs = timer.nsecsElapsed() / 1e6;
        check(view->image().size() == QSize(127, 68) && previewLoader->sourceLoadCount() == rawLoads
                && library->variant(rawId).recipe.crop->edges() == rawEdges,
            "Oriented RAW rotation changed the source crop.");
        std::cout << "RAW rotation through preview ready: " << rawRotationMs
                  << " ms, process peak before/after rotation: " << rawRotationPeak << "/"
                  << peakWorkingSetMiB() << " MiB (source hidden, zero source reloads)\n";
        reset->click();
        waitFor([&] { return exportButton->isEnabled() && !library->variant(rawId).recipe.crop; },
            "Reset Crop on rotated RAW could not reuse its developed raster.");
        check(library->variant(rawId).recipe.rotation == UserRotation::Clockwise90,
            "Reset Crop changed the saved rotation.");
        begin->click();
        waitFor([&] { return apply->isEnabled(); }, "Rotated RAW full-frame crop did not become ready.");
        enterEdge(0, rawWidth - rawEdges.bottom);
        enterEdge(1, rawEdges.left);
        enterEdge(2, rawWidth - rawEdges.top);
        enterEdge(3, rawEdges.right);
        apply->click();
        waitFor([&] { return exportButton->isEnabled() && library->variant(rawId).recipe.crop; },
            "Rotated RAW crop could not save.");
        check(library->variant(rawId).recipe.crop->edges() == rawEdges,
            "Rotated RAW crop controls saved the wrong upright source rectangle.");
        resetRotation->click();
        waitFor([&] { return exportButton->isEnabled() && library->variant(rawId).recipe.rotation == UserRotation::Identity; },
            "RAW Reset Rotation could not reuse the hidden developed raster.");
        timer.restart();
        activate(begin);
        waitFor([&] { return apply->isEnabled(); }, "Reopening the native draft tried to redevelop the hidden RAW.");
        const auto reopenMs = timer.nsecsElapsed() / 1e6;
        checkEdges(rawEdges);
        activate(cancel);
        check(QFile::rename(parked, rawPath) && readFixture(rawPath) == rawBytes,
            "The native crop interaction did not preserve RAW bytes.");
        const auto rawPrecisionOutput = root.filePath(QStringLiteral("crop-precision-raw.jpg"));
        check(library->variant(rawId).recipe.crop->edges() == rawEdges
                && exportPhotoJpeg(rawAssets, library->variant(rawId).recipe, *raw.source,
                       nativePath(rawPrecisionOutput), {}, raw.rawRaster) == JpegExportResult::Published
                && QImage(rawPrecisionOutput).size() == QSize(68, 127),
            "The keyboard RAW crop did not export the exact upright dimensions.");
        std::cout << "Crop overlay 80 moves and paints: " << dragMs
                  << " ms, JPEG apply through preview ready: " << applyMs
                  << " ms, native RAW apply through preview ready: " << rawApplyMs
                  << " ms, RAW draft reopen: " << reopenMs << " ms, process peak before/after RAW crop: "
                  << beforeRawCropPeak << "/" << peakWorkingSetMiB() << " MiB\n";
        std::cout << "200 keyboard nudges and paints: " << precisionMs
                  << " ms, inspection jobs during adjustments: "
                  << "0, process peak before/after nudges: " << beforePrecisionPeak << "/"
                  << afterPrecisionPeak << " MiB\n";
        window.closeCatalog();
    }

} // namespace

int main(int argc, char** argv)
{
#if defined(_WIN32) && defined(_DEBUG)
    _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_FILE);
    _CrtSetReportFile(_CRT_ASSERT, _CRTDBG_FILE_STDERR);
#endif
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    afterimage::frontend::StudyApplication application { argc, argv };
    try {
        if (argc >= 2 && (QString::fromLocal8Bit(argv[1]) == "--production-native-check"
                || QString::fromLocal8Bit(argv[1]) == "--production-native-study"))
            return afterimage::frontend::runProductionNativeStudy(application,
                QApplication::arguments().mid(1));
        if (argc == 5 && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--qualify-half-size")) {
            const auto mode = QString::fromLocal8Bit(argv[4]);
            check(mode == QStringLiteral("half") || mode == QStringLiteral("full")
                    || mode == QStringLiteral("rows"),
                "Unknown RAW qualification mode.");
            return runHalfSizeQualification(QString::fromLocal8Bit(argv[2]),
                QString::fromLocal8Bit(argv[3]), mode);
        }
        if (argc == 4 && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--compare-half-size")) {
            compareHalfSizeQualification(
                QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[3]));
            return 0;
        }
        if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--navigation-geometry") {
            checkNavigationView();
            std::cout << "Preview navigation geometry passed.\n";
            return 0;
        }
        if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--comparison-check") {
            checkComparisonView();
            return 0;
        }
        if (argc == 2 && QString::fromLocal8Bit(argv[1]) == "--straightening-check") {
            QTemporaryDir fixtures;
            check(fixtures.isValid(),"Could not create straightening fixtures.");
            checkStraightening(fixtures);
            std::cout << "Straightening reference and lifecycle checks passed.\n";
            return 0;
        }
        const auto command = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString {};
        if (command == "--native-check" || command == "--native-study" || command == "--memory-study")
            return afterimage::qualification::runNativeStudy(QApplication::arguments().mid(1));
        if (command == "--spatial-check") { afterimage::qualification::runSpatialCheck(); return 0; }
        if (command == "--sharpen-study" || command == "--noise-study" || command == "--spatial-study") {
            QStringList arguments;
            for (int i=2;i<argc;++i) arguments << QString::fromLocal8Bit(argv[i]);
            if (command == "--spatial-study") return afterimage::qualification::runSpatialStudy(arguments);
            return command == "--noise-study" ? afterimage::qualification::runNoiseStudy(arguments) : afterimage::qualification::runSharpeningStudy(arguments);
        }
        if (argc == 2 && command == "--icc-readiness-check") {
            for (const bool switchSource : { false, true }) {
                QTemporaryDir fixtures;
                check(fixtures.isValid(), "Could not create ICC readiness fixtures.");
                afterimage::frontend::MainWindow window;
                auto* list = window.findChild<QListView*>(QStringLiteral("photoList"));
                auto* thumbnails = list ? dynamic_cast<afterimage::frontend::ThumbnailDelegate*>(list->itemDelegate()) : nullptr;
                check(thumbnails, "The ICC readiness check needs the grid delegate.");
                thumbnails->setPersistentCache(afterimage::frontend::ThumbnailCache(
                    fixtures.filePath(QStringLiteral("grid-cache"))));
                thumbnails->setEditedPersistentCache(afterimage::frontend::ThumbnailCache(
                    fixtures.filePath(QStringLiteral("grid-edited-cache")), afterimage::frontend::editedThumbnailBudget));
                window.show();
                QString previousCatalog;
                if (switchSource) {
                    const auto source = fixtures.filePath(QStringLiteral("previous-source.jpg"));
                    previousCatalog = fixtures.filePath(QStringLiteral("previous.db"));
                    {
                        QImage fixture { 4000, 3000, QImage::Format_RGB888 };
                        fixture.fill(Qt::darkBlue);
                        check(fixture.save(source, "JPEG"), "Could not create the previous ICC source.");
                    }
                    auto session = afterimage::LibrarySession::create(afterimage::frontend::nativePath(previousCatalog));
                    (void)session->importPlan(session->previewImport({ afterimage::frontend::nativePath(source) }));
                }
                checkColorManagement(window, fixtures, true, previousCatalog);
            }
            std::cout << "ICC readiness and in-flight source switch checks passed.\n";
            return 0;
        }
        if(argc==3 && command=="--batch-export-roll-study") {
            studyBatchRollExport(QString::fromLocal8Bit(argv[2]));
            return 0;
        }
        if (argc==4 && command=="--batch-export-study") {
            studyBatchJpegExport(QString::fromLocal8Bit(argv[2]),QString::fromLocal8Bit(argv[3]));
            return 0;
        }
        if (argc==2 && command=="--batch-export-check") {
            QTemporaryDir fixtures;
            check(fixtures.isValid(),"Could not create batch export fixtures.");
            afterimage::frontend::MainWindow window;
            window.show();
            checkBatchJpegExport(window,fixtures);
            return 0;
        }
        if(argc==2 && command=="--film-roll-check") {
            QTemporaryDir fixtures;
            check(fixtures.isValid(),"Could not create film roll fixtures.");
            afterimage::frontend::MainWindow window;
            window.show();
            checkManualFilmRolls(window,fixtures);
            return 0;
        }
        if (argc == 2 && command == "--undo-redo-check") {
            QTemporaryDir fixtures;
            check(fixtures.isValid(), "Could not create undo fixtures.");
            afterimage::frontend::MainWindow window;
            window.show();
            checkUndoRedo(window, fixtures);
            return 0;
        }
        if (argc == 4 && command == "--negative-probe")
            return studyFilmNegative(QString::fromLocal8Bit(argv[2]),QString::fromLocal8Bit(argv[3]),{});
        if (argc == 2 && command == "--sharpen-production-check") {
            QTemporaryDir fixtures; check(fixtures.isValid(), "Could not create sharpening fixtures.");
            checkProductionSharpening(fixtures); return 0;
        }
        if (argc == 2 && command == "--negative-production-check") {
            QTemporaryDir fixtures;
            check(fixtures.isValid(),"Could not create negative production fixtures.");
            checkFilmNegativeProduction(fixtures);
            return 0;
        }
        if (argc == 3 && command == "--negative-synthetic")
            return studySyntheticFilmNegative(QString::fromLocal8Bit(argv[2]));
        if ((argc == 9 || argc == 10) && (command == "--negative-study" || command == "--negative-production-study")) {
            QStringList arguments;
            for (int i=4;i<argc;++i) arguments << QString::fromLocal8Bit(argv[i]);
            return studyFilmNegative(QString::fromLocal8Bit(argv[2]),QString::fromLocal8Bit(argv[3]),arguments,command == "--negative-production-study");
        }
        if (argc == 2 && (command == "--highlights-shadows-check" || command == "--saturation-vibrance-check")) {
            QTemporaryDir fixtures;
            check(fixtures.isValid(), "Could not create tonal fixtures.");
            checkTonalControls(fixtures, command == "--saturation-vibrance-check");
            std::cout << "Tonal control lifecycle checks passed.\n";
            return 0;
        }
        if ((argc == 4 || (argc == 5 && QString::fromLocal8Bit(argv[4]) == "--no-straightening"))
            && (command == "--highlights-shadows-study" || command == "--saturation-vibrance-study")) {
#ifdef _WIN32
            const auto font = QFontDatabase::addApplicationFont(
                QDir(qEnvironmentVariable("SystemRoot"))
                    .filePath(QStringLiteral("Fonts/segoeui.ttf")));
            const auto families = QFontDatabase::applicationFontFamilies(font);
            if (!families.empty())
                QApplication::setFont(QFont(families.front(), 9));
#endif
            exerciseTonalControls(QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[3]),
                argc == 4, command == "--saturation-vibrance-study");
            return 0;
        }
        if (argc == 4 && QString::fromLocal8Bit(argv[1]) == "--straightening-study") {
#ifdef _WIN32
            const auto font = QFontDatabase::addApplicationFont(
                QDir(qEnvironmentVariable("SystemRoot"))
                    .filePath(QStringLiteral("Fonts/segoeui.ttf")));
            const auto families = QFontDatabase::applicationFontFamilies(font);
            if (!families.empty())
                QApplication::setFont(QFont(families.front(), 9));
#endif
            measureStraightening(QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[3]));
            return 0;
        }
        if ((argc == 3 || argc == 4) && (QString::fromLocal8Bit(argv[1]) == "--navigation-study"
            || QString::fromLocal8Bit(argv[1]) == "--comparison-study")) {
#ifdef _WIN32
            if (argc == 4) {
                const auto font = QFontDatabase::addApplicationFont(
                    QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("Fonts/segoeui.ttf")));
                const auto families = QFontDatabase::applicationFontFamilies(font);
                if (!families.empty())
                    QApplication::setFont(QFont(families.front(), 9));
            }
#endif
            measureNavigation(QString::fromLocal8Bit(argv[2]),
                argc == 4 ? QString::fromLocal8Bit(argv[3]) : QString {},
                QString::fromLocal8Bit(argv[1]) == "--comparison-study");
            return 0;
        }
        if ((argc == 3 || argc == 4) && QString::fromLocal8Bit(argv[1]) == "--rotation-study") {
#ifdef _WIN32
            if (argc == 4) {
                const auto font = QFontDatabase::addApplicationFont(
                    QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("Fonts/segoeui.ttf")));
                const auto families = QFontDatabase::applicationFontFamilies(font);
                if (!families.empty())
                    QApplication::setFont(QFont(families.front(), 9));
            }
#endif
            measureRotation(QString::fromLocal8Bit(argv[2]), argc == 4 ? QString::fromLocal8Bit(argv[3]) : QString {});
            return 0;
        }
        if ((argc == 2 || argc == 3) && QString::fromLocal8Bit(argv[1]) == "--crop-study") {
            QTemporaryDir fixtures;
            check(fixtures.isValid(), "Could not create crop fixtures.");
#ifdef _WIN32
            if (argc == 3) {
                const auto font = QFontDatabase::addApplicationFont(
                    QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("Fonts/segoeui.ttf")));
                const auto families = QFontDatabase::applicationFontFamilies(font);
                if (!families.empty())
                    QApplication::setFont(QFont(families.front(), 9));
            }
#endif
            checkCrop(fixtures, argc == 3 ? QString::fromLocal8Bit(argv[2]) : QString {}, true);
            return 0;
        }
        if (argc >= 2 && argc <= 5
            && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--measure-fallback-latency")) {
            QTemporaryDir fixtures;
            check(fixtures.isValid(), "Could not create the fallback fixture directory.");
            afterimage::frontend::MainWindow window;
            window.show();
            const bool realistic = argc >= 3 && QString::fromLocal8Bit(argv[2]) == "realistic";
            check(argc == 2 || realistic, "Unknown fallback workload.");
            const auto study = argc >= 4 ? QString::fromLocal8Bit(argv[3]) : QString();
            check(study.isEmpty() || study == "baseline" || study == "qt" || study == "cancel"
                    || study == "combined" || study == "cng" || study == "cng-cancel"
                    || study == "micro" || study == "publication-baseline" || study == "early",
                "Unknown source queue study.");
            const bool idle = argc == 5 && QString::fromLocal8Bit(argv[4]) == "idle";
            check(argc != 5 || idle, "Unknown contention mode.");
            checkEditedThumbnails(window, fixtures, true, realistic, study, idle);
            return 0;
        }
        if (argc == 3
            && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--measure-thumbnail-sha256")) {
            measureThumbnailVerification(QString::fromLocal8Bit(argv[2]));
            return 0;
        }
        if (argc == 3
            && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--measure-edited-thumbnail")) {
            measureEditedThumbnail(QString::fromLocal8Bit(argv[2]));
            return 0;
        }
        if (argc == 3 && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--verify-raw-metadata"))
            return qualifyRawMetadata(QString::fromLocal8Bit(argv[2]));
        if (argc == 4) {
            const auto action = QString::fromLocal8Bit(argv[1]);
            if (action == QStringLiteral("--qualify-raw") || action == QStringLiteral("--verify-raw")) {
                return qualifyRaw(QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[3]),
                    action == QStringLiteral("--qualify-raw"));
            }
        }
        QTemporaryDir root { QDir::tempPath() + QStringLiteral("/dd-shell-XXXXXX") };
        check(root.isValid(), "Cannot create the test directory.");
        afterimage::frontend::MainWindow window;
        auto* gridList = window.findChild<QListView*>(QStringLiteral("photoList"));
        auto* gridThumbnails = gridList
            ? dynamic_cast<afterimage::frontend::ThumbnailDelegate*>(gridList->itemDelegate())
            : nullptr;
        check(gridThumbnails, "The lifecycle fixture needs the grid delegate.");
        gridThumbnails->setPersistentCache(
            afterimage::frontend::ThumbnailCache(root.filePath(QStringLiteral("grid-cache"))));
        gridThumbnails->setEditedPersistentCache(
            afterimage::frontend::ThumbnailCache(root.filePath(QStringLiteral("grid-edited-cache")),
                afterimage::frontend::editedThumbnailBudget));
        window.show();
        auto* close = window.findChild<QAction*>(QStringLiteral("closeCatalogAction"));
        check(close && !close->isEnabled(), "Close Catalog should be disabled at startup.");

        const auto unicodeName = QString::fromUtf8(u8"caf\u00e9 \u65e5\u672c.db");
        const auto first = root.filePath(unicodeName);
        const auto second = root.filePath(QStringLiteral("another.db"));
        const auto missing = root.filePath(QStringLiteral("missing.db"));
        checkSuccess(window.createCatalog(first), "Creating the Unicode catalog");
        const auto firstPath = window.catalogPath();
        check(afterimage::frontend::nativePath(firstPath) == afterimage::frontend::nativePath(first),
            "The created catalog path lost Unicode characters.");
        check(close->isEnabled(), "Close Catalog should be enabled for an open catalog.");
        check(window.windowTitle().contains(unicodeName),
            "The window title does not show the current catalog name.");

        check(!window.openCatalog(missing).isEmpty(), "Opening a missing path should fail.");
        check(!QFile::exists(missing), "Open created a missing database.");
        check(window.catalogPath() == firstPath, "A failed Open replaced the current catalog.");
        const auto collision = window.createCatalog(first);
        check(collision.contains(QStringLiteral("already exists")),
            "Creating over an occupied path should report a collision.");
        check(window.catalogPath() == firstPath, "A failed New replaced the current catalog.");

        const auto oversized
            = root.filePath(QString(300, QLatin1Char('x')) + QStringLiteral(".db"));
        check(window.createCatalog(oversized).contains(QStringLiteral("shorter")),
            "A path-limit failure should suggest choosing a shorter path.");
        check(window.openCatalog(oversized).contains(QStringLiteral("shorter")),
            "An open failure should explain how to retry a long path.");
        check(window.catalogPath() == firstPath,
            "A path-limit failure replaced the current catalog.");

        checkSuccess(window.createCatalog(second), "Creating the second catalog");
        check(window.catalogPath() != firstPath,
            "Creating the second catalog did not switch sessions.");
        checkSuccess(window.openCatalog(first), "Reopening the Unicode catalog");
        check(window.catalogPath() == firstPath, "Reopening selected the wrong catalog.");
        close->trigger();
        check(window.catalogPath().isEmpty(), "Close Catalog left a session active.");
        check(!close->isEnabled(), "Close Catalog should be disabled after closing.");
        check(
            QFile::exists(first) && QFile::exists(second), "Close Catalog removed a catalog file.");
        checkBrowser(window, root, second);
        checkAssetMetadata(window, root);
        checkManualCollections(window, root);
        checkManualFilmRolls(window, root);
        checkUndoRedo(window, root);
        checkBatchJpegExport(window, root);
        checkBatchMetadata(window, root);
        checkImportPreview(window, root, first);
        checkImportExecution(window, root, second);
        checkManagedCopy(window, root);
        checkImportRecovery(window, root, first);
        checkAssetRelink(window, root);
        checkJpegPreviews(window, root, first);
        checkRawPreviews(window, root, first);
        checkExposureAndJpegExport(window, root);
        checkRenderedWhiteBalance(window, root);
        checkMasterToneCurve(window, root);
        checkEditVariants(window, root);
        checkNativeRaw(window, root);
        checkThumbnailVerification(root);
        checkEditedThumbnails(window, root);
        checkRawMetadataTimestamps();
        checkRawMetadataBranding();
        checkRawCaptureSettings();
        checkRawLensMetadata();
        checkRawMetadataPersistence(window, root);
        checkLegacyHistogram();
        checkJpegExportPublication(root);
        checkOrientedJpegExport(root);
        checkNavigationView();
        checkComparisonView();
        checkCrop(root);
        checkStraightening(root);
        checkTonalControls(root);
        checkTonalControls(root, true);
        checkFilmNegativeProduction(root);
        checkProductionSharpening(root);
        afterimage::qualification::runSpatialCheck();
        checkMaximumJpegExport(root);
        checkThumbnailCache(root);
        checkColorManagement(window, root);
        checkPhotoCulling(window, root);
        return 0;
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
