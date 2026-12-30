#pragma once

#include "native_region_check.hpp"
#include "frontend/monitor_profile_provider.hpp"
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QSemaphore>
#include <QTimer>
#include <QThread>

namespace afterimage::frontend {
    // Installed only by the opt-in test executable. Keep the real view's navigation,
    // Fit, comparison state and geometry. Intercept only its native paint.
    class NativeInspectionStudy final : public QObject {
    public:
        enum class Mode { Production, Cold, Warm, Disabled };
        struct Sample {
            double first = 0, complete = 0, ready = 0, prepare = 0, filter = 0, icc = 0, setup = 0;
            double maxGap = 0;
            int hits = 0, misses = 0, evictions = 0;
            std::size_t cache = 0, scratch = 0;
            std::array<int, 4> covered {};
            int total = 0;
        };
        struct Request {
            std::uint64_t generation, epoch;
            PhotoPreviewResult source;
            imaging::ProfileInput monitor;
            QRect rect;
            bool compare;
            Mode mode;
            double start;
        };
        explicit NativeInspectionStudy(PhotoPreviewView& view) : view_(view)
        {
            view_.installEventFilter(this);
            timer_.setTimerType(Qt::PreciseTimer);
            connect(&timer_, &QTimer::timeout, this, [this] { tick(); });
            timer_.start(5);
        }
        ~NativeInspectionStudy() override
        {
            view_.removeEventFilter(this);
            cancel();
            if (active_)
                active_->wait();
        }
        void cancel()
        {
            ++serial_;
            if (active_ && !active_->isFinished()) {
                if (!cancelAt_)
                    cancelAt_ = now();
                active_->requestInterruption();
            }
            if (pending_)
                ++dropped;
            pending_.reset();
            current_.reset();
            parts_.clear();
        }
        void request(const PhotoPreviewResult& source, Mode mode, std::uint64_t epoch,
            const imaging::ProfileInput& profile = {})
        {
            const auto start = now();
            cancel();
            require(view_.nativeZoom() && view_.canInspect(), "Missing native inspection source.");
            const QRect rect = view_.inspectionRect();
            const bool compare = view_.comparing();
            const auto area = qint64(rect.width()) * rect.height();
            const auto limit = sizeof(void*) == 4 ? 2097152 : 4194304;
            require(!rect.isEmpty() && area * (compare ? 2 : 1) <= limit,
                "Native viewport exceeds existing display admission.");
            require(bool(qualification::verifiedPreSpatialIdentity(source, epoch)),
                "Unverified request.");
            require(!compare || source.recipe == committedRecipe, "Draft in comparison.");
            current_ = Request { serial_, epoch, source, profile, rect, compare, mode, start };
            pending_ = current_;
            sample = {};
            sample.total = int(area);
            error_.clear();
            painted_ = received_ = 0;
            lastTick_ = start;
            view_.update();
            startPending();
        }
        static double now() { return qualification::spatialNow(); }
        static void require(bool ok, const char* reason)
        {
            qualification::spatialRequire(ok, reason);
        }
        template <class Predicate> void wait(Predicate done)
        {
            QElapsedTimer timer;
            timer.start();
            while (!done() && timer.elapsed() < 90000) {
                QApplication::processEvents(QEventLoop::AllEvents, 5);
                if (!error_.isEmpty())
                    throw std::runtime_error(error_.toStdString());
                QThread::msleep(1);
            }
            require(done(), "Native integration study deadline exceeded.");
        }
        void waitComplete()
        {
            wait([&] { return current_ && sample.complete && !active_ && !pending_; });
            require(painted_ == sample.total, "Incomplete native coverage.");
        }
        void check(const QImage& oracle, const QImage& before = {}) const
        {
            require(current_ && oracle.size() == current_->source.compositionSize(),
                "Wrong oracle dimensions.");
            QRegion unionOfRegions;
            for (const auto& part : parts_) {
                require(!unionOfRegions.intersects(part.rect), "Overlapping presentation.");
                unionOfRegions += part.rect;
                require(part.after == oracle.copy(part.rect),
                    "After region differs from canonical frame.");
                if (current_->compare)
                    require(part.before == before.copy(part.rect),
                        "Before region differs from canonical frame.");
            }
            require(unionOfRegions == QRegion(current_->rect), "Missing native pixels.");
        }
        struct Evidence {
            QRect rect;
            QByteArray digest;
        };
        static QByteArray rgbDigest(const QImage& image)
        {
            QCryptographicHash hash(QCryptographicHash::Sha256);
            require(image.format() == QImage::Format_RGB888, "Unexpected native display encoding.");
            for (int y = 0; y < image.height(); ++y)
                hash.addData(
                    reinterpret_cast<const char*>(image.constScanLine(y)), 3 * image.width());
            return hash.result();
        }
        void record(std::vector<Evidence>& evidence) const
        {
            require(
                current_ && coveredRegion() == QRegion(current_->rect), "Missing patch coverage.");
            for (const auto& part : parts_)
                evidence.push_back({ part.rect, rgbDigest(part.after) });
        }
        int dropped = 0, cancelled = 0, stale = 0;
        double cancelLatency = 0, obsoleteMs = 0;
        int obsoleteRows = 0;
        EditRecipe committedRecipe;
        Sample sample;
        QRect viewport() const { return view_.inspectionRect(); }
        bool running() const { return active_ && active_->isRunning(); }
        bool delivered() const { return received_ != 0; }

