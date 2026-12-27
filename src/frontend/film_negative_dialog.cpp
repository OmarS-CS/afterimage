#include "film_negative_dialog.hpp"
#include "managed_render.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

namespace afterimage::frontend {
    std::optional<EditRecipe> editFilmNegative(QWidget* parent, const PhotoPreviewResult& source,
        const EditRecipe& committed)
    {
        QDialog dialog(parent);
        dialog.setObjectName("negativeDialog");
        dialog.setWindowTitle(QObject::tr("Film Negative"));
        dialog.resize(1050,760);
        auto* layout=new QVBoxLayout(&dialog);
        auto* modes=new QComboBox(&dialog);
        modes->setObjectName("negativeMode");
        modes->addItems({QObject::tr("Disabled"),QObject::tr("B&W Negative"),QObject::tr("Color Negative")});
        modes->setCurrentIndex(committed.negative ? int(committed.negative->mode()) : 2);
        layout->addWidget(modes);
        auto* panes=new QHBoxLayout;
        auto* original=new PhotoPreviewView(&dialog);
        original->setObjectName("negativeSamplingView");
        original->setAccessibleName(QObject::tr("Unedited negative film-base sampling view"));
        auto* positive=new PhotoPreviewView(&dialog);
        positive->setAccessibleName(QObject::tr("Reduced positive draft"));
        positive->setObjectName("negativeDraftView");
        for(auto item : {std::make_pair(original,QObject::tr("Source negative — select clear film base")),
                         std::make_pair(positive,QObject::tr("Reduced draft — committed framing"))}) {
            auto* column=new QVBoxLayout;
            column->addWidget(new QLabel(item.second,&dialog));
            column->addWidget(item.first,1);
            panes->addLayout(column,1);
        }
        layout->addLayout(panes,1);
        auto* patchControls=new QHBoxLayout;
        auto* native=new QPushButton(QObject::tr("100% / Fit"),&dialog);
        patchControls->addWidget(native);
        QObject::connect(native,&QPushButton::clicked,&dialog,[original]{original->setNativeZoom(!original->nativeZoom());});
        std::array<QSpinBox*,4> edges{};
        const std::array<QString,4> edgeLabels{QObject::tr("Left"),QObject::tr("Top"),QObject::tr("Right"),QObject::tr("Bottom")};
        for(std::size_t i=0;i<edges.size();++i) {
            auto* spin=new QSpinBox(&dialog);
            edges[i]=spin;
            spin->setObjectName(QStringLiteral("negativeEdge%1").arg(int(i)));
            spin->setAccessibleName(edgeLabels[i]);
            patchControls->addWidget(new QLabel(edgeLabels[i],&dialog));patchControls->addWidget(spin);
        }
        auto* sampleButton=new QPushButton(QObject::tr("Sample Film Base"),&dialog);
        sampleButton->setObjectName("sampleFilmBase");patchControls->addWidget(sampleButton);
        layout->addLayout(patchControls);
        auto* grid=new QGridLayout;
        grid->addWidget(new QLabel(QObject::tr("Relative density stops"),&dialog),0,0);
        grid->addWidget(new QLabel(QObject::tr("Black"),&dialog),0,1);
        grid->addWidget(new QLabel(QObject::tr("White"),&dialog),0,2);
        std::array<QDoubleSpinBox*,3> black{},white{};
        const std::array<QString,3> channels{QObject::tr("Red / Mono"),QObject::tr("Green"),QObject::tr("Blue")};
        for(std::size_t c=0;c<3;++c) {
            grid->addWidget(new QLabel(channels[c],&dialog),int(c)+1,0);
            for(auto* group:{&black,&white}) {
                auto* spin=new QDoubleSpinBox(&dialog);(*group)[c]=spin;
                spin->setRange(-4,16);spin->setDecimals(4);spin->setSingleStep(.01);
                const bool isBlack=group==&black;
                spin->setObjectName(QStringLiteral("negative%1%2").arg(isBlack?"Black":"White").arg(int(c)));
                spin->setAccessibleName(channels[c]+(isBlack?QObject::tr(" black"):QObject::tr(" white")));
                spin->setValue(committed.negative ? (isBlack?committed.negative->black()[c]:committed.negative->white()[c])/10000.0 : isBlack?0:6);
                grid->addWidget(spin,int(c)+1,isBlack?1:2);
            }
        }
        auto* linked=new QCheckBox(QObject::tr("Link RGB endpoint adjustments"),&dialog);
        linked->setChecked(!committed.negative || committed.negative->mode()==NegativeMode::Monochrome);
        grid->addWidget(linked,4,0,1,3);layout->addLayout(grid);
        auto* status=new QLabel(QObject::tr("Preparing verified source…"),&dialog);status->setWordWrap(true);layout->addWidget(status);
        auto* actions=new QHBoxLayout;
        auto* reset=new QPushButton(QObject::tr("Reset Negative Conversion"),&dialog);
        auto* apply=new QPushButton(QObject::tr("Apply"),&dialog);apply->setObjectName("applyNegative");
        auto* cancel=new QPushButton(QObject::tr("Cancel"),&dialog);cancel->setObjectName("cancelNegative");
        actions->addWidget(reset);actions->addStretch();actions->addWidget(apply);actions->addWidget(cancel);layout->addLayout(actions);

        std::optional<PhotoPreviewResult> verified;
        std::optional<FilmNegative::Base> base;
        std::optional<CropEdges> sampledPatch;
        std::optional<EditRecipe> draft, accepted;
        QThread* sampling=nullptr;
        QTimer debounce;debounce.setSingleShot(true);debounce.setInterval(40);
        PhotoPreviewLoader loader([&](PhotoPreviewResult result) {
            if(result.cropDraft) {
                if(result.image.isNull() || !result.source || !source.source || !result.source->matchesFile(*source.source)) {
                    status->setText(QObject::tr("Could not prepare the verified negative."));return;
                }
                verified=std::move(result);
                original->showPreview(*verified);
                const auto size=verified->fullRasterSize();
                CropEdges patch{0,0,size.width(),size.height()};
                if(committed.negative && committed.negative->matchesSource(verified->source->asset,verified->source->contentHash,verified->interpretation)
                    && committed.negative->matchesGeometry(size.width(),size.height())
                    && committed.negative->profileIdentity()==negativeProfileKey(verified->source->inputProfile,bool(verified->rawRaster))) {
                    base=committed.negative->base();sampledPatch=committed.negative->patch();patch=*sampledPatch;
                }
                original->showCrop(size,patch);
                debounce.start();
            } else if(draft && result.recipe==*draft && result.tonalDraft) {
                if(result.image.isNull()) { status->setText(QObject::tr("The positive draft could not be rendered.")); apply->setEnabled(false); } else { positive->showPreview(result.image,{},result.canonical); apply->setEnabled(true); }
            }
        },&dialog);
        const auto refresh=[&] {
            draft.reset();apply->setEnabled(false);
            const bool enabled=modes->currentIndex()!=0;
            const bool color=modes->currentIndex()==2;
            linked->setEnabled(color);
            for(std::size_t c=0;c<3;++c) { black[c]->setEnabled(enabled && (c==0 || color)); white[c]->setEnabled(enabled && (c==0 || color)); }
            sampleButton->setEnabled(enabled && verified && !sampling);
            if(!enabled) { draft=committed; draft->negative.reset(); apply->setEnabled(true); return; }
            if(!verified || !base || !sampledPatch) { status->setText(QObject::tr("Select a clean film-base rectangle and sample it."));return; }
            try {
                FilmNegative::Stops b{},w{};
                for(std::size_t c=0;c<3;++c) { b[c]=qRound(black[color?c:0]->value()*10000);w[c]=qRound(white[color?c:0]->value()*10000); }
                const auto size=verified->fullRasterSize();const auto& revision=*verified->source;
                draft=committed;
                draft->negative.emplace(static_cast<NegativeMode>(modes->currentIndex()),*base,b,w,*sampledPatch,size.width(),size.height(),
                    revision.asset,revision.contentHash,revision.interpretation,negativeProfileKey(revision.inputProfile,bool(verified->rawRaster)));
                status->setText(QObject::tr("Film base: %1, %2, %3. Draft is reduced resolution.").arg((*base)[0],0,'g',6).arg((*base)[1],0,'g',6).arg((*base)[2],0,'g',6));
                loader.render(*verified,*draft,false,false,true);
            } catch(const std::exception& e) { draft.reset(); status->setText(QString::fromUtf8(e.what())); }
        };
        QObject::connect(&debounce,&QTimer::timeout,&dialog,refresh);
        const auto schedule=[&] { apply->setEnabled(false);draft.reset();positive->showPreview(QImage{},QObject::tr("Preparing draft…"));debounce.start(); };
        original->setCropChanged([&] {
            if(!verified || !original->draftCrop())return;
            const auto patch=*original->draftCrop();const auto size=verified->fullRasterSize();
            const std::array<int,4> values{patch.left,patch.top,patch.right,patch.bottom};
            for(std::size_t i=0;i<4;++i) { QSignalBlocker block(edges[i]);edges[i]->setRange(0,i%2?size.height():size.width());edges[i]->setValue(values[i]); }
            if(sampledPatch && !(*sampledPatch==patch)) {base.reset();sampledPatch.reset();}
            schedule();
        });
        for(auto* spin:edges) QObject::connect(spin,qOverload<int>(&QSpinBox::valueChanged),&dialog,[&](int){
            if(!verified)return;
            const CropEdges patch{edges[0]->value(),edges[1]->value(),edges[2]->value(),edges[3]->value()};
            if(patch.fits(verified->fullRasterSize().width(),verified->fullRasterSize().height()))original->setDraftCrop(patch);
            else { base.reset();sampledPatch.reset();schedule(); }
        });
        for(auto* group:{&black,&white}) for(auto* spin:*group) QObject::connect(spin,qOverload<double>(&QDoubleSpinBox::valueChanged),&dialog,[&,group](double value){
            if(linked->isChecked() || modes->currentIndex()==1) for(auto* other:*group) {QSignalBlocker block(other);other->setValue(value);}
            schedule();
        });
        QObject::connect(modes,qOverload<int>(&QComboBox::currentIndexChanged),&dialog,[&](int){schedule();});
        QObject::connect(sampleButton,&QPushButton::clicked,&dialog,[&]{
            if(!verified || sampling || !original->draftCrop())return;
            const auto patch=*original->draftCrop();
            if(!(patch==CropEdges{edges[0]->value(),edges[1]->value(),edges[2]->value(),edges[3]->value()}))return;
            auto outcome=std::make_shared<std::optional<FilmNegative::Base>>();auto error=std::make_shared<QString>();
            base.reset();sampledPatch.reset();draft.reset();apply->setEnabled(false);sampleButton->setEnabled(false);
            status->setText(QObject::tr("Sampling film base…"));
            sampling=QThread::create([snapshot=*verified,patch,outcome,error]{try{*outcome=sampleFilmBase(snapshot,patch);}catch(const std::exception& e){*error=QString::fromUtf8(e.what());}});
            QObject::connect(sampling,&QThread::finished,&dialog,[&,patch,outcome,error,worker=sampling]{
                worker->wait();worker->deleteLater();sampling=nullptr;
                if(*outcome && original->draftCrop() && *original->draftCrop()==patch) {base=**outcome;sampledPatch=patch;schedule();}
                else {sampleButton->setEnabled(true);status->setText(error->isEmpty()?QObject::tr("Sampling selection changed."):*error);}
            });
            sampling->start();
        });
        QObject::connect(apply,&QPushButton::clicked,&dialog,[&]{if(draft){accepted=*draft;dialog.accept();}});
        QObject::connect(cancel,&QPushButton::clicked,&dialog,&QDialog::reject);
        QObject::connect(reset,&QPushButton::clicked,&dialog,[&]{accepted=committed;accepted->negative.reset();dialog.accept();});
        apply->setEnabled(false);sampleButton->setEnabled(false);
        loader.render(source,EditRecipe{},true);
        dialog.exec();
        debounce.stop();loader.clear();
        if(sampling){sampling->requestInterruption();sampling->wait();delete sampling;}
        return accepted;
    }
}
