#include "application/library_session.hpp"
#include "application/metadata_discovery_batch.hpp"
#include "core/file_hasher.hpp"
#include "frontend/batch_export.hpp"
#include "frontend/catalog_photo_model.hpp"
#include "frontend/film_negative_dialog.hpp"
#include "frontend/main_window.hpp"
#include "frontend/managed_render.hpp"
#include "frontend/photo_histogram_view.hpp"
#include "frontend/qt_path.hpp"
#include "imaging/straightening.hpp"
#include "imaging/jpeg_icc.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QListView>
#include <QPushButton>
#include <QSpinBox>
#include <QStatusBar>
#include <QTimer>

#include <algorithm>
#include <iostream>
#include <stdexcept>

using namespace afterimage;
using namespace afterimage::frontend;

namespace {
    void require(bool condition, const char* message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    void waitFor(const std::function<bool()>& ready, const char* message, int deadlineMs = 60000)
    {
        if (ready()) return;
        QEventLoop loop;
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, &loop, [&] { if (ready()) loop.quit(); });
        QTimer::singleShot(deadlineMs, &loop, &QEventLoop::quit);
        poll.start(15);
        loop.exec();
        require(ready(), message);
    }

    void mkdir(const QString& directory) { require(QDir().mkpath(directory), "Could not create qualification directory."); }

    QByteArray bytes(const QString& path)
    {
        QFile file(path);
        require(file.open(QIODevice::ReadOnly), "Could not read qualification file.");
        return file.readAll();
    }

    void write(const QString& path, const QByteArray& data)
    {
        QFile file(path);
        require(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(), "Could not write qualification fixture.");
    }

    template <typename Widget> Widget* widget(QWidget& window, const char* name)
    {
        auto* item = dynamic_cast<Widget*>(window.findChild<QObject*>(QString::fromLatin1(name)));
        require(item != nullptr, name);
        return item;
    }

    void open(MainWindow& window, const QString& catalog)
    {
        const auto error = window.openCatalog(catalog);
        if (!error.isEmpty()) throw std::runtime_error(error.toStdString());
    }