    private:
        struct Part {
            QRect rect;
            QImage after, before;
            double ready;
        };
        struct Work {
            QSemaphore credit { 1 };
            Sample stats;
            QString error;
            double start = 0, finish = 0;
            int rows = 0;
        };
        PhotoPreviewView& view_;
        qualification::NativeRegionEvaluator evaluator_;
        QTimer timer_;
        std::uint64_t serial_ = 0;
        double cancelAt_ = 0, lastTick_ = 0;
        QThread* active_ = nullptr;
        std::optional<Request> current_, pending_;
        std::vector<Part> parts_;
        QString error_;
        int painted_ = 0, received_ = 0;

        void tick()
        {
            if (!current_ || sample.complete)
                return;
            const auto t = now();
            sample.maxGap = std::max(sample.maxGap, t - lastTick_);
            lastTick_ = t;
        }
        bool matches(std::uint64_t generation) const
        {
            return current_ && generation == serial_ && view_.nativeZoom()
                && current_->compare == view_.comparing() && current_->rect == viewport();
        }

    public:
        // Use the same centre-first order for the adaptive cache experiment.
        static std::vector<QRect> patches(QRect visible)
        {
            std::vector<QRect> list;
            for (int y = visible.top(); y <= visible.bottom(); y += 192)
                for (int x = visible.left(); x <= visible.right(); x += 256)
                    list.push_back(visible.intersected(QRect(x, y, 256, 192)));
            const auto centre = visible.center();
            std::stable_sort(list.begin(), list.end(), [centre](QRect a, QRect b) {
                return (a.center() - centre).manhattanLength()
                    < (b.center() - centre).manhattanLength();
            });
            return list;
        }

