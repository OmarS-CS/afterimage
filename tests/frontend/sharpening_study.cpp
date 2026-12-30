#include "sharpening_study.hpp"
#include "../imaging/sharpening_reference.hpp"
#include "noise_study.hpp"
#include "spatial_study.hpp"
#include "adaptive_region_study.hpp"

#include "application/library_session.hpp"
#include "frontend/managed_render.hpp"
#include "frontend/main_window.hpp"
#include "frontend/photo_histogram_view.hpp"
#include "frontend/photo_preview.hpp"
#include "frontend/qt_path.hpp"
#include "imaging/scanline_edits.hpp"

#include <QDir>
#include <QApplication>
#include <QEventLoop>
#include <QSlider>
#include <QPushButton>
#include <QThread>
#include <QColorSpace>
#include <QElapsedTimer>
#include <QTemporaryDir>

#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

namespace afterimage::qualification {
    using namespace afterimage::frontend;
    using namespace afterimage::imaging;

    namespace {
        void require(bool condition, const char* message)
        {
            if (!condition) throw std::runtime_error(message);
        }

        void reportProcessMemory(const char* stage)
        {
#ifdef _WIN32
            PROCESS_MEMORY_COUNTERS_EX counters {};
            counters.cb = sizeof(counters);
            require(GetProcessMemoryInfo(GetCurrentProcess(),
                reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),sizeof(counters)) != FALSE,"Process memory query failed.");
            std::cout<<stage<<" workingMiB="<<double(counters.WorkingSetSize)/1048576
                <<" peakWorkingMiB="<<double(counters.PeakWorkingSetSize)/1048576
                <<" privateMiB="<<double(counters.PrivateUsage)/1048576
                <<" peakCommitMiB="<<double(counters.PeakPagefileUsage)/1048576<<'\n';
#else
            rusage usage {};
            if (getrusage(RUSAGE_SELF,&usage)==0)
                std::cout<<stage<<" peakWorkingMiB="<<double(usage.ru_maxrss)/1024<<'\n';
#endif
        }

        struct FilmFixture {
            const char* name;
            NegativeMode mode;
            CropEdges patch, crop;
            FilmNegative::Stops black, white;
        };

        const std::array<FilmFixture,4> negativeFixtures {{
            {"ektar",NegativeMode::Color,{1770,1450,1790,1550},{1825,1165,3585,2315},
                {-944,482,377},{26222,40825,79930}},
            {"double-x",NegativeMode::Monochrome,{1284,700,1299,740},{500,670,1240,1190},
                {-4000,-4000,-4000},{78000,78000,78000}},
            {"superia",NegativeMode::Color,{2900,470,2960,495},{610,520,5160,3520},
                {-1200,-1200,-1000},{40000,42000,47000}},
            {"bw",NegativeMode::Monochrome,{850,180,910,240},{610,420,3910,2600},
                {-2000,-2000,-2000},{35000,35000,35000}}
        }};

        EditRecipe studyRecipe(const PhotoPreviewResult& source,const QString& mode)
        {
            auto recipe=source.recipe;
            const auto size=source.fullRasterSize();
            const auto& revision=*source.source;
            const auto crop=[&](CropEdges edges) {
                return Crop::forSource(edges,size.width(),size.height(),revision.asset,revision.contentHash,source.interpretation);
            };
            if (mode=="photo" || mode=="geometry") {
                recipe.exposure=ExposureAdjustment(3);
                recipe.whiteBalance=RenderedRgbGains(1040,1000,970);
                recipe.highlightsShadows=HighlightsShadows(-12,15);
                recipe.saturationVibrance=SaturationVibrance(8,6);
                if (mode=="geometry") {
                    const int width=std::min(size.width()-4,1400),height=std::min(size.height()-4,1000);
                    require(width>10 && height>10,"Geometry study image too small.");
                    const int left=(size.width()-width)/2,top=(size.height()-height)/2;
                    recipe.crop=crop({left,top,left+width,top+height});
                    recipe.straightening=StraighteningAngle(250);
                    recipe.rotation=UserRotation::Clockwise90;
                }
                return recipe;
            }
            const auto fixture=std::find_if(negativeFixtures.begin(),negativeFixtures.end(),[&](const auto& f){return mode==f.name;});
            require(fixture!=negativeFixtures.end(),"Unknown photographic study mode.");
            recipe.crop=crop(fixture->crop);
            recipe.negative.emplace(fixture->mode,sampleFilmBase(source,fixture->patch),fixture->black,fixture->white,
                fixture->patch,size.width(),size.height(),revision.asset,revision.contentHash,source.interpretation,
                negativeProfileKey(revision.inputProfile,bool(source.rawRaster)));
            return recipe;
        }