    void select(MainWindow& window, const PhotoId& photo)
    {
        auto* list = widget<QListView>(window, "photoList");
        auto* model = dynamic_cast<CatalogPhotoModel*>(list->model());
        require(model != nullptr, "Library model unavailable.");
        for (int row = 0; row < model->rowCount(); ++row) {
            const auto index = model->index(row, 0);
            if (model->photoAt(index)->photo.id() == photo) {
                list->selectionModel()->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect);
                waitFor([&] { return widget<QPushButton>(window, "exportJpeg")->isEnabled(); }, "Authoritative real preview unavailable.");
                return;
            }
        }
        throw std::runtime_error("Photo was not visible in the Library.");
    }

    void screenshot(QWidget& window, const QString& path)
    {
        QApplication::processEvents();
        require(window.grab().save(path), "Could not save qualification screenshot.");
    }

    void verifyOriginals(LibrarySession& library, const std::vector<PhotoId>& photos)
    {
        for (const auto& photo : photos) for (const auto& asset : library.assetsForPhoto(photo))
            require(Sha256FileHasher{}.hashFile(asset.path()) == asset.fingerprint().contentHash, "Original file digest changed.");
    }

    void exportUi(MainWindow& window, const QString& path)
    {
        auto* button = widget<QPushButton>(window, "exportJpeg");
        waitFor([&] { return button->isEnabled(); }, "Export not authorized.");
        QTimer poll;
        bool submitted = false;
        QObject::connect(&poll, &QTimer::timeout, &poll, [&] {
            if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
                poll.stop();
                const QFileInfo info(path);
                dialog->setDirectory(info.absolutePath());
                dialog->selectFile(info.fileName());
                static_cast<QDialog*>(dialog)->accept();
                submitted = !dialog->isVisible();
                if (!submitted) dialog->reject();
            }
        });
        poll.start(10);
        button->click();
        require(submitted, "Export dialog did not accept the path.");
        waitFor([&] { return window.statusBar()->currentMessage().contains(QStringLiteral("JPEG exported")); }, "Authoritative export did not complete.");
        require(QFileInfo::exists(path), "Authoritative export missing.");
    }

    QString individual(LibrarySession& library, const Variant& variant, const QString& output, JpegExportOptions options = {})
    {
        const auto assets = library.assetsForPhoto(variant.key.photoId);
        auto decoded = readPhotoForExport(assets, variant.recipe, variant.source);
        require(decoded.source && decoded.hasRaster(), "Real source decode for individual comparison failed.");
        require(exportPhotoJpeg(assets, variant.recipe, *decoded.source, nativePath(output), options, decoded.rawRaster)
            == JpegExportResult::Published, "Real individual export failed.");
        const auto data = bytes(output);
        require(imaging::jpegIccProfile(data.constData(), data.size()).bytes == imaging::canonicalSrgbProfile(), "Export ICC mismatch.");
        return output;
    }

    void digitalWorkflow(MainWindow& window, const QDir& fixtures, const QDir& out)
    {
        const auto jpeg = out.filePath("digital-source.jpg");
        require(QFile::copy(fixtures.filePath("digital.jpg"), jpeg), "Could not copy real JPEG for stale-source test.");
        const auto originalJpeg = Sha256FileHasher{}.hashFile(nativePath(fixtures.filePath("digital.jpg")));
        const auto raw = fixtures.filePath("camera.nef");
        const auto catalog = out.filePath("digital.db");
        write(jpeg + ".xmp", "<x:xmpmeta xmlns:x='adobe:ns:meta/'><rdf:RDF xmlns:rdf='http://www.w3.org/1999/02/22-rdf-syntax-ns#'><rdf:Description xmlns:dc='http://purl.org/dc/elements/1.1/'><dc:title><rdf:Alt><rdf:li xml:lang='x-default'>Alpha portrait</rdf:li></rdf:Alt></dc:title><dc:subject><rdf:Bag><rdf:li>qualification</rdf:li></rdf:Bag></dc:subject></rdf:Description></rdf:RDF></x:xmpmeta>");
        const auto sidecarDigest = Sha256FileHasher{}.hashFile(nativePath(jpeg+".xmp"));
        auto library = LibrarySession::create(nativePath(catalog));
        const auto imported = library->importPlan(library->previewImport({nativePath(jpeg),nativePath(raw)}));
        require(imported.imported.size()==2,"Digital import did not create both Photos.");
        std::vector<PhotoId> photos;
        std::optional<PhotoId> rawPhoto, jpegPhoto;
        for(const auto& entry:imported.imported) {
            const auto photo=entry.result.photoId;
            photos.push_back(photo);
            if(classifyPhotoFile(library->assetsForPhoto(photo).front().path())==PhotoFileType::Raw) rawPhoto=photo; else jpegPhoto=photo;
        }
        require(rawPhoto && jpegPhoto,"Missing digital source identities.");
        const auto discovered=discoverSelectedMetadata(*library,photos);
        require(discovered.fatalError.empty() && discovered.processed()==2 && discovered.rawParses && discovered.jpegParses,"Real metadata discovery failed.");
        const auto collection=library->createCollection("MVP Digital");
        library->addCollectionPhotos(collection.id,photos);
        (void)library->updatePhotoCulling(*jpegPhoto,PhotoCullingChange{5,true,PickState::Picked});
        CatalogPhotoFilter filter;
        filter.collection=collection.id;filter.rating=5;filter.metadata.flatKeyword="qualification";filter.metadata.descriptive=DescriptiveSearch("alpha portrait");
        const auto matches=library->listPhotos(10,{},filter);
        require(matches.size()==1 && matches.front().photo.id()==*jpegPhoto,"Real sidecar/rating/collection search mismatch.");
        const auto camera=library->metadataFacetOptions(MetadataField::CameraMake);
        require(!camera.empty(),"Real RAW camera facet missing.");

        const auto original=library->variantsForPhoto(*rawPhoto).front();
        auto source=readPhotoForExport(library->assetsForPhoto(*rawPhoto),original.recipe,original.source);
        require(source.rawRaster && source.source,"Admitted Nikon RAW native development failed.");
        auto recipe=original.recipe;
        const auto size=source.fullRasterSize();
        recipe.crop=Crop::forSource({40,30,size.width()-80,size.height()-60},size.width(),size.height(),source.source->asset,source.source->contentHash,original.source);
        recipe.rotation=UserRotation::Clockwise90;
        recipe.straightening=StraighteningAngle(250);
        recipe.whiteBalance=RenderedRgbGains(1050,1000,940);
        recipe.exposure=ExposureAdjustment(3);
        recipe.highlightsShadows=HighlightsShadows(-20,15);
        recipe.masterCurve=MasterToneCurve({{0,0},{500,570},{1000,1000}});
        recipe.saturationVibrance=SaturationVibrance(12,9);
        source.recipe=recipe;
        const auto composition=source.compositionSize();
        source={};
        library->setVariantRecipe(original.key.id,recipe);
        open(window,catalog);
        select(window,*rawPhoto);
        const auto* histogram=widget<PhotoHistogramView>(window,"photoHistogram");
        require(histogram->histogram().totalPixels==std::uint64_t(composition.width())*composition.height(),"Real edited histogram geometry differs.");
        auto* preview=widget<PhotoPreviewView>(window,"photoPreview");
        preview->setNativeZoom(true);
        waitFor([&]{return preview->inspectionReady();},"Real committed native inspection did not complete.");
        preview->setNativeZoom(false);
        widget<QPushButton>(window,"comparePreview")->click();
        waitFor([&]{return preview->comparing() && !preview->comparisonBeforeImage().isNull();},"Real aligned comparison unavailable.");
        screenshot(window,out.filePath("digital-comparison.png"));
        widget<QPushButton>(window,"comparePreview")->click();
        const auto defaultExport=out.filePath("digital-default.jpg");
        exportUi(window,defaultExport);
        require(QImageReader(defaultExport).size()==composition,"Real native geometry export dimensions differ.");
        widget<QPushButton>(window,"createVirtualCopy")->click();
        auto* selector=widget<QComboBox>(window,"photoVariant");
        waitFor([&]{return selector->count()==2 && selector->currentIndex()==1 && widget<QPushButton>(window,"exportJpeg")->isEnabled();},"Real virtual copy unavailable.");
        const auto copy=library->variantsForPhoto(*rawPhoto).back();
        widget<QDoubleSpinBox>(window,"photoExposure")->setValue(-0.7);
        waitFor([&]{return library->variant(copy.key.id).recipe.exposure.tenths()==-7 && widget<QPushButton>(window,"exportJpeg")->isEnabled();},"Real virtual copy edit did not persist.");
        require(library->variant(original.key.id).recipe==recipe,"Virtual copy altered its default.");
        exportUi(window,out.filePath("digital-copy.jpg"));
        require(bytes(defaultExport)!=bytes(out.filePath("digital-copy.jpg")),"Independent edit produced identical exports.");
        window.closeCatalog();
        library=LibrarySession::open(nativePath(catalog));
        require(library->variant(original.key.id).recipe==recipe && library->variant(copy.key.id).recipe.exposure.tenths()==-7,"Digital reopen lost recipes.");
        mkdir(out.filePath("digital-batch"));
        const auto plan=planBatchExport(*library,photos,nativePath(out.filePath("digital-batch")),{},BatchExportNaming::SourceBasename,BatchExportCollision::Skip);
        const auto result=executeBatchExport(plan);
        require(result.size()==2 && std::all_of(result.begin(),result.end(),[](const auto& item){return item.status==BatchExportStatus::Exported;}),"Real digital batch failed.");
        for(const auto& item:plan.items) if(item.photo==*rawPhoto) require(bytes(displayPath(item.destination))==bytes(defaultExport),"Real individual/batch RAW differs.");
        // Intentionally modify only the temporary JPEG copy, then restore it.
        const auto j=library->variantsForPhoto(*jpegPhoto).front();
        const auto assets=library->assetsForPhoto(*jpegPhoto);
        const auto approved=readPhotoForExport(assets,j.recipe,j.source).source;
        require(approved.has_value(),"JPEG revision could not be established.");
        const auto originalBytes=bytes(jpeg);
        const auto stamp=std::filesystem::last_write_time(nativePath(jpeg));
        auto changed=originalBytes;changed[changed.size()-1]=char(changed.at(changed.size()-1)^1);
        write(jpeg,changed);std::filesystem::last_write_time(nativePath(jpeg),stamp);
        const auto stale=out.filePath("stale.jpg");
        const auto rejected=exportPhotoJpeg(assets,j.recipe,*approved,nativePath(stale));
        require(rejected!=JpegExportResult::Published && !QFileInfo::exists(stale),"Stale approved JPEG was published.");
        write(jpeg,originalBytes);std::filesystem::last_write_time(nativePath(jpeg),stamp);
        verifyOriginals(*library,photos);
        require(Sha256FileHasher{}.hashFile(nativePath(fixtures.filePath("digital.jpg")))==originalJpeg
            && Sha256FileHasher{}.hashFile(nativePath(jpeg+".xmp"))==sidecarDigest,"Digital original or sidecar modified.");
        std::cout<<"Digital workflow passed, real RAW composition "<<composition.width()<<"x"<<composition.height()<<"; metadata refreshed="<<discovered.refreshed<<" partial="<<discovered.partial<<'\n';
    }

    class PaintProbe final : public QObject {
    public:
        PhotoPreviewView* view=nullptr;
        QElapsedTimer timer;
        qint64 prior=0;
        bool armed=false, pending=false;
        std::optional<double> completed;

        void arm() { prior=view->image().cacheKey(); completed.reset(); pending=false; armed=true; timer.restart(); }
        bool eventFilter(QObject* object,QEvent* event) override
        {
            if(object==view && event->type()==QEvent::Paint && armed && !pending && !view->image().isNull() && view->image().cacheKey()!=prior) {
                pending=true;
                QTimer::singleShot(0,this,[this]{completed=timer.nsecsElapsed()/1e6;armed=false;pending=false;});
            }
            return QObject::eventFilter(object,event);
        }
    };

    std::optional<EditRecipe> sampleNegative(LibrarySession& library, const Variant& variant,
        NegativeMode mode, CropEdges patch, CropEdges crop, FilmNegative::Stops black,
        FilmNegative::Stops white, const QString& screenshotPath, const std::string& name)
    {
        auto decoded=readPhotoForExport(library.assetsForPhoto(variant.key.photoId),variant.recipe,variant.source);
        if(!decoded.source || !decoded.hasRaster()) {
            if(decoded.rawStatus==imaging::RawStatus::TooLarge) {
                std::cout<<"Admission limitation "<<name<<": TooLarge\n";return {};
            }
            throw std::runtime_error("Real negative source decode failed: "+name);
        }
        auto recipe=variant.recipe;
        const auto size=decoded.fullRasterSize();
        recipe.crop=Crop::forSource(crop,size.width(),size.height(),decoded.source->asset,decoded.source->contentHash,variant.source);
        recipe.exposure=ExposureAdjustment(3);
        recipe.highlightsShadows=HighlightsShadows(-10,15);
        PaintProbe probe;
        QTimer control;control.setInterval(10);
        QElapsedTimer deadline;deadline.start();
        int stage=0;
        std::vector<double> samples;
        double firstPaint=0;
        QObject::connect(&control,&QTimer::timeout,[&] {
            auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if(!dialog || dialog->objectName()!=QStringLiteral("negativeDialog"))return;
            if(deadline.elapsed()>120000){dialog->reject();return;}
            auto* sample=dialog->findChild<QPushButton*>("sampleFilmBase");
            auto* apply=dialog->findChild<QPushButton*>("applyNegative");
            auto* positive=dynamic_cast<PhotoPreviewView*>(dialog->findChild<QLabel*>("negativeDraftView"));
            if(stage==0 && sample && sample->isEnabled() && positive) {
                probe.view=positive;positive->installEventFilter(&probe);
                dialog->findChild<QComboBox*>("negativeMode")->setCurrentIndex(int(mode));
                if(auto* link=dialog->findChild<QCheckBox*>())link->setChecked(mode==NegativeMode::Monochrome);
                const std::array<int,4> values{patch.left,patch.top,patch.right,patch.bottom};
                for(int i=0;i<4;++i)dialog->findChild<QSpinBox*>(QStringLiteral("negativeEdge%1").arg(i))->setValue(values[i]);
                for(int i=0;i<(mode==NegativeMode::Color?3:1);++i){
                    dialog->findChild<QDoubleSpinBox*>(QStringLiteral("negativeBlack%1").arg(i))->setValue(black[i]/10000.0);
                    dialog->findChild<QDoubleSpinBox*>(QStringLiteral("negativeWhite%1").arg(i))->setValue(white[i]/10000.0);
                }
                probe.arm();sample->click();stage=1;
            } else if(stage>=1 && apply && apply->isEnabled() && probe.completed) {
                if(stage==1) firstPaint=*probe.completed; else samples.push_back(*probe.completed);
                if(samples.size()==12) {
                    screenshot(*dialog,screenshotPath);stage=3;apply->click();return;
                }
                const double value=white[0]/10000.0+(samples.size()%2==0?0.05:0.0);
                probe.arm();dialog->findChild<QDoubleSpinBox*>("negativeWhite0")->setValue(value);stage=2;
            }
        });
        control.start();const auto chosen=editFilmNegative(nullptr,decoded,recipe);control.stop();
        require(stage==3 && chosen && chosen->negative && samples.size()==12,"Real manual negative sampling/paint did not complete.");
        require(chosen->negative->patch()==patch && chosen->negative->white()==white,"Negative sample or endpoint replay differs.");
        std::sort(samples.begin(),samples.end());
        std::cout<<"Negative paint "<<name<<" sample-to-first="<<firstPaint<<" ms n="<<samples.size()<<" median="<<(samples[5]+samples[6])/2<<" ms p95="<<samples.back()<<" ms worst="<<samples.back()<<" ms\n";
        library.setVariantRecipe(variant.key.id,*chosen);
        return chosen;
    }

    void filmWorkflow(MainWindow& window,const QDir& fixtures,const QDir& rollFiles,const QDir& out)
    {
        const auto catalog=out.filePath("film.db");
        auto library=LibrarySession::create(nativePath(catalog));
        const std::array<QString,4> names{"ektar-strip.jpg","double-x.jpg","superia.arw","bw.nef"};
        const std::array<CropEdges,4> patches{{{1770,1450,1790,1550},{1284,700,1299,740},{2900,470,2960,495},{850,180,910,240}}};
        const std::array<CropEdges,4> crops{{{1825,1165,3585,2315},{500,670,1240,1190},{610,520,5160,3520},{610,420,3910,2600}}};
        const std::array<FilmNegative::Stops,4> blacks{{{-944,482,377},{-4000,-4000,-4000},{-1200,-1200,-1000},{-2000,-2000,-2000}}};
        const std::array<FilmNegative::Stops,4> whites{{{26222,40825,79930},{78000,78000,78000},{40000,42000,47000},{35000,35000,35000}}};
        std::vector<PhotoId> negatives, allPhotos;
        std::vector<Variant> converted;
        for(std::size_t i=0;i<names.size();++i){
            const auto file=fixtures.filePath(names[i]);
            const auto imported=library->importPlan(library->previewImport({nativePath(file)}));
            require(imported.imported.size()==1,"Real negative import failed.");
            const auto photo=imported.imported.front().result.photoId;allPhotos.push_back(photo);
            auto variant=library->variantsForPhoto(photo).front();
            const auto chosen=sampleNegative(*library,variant,i%2?NegativeMode::Monochrome:NegativeMode::Color,patches[i],crops[i],blacks[i],whites[i],out.filePath(names[i]+"-dialog.png"),names[i].toStdString());
            if(chosen){variant.recipe=*chosen;converted.push_back(variant);negatives.push_back(photo);}
        }
        require(converted.size()>=2,"Real B&W and color JPEG negatives did not convert.");
        // Transfer endpoints between independently sampled real negatives when the RAW is admitted.
        // For x86's established large-RAW limit, create a monochrome copy of the real Ektar
        // and transfer the Double-X endpoints while preserving that copy's base and patch.
        auto donor=converted[0];
        Variant target=converted[1];
        if(converted.size()>=3 && converted[2].recipe.negative->mode()==NegativeMode::Color) target=converted[2];
        else {
            donor=converted[1];target=library->createVirtualCopy(converted[0].key.id);
            const auto color=*target.recipe.negative;
            const auto assets=library->assetsForPhoto(target.key.photoId);
            const auto source=readPhotoForExport(assets,target.recipe,target.source);
            require(source.source && source.hasRaster(),"Independent real monochrome copy source unavailable.");
            const auto size=source.fullRasterSize();
            target.recipe.negative.emplace(NegativeMode::Monochrome,sampleFilmBase(source,color.patch()),FilmNegative::Stops{0,0,0},FilmNegative::Stops{60000,60000,60000},color.patch(),size.width(),size.height(),source.source->asset,source.source->contentHash,target.source,negativeProfileKey(source.source->inputProfile,bool(source.rawRaster)));
            library->setVariantRecipe(target.key.id,target.recipe);
        }
        const auto clipboard=library->copyEdits(donor.key.id,{false,false,false,false,false,false,false,true});
        const auto transfer=library->reviewEditPaste(clipboard,target.key.id);
        require(transfer.replacement.negative==target.recipe.negative->withEndpoints(donor.recipe.negative->black(),donor.recipe.negative->white()),"Density transfer replaced target sample provenance.");
        library->applyEditPaste({transfer});
        const auto negativeRoll=library->createFilmRoll({"Negative qualification",{},{},{},{}});
        library->assignFilmRoll(negativeRoll.id,negatives,false);
        std::vector<FrameAssignment> frames;
        for(std::size_t i=0;i<negatives.size();++i)frames.push_back({negatives[i],{},int(i+1)});
        library->setFilmRollFrames(negativeRoll.id,frames);
        library=LibrarySession::open(nativePath(catalog));
        require(library->variant(target.key.id).recipe==transfer.replacement,"Reopened negative transfer differs.");
        mkdir(out.filePath("negative-batch"));mkdir(out.filePath("negative-reference"));
        const auto plan=planBatchExport(*library,negatives,nativePath(out.filePath("negative-batch")),{},BatchExportNaming::RollFrame,BatchExportCollision::Skip);
        const auto results=executeBatchExport(plan);
        require(results.size()==negatives.size() && std::all_of(results.begin(),results.end(),[](const auto& item){return item.status==BatchExportStatus::Exported;}),"Real negative batch export failed.");
        for(const auto& item:plan.items){const auto reference=QDir(out.filePath("negative-reference")).filePath(displayPath(item.destination.filename()));
            individual(*library,*item.variant,reference);require(bytes(reference)==bytes(displayPath(item.destination)),"Real negative batch/individual mismatch.");}
        open(window,catalog);select(window,negatives.front());screenshot(window,out.filePath("film-positive.png"));window.closeCatalog();

        std::vector<std::filesystem::path> files;
        for(const auto& name:rollFiles.entryList({"*.jpg","*.JPG","*.jpeg","*.JPEG"},QDir::Files,QDir::Name))files.push_back(nativePath(rollFiles.absoluteFilePath(name)));
        require(files.size()==36,"Expected the local 36-frame scan set.");
        const auto imported=library->importPlan(library->previewImport(files));
        require(imported.imported.size()==36,"Real roll import failed.");
        std::vector<PhotoId> rollPhotos;frames.clear();
        for(const auto& entry:imported.imported){const auto photo=entry.result.photoId;rollPhotos.push_back(photo);allPhotos.push_back(photo);frames.push_back({photo,{},int(rollPhotos.size())});}
        const auto roll=library->createFilmRoll({"MVP 36 frames",{},{},{},{}});
        library->assignFilmRoll(roll.id,rollPhotos,false);library->setFilmRollFrames(roll.id,frames);
        const auto ordinary=library->copyEdits(converted.front().key.id,{false,true,true,true,false,false,false,false});
        std::vector<VariantRecipeChange> changes;
        for(const auto& photo:rollPhotos)changes.push_back(library->reviewEditPaste(ordinary,library->variantsForPhoto(photo).front().key.id));
        library->applyEditPaste(changes);library=LibrarySession::open(nativePath(catalog));
        for(const auto& change:changes)require(library->variant(change.expected.key.id).recipe==change.replacement,"Roll batch edit did not persist.");
        CatalogPhotoFilter filter;filter.roll=roll.id;
        const auto ordered=library->listPhotos(36,{},filter);
        require(ordered.size()==36 && ordered.front().frameNumber==1 && ordered.back().frameNumber==36,"Reopened roll frame order failed.");
        mkdir(out.filePath("roll-jpegs"));
        const JpegExportOptions options{92,1280};
        const auto rollPlan=planBatchExport(*library,rollPhotos,nativePath(out.filePath("roll-jpegs")),options,BatchExportNaming::RollFrame,BatchExportCollision::Skip);
        const auto rollResults=executeBatchExport(rollPlan);
        require(rollResults.size()==36 && std::all_of(rollResults.begin(),rollResults.end(),[](const auto& item){return item.status==BatchExportStatus::Exported;}),"Integrated 36-frame export failed.");
        for(std::size_t index:{std::size_t(0),std::size_t(17),std::size_t(35)}){const auto& item=rollPlan.items[index];const auto reference=out.filePath(QStringLiteral("roll-reference-%1.jpg").arg(int(index)));
            individual(*library,*item.variant,reference,options);require(bytes(reference)==bytes(displayPath(item.destination)),"Integrated roll reference mismatch.");}
        const auto retry=planBatchExport(*library,{rollPhotos[0],rollPhotos[1],rollPhotos[2]},nativePath(out.filePath("roll-jpegs")),options,BatchExportNaming::RollFrame,BatchExportCollision::Suffix);
        write(displayPath(retry.items[0].destination),"occupied");
        bool cancel=false;const auto partial=executeBatchExport(retry,[&]{return cancel;},[&](const auto& item){if(item.status==BatchExportStatus::Exported)cancel=true;});
        require(partial[0].status==BatchExportStatus::Failed && partial[1].status==BatchExportStatus::Exported && partial[2].status==BatchExportStatus::Cancelled
            && bytes(displayPath(retry.items[0].destination))=="occupied","Integrated partial publication or cancellation failed.");
        open(window,catalog);
        auto* scope=widget<QComboBox>(window,"filmRollScope");
        for(int i=0;i<scope->count();++i)if(scope->itemText(i)==QStringLiteral("MVP 36 frames")){scope->setCurrentIndex(i);break;}
        waitFor([&]{return widget<QListView>(window,"photoList")->model()->rowCount()==36;},"Real roll scope unavailable.");
        screenshot(window,out.filePath("film-roll.png"));window.closeCatalog();
        verifyOriginals(*library,allPhotos);
        std::cout<<"Film integrated workflow passed, "<<negatives.size()<<" real negative exports, 36 roll exports, source-safe partial batch\n";
    }
}

int main(int argc,char** argv)
{
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication application(argc,argv);
    application.setApplicationName(QStringLiteral("Afterimage"));
    try {
        const auto args=application.arguments();
        require(args.size()==4,"Usage: afterimage-mvp-qualification <fixture directory> <36-JPEG directory> <new output directory>");
        const QDir fixtures(args[1]),roll(args[2]);
        const QDir out(args[3]);
        require(!out.exists() || out.entryList(QDir::AllEntries|QDir::NoDotAndDotDot).isEmpty(),"Qualification output directory must be new or empty.");
        mkdir(out.absolutePath());
        MainWindow window;window.resize(1350,920);window.show();
        digitalWorkflow(window,fixtures,out);
        filmWorkflow(window,fixtures,roll,out);
        std::cout<<"MVP integrated qualification passed\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<"MVP qualification failed: "<<error.what()<<'\n';return 1;}
}