    private:
        void run(const Request& job, const std::shared_ptr<Work>& work)
        {
            auto* thread = QThread::currentThread();
            const auto stop = [thread] { return thread->isInterruptionRequested(); };
            if (job.mode == Mode::Cold)
                evaluator_.clear();
            const auto order = job.mode == Mode::Production ? std::vector<QRect> { job.rect }
                                                            : patches(job.rect);
            auto render = [&](const PhotoPreviewResult& input, QRect rect) {
                if (job.mode == Mode::Production)
                    return renderPreviewRegion(input, rect, job.monitor);
                auto part = evaluator_.render(
                    input, job.epoch, rect, job.monitor, job.mode != Mode::Disabled, stop);
                auto& s = work->stats;
                s.hits += part.hits;
                s.misses += part.misses;
                s.evictions += part.evictions;
                s.cache = std::max(s.cache, part.cacheBytes);
                s.scratch = std::max(s.scratch, part.scratchBytes);
                s.prepare += part.prepareMs;
                s.filter += part.filterMs;
                s.icc += part.displayMs;
                s.setup += part.transformSetupMs;
                work->rows += part.rows;
                return std::move(part.image);
            };
            for (const auto rect : order) {
                if (stop())
                    return;
                Part part { rect, render(job.source, rect), {}, 0 };
                if (job.compare && !stop()) {
                    auto before = job.source;
                    before.recipe = comparisonBaseline(job.source.recipe);
                    part.before = render(before, rect);
                }
                if (stop())
                    return;
                require(part.after.size() == rect.size()
                        && (!job.compare || part.before.size() == rect.size()),
                    "Incomplete native patch.");
                part.ready = now();
                // Only one queued result plus one tile under construction.
                while (!work->credit.tryAcquire(1, 2))
                    if (stop())
                        return;
                QMetaObject::invokeMethod(
                    this,
                    [this, work, generation = job.generation, part = std::move(part)]() mutable {
                        work->credit.release();
                        if (!matches(generation)) {
                            ++stale;
                            return;
                        }
                        received_ += part.rect.width() * part.rect.height();
                        sample.ready = part.ready - current_->start;
                        parts_.push_back(std::move(part));
                        view_.repaint();
                    },
                    Qt::QueuedConnection);
            }
        }
        void startPending()
        {
            if (active_ || !pending_)
                return;
            const auto job = *pending_;
            pending_.reset();
            const auto work = std::make_shared<Work>();
            auto* thread = QThread::create([this, job, work] {
                work->start = now();
                try {
                    run(job, work);
                }
                catch (const std::exception& e) {
                    work->error = QString::fromUtf8(e.what());
                }
                work->finish = now();
            });
            active_ = thread;
            thread->setParent(this);
            connect(thread, &QThread::finished, this, [this, thread, id = job.generation, work] {
                thread->wait();
                active_ = nullptr;
                thread->deleteLater();
                if (matches(id)) {
                    error_ = work->error;
                    const auto& s = work->stats;
                    sample.hits = s.hits;
                    sample.misses = s.misses;
                    sample.evictions = s.evictions;
                    sample.cache = s.cache;
                    sample.scratch = s.scratch;
                    sample.prepare = s.prepare;
                    sample.filter = s.filter;
                    sample.icc = s.icc;
                    sample.setup = s.setup;
                }
                else {
                    ++cancelled;
                    obsoleteMs += work->finish - work->start;
                    obsoleteRows += work->rows;
                    if (cancelAt_)
                        cancelLatency = std::max(cancelLatency, work->finish - cancelAt_);
                }
                cancelAt_ = 0;
                startPending();
            });
            thread->start();
        }
        bool eventFilter(QObject* object, QEvent* event) override
        {
            if (object != &view_ || event->type() != QEvent::Paint || !view_.nativeZoom())
                return false;
            QPainter p(&view_);
            p.fillRect(view_.rect(), Qt::black);
            if (!matches(serial_)) {
                p.setPen(Qt::white);
                p.drawText(view_.rect(), Qt::AlignCenter, "Native preview pending");
                return true;
            }
            const qreal dpr = view_.devicePixelRatioF();
            for (int side = 0; side <= int(current_->compare); ++side) {
                const auto pane
                    = current_->compare ? view_.comparisonPane(side != 0) : view_.inspectionPane();
                const auto origin = view_.imageBounds().topLeft()
                    + (current_->compare ? pane.topLeft() - view_.comparisonPane(false).topLeft()
                                         : QPointF {});
                p.setClipRect(pane);
                for (const auto& part : parts_) {
                    const auto dest = origin + QPointF(part.rect.topLeft()) / dpr;
                    p.drawImage(QRectF(dest, QSizeF(part.rect.size()) / dpr),
                        side ? part.before : part.after);
                }
                p.setClipping(false);
                if (current_->compare) {
                    p.setPen(Qt::white);
                    p.drawText(QRectF(pane.left(), 0, pane.width(), pane.top()), Qt::AlignCenter,
                        side ? "Before (same framing)" : "After");
                }
            }
            if (received_ < sample.total) {
                p.setPen(Qt::white);
                const auto gap = QRegion(current_->rect).subtracted(coveredRegion());
                if (!gap.isEmpty()) {
                    const auto missing = *gap.begin();
                    const auto bounds
                        = QRectF(view_.imageBounds().topLeft() + QPointF(missing.topLeft()) / dpr,
                            QSizeF(missing.size()) / dpr);
                    p.setClipRect(bounds);
                    p.drawText(bounds, Qt::AlignCenter, "Preparing native pixels");
                }
            }
            p.end();
            if (received_ > painted_) {
                tick();
                const double elapsed = now() - current_->start;
                if (!painted_)
                    sample.first = elapsed;
                painted_ = received_;
                const int deadlines[] = { 100, 250, 500, 1000 };
                for (int i = 0; i < 4; ++i)
                    if (elapsed <= deadlines[i])
                        sample.covered[i] = painted_;
                if (painted_ == sample.total)
                    sample.complete = elapsed;
            }
            return true;
        }
        QRegion coveredRegion() const
        {
            QRegion region;
            for (const auto& part : parts_)
                region += part.rect;
            return region;
        }
    };
}