        // Study adapter for ordinary geometry. Source interpretation and the
        // positive/negative edits use their actual production implementations.
        // Nonzero straightening uses the canonical native renderer as input.
        class CompositionRows final {
        public:
            CompositionRows(const PhotoPreviewResult& source,EditRecipe recipe)
                : source_(source),recipe_(std::move(recipe)),edits_(recipe_)
            {
                const auto full=source.fullRasterSize();
                bounds_=recipe_.crop ? recipe_.crop->edges() : CropEdges{0,0,full.width(),full.height()};
                if (recipe_.straightening.centidegrees()) {
                    const auto result=renderManagedPhoto(source.raster,source.embeddedProfile?*source.embeddedProfile:ProfileInput{},
                        source.rawRaster.get(),recipe_,0,true,OutputTransformVersion::IccV1);
                    require(result.canonical && !result.image.isNull(),"Canonical geometry input failed.");
                    materialized_=result.canonical;
                    size_=materialized_->size;
                } else {
                    size_={bounds_.right-bounds_.left,bounds_.bottom-bounds_.top};
                    if(swapsAxes(recipe_.rotation))size_.transpose();
                    if(!source.rawRaster) {
                        input_.emplace(sourceColorConversion(source.embeddedProfile?*source.embeddedProfile:ProfileInput{}));
                        require(source.source->inputProfile && input_->identity==*source.source->inputProfile,
                            "Verified source ICC identity differs from study row conversion.");
                    }
                }
                require(size_.width()>0 && size_.height()>0,"Invalid qualification composition size.");
            }

            QSize size() const noexcept { return size_; }
            std::size_t materializedBytes() const noexcept
            { return materialized_ ? materialized_->pixels.capacity()*sizeof(LinearRgb) : 0; }

            void read(int y,LinearRgb* row,std::size_t count) const
            {
                require(count==std::size_t(size_.width()),"Unexpected qualification row width.");
                if(materialized_) {
                    std::copy_n(materialized_->pixels.data()+std::size_t(y)*count,count,row);
                    return;
                }
                const int width=bounds_.right-bounds_.left,height=bounds_.bottom-bounds_.top;
                if(source_.rawRaster && recipe_.rotation==UserRotation::Identity) {
                    const auto offset=std::size_t(y+bounds_.top)*source_.rawRaster->width+bounds_.left;
                    std::copy_n(source_.rawRaster->pixels.data()+offset,count,row);
                } else {
                    for(std::size_t x=0;x<count;++x) {
                        const auto pixel=rotationSourcePixel(int(x),y,width,height,recipe_.rotation);
                        const int sx=bounds_.left+pixel.x,sy=bounds_.top+pixel.y;
                        if(source_.rawRaster)
                            row[x]=source_.rawRaster->pixels[std::size_t(sy)*source_.rawRaster->width+sx];
                        else {
                            const auto value=source_.raster.pixel(sx,sy);
                            row[x]={qRed(value)/255.f,qGreen(value)/255.f,qBlue(value)/255.f};
                        }
                    }
                }
                if(input_)require(input_->transform.apply(row,count),"Study source transform failed.");
                edits_.apply(row,count,nullptr);
            }

