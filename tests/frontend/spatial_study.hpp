#pragma once
#include "spatial_region.hpp"
#include "frontend/edited_thumbnail.hpp"
#include "core/file_hasher.hpp"
#include <QPainter>
#include <QCryptographicHash>
#include <QWidget>
#include <QThread>
#include <QEventLoop>
#include <chrono>

namespace afterimage::qualification {
    inline double spatialNow()
    {
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }
    inline void spatialRequire(bool condition, const char* message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }
    enum class SpatialKind {
        ProductionRegion,
        ColdRegion,
        WarmRegion,
        ProductionDraft,
        ProductionFit,
        CombinedFit
    };
    struct SpatialRequest {
        std::uint64_t generation = 0;
        SpatialKind kind;
        QRect region;
        SpatialParameters parameters;
        double submitted = 0;
    };
    struct SpatialDelivery {
        SpatialRequest request;
        SpatialRegionResult result;
        double ready = 0;
        QString error;
    };

    // Real QWidget paint instrumentation: placeholders and superseded paint
    // events cannot satisfy a current generation's latency measurement.
    class SpatialCanvas final : public QWidget {
    public:
        void begin(const SpatialRequest& request)
        {
            expected_ = request.generation;
            image_ = {};
            last.result.image = {};
            painted_ = 0;
            paintedAt_ = 0;
            update();
        }
        void deliver(SpatialDelivery delivery)
        {
            if (delivery.request.generation != expected_) {
                ++staleDeliveries;
                return;
            }
            last = std::move(delivery);
            image_ = last.result.image;
            if (!image_.isNull()) {
                const auto dpr = devicePixelRatioF();
                resize(int(std::ceil(image_.width() / dpr)), int(std::ceil(image_.height() / dpr)));
            }
            repaint();
        }
        bool currentPainted(std::uint64_t generation) const { return painted_ == generation; }
        double paintMs() const { return paintedAt_ - last.request.submitted; }
        SpatialDelivery last {};
        int staleDeliveries = 0;

    protected:
        void paintEvent(QPaintEvent*) override
        {
            QPainter painter(this);
            painter.fillRect(rect(), QColor(26, 28, 30));
            if (!image_.isNull() && last.request.generation == expected_) {
                auto native = image_;
                native.setDevicePixelRatio(devicePixelRatioF());
                painter.drawImage(QPoint(0, 0), native);
                painter.end();
                if (painted_ != expected_) {
                    painted_ = expected_;
                    paintedAt_ = spatialNow();
                }
            }
            else {
                painter.setPen(Qt::white);
                painter.drawText(
                    rect(), Qt::AlignCenter, QStringLiteral("Spatial adjustment pending"));
            }
        }

    private:
        QImage image_;
        std::uint64_t expected_ = 0, painted_ = 0;
        double paintedAt_ = 0;
    };

    // Isolated single worker, one latest pending request, no scheduler or pool.
    // The worker owns the cache, decoded source remains on the existing admission path.
    class SpatialWorker final {
    public:
        SpatialWorker(const PhotoPreviewResult& source, SpatialCanvas& canvas)
            : source_(source), canvas_(canvas), identity_(verifiedPreSpatialIdentity(source, 1)),
              thread_([this] { process(); })
        {
        }
        ~SpatialWorker()
        {
            stopping_ = true;
            ++latest_;
            wake_.notify_one();
            thread_.join();
        }
        std::uint64_t submit(SpatialKind kind, QRect rect, SpatialParameters parameters)
        {
            const double submitted = spatialNow();

            SpatialRequest request;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                request = SpatialRequest { ++latest_, kind, rect, parameters, submitted };
                if (activeGeneration_ && cancelRequested_ == 0) cancelRequested_ = submitted;
                if (pending_) ++dropped_;
                pending_ = request;
            }
            canvas_.begin(request);
            wake_.notify_one();
            return request.generation;
        }
        int dropped() const { return dropped_; }
        int obsolete() const { return obsolete_; }
        int cacheHits() const { return cacheHits_; }
        int cacheMisses() const { return cacheMisses_; }
        bool active(std::uint64_t generation) const { return activeGeneration_ == generation; }
        double lastCancelMs() const { return cancellationMs_; }
        int obsoleteRows() const { return obsoleteRows_; }
        double obsoleteWorkMs() const { return obsoleteWorkMs_; }
        std::size_t maximumCache() const { return maximumCache_; }
        std::size_t maximumScratch() const { return maximumScratch_; }
        void waitPaint(std::uint64_t generation)
        {
            QElapsedTimer timer;
            timer.start();
            while (!canvas_.currentPainted(generation) && timer.elapsed() < 90000) {
                QApplication::processEvents(QEventLoop::AllEvents, 5);
                if (canvas_.last.request.generation == generation && !canvas_.last.error.isEmpty())
                    throw std::runtime_error(canvas_.last.error.toStdString());
                QThread::msleep(1);
            }
            spatialRequire(canvas_.currentPainted(generation),
                "No completed current-parameter spatial paint before study deadline.");
        }