namespace afterimage::qualification {
    using Inspection = frontend::NativeInspectionStudy;
    using InspectionMode = Inspection::Mode;

    // Production loader for committed and tonal draft paints. The qualification
    // path receives an immutable view of that same already-developed source.
    struct NativeSession {
        frontend::PhotoPreviewView view { nullptr };
        Inspection study { view };
        std::optional<PhotoPreviewResult> rendered;
        frontend::PhotoPreviewLoader loader {
            [this](PhotoPreviewResult result) { rendered = std::move(result); }, nullptr
        };

        NativeSession()
        {
            view.setFrameShape(QFrame::NoFrame);
            view.resize(960, 640);
            view.show();
            QApplication::processEvents();
        }
        double fit(const PhotoPreviewResult& input, bool draft)
        {
            study.cancel();
            view.setNativeZoom(false);
            rendered.reset();
            const auto start = spatialNow();
            loader.render(input, input.recipe, false, false, draft);
            study.wait([&] { return rendered.has_value(); });
            spatialRequire(!rendered->image.isNull(), "Production Fit failed.");
            if (draft)
                view.showTonalDraft(*rendered);
            else {
                view.showPreview(*rendered);
                study.committedRecipe = rendered->recipe;
            }
            view.repaint();
            return spatialNow() - start;
        }
    };
    inline QImage fullNativeReference(
        const PhotoPreviewResult& source, const imaging::ProfileInput& monitor = {})
    {
        const auto frame = frontend::renderPreviewRegion(
            source, QRect(QPoint {}, source.compositionSize()), monitor);
        spatialRequire(!frame.isNull(), "Native full-frame reference unavailable.");
        return frame;
    }
    inline void checkNativeInteractions()
    {
        checkNativeRegions();
        NativeSession session;
        auto& view = session.view;
        auto& study = session.study;
        auto source = nativeFixture({ 621, 435 });
        source.variant = VariantKey { PhotoId::generate(), VariantId::generate() };
        source.recipe.sharpening = Sharpening(100, 10, 3);
        session.fit(source, false);
        view.resize(399, 289);
        view.setNativeZoom(true);
        const auto original = fullNativeReference(source);
        const auto verify = [&](const PhotoPreviewResult& input, std::uint64_t epoch,
                                const imaging::ProfileInput& profile = {}) {
            study.request(input, InspectionMode::Warm, epoch, profile);
            study.waitComplete();
            study.check(fullNativeReference(input, profile));
        };
        verify(source, 1);
        const auto initial = study.viewport();
        const auto pan = [&](QEvent::Type type, QPointF position) {
            QMouseEvent event(type, position, Qt::MiddleButton,
                type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::MiddleButton,
                Qt::NoModifier);
            QApplication::sendEvent(&view, &event);
        };
        study.request(source, InspectionMode::Cold, 1);
        pan(QEvent::MouseButtonPress, { 175, 100 });
        pan(QEvent::MouseMove, { 115, 90 });
        pan(QEvent::MouseButtonRelease, { 115, 90 });
        spatialRequire(initial != study.viewport(), "Middle drag failed to move inspection.");
        verify(source, 1);
        study.request(source, InspectionMode::Warm, 1);
        view.resize(281, 205);
        verify(source, 1);
        // Each handoff supersedes the previous job before Qt can publish it.
        auto edited = source;
        edited.recipe.sharpening = Sharpening(161, 21, 0);
        study.request(source, InspectionMode::Cold, 1);
        verify(edited, 1);
        study.request(edited, InspectionMode::Warm, 1);
        verify(source, 1); // undo snapshot
        study.request(source, InspectionMode::Warm, 1);
        verify(edited, 1); // redo snapshot
        const imaging::ProfileInput other { true, imaging::workingRommProfile() };
        study.request(edited, InspectionMode::Cold, 1);
        verify(edited, 1, other);
        auto copy = edited;
        copy.variant->id = VariantId::generate();
        copy.recipe.exposure = ExposureAdjustment(5);
        study.request(edited, InspectionMode::Warm, 1, other);
        verify(copy, 1);
        auto replacement = nativeFixture(source.raster.size());
        replacement.raster.fill(Qt::blue);
        replacement.source->contentHash
            = hashBytes(reinterpret_cast<const char*>(replacement.raster.constBits()),
                std::size_t(replacement.raster.sizeInBytes()));
        replacement.recipe.sharpening = edited.recipe.sharpening;
        study.request(copy, InspectionMode::Warm, 1);
        verify(replacement, 2);
        study.request(replacement, InspectionMode::Warm, 2);
        study.cancel();
        view.showPreview(QImage {}); // catalog close
        study.wait([&] { return !study.running(); });
        QApplication::processEvents();
        spatialRequire(!study.delivered() && !view.canInspect(), "Stale catalog pixels survived.");
        auto geometry = source;
        geometry.recipe.crop = Crop::forSource(CropEdges { 13, 11, 601, 419 }, 621, 435,
            source.source->asset, source.source->contentHash, source.interpretation);
        geometry.recipe.rotation = UserRotation::Clockwise270;
        geometry.recipe.straightening = StraighteningAngle(365);
        session.fit(source, false);
        view.setNativeZoom(true);
        study.request(source, InspectionMode::Cold, 3);
        session.fit(geometry, false);
        view.setNativeZoom(true);
        verify(geometry, 3);
        spatialRequire(view.beginComparison(*session.rendered), "Could not enter Comparison.");
        auto before = geometry;
        before.recipe = comparisonBaseline(geometry.recipe);
        study.request(geometry, InspectionMode::Warm, 3);
        study.waitComplete();
        study.check(fullNativeReference(geometry), fullNativeReference(before));
        study.request(geometry, InspectionMode::Cold, 3);
        view.endComparison();
        verify(geometry, 3);
        const auto restore = session.fit(source, false);
        spatialRequire(
            fullNativeReference(source) == original && session.loader.sourceLoadCount() == 0,
            "Interaction changed canonical pixels or requested a source.");
        std::cout << "Interaction checks passed; restoredFitMs=" << restore
                  << " cancelled=" << study.cancelled << " stale=" << study.stale
                  << " reloads=" << session.loader.sourceLoadCount() << std::endl;
    }