        private:
            const PhotoPreviewResult& source_;
            EditRecipe recipe_;
            ScanlineEdits edits_;
            CropEdges bounds_{};
            QSize size_;
            std::optional<SourceColorConversion> input_;
            std::shared_ptr<const WorkingPreview> materialized_;
        };

        struct NamedSettings { const char* name; SharpenSettings settings; };
        const std::array<NamedSettings,10> studies {{
            {"baseline",{0,10,3}}, {"moderate",{100,10,3}}, {"strong",{200,20,3}},
            {"unrestricted",{200,20,3,SharpenHalo::Unrestricted}},
            {"additive",{200,20,3,SharpenHalo::LocalFivePercent,SharpenReconstruction::Additive}},
            {"no-threshold",{200,20,0}},
            {"soft-moderate",{100,10,3,SharpenHalo::SoftFivePercent}},
            {"soft-strong",{200,20,3,SharpenHalo::SoftFivePercent}},
            {"soft-high-threshold",{200,20,20,SharpenHalo::SoftFivePercent}},
            {"soft-additive",{200,20,3,SharpenHalo::SoftFivePercent,SharpenReconstruction::Additive}}
        }};

        struct PixelMetrics {
            double sumDelta=0,sumSquared=0,chromaChange=0;
            double minimum=std::numeric_limits<double>::infinity(),maximum=-minimum;
            std::uint64_t below=0,above=0,count=0;
            void add(const LinearRgb* before,const LinearRgb* after,std::size_t size)
            {
                count+=size;
                for(std::size_t x=0;x<size;++x) {
                    const auto a=before[x],b=after[x];
                    const double d=rommLuminance(b)-rommLuminance(a);
                    sumDelta+=std::abs(d);sumSquared+=d*d;
                    const float original[]={a.red,a.green,a.blue},changed[]={b.red,b.green,b.blue};
                    for(int c=0;c<3;++c) {
                        chromaChange+=std::abs(double(changed[c])-original[c]-d);
                        minimum=std::min(minimum,double(changed[c]));maximum=std::max(maximum,double(changed[c]));
                        below+=changed[c]<0;above+=changed[c]>1;
                    }
                }
            }
        };

        void writeDisplay(unsigned char* output,const std::vector<LinearRgb>& row)
        {
            for(const auto pixel:row) for(const auto c:{pixel.red,pixel.green,pixel.blue})
                *output++=static_cast<unsigned char>(std::lround(std::clamp(c,0.f,1.f)*255.f));
        }

        void report(const NamedSettings& named,const SharpenResult& stats,const PixelMetrics& metrics,
            double totalMs,double readerMs,double sinkMs)
        {
            std::cout<<named.name<<" complete="<<stats.complete<<" rows="<<stats.rowsWritten
                <<" totalMs="<<totalMs<<" readerMs="<<readerMs<<" sinkMs="<<sinkMs
                <<" operatorMs="<<totalMs-readerMs-sinkMs<<" scratchBytes="<<stats.scratchBytes
                <<" meanAbsDeltaY="<<metrics.sumDelta/metrics.count<<" rmsDeltaY="<<std::sqrt(metrics.sumSquared/metrics.count)
                <<" meanAbsChromaChange="<<metrics.chromaChange/(3*metrics.count)
                <<" range="<<metrics.minimum<<','<<metrics.maximum<<" below0="<<metrics.below<<" above1="<<metrics.above
                <<" suppressed="<<stats.thresholdSuppressed<<" haloLimited="<<stats.haloLimited<<" gainBounded="<<stats.boundedGain
                <<" localOvershoot="<<stats.maxOvershoot<<" localUndershoot="<<stats.maxUndershoot<<'\n';
        }