    private:
        static void updateMax(std::atomic<std::size_t>& value, std::size_t observed)
        {
            auto previous = value.load();
            while (previous < observed && !value.compare_exchange_weak(previous, observed)) { };
        }
        SpatialRegionResult execute(
            const SpatialRequest& request, PreSpatialReader& reader, PreSpatialCache& cache)
        {
            const auto cancel = [&] { return stopping_ || latest_ != request.generation; };
            auto sourceRecipe = source_;
            sourceRecipe.recipe.sharpening = request.parameters.sharpen;
            SpatialRegionResult result;
            QElapsedTimer timer;
            timer.start();
            if (request.kind == SpatialKind::ProductionRegion) {
                result.image = frontend::renderPreviewRegion(sourceRecipe, request.region, {});
                result.filterMs = timer.nsecsElapsed() / 1e6;
                return result;
            }
            if (request.kind == SpatialKind::ProductionDraft) {
                result.image = frontend::renderTonalDraft(sourceRecipe).image;
                result.filterMs = timer.nsecsElapsed() / 1e6;
                return result;
            }
            if (request.kind == SpatialKind::ProductionFit) {
                const imaging::ProfileInput none {};
                const auto rendered = frontend::renderManagedPhoto(sourceRecipe.raster,
                    sourceRecipe.embeddedProfile ? *sourceRecipe.embeddedProfile : none,
                    sourceRecipe.rawRaster.get(), sourceRecipe.recipe, 1024, true,
                    imaging::OutputTransformVersion::IccV1, true);
                result.image = rendered.image;
                result.filterMs = timer.nsecsElapsed() / 1e6;
                result.rows = sourceRecipe.compositionSize().height();
                return result;
            }
            if (request.kind == SpatialKind::CombinedFit) {
                const auto size = source_.compositionSize();
                NoiseStudyArea area(size, 1024);
                imaging::RgbHistogram histogram;
                std::vector<LinearRgb> strip;
                int stripStart = -1, stripHeight = 0;
                const auto stats = runSpatialChain(
                    size, request.parameters,
                    [&](int y, LinearRgb* dst, std::size_t n) {
                        if (cancel())
                            return false;
                        if (stripStart < 0 || y >= stripStart + stripHeight) {
                            stripStart = y;
                            stripHeight = std::min(16, size.height() - y);
                            strip.resize(std::size_t(stripHeight) * size.width());
                            if (!reader.fill(
                                    QRect(0, y, size.width(), stripHeight), strip.data(), cancel))
                                return false;
                        }
                        std::copy_n(
                            strip.data() + std::size_t(y - stripStart) * size.width(), n, dst);
                        return true;
                    },
                    [&](int y, const LinearRgb* row, std::size_t n) {
                        area.add(y, row);
                        histogram.add(row, n);
                    },
                    cancel);
                result.filterMs = timer.nsecsElapsed() / 1e6;
                result.rows = stats.rows;
                result.scratchBytes = stats.scratch + strip.capacity() * sizeof(LinearRgb)
                    + area.scratchBytes()
                    + PreSpatialCache::pixels(QRect(QPoint {}, area.size())) * sizeof(LinearRgb);
                if (stats.complete && !cancel()) {
                    timer.restart();
                    result.image = noiseStudyImage(area.pixels(), area.size());
                    result.displayMs = timer.nsecsElapsed() / 1e6;
                }
                return result;
            }
            return spatialRegion(
                identity_, request.region, request.parameters, cache,
                [&](QRect r, LinearRgb* dst, const auto& stop) {
                    return reader.fill(r, dst, stop);
                },
                cancel, request.kind == SpatialKind::WarmRegion);
        }
        void process()
        {
            PreSpatialCache cache;
            try {
                PreSpatialReader reader(source_);
                while (!stopping_) {
                    SpatialRequest request {};
                    {
                        std::unique_lock<std::mutex> lock(mutex_);
                        wake_.wait(lock, [&] { return stopping_ || pending_.has_value(); });
                        if (stopping_)
                            break;
                        request = *pending_;
                        pending_.reset();
                        activeGeneration_=request.generation;
                        cancelRequested_=0;
                    }
                    const double start = spatialNow();
                    SpatialDelivery delivery;
                    delivery.request = request;
                    try {
                        delivery.result = execute(request, reader, cache);
                        if (delivery.result.image.isNull() && latest_ == request.generation)
                            delivery.error = QStringLiteral(
                                "Current region failed or exceeded bounded cache admission.");
                    }
                    catch (const std::exception& e) {
                        delivery.error = QString::fromUtf8(e.what());
                    }
                    delivery.ready = spatialNow();
                    cacheHits_=cache.hits; cacheMisses_=cache.misses;
                    updateMax(maximumCache_, cache.bytes());
                    updateMax(maximumScratch_, delivery.result.scratchBytes);
                    double requested=0;
                    { std::lock_guard<std::mutex> lock(mutex_); requested=cancelRequested_; activeGeneration_=0; cancelRequested_=0; }
                    if (latest_ != request.generation || stopping_) {
                        ++obsolete_;
                        obsoleteRows_ = delivery.result.rows;
                        obsoleteWorkMs_ = delivery.ready - start;
                        cancellationMs_ = requested>0 ? std::max(0.,delivery.ready-requested) : 0.;
                        continue;
                    }
                    QMetaObject::invokeMethod(
                        &canvas_,
                        [canvas = &canvas_, delivery = std::move(delivery)]() mutable {
                            canvas->deliver(std::move(delivery));
                        },
                        Qt::QueuedConnection);
                }
            }
            catch (const std::exception& e) {
                SpatialDelivery error;
                error.request.generation = latest_;
                error.error = QString::fromUtf8(e.what());
                QMetaObject::invokeMethod(
                    &canvas_,
                    [canvas = &canvas_, error = std::move(error)]() mutable {
                        canvas->deliver(std::move(error));
                    },
                    Qt::QueuedConnection);
            }
        }
        const PhotoPreviewResult& source_;
        SpatialCanvas& canvas_;
        std::optional<PreSpatialIdentity> identity_;
        std::atomic<bool> stopping_ { false };
        std::atomic<std::uint64_t> latest_ { 0 };
        std::atomic<int> dropped_ { 0 }, obsolete_ { 0 }, obsoleteRows_ { 0 };
        std::atomic<double> cancellationMs_ { 0 }, obsoleteWorkMs_ { 0 };
        std::atomic<std::uint64_t> activeGeneration_{0};
        std::atomic<int> cacheHits_{0},cacheMisses_{0};
        double cancelRequested_=0;
        std::atomic<std::size_t> maximumCache_ { 0 }, maximumScratch_ { 0 };
        std::mutex mutex_;
        std::condition_variable wake_;
        std::optional<SpatialRequest> pending_;
        std::thread thread_;
    };
    struct SpatialSeries {
        std::vector<QByteArray> results;
        std::vector<double> paints, ready, prepare, filter, display;
    };
    inline double spatialPercentile(std::vector<double> values, double fraction)
    {
        std::sort(values.begin(), values.end());
        return values[std::max<std::size_t>(1, std::size_t(std::ceil(fraction * values.size())))
            - 1];
    }
    inline void printSpatialSeries(const char* name, const SpatialSeries& s)
    {
        std::cout << name << " n=" << s.paints.size()
                  << " medianPaintMs=" << spatialPercentile(s.paints, .5)
                  << " p95PaintMs=" << spatialPercentile(s.paints, .95)
                  << " medianReadyMs=" << spatialPercentile(s.ready, .5)
                  << " p95ReadyMs=" << spatialPercentile(s.ready, .95)
                  << " medianPrepareMs=" << spatialPercentile(s.prepare, .5)
                  << " medianFilterMs=" << spatialPercentile(s.filter, .5)
                  << " medianIccMs=" << spatialPercentile(s.display, .5) << '\n';
    }
    inline SpatialSeries spatialSeries(SpatialWorker& worker, SpatialCanvas& canvas,
        SpatialKind kind, QRect rect, int type, bool warm)
    {
        SpatialSeries out;
        const auto parameters = [&](int i) {
            SpatialParameters p;
            if (type != 0)
                p.noise = { 20 + i * 8, 30 + i * 7, 1 + i % 4, .02, .03 };
            if (type != 1)
                p.sharpen = Sharpening(65 + i * 12, 5 + (i * 3) % 26, 3);
            return p;
        };
        if (warm) {
            const auto id = worker.submit(kind, rect, parameters(0));
            worker.waitPaint(id);
            std::cout << "Warm prime paintMs=" << canvas.paintMs()
                      << " prepareMs=" << canvas.last.result.prepareMs
                      << " cacheBytes=" << canvas.last.result.cacheBytes << '\n';
        }
        for (int i = 0; i < 10; ++i) {
            const auto id = worker.submit(kind, rect, parameters(i));
            worker.waitPaint(id);
            const auto& r = canvas.last;
            QCryptographicHash hash(QCryptographicHash::Sha256);
            for (int y = 0; y < r.result.image.height(); ++y)
                hash.addData(reinterpret_cast<const char*>(r.result.image.constScanLine(y)),
                    r.result.image.width() * 3);
            out.results.push_back(hash.result());
            out.paints.push_back(canvas.paintMs());
            out.ready.push_back(r.ready - r.request.submitted);
            out.prepare.push_back(r.result.prepareMs);
            out.filter.push_back(r.result.filterMs);
            out.display.push_back(r.result.displayMs);
        }
        return out;
    }
    inline void compareSpatialSeries(const SpatialSeries& a, const SpatialSeries& b)
    {
        spatialRequire(a.results.size() == b.results.size(), "Paired series size mismatch.");
        int exact = 0;
        for (std::size_t i = 0; i < a.results.size(); ++i) {
            if (a.results[i] == b.results[i])
                ++exact;
        }
        std::cout << "Paired identical images=" << exact << '/' << a.results.size() << '\n';
        spatialRequire(exact == int(a.results.size()), "Paired native output differs.");
    }

    inline void spatialViewportStudy(SpatialWorker& worker, SpatialCanvas& canvas, QRect rect)
    {
        std::cout << "Physical viewport=" << rect.width() << 'x' << rect.height()
                  << " DPR=" << canvas.devicePixelRatioF() << '\n';
        for (int type = 0; type < 3; ++type) {
            const auto baseline = spatialSeries(worker, canvas,
                type == 0 ? SpatialKind::ProductionRegion : SpatialKind::ColdRegion, rect, type,
                false);
            const auto warm
                = spatialSeries(worker, canvas, SpatialKind::WarmRegion, rect, type, true);
            const char* names[] = { "Sharpening", "Noise", "Combined" };
            std::cout << names[type] << '\n';
            printSpatialSeries("Baseline", baseline);
            printSpatialSeries("Reused", warm);
            compareSpatialSeries(baseline, warm);
        }
    }
}