    inline void reportNativeSample(
        const char* name, int index, QRect rect, const Inspection::Sample& s)
    {
        std::cout << "sample " << name << " " << index << " " << rect.width() << "x"
                  << rect.height() << " first=" << s.first << " complete=" << s.complete
                  << " ready=" << s.ready << " prep=" << s.prepare << " filter=" << s.filter
                  << " icc=" << s.icc << " setup=" << s.setup << " gap=" << s.maxGap
                  << " hits=" << s.hits << " misses=" << s.misses << " evicted=" << s.evictions
                  << " cache=" << s.cache << " scratch=" << s.scratch << " coverage=";
        for (auto count : s.covered)
            std::cout << 100. * count / s.total << ",";
        std::cout << std::endl;
    }
    inline void studyNativePreview(
        PhotoPreviewResult source, bool large, void (*memory)(const char*))
    {
        NativeSession session;
        auto& study = session.study;
        auto& view = session.view;
        const auto size = source.compositionSize();
        source.recipe.sharpening = Sharpening(35, 10, 3);
        const double startFit = session.fit(source, false);
        std::cout << "InitialFit=" << startFit << " size=" << size.width() << "x" << size.height()
                  << std::endl;
        memory("Fit");
        const std::array<Sharpening, 3> series { Sharpening(70, 8, 2), Sharpening(145, 17, 3),
            Sharpening(190, 30, 6) };
        std::array<std::vector<Inspection::Evidence>, 3> records;
        int verified = 0;
        // Keep only validation digests. Full-size RGB888 references are generated
        // one at a time after collecting interactive process high-water marks.
        for (const auto extent : { QSize(960, 640), QSize(1600, 900) }) {
            if (extent.width() > 1000 && !large)
                continue;
            view.resize(extent);
            view.setNativeZoom(true);
            for (auto mode :
                { InspectionMode::Production, InspectionMode::Cold, InspectionMode::Warm }) {
                const char* label = mode == InspectionMode::Production ? "production"
                    : mode == InspectionMode::Cold                     ? "cold"
                                                                       : "warm";
                // The last cold result supplies the initial warm cache contents.
                for (int i = 0; i < 6; ++i) {
                    const auto index = i % series.size();
                    source.recipe.sharpening = series[index];
                    study.request(source, mode, 1);
                    study.waitComplete();
                    reportNativeSample(label, i, study.viewport(), study.sample);
                    study.record(records[index]);
                    ++verified;
                }
                memory(label);
            }
        }
        view.resize(960, 640);
        // Simulate a continuous drag, then settle the latest value. Discarded
        // intermediate requests never contribute a successful latency sample.
        study.request(source, InspectionMode::Cold, 1);
        study.wait([&] { return study.running(); });
        for (int i = 0; i < 12; ++i) {
            const auto end = spatialNow() + 12;
            while (spatialNow() < end) {
                QApplication::processEvents(QEventLoop::AllEvents, 2);
                QThread::msleep(1);
            }
            source.recipe.sharpening = Sharpening(50 + i * 10, 12, 3);
            study.request(source, InspectionMode::Warm, 1);
        }
        study.waitComplete();
        reportNativeSample("burst", 0, study.viewport(), study.sample);
        memory("After all interactions");
        study.check(fullNativeReference(source));
        std::cout << "burst dropped=" << study.dropped << " cancelled=" << study.cancelled
                  << " stale=" << study.stale << " cancelMax=" << study.cancelLatency
                  << " obsoleteMs=" << study.obsoleteMs << " obsoleteRows=" << study.obsoleteRows
                  << std::endl;
        const auto finalFit = session.fit(source, false);
        spatialRequire(!session.loader.sourceLoadCount(), "Unexpected source re-read.");
        std::cout << "restoredFit=" << finalFit << " validated=" << verified
                  << " extraLoads=" << session.loader.sourceLoadCount() << std::endl;
        for (int i = 0; i < int(series.size()); ++i) {
            source.recipe.sharpening = series[i];
            const auto draft = session.fit(source, true);
            const auto settled = session.fit(source, false);
            const auto start = spatialNow();
            const auto reference = fullNativeReference(source);
            std::cout << "settled " << i << " draft=" << draft << " fit=" << settled
                      << " full=" << spatialNow() - start << " verifiedParts=" << records[i].size()
                      << std::endl;
            for (const auto& record : records[i])
                spatialRequire(record.digest == Inspection::rgbDigest(reference.copy(record.rect)),
                    "Native region differs from corresponding full-frame result.");
        }
        memory("Including oracle");
    }
}