        void compareReference(const CompositionRows& rows,SharpenHalo halo)
        {
            const int width=std::min(97,rows.size().width()),height=std::min(83,rows.size().height());
            const int left=(rows.size().width()-width)/2,top=(rows.size().height()-height)/2;
            std::vector<LinearRgb> input(std::size_t(width)*height),fullRow(rows.size().width());
            for(int y=0;y<height;++y) {
                rows.read(top+y,fullRow.data(),fullRow.size());
                std::copy_n(fullRow.data()+left,width,input.data()+std::size_t(y)*width);
            }
            const SharpenSettings settings{200,30,3,halo};
            QElapsedTimer timer;timer.start();
            const auto reference=sharpeningReference(input,width,height,settings);
            const double referenceMs=timer.nsecsElapsed()/1e6;
            double maximum=0;
            timer.restart();
            const auto result=sharpenRows(width,height,settings,[&](int y,LinearRgb* row,std::size_t size){
                std::copy_n(input.data()+std::size_t(y)*width,size,row);
            },[&](int y,const LinearRgb*,const LinearRgb* row,std::size_t size){
                for(std::size_t x=0;x<size;++x) {
                    const auto ref=reference[std::size_t(y)*width+x];
                    const float expected[]={ref.red,ref.green,ref.blue},actual[]={row[x].red,row[x].green,row[x].blue};
                    for(int c=0;c<3;++c) {
                        const double difference=std::abs(double(expected[c])-actual[c]);
                        maximum=std::max(maximum,difference);
                        require(difference<=3e-6*std::max(1.0,std::abs(double(expected[c]))),"Photographic 2D reference mismatch.");
                    }
                }
            },[]{return false;});
            require(result.complete,"Photographic reference stream incomplete.");
            std::cout<<"Independent cropped composition "<<width<<'x'<<height<<" halo="<<int(halo)<<" referenceMs="<<referenceMs
                <<" rollingMs="<<timer.nsecsElapsed()/1e6<<" maximumWorkingError="<<maximum<<'\n';
        }