namespace afterimage::qualification {
    inline void checkSpatialQualification()
    {
        const auto make = [](QSize size) {
            PhotoPreviewResult s;
            s.raster = QImage(size, QImage::Format_RGB32);
            for (int y = 0; y < size.height(); ++y)
                for (int x = 0; x < size.width(); ++x)
                    s.raster.setPixel(x, y,
                        qRgb((x * 17 + y * 3) % 256, (x * 3 + y * 29) % 256,
                            (x * 11 + y * 7) % 256));
            s.embeddedProfile = std::make_shared<imaging::ProfileInput>();
            s.decodedAtNativeSize = true;
            s.source.emplace(SourceRevision { AssetId::generate(), hashBytes("spatial", 7),
                PhotoFileType::Jpeg, s.interpretation,
                imaging::sourceColorConversion(*s.embeddedProfile).identity });
            return s;
        };
        double maximum = 0;
        int comparisons = 0;
        for (int geometry : { 0, 1, 2, 3, 4 }) {
            auto source = make(geometry == 0 ? QSize(1, 1)
                    : geometry == 1          ? QSize(2, 37)
                                             : QSize(61, 47));
            source.recipe.exposure = ExposureAdjustment(4);
            source.recipe.saturationVibrance = SaturationVibrance(10, -5);
            if (geometry >= 2) {
                const auto size = source.fullRasterSize();
                source.recipe.crop = Crop::forSource(
                    geometry == 4 ? CropEdges { 2, 3, 4, 43 } : CropEdges { 2, 3, 59, 44 },
                    size.width(), size.height(), source.source->asset, source.source->contentHash,
                    source.interpretation);
                source.recipe.rotation = UserRotation::Clockwise90;
                if (geometry == 3)
                    source.recipe.straightening = StraighteningAngle(370);
            }
            const auto reference
                = frontend::renderManagedPhoto(source.raster, *source.embeddedProfile, nullptr,
                    source.recipe, 0, true, imaging::OutputTransformVersion::IccV1, false);
            spatialRequire(bool(reference.canonical), "Synthetic trusted composition unavailable");
            const auto size = reference.canonical->size;
            PreSpatialReader reader(source);
            PreSpatialCache cache;
            const auto identity = verifiedPreSpatialIdentity(source, 1);
            spatialRequire(bool(identity), "Synthetic verified identity unavailable");
            const auto fill = [&](QRect r, LinearRgb* p, const auto& cancelled) {
                return reader.fill(r, p, cancelled);
            };
            auto cancel = []() { return false; };
            for (int type = 0; type < 4; ++type) {
                SpatialParameters p;
                if (type == 1 || type == 3)
                    p.noise = { 100, 100, 4, .04, .06 };
                if (type == 2 || type == 3)
                    p.sharpen = Sharpening(200, 30, 0);
                std::vector<LinearRgb> full(reference.canonical->pixels.size());
                auto result = runSpatialChain(
                    size, p,
                    [&](int y, LinearRgb* dst, std::size_t n) {
                        std::copy_n(
                            reference.canonical->pixels.data() + std::size_t(y) * n, n, dst);
                        return true;
                    },
                    [&](int y, const LinearRgb* row, std::size_t n) {
                        std::copy_n(row, n, full.data() + std::size_t(y) * n);
                    },
                    cancel);
                spatialRequire(result.complete, "Trusted full synthetic traversal incomplete");
                const int w = std::min(7, size.width()), h = std::min(5, size.height());
                for (const QRect rect :
                    { QRect(0, 0, w, h), QRect(size.width() - w, size.height() - h, w, h),
                        QRect((size.width() - w) / 2, (size.height() - h) / 2, w, h),
                        QRect(QPoint {}, size) }) {
                    std::vector<LinearRgb> actual;
                    auto region
                        = spatialRegion(identity, rect, p, cache, fill, cancel, true, &actual);
                    spatialRequire(!region.image.isNull(), "Synthetic region failed");
                    const auto expected = noiseStudyCrop(full, size.width(), rect);
                    spatialRequire(
                        actual.size() == expected.size(), "Synthetic region dimensions differ");
                    for (std::size_t i = 0; i < actual.size(); ++i) {
                        const auto a = actual[i], b = expected[i];
                        const std::array<float, 3> av { a.red, a.green, a.blue },
                            bv { b.red, b.green, b.blue };
                        for (int c = 0; c < 3; ++c) {
                            const double error = std::abs(double(av[c]) - bv[c]);
                            maximum = std::max(maximum, error);
                            spatialRequire(error <= 3e-6 * std::max(1., std::abs(double(bv[c]))),
                                "Region working pixels differ from trusted composition");
                        }
                    }
                    if (type == 2) {
                        auto prod = source;
                        prod.recipe.sharpening = p.sharpen;
                        spatialRequire(
                            frontend::renderPreviewRegion(prod, rect, {}) == region.image,
                            "Sharpening region differs from production");
                    }
                    ++comparisons;
                }
            }
        }
        auto source = make({ 181, 149 });
        PreSpatialCache cache;
        auto key = verifiedPreSpatialIdentity(source, 1);
        auto cancel = []() { return false; };
        int fills = 0;
        auto fill = [&](QRect r, LinearRgb* p, const auto&) {
            ++fills;
            std::fill_n(p, PreSpatialCache::pixels(r), LinearRgb { .1f, .2f, .3f });
            return true;
        };
        const QRect rect(70, 70, 18, 16);
        spatialRequire(cache.acquire(key, rect, fill, cancel), "First cache acquisition failed");
        source.recipe.sharpening = Sharpening(100, 20, 7);
        spatialRequire(verifiedPreSpatialIdentity(source, 1) == key,
            "Spatial params altered pre-spatial identity");
        spatialRequire(cache.acquire(key, rect.translated(5, 7), fill, cancel) && fills == 1,
            "Overlapping pan did not reuse region");
        spatialRequire(cache.acquire(key, QRect(0, 0, 10, 10), fill, cancel) && fills == 2,
            "Pan beyond cache did not refill");
        source.recipe.exposure = ExposureAdjustment(7);
        auto changed = verifiedPreSpatialIdentity(source, 1);
        spatialRequire(
            !(changed == key) && cache.acquire(changed, rect, fill, cancel) && fills == 3,
            "Pre-spatial edit did not invalidate");
        source.source->contentHash = hashBytes("changed", 7);
        auto revision = verifiedPreSpatialIdentity(source, 1);
        spatialRequire(
            !(revision == changed) && cache.acquire(revision, rect, fill, cancel) && fills == 4,
            "Source revision did not invalidate");
        auto epoch = verifiedPreSpatialIdentity(source, 2);
        spatialRequire(cache.acquire(epoch, rect, fill, cancel) && fills == 5,
            "Verification epoch did not invalidate");
        source.proxy = RawSourceMode::Embedded;
        spatialRequire(!verifiedPreSpatialIdentity(source, 2)
                && !cache.acquire(std::nullopt, rect, fill, cancel) && cache.bytes() == 0,
            "Proxy admitted or stale cache retained");
        source.proxy.reset();
        auto huge = *epoch;
        huge.compositionSize = { 2000, 2000 };
        spatialRequire(
            !cache.acquire(huge, QRect(0, 0, 2000, 2000), fill, cancel) && cache.bytes() == 0,
            "Oversize cache admitted");
        int reads = 0;
        auto stopped = [&]() { return reads > 0; };
        auto interruptedFill = [&](QRect r, LinearRgb* p, const auto&) {
            ++reads;
            std::fill_n(p, PreSpatialCache::pixels(r), LinearRgb {});
            return true;
        };
        spatialRequire(!cache.acquire(epoch, rect, interruptedFill, stopped) && cache.bytes() == 0,
            "Cancelled fill became cache authority");
        std::cout << "Spatial qualification " << comparisons
                  << " working-pixel region checks, maximumError=" << maximum
                  << " cache invalidation/bound/cancellation passed\n";
    }