        int syntheticMemoryStudy()
        {
            constexpr int width=6000,height=4000;
            const NamedSettings named{"synthetic-max-radius-soft",{200,30,3,SharpenHalo::SoftFivePercent}};
            std::vector<float> pattern(width);
            for(int x=0;x<width;++x)pattern[x]=float(.3+.15*std::sin(x*.22));
            reportProcessMemory("Synthetic before");
            QElapsedTimer clock,stage;clock.start();
            double readerMs=0,sinkMs=0;PixelMetrics metrics;
            const auto result=sharpenRows(width,height,named.settings,[&](int y,LinearRgb* row,std::size_t n){
                stage.start();const float shift=float(y%23)*.002f;
                for(std::size_t x=0;x<n;++x)row[x]={pattern[x]+shift,pattern[x]*.8f+shift,pattern[x]*1.2f+shift};
                readerMs+=stage.nsecsElapsed()/1e6;
            },[&](int,const LinearRgb* before,const LinearRgb* after,std::size_t n){
                stage.start();metrics.add(before,after,n);sinkMs+=stage.nsecsElapsed()/1e6;
            },[]{return false;});
            require(result.complete,"Synthetic memory study did not complete.");
            report(named,result,metrics,clock.nsecsElapsed()/1e6,readerMs,sinkMs);
            reportProcessMemory("Synthetic after");
            return 0;
        }
    }

    int runSharpeningStudy(const QStringList& arguments)
    {
        if(arguments.size()==1 && arguments.front()=="synthetic")return syntheticMemoryStudy();
        require(arguments.size()==3||(arguments.size()==4 && (arguments[3]=="soft" || arguments[3]=="production")),"Usage: --sharpen-study <source> <existing output directory> <photo|geometry|ektar|double-x|superia|bw> [soft|production] or synthetic.");
        const auto filename=arguments[0];const QDir output(arguments[1]);const auto mode=arguments[2];
        require(output.exists(),"Create a new study output directory first.");
        QTemporaryDir temporary;require(temporary.isValid(),"Could not create study catalog.");
        const auto path=nativePath(filename);const auto digest=Sha256FileHasher{}.hashFile(path);
        auto library=LibrarySession::create(nativePath(temporary.filePath("study.db")));
        const auto imported=library->importPlan(library->previewImport({path}));
        const auto photo=imported.imported.at(0).result.photoId;
        const auto variant=library->variantsForPhoto(photo).front();
        reportProcessMemory("Before decode"); QElapsedTimer timer;timer.start();
        auto source=readPhotoForExport(library->assetsForPhoto(photo),variant.recipe,variant.source);
        std::cout<<"Source decode ms="<<timer.nsecsElapsed()/1e6<<'\n';reportProcessMemory("After decode");
        if(!source.source || !source.hasRaster() || source.proxy) {
            std::cout<<"Source not admitted; RAW status="<<(source.rawStatus?int(*source.rawStatus):-1)<<'\n';
            require(Sha256FileHasher{}.hashFile(path)==digest,"Source changed during rejected decode.");
            return 2;
        }
        require(source.source->contentHash==digest,"Study source revision mismatch.");
        timer.restart();const auto recipe=studyRecipe(source,mode);
        if(arguments.size()==4 && arguments[3]=="production") {
            auto sharpened=recipe; sharpened.sharpening=Sharpening(200,20,3);
            source.recipe=sharpened;
            const auto size=source.compositionSize();
            const QSize regionSize(std::min(512,size.width()),std::min(384,size.height()));
            const QRect region(QPoint((size.width()-regionSize.width())/2,(size.height()-regionSize.height())/2),regionSize);
            timer.restart();
            const auto native=renderPreviewRegion(source,region,{});
            require(!native.isNull(),"Production native region unavailable.");
            std::cout<<"Production region ms="<<timer.nsecsElapsed()/1e6<<" composition="<<size.width()<<'x'<<size.height()<<'\n';
            require(native.save(output.filePath("production-native.png")),"Production region save failed.");
            library->setVariantRecipe(variant.key.id,sharpened);
            source={};
            MainWindow window; window.resize(1450,1080); window.show();
            const auto wait=[&](const auto& predicate,const char* description) {
                QElapsedTimer deadline;deadline.start();
                while(!predicate() && deadline.elapsed()<90000) {
                    QApplication::processEvents(QEventLoop::AllEvents,5); QThread::msleep(5);
                }
                require(predicate(),description);
            };
            timer.restart();
            require(window.openCatalog(displayPath(library->catalogPath())).isEmpty(),"Production study catalog open failed.");
            auto* loader=dynamic_cast<PhotoPreviewLoader*>(window.findChild<QObject*>("photoPreviewLoader"));
            auto* view=dynamic_cast<PhotoPreviewView*>(window.findChild<QLabel*>("photoPreview"));
            auto* amount=window.findChild<QSlider*>("sharpenAmountSlider");
            auto* exportButton=window.findChild<QPushButton*>("exportJpeg");
            require(loader && view && amount && exportButton,"Production controls unavailable.");
            wait([&]{return exportButton->isEnabled();},"Initial production preview unavailable.");
            view->repaint();
            std::cout<<"Initial authoritative paint ms="<<timer.nsecsElapsed()/1e6<<'\n';reportProcessMemory("Initial preview");
            const auto loads=loader->sourceLoadCount();
            amount->setSliderDown(true);
            std::vector<double> samples;
            for(int value:{60,100,140,180,120,200,160,80,150,190}) {
                const auto previous=view->workingPreview(); timer.restart(); amount->setValue(value);
                wait([&]{return !loader->loading() && view->workingPreview()!=previous;},"Native sharpening draft did not arrive.");
                view->repaint(); samples.push_back(timer.nsecsElapsed()/1e6);
                require(!exportButton->isEnabled() && !view->canInspect(),"Draft authorized native output.");
            }
            std::sort(samples.begin(),samples.end());
            std::cout<<"Draft paint N="<<samples.size()<<" medianMs="<<(samples[4]+samples[5])/2
                <<" p95Ms="<<samples.back()<<" maxMs="<<samples.back()<<'\n';reportProcessMemory("Draft preview");
            // A superseded update must never become authoritative after release.
            amount->setValue(30);
            wait([&]{return loader->loading();},"Expected in-flight draft did not start.");
            amount->setValue(175);
            timer.restart(); amount->setSliderDown(false);
            wait([&]{return exportButton->isEnabled() && library->variant(variant.key.id).recipe.sharpening.amount()==175;},"Sharpening commit unavailable.");
            view->repaint(); std::cout<<"Commit paint after in-flight supersession ms="<<timer.nsecsElapsed()/1e6<<'\n';reportProcessMemory("Committed preview");
            timer.restart(); view->setNativeZoom(true);
            wait([&]{return view->inspectionReady();},"Native inspection unavailable.");
            view->repaint(); std::cout<<"Inspection paint ms="<<timer.nsecsElapsed()/1e6<<" coverage="<<view->inspectionCoverage()
                <<" additionalSourceLoads="<<loader->sourceLoadCount()-loads<<'\n';reportProcessMemory("Inspection");
            require(window.grab().save(output.filePath("production-inspection.png")),"Production screenshot failed.");
            require(Sha256FileHasher{}.hashFile(path)==digest,"Production sharpening modified the original.");
            return 0;
        }
        CompositionRows composition(source,recipe);
        const auto size=composition.size();
        std::cout<<"Source "<<source.fullRasterSize().width()<<'x'<<source.fullRasterSize().height()
            <<" composition "<<size.width()<<'x'<<size.height()<<" SHA256="<<digest.toHex()
            <<" preparationMs="<<timer.nsecsElapsed()/1e6<<" studyMaterializedBytes="<<composition.materializedBytes()<<'\n';
        reportProcessMemory("After composition preparation");
        if(arguments.size()==3)compareReference(composition,SharpenHalo::LocalFivePercent);
        compareReference(composition,SharpenHalo::SoftFivePercent);
        // Only the displayed native-pixel region is retained, while the entire
        // composition is filtered. Its physical edges never become filter edges.
        const QSize regionSize(std::min(512,size.width()),std::min(384,size.height()));
        const QRect region(QPoint((size.width()-regionSize.width())/2,(size.height()-regionSize.height())/2),regionSize);
        std::cout<<"Native-pixel ROI "<<region.x()<<','<<region.y()<<','<<region.width()<<','<<region.height()<<'\n';
        auto transform=IccTransform::create(workingRommProfile(),canonicalSrgbProfile(),true);
        require(transform.has_value(),"Could not create output ICC transform.");
        std::vector<LinearRgb> displayRow(region.width());
        for(const auto& named:studies) {
            if(arguments.size()==4 && !QString::fromLatin1(named.name).startsWith("soft-"))continue;
            QImage image(region.size(),QImage::Format_RGB888);
            require(!image.isNull(),"Could not allocate bounded study ROI.");
            PixelMetrics metrics;QElapsedTimer stage;double readerMs=0,sinkMs=0;
            timer.restart();
            const auto result=sharpenRows(size.width(),size.height(),named.settings,
                [&](int y,LinearRgb* row,std::size_t n){stage.start();composition.read(y,row,n);readerMs+=stage.nsecsElapsed()/1e6;},
                [&](int y,const LinearRgb* before,const LinearRgb* after,std::size_t n){
                    stage.start();metrics.add(before,after,n);
                    if(y>=region.top() && y<=region.bottom()) {
                        std::copy_n(after+region.left(),displayRow.size(),displayRow.data());
                        require(transform->apply(displayRow.data(),displayRow.size()),"Study output conversion failed.");
                        writeDisplay(image.scanLine(y-region.top()),displayRow);
                    }
                    sinkMs+=stage.nsecsElapsed()/1e6;
                },[]{return false;});
            const double totalMs=timer.nsecsElapsed()/1e6;
            require(result.complete,"Photo sharpening study was incomplete.");
            report(named,result,metrics,totalMs,readerMs,sinkMs);reportProcessMemory(named.name);
            image.setColorSpace(QColorSpace{QColorSpace::SRgb});
            require(image.save(output.filePath(QString::fromLatin1(named.name)+".png")),"Could not save native-pixel comparison.");
        }
        require(Sha256FileHasher{}.hashFile(path)==digest,"Sharpening changed the original.");
        std::cout<<"Original digest unchanged.\n";
        return 0;
    }
    int runNoiseStudy(const QStringList& arguments)
    {
        if (arguments.size() == 1 && arguments.front() == "synthetic") {
            const QSize size(6000, 4000);
            const NoiseSettings settings { 100, 100, 4, .04, .06 };
            double checksum = 0;
            reportProcessMemory("Before synthetic");
            for (int mode : { 0, 1, 2 }) {
                const bool combined = mode == 2, running = mode != 0;
                const auto stats = noiseStudyRun(
                    size, settings, combined,
                    [](int y, LinearRgb* dst, std::size_t n) {
                        for (std::size_t x = 0; x < n; ++x) {
                            const float a = .2f + float((x * 17 + y * 13) % 73) * .004f;
                            dst[x] = { a + .01f, a, a - .02f };
                        }
                    },
                    [&](int, const LinearRgb* p, std::size_t n) { checksum += p[n / 2].red; },
                    afterimage::Sharpening(100, 10, 3), running);
                noiseStudyReport(combined ? "24MP running combined"
                        : running         ? "24MP running guided"
                                          : "24MP direct vertical guided",
                    stats);
                reportProcessMemory(combined ? "After synthetic combined" : "After synthetic guided");
            }
            std::cout << "Checksum=" << checksum << '\n';
            return 0;
        }
        const bool production = arguments.size() == 4 && arguments[3] == "production";
        require(arguments.size() == 3 || production,
            "Usage: --noise-study <source> <existing directory> "
            "<photo|geometry|ektar|double-x|superia|bw> [production] or synthetic.");
        const QDir output(arguments[1]);
        require(output.exists(), "Create an existing study directory.");
        QTemporaryDir temporary;
        require(temporary.isValid(), "Cannot create study catalog.");
        const auto path = nativePath(arguments[0]);
        const auto digest = Sha256FileHasher {}.hashFile(path);
        auto library = LibrarySession::create(nativePath(temporary.filePath("noise.db")));
        const auto photo
            = library->importPlan(library->previewImport({ path })).imported.at(0).result.photoId;
        const auto variant = library->variantsForPhoto(photo).front();
        QElapsedTimer timer;
        timer.start();
        reportProcessMemory("Before decode");
        const auto source
            = readPhotoForExport(library->assetsForPhoto(photo), variant.recipe, variant.source);
        std::cout << "Source decode ms=" << timer.nsecsElapsed() / 1e6 << '\n';
        reportProcessMemory("After decode");
        if (!source.source || !source.hasRaster() || source.proxy) {
            std::cout << "Source not admitted; RAW status="
                      << (source.rawStatus ? int(*source.rawStatus) : -1) << '\n';
            require(Sha256FileHasher {}.hashFile(path) == digest, "Rejected source changed.");
            return 2;
        }
        require(source.source->contentHash == digest, "Source digest mismatch.");
        CompositionRows composition(source, studyRecipe(source, arguments[2]));
        std::cout << "Composition=" << composition.size().width() << 'x'
                  << composition.size().height() << " SHA256=" << digest.toHex()
                  << " materializedBytes=" << composition.materializedBytes() << '\n';
        const auto read = [&](int y, LinearRgb* row, std::size_t n) {
            composition.read(y, row, n);
        };
        if (production)
            noiseProductionPhoto(composition.size(), read, reportProcessMemory, output);
        else
            noiseStudyPhoto(composition.size(), read, reportProcessMemory, output);
        require(Sha256FileHasher {}.hashFile(path) == digest, "Noise study changed source.");
        std::cout << "Original digest unchanged.\n";
        return 0;
    }
    void runSpatialCheck() { checkSpatialQualification(); }
    int runNativeStudy(const QStringList& args)
    {
        if (args.front() == "--native-check") {
            checkNativeInteractions();
            return 0;
        }
        const bool adaptive = args.front() == "--memory-study";
        if (adaptive && args.size() == 1) {
            auto source = nativeFixture({ 2560, 1440 });
            source.recipe = studyRecipe(source, QStringLiteral("photo"));
            studyAdaptiveRegions(source, reportProcessMemory);
            return 0;
        }
        require(adaptive ? args.size() == 2 : args.size() == 3,
            "Usage: --memory-study [source] or --native-study <source> <photo|geometry|ektar|double-x>.");
        QTemporaryDir temp;
        require(temp.isValid(), "Cannot create native study catalog.");
        const auto path = nativePath(args[1]);
        const auto digest = Sha256FileHasher {}.hashFile(path);
        auto catalog = LibrarySession::create(nativePath(temp.filePath("native.db")));
        const auto photo
            = catalog->importPlan(catalog->previewImport({ path })).imported.at(0).result.photoId;
        const auto variant = catalog->variantsForPhoto(photo).front();
        auto source
            = readPhotoForExport(catalog->assetsForPhoto(photo), variant.recipe, variant.source);
        require(source.source && source.source->contentHash == digest && source.hasRaster()
                && !source.proxy,
            "Native verified source required.");
        source.variant = variant.key;
        source.recipe = studyRecipe(source, adaptive ? QStringLiteral("photo") : args[2]);
        reportProcessMemory("After decode");
        if (adaptive)
            studyAdaptiveRegions(source, reportProcessMemory);
        else
            studyNativePreview(source, args[2] == "photo" && source.compositionSize().width() >= 1600,
                reportProcessMemory);
        require(Sha256FileHasher {}.hashFile(path) == digest, "Source digest changed.");
        std::cout << "Verified original SHA256=" << digest.toHex() << std::endl;
        return 0;
    }

    int runSpatialStudy(const QStringList& args)
    {
        require(args.size() == 3,
            "Usage: --spatial-study <source> <existing directory> "
            "<photo|geometry|ektar|double-x|superia|bw>.");
        QDir output(args[1]);
        require(output.exists(), "Create study output directory first.");
        QTemporaryDir temp;
        require(temp.isValid(), "Cannot create spatial study catalog.");
        const auto path = nativePath(args[0]);
        const auto digest = Sha256FileHasher {}.hashFile(path);
        auto catalog = LibrarySession::create(nativePath(temp.filePath("spatial.db")));
        const auto photo
            = catalog->importPlan(catalog->previewImport({ path })).imported.at(0).result.photoId;
        auto variant = catalog->variantsForPhoto(photo).front();
        const auto assets = catalog->assetsForPhoto(photo);
        QElapsedTimer timer;
        timer.start();
        reportProcessMemory("Before initial decode");
        auto source = readPhotoForExport(assets, variant.recipe, variant.source);
        std::cout << "Initial source decode ms=" << timer.nsecsElapsed() / 1e6 << '\n';
        reportProcessMemory("After initial decode");
        if (!source.source || !source.hasRaster() || source.proxy) {
            std::cout << "Source not admitted; RAW status="
                      << (source.rawStatus ? int(*source.rawStatus) : -1) << '\n';
            require(Sha256FileHasher {}.hashFile(path) == digest, "Rejected source changed.");
            return 2;
        }
        require(source.source->contentHash == digest, "Verified digest mismatch.");
        source.recipe = studyRecipe(source, args[2]);
        std::cout << "Composition=" << source.compositionSize().width() << 'x'
                  << source.compositionSize().height() << " verified SHA256=" << digest.toHex()
                  << '\n';
        runSpatialPhoto(source, assets, variant, args[2], output, reportProcessMemory);
        require(Sha256FileHasher {}.hashFile(path) == digest, "Spatial study changed source.");
        std::cout << "Original digest unchanged.\n";
        return 0;
    }
}