    inline void runSpatialPhoto(const PhotoPreviewResult& source, const std::vector<Asset>& assets,
        const Variant& variant, const QString& mode, const QDir& output,
        void (*memory)(const char*))
    {
        spatialRequire(bool(verifiedPreSpatialIdentity(source, 1)),
            "Spatial photo is not verified native managed input");
        SpatialCanvas canvas;
        canvas.show();
        SpatialWorker worker(source, canvas);
        const auto size = source.compositionSize();
        const auto center = [&](QSize view) {
            view = QSize(
                std::min(view.width(), size.width()), std::min(view.height(), size.height()));
            return QRect(
                QPoint((size.width() - view.width()) / 2, (size.height() - view.height()) / 2),
                view);
        };
        const auto rect = center({ 512, 384 });
        spatialViewportStudy(worker, canvas, rect);
        if (mode == "photo" && size.width() >= 1050 && size.height() >= 800
            && (source.rawRaster || source.raster.width() < 1500))
            spatialViewportStudy(worker, canvas, center({ 1024, 768 }));
        SpatialParameters combined { { 65, 80, 4, .02, .03 }, Sharpening(150, 20, 3) };
        const auto prime = worker.submit(SpatialKind::WarmRegion, rect, combined);
        worker.waitPaint(prime);
        for (int offset : { 12, 24, 80, 100 }) {
            QRect panned = rect.translated(offset, 0);
            if (!QRect(QPoint {}, size).contains(panned))
                continue;
            const auto id = worker.submit(SpatialKind::WarmRegion, panned, combined);
            worker.waitPaint(id);
            std::cout << "Pan offset=" << offset << " paintMs=" << canvas.paintMs()
                      << " prepareMs=" << canvas.last.result.prepareMs << "\n";
        }
        const auto obsoleteBefore = worker.obsolete();
        const auto droppedBefore = worker.dropped();
        const auto inFlight = worker.submit(SpatialKind::CombinedFit, QRect {}, combined);
        QElapsedTimer startWait; startWait.start();
        while (!worker.active(inFlight) && startWait.elapsed()<5000) { QApplication::processEvents(); QThread::msleep(1); }
        spatialRequire(worker.active(inFlight), "Cancellation workload did not start.");
        QThread::msleep(10);
        for (int i = 0; i < 6; ++i) {
            combined.sharpen = Sharpening(100 + i * 10, 20, 3);
            worker.submit(SpatialKind::WarmRegion, rect, combined);
        }
        const auto final = worker.submit(SpatialKind::WarmRegion, rect, combined);
        worker.waitPaint(final);
        std::cout << "Supersession dropped=" << worker.dropped() - droppedBefore
                  << " obsolete=" << worker.obsolete() - obsoleteBefore
                  << " lastCancellationMs=" << worker.lastCancelMs()
                  << " obsoleteWorkMs=" << worker.obsoleteWorkMs()
                  << " obsoleteRows=" << worker.obsoleteRows()
                  << " finalPaintMs=" << canvas.paintMs() << "\n";
        spatialRequire(
            canvas.last.result.image.save(output.filePath("current-combined-region.png")),
            "Could not save exact region");
        SpatialParameters sharp { { 0, 0, 2, .02, .03 }, combined.sharpen };
        for (auto kind : { SpatialKind::ProductionDraft, SpatialKind::ProductionFit,
                 SpatialKind::CombinedFit }) {
            const auto id
                = worker.submit(kind, {}, kind == SpatialKind::CombinedFit ? combined : sharp);
            worker.waitPaint(id);
            const auto& r = canvas.last;
            std::cout << (kind == SpatialKind::ProductionDraft ? "Production sharpen draft"
                    : kind == SpatialKind::ProductionFit       ? "Production settled Fit"
                                                         : "Combined full traversal settled Fit")
                      << " paintMs=" << canvas.paintMs()
                      << " readyMs=" << r.ready - r.request.submitted
                      << " filterMs=" << r.result.filterMs << " rows=" << r.result.rows
                      << " scratchBytes=" << r.result.scratchBytes << '\n';
            if (kind == SpatialKind::CombinedFit)
                spatialRequire(r.result.image.save(output.filePath("settled-combined-fit.png")),
                    "Could not save exact Fit");
        }
        if (mode == "photo" && source.rawRaster && size.width() < 4000) {
            // One independent existing production edited-thumbnail decode/render,
            // not an added production worker. Existing thumbnail admission applies.
            std::atomic<bool> started { false };
            bool admitted = false;
            double thumbnailMs = 0;
            auto tv = variant;
            tv.recipe = source.recipe;
            tv.recipe.sharpening = Sharpening(125, 10, 3);
            std::thread thumbnail([&] {
                started = true;
                const double begin = spatialNow();
                try {
                    auto decoded = frontend::readThumbnailSource(
                        assets, tv, [](const Asset&, PhotoFileType) { return false; });
                    admitted = !decoded.proxy && decoded.hasRaster()
                        && !frontend::renderEditedThumbnail(decoded, 128).isNull();
                }
                catch (...) {
                    admitted = false;
                }
                thumbnailMs = spatialNow() - begin;
            });
            struct JoinOnExit {
                std::thread& thread;
                ~JoinOnExit()
                {
                    if (thread.joinable())
                        thread.join();
                }
            } join { thumbnail };
            while (!started)
                QThread::msleep(1);
            const auto contended
                = spatialSeries(worker, canvas, SpatialKind::WarmRegion, rect, 2, true);
            thumbnail.join();
            printSpatialSeries("Combined paired thumbnail contention", contended);
            std::cout << "Thumbnail decode/render admitted=" << admitted << " ms=" << thumbnailMs
                      << "\n";
            memory("After thumbnail contention");
        }
        std::cout << "Maximum pre-spatial cache bytes=" << worker.maximumCache()
                  << " maximum accounted filter/display scratch bytes=" << worker.maximumScratch()
                  << " cacheHits="<<worker.cacheHits()<<" cacheMisses="<<worker.cacheMisses()
                  << " additional spatial source loader requests=0 stale deliveries rejected="
                  << canvas.staleDeliveries << '\n';
        memory("After spatial study");
    }
}
