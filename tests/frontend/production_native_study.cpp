#include "production_native_study.hpp"

#include "core/file_hasher.hpp"
#include "core/memory_observation.hpp"
#include "frontend/batch_export.hpp"
#include "frontend/export_file.hpp"
#include "frontend/edited_thumbnail.hpp"
#include "frontend/main_window.hpp"
#include "frontend/managed_render.hpp"
#include "frontend/monitor_profile_provider.hpp"
#include "frontend/photo_edit.hpp"
#include "frontend/photo_preview.hpp"
#include "frontend/qt_path.hpp"

#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QColorSpace>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPushButton>
#include <QSlider>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <future>
#include <iostream>
#include <stdexcept>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

namespace afterimage::frontend {
    bool StudyApplication::notify(QObject* receiver, QEvent* event)
    {
        const bool result = QApplication::notify(receiver, event);
        if (painted && event->type() == QEvent::Paint)
            painted(receiver, static_cast<QPaintEvent*>(event));
        return result;
    }

    namespace {
        void check(bool condition, const char* message)
        {
            if (!condition)
                throw std::runtime_error(message);
        }

        qint64 area(const QRegion& region)
        {
            qint64 count = 0;
            for (const auto& rect : region)
                count += qint64(rect.width()) * rect.height();
            return count;
        }

        qint64 peakBytes()
        {
#ifdef _WIN32
            PROCESS_MEMORY_COUNTERS memory {};
            if (GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof memory))
                return static_cast<qint64>(memory.PeakWorkingSetSize);
            return -1;
#else
            rusage usage {};
            return getrusage(RUSAGE_SELF, &usage) == 0 ? qint64(usage.ru_maxrss) * 1024 : -1;
#endif
        }

        const std::array<int, 4> deadlines { 100, 250, 500, 1000 };

        struct Progress {
            QImage reference;
            QRegion painted;
            QRect visible;
            qint64 target {};
            std::array<qint64, 4> delivered {};
            double first = -1, centre = -1, half = -1, ninety = -1, full = -1;
            int paints {};
        };
    }

    // Friend access is confined to the test executable. Timing starts at the
    // input dispatch, never when a worker happens to accept the request.
    class ProductionNativeStudy final {
        using Mode = PhotoPreviewView::NativeMode;
        using Stats = PhotoPreviewView::NativeStats;
        StudyApplication& app;
        MainWindow window;
        PhotoPreviewView& view = *window.photoPreview_;
        QSlider& amount = *window.spatialSliders_[0];
        bool adjustNoise {};
        QSlider& control() { return adjustNoise ? *window.spatialSliders_[4] : amount; }
        int initialValue() const { return adjustNoise ? 75 : 95; }
        int changedValue() const { return adjustNoise ? 90 : 150; }
        unsigned requestId {};
        QTimer heartbeat;
        QElapsedTimer clock;
        double start {}, tick {}, gap {}, audit {};
        double commitStart {}, fitPaint = -1;
        bool awaitingFit {}, switching {};
        Stats initial {};
        std::array<Progress, 2> panes;
        bool tracing {}, comparing {};
        const char* error {};
        QString captures;
        Mode mode = Mode::Adaptive;
        int repetition {};
        unsigned requests {};

        double now() const { return clock.nsecsElapsed() / 1e6; }

        template<class Predicate>
        void wait(Predicate ready, const char* message)
        {
            const auto deadline = now() + 60000;
            while (!ready()) {
                check(!error, error);
                check(now() < deadline, message);
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
                QThread::msleep(1);
            }
            check(!error, error);
        }

        void pump(int ms)
        {
            const auto until = now() + ms;
            wait([&] { return now() >= until; }, "Event loop stalled.");
        }

        void snapshot(const QString& name)
        {
            if (captures.isEmpty())
                return;
            check(!tracing, "Screenshots may not trigger measured paints.");
            check(QDir().mkpath(captures) && view.grab().save(QDir(captures).filePath(name + ".png")),
                "Cannot save native screenshot.");
        }

        QImage reference(bool before, const EditRecipe* recipe = nullptr)
        {
            const auto* input = view.nativeInput(before);
            check(input && input->source && input->hasManagedRgb(), "Missing developed source.");
            auto copy = *input;
            if (recipe)
                copy.recipe = *recipe;
            const auto frame = renderPreviewRegion(copy, QRect(QPoint {}, copy.compositionSize()),
                view.nativeMonitor());
            check(!frame.isNull(), "Full composition oracle unavailable.");
            return frame;
        }

        // Include only actual image pixels inside this paint event. The view
        // stores its coverage in upright, committed composition coordinates.
        QRegion damage(QPaintEvent& event, bool before) const
        {
            auto origin = view.imageBounds().topLeft();
            if (before)
                origin += view.comparisonPane(true).topLeft() - view.comparisonPane(false).topLeft();
            const auto dpr = view.devicePixelRatioF();
            QRegion result;
            for (const auto& r : event.region()) {
                const auto x = qRound((r.x() - origin.x()) * dpr);
                const auto y = qRound((r.y() - origin.y()) * dpr);
                result += QRect(x, y, qRound((r.x() + r.width() - origin.x()) * dpr) - x,
                    qRound((r.y() + r.height() - origin.y()) * dpr) - y);
            }
            return result;
        }

        static bool matches(const QImage& expected, const QImage& actual, QRect bounds, const QRegion& area)
        {
            if (actual.size() != bounds.size())
                return false;
            for (const auto& r : area) {
                if (!bounds.contains(r) || !expected.rect().contains(r))
                    return false;
                const auto src = r.translated(-bounds.topLeft());
                if (actual.format() != expected.format() || expected.depth() % 8 != 0) {
                    if (actual.copy(src).convertToFormat(QImage::Format_RGB32)
                        != expected.copy(r).convertToFormat(QImage::Format_RGB32))
                        return false;
                    continue;
                }
                const auto bytes = expected.depth() / 8;
                for (int row = 0; row < r.height(); ++row) {
                    if (std::memcmp(actual.constScanLine(src.y() + row) + bytes * src.x(),
                        expected.constScanLine(r.y() + row) + bytes * r.x(),
                        static_cast<size_t>(r.width()) * bytes))
                        return false;
                }
            }
            return true;
        }

        // An untimed grab verifies physical placement. The per-event audit
        // above checks every covered source pixel but cannot see a misplaced
        // QPainter target. Never use this extra repaint as a timing sample.
        void verifyPlacement(const QImage& after, const QImage& before = {})
        {
            check(!tracing && view.inspectionReady(), "Cannot inspect a pending screenshot.");
            const auto surface = view.grab().toImage().convertToFormat(QImage::Format_RGB32);
            const auto dpr = view.devicePixelRatioF();
            const auto visible = view.inspectionRect();
            for (int side = 0; side <= int(!before.isNull()); ++side) {
                auto origin = view.imageBounds().topLeft();
                if (side)
                    origin += view.comparisonPane(true).topLeft() - view.comparisonPane(false).topLeft();
                const QPoint offset(qRound(origin.x()*dpr), qRound(origin.y()*dpr));
                const auto wanted = (side ? before : after).copy(visible).convertToFormat(QImage::Format_RGB32);
                const auto shown = surface.copy(visible.translated(offset));
                check(shown == wanted, "Native widget rendered a displaced or incorrectly scaled pixel.");
            }
        }

        void painted(QPaintEvent& event)
        {
            if (switching && view.nativeZoom() && !view.nativeSnapshot(false).coverage.isEmpty())
                error = "Retired native delivery painted during a source or Variant change.";
            if (awaitingFit && fitPaint < 0 && !view.nativeZoom() && window.previewMatchesEdit()
                && (adjustNoise ? window.preview_->recipe.noiseReduction.chrominance() == 90
                                    : window.preview_->recipe.sharpening.amount() == 150)
                && event.region().contains(view.contentsRect().center()))
                fitPaint = now() - commitStart;
            if (!tracing || !view.nativeZoom() || error)
                return;
            const auto latency = now() - start;
            for (int side = 0; side <= int(comparing); ++side) {
                auto& progress = panes[side];
                const auto native = view.nativeSnapshot(side != 0);
                if (native.coverage.isEmpty())
                    continue;
                if (native.visible != view.inspectionRect()) {
                    error = "Native display exposed obsolete screen coordinates.";
                    return;
                }
                const auto pixels = native.coverage.intersected(native.visible)
                    .intersected(damage(event, side != 0));
                if (pixels.isEmpty())
                    continue;
                if (!matches(progress.reference, native.pixels, native.bounds, pixels)) {
                    error = side ? "Obsolete or incorrect Before pixels." : "Obsolete or incorrect After pixels.";
                    return;
                }
                ++progress.paints;
                if (progress.visible.isEmpty()) {
                    progress.visible = native.visible;
                    progress.target = area(progress.visible);
                }
                if (native.visible != progress.visible) {
                    error = "Viewport geometry changed within a sample.";
                    return;
                }
                progress.painted += pixels;
                const auto count = area(progress.painted);
                if (progress.first < 0)
                    progress.first = latency;
                if (progress.centre < 0 && pixels.contains(native.visible.center()))
                    progress.centre = latency;
                if (progress.half < 0 && 2 * count >= progress.target)
                    progress.half = latency;
                if (progress.ninety < 0 && 10 * count >= 9 * progress.target)
                    progress.ninety = latency;
                if (progress.full < 0 && count == progress.target)
                    progress.full = latency;
                for (std::size_t i = 0; i < deadlines.size(); ++i)
                    if (latency <= deadlines[i])
                        progress.delivered[i] = count;
            }
        }

        void begin(const QImage& after, const QImage& before = {})
        {
            ++requestId;
            panes = {};
            panes[0].reference = after;
            comparing = !before.isNull();
            panes[1].reference = before;
            initial = view.nativeStats();
            requests = window.previewLoader_->sourceLoadCount();
            start = tick = now();
            audit = gap = 0;
            tracing = true;
        }

        void finish(const char* operation, bool superseded = false, bool requireBefore = true)
        {
            if (!superseded) {
                wait([&] {
                    return panes[0].full >= 0 && (!comparing || !requireBefore || panes[1].full >= 0);
                }, "Current native viewport did not reach complete actual paint coverage.");
            }
            tracing = false;
            const auto end = now();
            gap = std::max(gap, end - tick);
            const auto stats = view.nativeStats();
            check(stats.peakQueueCount <= PhotoPreviewView::queueLimit
                && stats.peakQueueBytes <= PhotoPreviewView::queueByteLimit,
                "Native handoff exceeded its bounded display payload.");
            for (int i = 0; i <= int(comparing); ++i) {
                const auto& p = panes[i];
                const auto target = p.target ? p.target : area(view.inspectionRect());
                check(target > 0, "No requested pixels.");
                std::cout << "PAINT rep=" << repetition << " id=" << requestId << " mode="
                    << (mode == Mode::Adaptive ? "adaptive" : mode == Mode::Uncached ? "uncached" : "legacy")
                    << " case=" << operation << " pane=" << (i ? "before" : "after")
                    << " superseded=" << int(superseded) << " unseen=" << int(p.first < 0)
                    << " target=" << target << " delivered=" << area(p.painted)
                    << " first=" << p.first << " centre=" << p.centre << " half=" << p.half
                    << " ninety=" << p.ninety << " full=" << p.full;
                for (std::size_t j = 0; j < deadlines.size(); ++j)
                    std::cout << " at" << deadlines[j] << "=" << p.delivered[j];
                std::cout << " paints=" << p.paints << " duration=" << end - start
                    << " gap=" << gap << " audit=" << audit << " hits=" << stats.hits - initial.hits
                    << " misses=" << stats.misses - initial.misses
                    << " evictions=" << stats.evictions - initial.evictions
                    << " rejected=" << stats.rejected - initial.rejected
                    << " charged=" << stats.chargedBytes << " peakQueueCount=" << stats.peakQueueCount
                    << " peakQueueBytes=" << stats.peakQueueBytes
                    << " canceled=" << stats.cancellations - initial.cancellations
                    << " coalesced=" << stats.coalesced - initial.coalesced
                    << " cancelMaxMs=" << stats.cancelMs
                    << " prepare=" << stats.prepareMs - initial.prepareMs
                    << " filter=" << stats.filterMs - initial.filterMs
                    << " display=" << stats.displayMs - initial.displayMs
                    << " loads=" << window.previewLoader_->sourceLoadCount() - requests
                    << " peak=" << peakBytes() << std::endl;
            }
            check(!error, error);
        }

        void pan(QPoint offset)
        {
            const auto send = [&](QEvent::Type type, QPointF position) {
                QMouseEvent event(type, position,
                    type == QEvent::MouseMove ? Qt::NoButton : Qt::MiddleButton,
                    type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::MiddleButton, Qt::NoModifier);
                QApplication::sendEvent(&view, &event);
            };
            const auto origin = view.inspectionPane().center();
            send(QEvent::MouseButtonPress, origin);
            send(QEvent::MouseMove, origin + offset);
            send(QEvent::MouseButtonRelease, origin + offset);
        }

        void authoritative(int value)
        {
            wait([&] {
                return window.exportJpegButton_->isEnabled() && window.previewMatchesEdit()
                    && !window.previewLoader_->loading() && control().value() == value;
            }, "Committed preview did not settle.");
        }

        void hold()
        {
            view.holdNativeDelivery(true);
        }

        void queued()
        {
            wait([&] { return view.nativeStats().queueCount > 0; },
                "Held request produced no display payload.");
        }

        void release()
        {
            view.holdNativeDelivery(false);
        }

        void arm(Mode selected, const QImage& base, const QImage& adjusted)
        {
            view.setNativeZoom(false);
            mode = selected;
            view.setNativeMode(mode);
            pump(20);
            const auto loads = window.previewLoader_->sourceLoadCount();
            begin(base);
            view.setNativeZoom(true);
            finish("entry");

            begin(adjusted);
            control().setSliderDown(true);
            control().setValue(changedValue());
            finish("change");
            check(!window.exportJpegButton_->isEnabled(), "Native draft authorized export.");
            begin(base);
            control().setValue(initialValue());
            finish("repeat");
            for (int i = 0; i < 6; ++i) {
                begin(i % 2 ? base : adjusted);
                control().setValue(i % 2 ? initialValue() : changedValue());
                if (i < 5)
                    pump(32);
                finish(i < 5 ? "burst" : "settle", i < 5);
            }
            control().setSliderDown(false);
            authoritative(initialValue());
            wait([&] { return view.inspectionReady(); }, "Sharpness commit lost native inspection.");

            // Move several times before the exposed band is ready. Retained
            // overlap is counted as painted, never as newly computed detail.
            const auto home = view.inspectionRect();
            if (base.size() != home.size()) {
                for (int i = 0; i < 5; ++i) {
                    begin(base);
                    pan({ -18, -13 });
                    if (i < 4)
                        pump(32);
                    finish(i < 4 ? "pan" : "panSettle", i < 4);
                }
                check(view.inspectionRect() != home, "Middle-drag did not pan.");
                begin(base);
                pan({ 90, 65 });
                finish("panBack");
            }
            check(loads == window.previewLoader_->sourceLoadCount(), "Spatial feedback reloaded the source.");
        }

        void compare(const QImage& base, const QImage& adjusted)
        {
            view.setNativeZoom(false);
            mode = Mode::Adaptive;
            view.setNativeMode(mode);
            const auto noEdits = comparisonBaseline(window.savedRecipe_);
            const auto before = reference(false, &noEdits);
            check(window.comparisonButton_->isEnabled(), "Comparison unavailable.");
            window.comparisonButton_->click();
            wait([&] { return view.comparing() && view.canInspect(); }, "Comparison not ready.");
            begin(base, before);
            window.findChild<QPushButton*>("previewNative")->click();
            finish("dual");
            verifyPlacement(base, before);
            check(control().isEnabled(), "Cannot adjust sharpening during native comparison.");
            begin(adjusted, before);
            control().setSliderDown(true);
            control().setValue(changedValue());
            finish("dualChange", false, false);
            const auto old = view.nativeSnapshot(true).coverage;
            check((QRegion(view.inspectionRect()) - old).isEmpty(), "Lost comparison Before while changing After.");
            snapshot("comparison");
            begin(base, before);
            control().setValue(initialValue());
            finish("dualReverse", false, false);
            control().setSliderDown(false);
            wait([&] { return !window.previewLoader_->loading() && !window.tonalDraftActive_; },
                "Comparison never left draft mode.");
            if (view.comparing())
                window.comparisonButton_->click();
            authoritative(initialValue());
        }

        void memoryChecks(const QImage& base)
        {
            using namespace memory;
            // These readings limit optional retention only. Never force a real
            // system into low-memory conditions, including on the 2 GiB guest.
            const auto simulate = [&](const char* name, Bytes slack, bool pressure, bool valid, bool fail) {
                view.setNativeZoom(false);
                auto attempts = std::make_shared<std::atomic<unsigned>>(0);
                view.setNativeProbes([=](const Clock& clock) {
                    Reading reading;
                    reading.total = 2048 * MiB;
                    reading.available = (256 + slack) * MiB;
                    reading.systemCommit = reading.processCommit = reading.available;
                    reading.accounting = Accounting::Windows;
                    reading.valid = valid;
                    reading.pressure = pressure;
                    return Observation { clock.now(), reading };
                }, [=](std::size_t n) -> std::unique_ptr<imaging::LinearRgb[]> {
                    ++*attempts;
                    if (fail)
                        throw std::bad_alloc();
                    return std::make_unique<imaging::LinearRgb[]>(n);
                });
                // Retirement is asynchronous and process-wide recovery needs
                // three healthy readings at least one second apart. Make
                // each request auditable, including the uncached interval.
                pump(50);
                for (int observation = 0; observation < 5; ++observation) {
                    if (observation) {
                        pump(1050);
                        view.setNativeZoom(false);
                    }
                    begin(base);
                    view.setNativeZoom(true);
                    finish(name);
                    if (!valid || pressure || !slack || *attempts)
                        break;
                }
                if (pressure || !valid || fail || !slack)
                    check(view.nativeStats().chargedBytes == 0, "Optional retained allocation survived denial.");
                if (fail)
                    check(*attempts > 0, "Injected optional allocation failure was not exercised.");
                if (slack == 64)
                    check(*attempts > 0 && view.nativeStats().chargedBytes <= 7 * MiB,
                        "Partial retention did not respect headroom.");
            };
            simulate("observerFailure", 512, false, false, false);
            simulate("pressure", 512, true, true, false);
            simulate("zero", 0, false, true, false);
            simulate("partialRecovery", 64, false, true, false);
            simulate("allocationFailure", 512, false, true, true);
            view.setNativeZoom(false);
            view.setNativeProbes({}, {});
        }

        void settleRealCommit(const QImage& adjusted)
        {
            const auto loads = window.previewLoader_->sourceLoadCount();
            view.setNativeZoom(true);
            begin(adjusted);
            control().setSliderDown(true);
            control().setValue(changedValue());
            finish("preCommit");
            commitStart = now();
            awaitingFit = true;
            control().setSliderDown(false);
            window.fitPreviewButton_->click();
            authoritative(changedValue());
            const auto authorized = now() - commitStart;
            wait([&] { return fitPaint >= 0 && (adjustNoise ? window.savedRecipe_.noiseReduction.chrominance() == 90
                    : window.savedRecipe_.sharpening.amount() == 150); },
                "A committed full render did not restore Fit.");
            awaitingFit = false;
            std::cout << "COMMITTED authorized=" << authorized << " fitPaint=" << fitPaint
                << " savedBy=" << now() - commitStart << " loads="
                << window.previewLoader_->sourceLoadCount() - loads << std::endl;
            check(loads == window.previewLoader_->sourceLoadCount(), "Commit reloaded the source.");
        }

        void switchCatalog(const QTemporaryDir& root)
        {
            const auto name = root.filePath("other.jpg");
            QImage pattern(723, 517, QImage::Format_RGB32);
            pattern.fill(qRgb(81, 50, 140));
            check(pattern.save(name, "JPEG"), "Cannot save second source.");
            const auto path = nativePath(name);
            const auto file = root.filePath("other.db");
            const auto hash = Sha256FileHasher {}.hashFile(path);
            auto session = LibrarySession::create(nativePath(file));
            const auto imported = session->importPlan(session->previewImport({ path }));
            check(imported.imported.size() == 1, "Second study source not imported.");
            auto variant = session->variantsForPhoto(imported.imported.front().result.photoId).front();
            variant.recipe.sharpening = Sharpening(70, 10, 3);
            session->setVariantRecipe(variant.key.id, variant.recipe);
            session.reset();
            switching = true;
            window.closeCatalog();
            check(window.openCatalog(file).isEmpty(), "Unable to reopen another catalog.");
            release();
            authoritative(70);
            switching = false;
            check(window.preview_->source->contentHash == hash, "Reopened the wrong source.");
            begin(reference(false));
            view.setNativeZoom(true);
            finish("reopen");
            view.setNativeZoom(false);
            hold();
            view.setNativeZoom(true);
            queued();
            window.close();
        }

        void fitRoundTrip(const QImage& base)
        {
            const auto requestsBefore = window.previewLoader_->sourceLoadCount();
            const auto original = window.savedRecipe_;
            view.setNativeZoom(false);
            for (int value : { 0, 95 }) {
                amount.setValue(value);
                authoritative(value);
                const auto expected = value ? base : reference(false);
                for (int step = 0; step != 2; ++step) {
                    begin(expected);
                    view.setNativeZoom(true);
                    finish(value ? "fitReturnSharp" : "fitReturnZero");
                    verifyPlacement(expected);
                    view.setNativeZoom(false);
                    pump(20);
                }
            }
            check(window.savedRecipe_ == original && window.previewLoader_->sourceLoadCount() == requestsBefore,
                "Fit round trip changed edits or reloaded the source.");
        }

        void noiseControls(const QImage& base)
        {
            const auto before = window.savedRecipe_;
            const auto requestsBefore = window.previewLoader_->sourceLoadCount();
            check(comparisonBaseline(before).noiseReduction.neutral(), "Before retained noise reduction.");
            const auto equal = [](const auto& a, const auto& b) {
                return a.red.bins == b.red.bins && a.green.bins == b.green.bins && a.blue.bins == b.blue.bins;
            };
            const auto savedHistogram = window.preview_->histogram;
            auto copy = *window.preview_;
            auto& chroma = *window.spatialSliders_[4];
            auto draft = before;
            draft.noiseReduction = NoiseReduction(50, 90, 2);
            const auto adjusted = reference(false, &draft);
            check(adjusted != base, "Noise adjustment did not change pixels.");
            view.setNativeZoom(false);
            hold();
            view.setNativeZoom(true);
            queued();
            chroma.setSliderDown(true);
            chroma.setValue(10);
            chroma.setValue(85);
            begin(adjusted);
            chroma.setValue(90);
            release();
            finish("lateChroma");
            check(window.savedRecipe_ == before && !window.exportJpegButton_->isEnabled()
                    && equal(savedHistogram, window.preview_->histogram),
                "A spatial draft changed histogram, export authority or recipe.");
            chroma.setSliderDown(false);
            authoritative(95);
            check(window.savedRecipe_ == draft && !equal(savedHistogram, window.preview_->histogram),
                "Committed chrominance missing from recipe or histogram.");
            window.undoEditAction_->trigger();
            authoritative(95);
            check(window.savedRecipe_ == before && equal(savedHistogram, window.preview_->histogram),
                "Continuous gesture did not restore in one history step.");
            window.redoEditAction_->trigger();
            authoritative(95);
            check(window.savedRecipe_ == draft, "Noise redo lost an adjustment.");
            view.setNativeZoom(false);
            window.resetNoise_->click();
            authoritative(95);
            auto reset = before;
            reset.noiseReduction = NoiseReduction {};
            check(window.savedRecipe_ == reset, "Noise reset changed another edit.");
            window.spatialInputs_[5]->setValue(4);
            authoritative(95);
            const auto dormant = window.savedRecipe_;
            check(dormant.noiseReduction == NoiseReduction(0, 0, 4)
                    && thumbnailRecipeFingerprint(dormant) == thumbnailRecipeFingerprint(reset)
                    && thumbnailRecipeFingerprint(before) != thumbnailRecipeFingerprint(reset),
                "Noise thumbnail identity mismatch.");
            copy.recipe = before;
            const auto changedTile = renderEditedThumbnail(copy, 128);
            copy.recipe = dormant;
            const auto oldTile = renderEditedThumbnail(copy, 128);
            copy.recipe = reset;
            check(!changedTile.isNull() && !oldTile.isNull() && changedTile != oldTile
                    && renderEditedThumbnail(copy, 128) == oldTile, "Incorrect edited thumbnail.");
            for (int i = 0; i < 3; ++i) {
                window.undoEditAction_->trigger();
                authoritative(95);
            }
            check(window.savedRecipe_ == before && window.previewLoader_->sourceLoadCount() == requestsBefore,
                "Noise control restoration or source reuse failed.");
        }

        void boundaries(const QImage& base, const QImage& adjusted)
        {
            const auto before = window.savedRecipe_;
            const auto histogram = window.preview_->histogram;
            auto test = before;
            test.sharpening = Sharpening(0, 17, 3);
            const auto bypass = reference(false, &test);
            test.sharpening = Sharpening(95, 30, 3);
            const auto wide = reference(false, &test);
            test.sharpening = Sharpening(95, 17, 20);
            const auto threshold = reference(false, &test);
            view.setNativeZoom(false);
            view.setNativeMode(Mode::Adaptive);
            hold();
            view.setNativeZoom(true);
            queued();
            amount.setSliderDown(true);
            begin(adjusted);
            amount.setValue(150);
            release();
            finish("lateSettings");
            begin(bypass);
            amount.setValue(0);
            finish("zeroAmount");
            begin(base);
            amount.setValue(95);
            finish("restore");
            amount.setSliderDown(false);
            authoritative(95);

            const auto gesture = [&](int index, int value, const QImage& expected, const char* name) {
                auto* slider = window.spatialSliders_[index];
                const auto previous = slider->value();
                begin(expected);
                slider->setSliderDown(true);
                slider->setValue(value);
                finish(name);
                begin(base);
                slider->setValue(previous);
                finish("reverse");
                slider->setSliderDown(false);
                authoritative(95);
            };
            gesture(1, 30, wide, "radius");
            gesture(2, 20, threshold, "threshold");
            check(before == window.savedRecipe_ && window.preview_->histogram.red.bins == histogram.red.bins
                && window.preview_->histogram.green.bins == histogram.green.bins
                && window.preview_->histogram.blue.bins == histogram.blue.bins,
                "Reversed gestures changed recipe or histogram.");

            const auto originalSize = view.size();
            begin(base);
            view.setFixedSize(originalSize - QSize(33, 35));
            finish("shrink");
            begin(base);
            view.setFixedSize(originalSize);
            finish("grow");
            view.setNativeZoom(false);
            hold();
            view.setNativeZoom(true);
            queued();
            begin(base);
            pan({ -38, -19 });
            release();
            finish("latePan");
            verifyPlacement(base);
            view.setNativeZoom(false);
            hold();
            view.setNativeZoom(true);
            queued();
            struct Monitor final : MonitorProfileProvider {
                imaging::ProfileInput profile(const QScreen&) const override
                {
                    return { true, imaging::workingRommProfile() };
                }
            };
            view.setMonitorProfileProvider(std::make_unique<Monitor>());
            view.refreshDisplayProfile();
            begin(reference(false));
            release();
            finish("lateMonitor");
            view.setMonitorProfileProvider(systemMonitorProfiles());
            view.refreshDisplayProfile();
            begin(base);
            view.update();
            finish("systemMonitor");

            begin(adjusted);
            amount.setSliderDown(true);
            amount.setValue(150);
            finish("preCommit");
            check(!window.exportJpegButton_->isEnabled() && window.savedRecipe_ == before,
                "Complete draft escaped into committed state.");
            const auto releaseAt = now();
            amount.setSliderDown(false);
            authoritative(150);
            std::cout << "COMMITTED ms=" << now() - releaseAt << std::endl;
            check(window.undoEditAction_->isEnabled(), "Missing sharpening history.");
            window.undoEditAction_->trigger();
            authoritative(95);
            check(window.redoEditAction_->isEnabled(), "Cannot redo sharpening.");
            window.redoEditAction_->trigger();
            authoritative(150);
            window.undoEditAction_->trigger();
            authoritative(95);
            check(window.savedRecipe_ == before, "Undo did not restore original recipe.");
            begin(base);
            view.setNativeZoom(true);
            view.update();
            finish("undo");
        }

        void exportCheck(const QTemporaryDir& root, const std::filesystem::path& catalog, const PhotoId& photo)
        {
            const auto source = *window.preview_->source;
            const auto recipe = window.savedRecipe_;
            const auto individual = nativePath(root.filePath("individual.jpg"));
            const auto folder = root.filePath("batch");
            check(QDir().mkpath(folder), "Cannot prepare export destination.");
            view.setNativeZoom(false);
            hold();
            view.setNativeZoom(true);
            wait([&] { return view.nativeStats().queueCount == PhotoPreviewView::queueLimit; },
                "Failed to exercise a saturated delivery queue.");
            auto task = std::async(std::launch::async, [=] {
                auto library = LibrarySession::open(catalog);
                const auto assets = library->assetsForPhoto(photo);
                check(library->variantsForPhoto(photo).front().recipe == recipe, "Reopen lost spatial settings.");
                const auto plan = planBatchExport(*library, { photo }, nativePath(folder), { 99, 0 },
                    BatchExportNaming::SourceBasename, BatchExportCollision::Skip);
                check(exportPhotoJpeg(assets, recipe, source, individual, { 99, 0 })
                    == JpegExportResult::Published, "Individual export failed under contention.");
                const auto result = executeBatchExport(plan);
                check(result.size() == 1 && result[0].status == BatchExportStatus::Exported
                    && Sha256FileHasher {}.hashFile(individual)
                        == Sha256FileHasher {}.hashFile(result[0].destination), "Batch output differs.");
                const QImage native(displayPath(individual));
                check(!native.isNull() && native.colorSpace().isValid(), "Missing native export ICC.");
                const auto scaled = nativePath(QDir(folder).filePath("resizedBatch.jpg"));
                const auto resized = planBatchExport(*library, { photo }, nativePath(folder), { 91, 311 },
                    BatchExportNaming::SourceBasename, BatchExportCollision::Suffix);
                check(exportPhotoJpeg(assets, recipe, source, scaled, { 91, 311 })
                    == JpegExportResult::Published, "Resized individual failed.");
                const auto resizedBatch = executeBatchExport(resized);
                const QImage image(displayPath(scaled));
                check(resizedBatch.size() == 1 && resizedBatch[0].status == BatchExportStatus::Exported
                        && Sha256FileHasher {}.hashFile(scaled) == Sha256FileHasher {}.hashFile(resizedBatch[0].destination)
                        && std::max(image.width(), image.height()) == 311 && image.colorSpace() == native.colorSpace(),
                    "Resized batch output or ICC differs.");
            });
            wait([&] { return task.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready; },
                "Stalled delivery blocked photographic work.");
            task.get();
            view.setNativeZoom(false);
            release();
            pump(30);
            check(!view.nativeZoom() && view.nativeStats().queueCount == 0, "Fit retained pending delivery.");
        }

        void screenshots(const QImage& base)
        {
            if (captures.isEmpty())
                return;
            view.setNativeZoom(false);
            hold();
            view.setNativeZoom(true);
            queued();
            release();
            wait([&] { return !view.nativeSnapshot(false).coverage.isEmpty(); },
                "No native screenshot available.");
            hold();
            snapshot("pending");
            release();
            wait([&] { return view.inspectionReady(); }, "Native screenshot never settled.");
            const auto ready = view.nativeSnapshot(false);
            check(matches(base, ready.pixels, ready.bounds, ready.visible), "Wrong settled screenshot.");
            snapshot("settled");
        }

    public:
        explicit ProductionNativeStudy(StudyApplication& application)
            : app(application)
        {
            clock.start();
            heartbeat.setTimerType(Qt::PreciseTimer);
            QObject::connect(&heartbeat, &QTimer::timeout, [&] {
                if (tracing) {
                    const auto t = now();
                    gap = std::max(gap, t - tick);
                    tick = t;
                }
            });
            heartbeat.start(10);
            app.painted = [&](QObject* receiver, QPaintEvent* event) {
                if (receiver == &view) {
                    const auto entered = now();
                    painted(*event);
                    audit += now() - entered;
                }
            };
        }

        ~ProductionNativeStudy()
        {
            app.painted = {};
        }

        void run(const QStringList& args)
        {
            const bool self = args.front() == "--production-native-check";
            check(self || args.size() >= 6,
                "Expected --production-native-study <photo|geometry|ektar> FILE WIDTH HEIGHT REPEATS [CAPTURES].");
            const int repetitions = self ? 0 : args[5].toInt();
            const QSize requested = self ? QSize(607, 417) : QSize(args[3].toInt(), args[4].toInt());
            check(repetitions >= 0 && repetitions <= 100 && requested.width() >= 256
                && requested.height() >= 192 && requested.width() <= 4096 && requested.height() <= 2160,
                "Invalid native study dimensions or repetitions.");
            const bool noiseCheck = self && args.value(1) == "noise";
            captures = noiseCheck ? QString {} : args.value(self ? 1 : 6);
            if (captures == "-") captures.clear();
            const auto kind = args.value(7);
            adjustNoise = !self && (kind == "noise" || kind == "combined");
            QTemporaryDir root;
            check(root.isValid(), "Cannot create native study directory.");
            const auto filename = self ? root.filePath("fixture.jpg") : args[2];
            if (self) {
                QImage pattern(971, 727, QImage::Format_RGB32);
                for (int y = 0; y < pattern.height(); ++y)
                    for (int x = 0; x < pattern.width(); ++x)
                        pattern.setPixel(x, y, qRgb((17*x+5*y)%256, (7*x+29*y)%256, (37*x+3*y)%256));
                check(pattern.save(filename, "JPEG", 100), "Cannot save native study fixture.");
            }
            const auto path = nativePath(filename), catalog = nativePath(root.filePath("study.db"));
            const auto digest = Sha256FileHasher {}.hashFile(path);
            auto library = LibrarySession::create(catalog);
            const auto plan = library->importPlan(library->previewImport({ path }));
            check(plan.imported.size() == 1, "Study source not imported.");
            const auto photo = plan.imported.front().result.photoId;
            const auto variant = library->variantsForPhoto(photo).front();
            auto recipe = variant.recipe;
            recipe.exposure = ExposureAdjustment(3);
            recipe.whiteBalance = RenderedRgbGains(1040, 1000, 970);
            recipe.highlightsShadows = HighlightsShadows(-12, 15);
            recipe.saturationVibrance = SaturationVibrance(8, 6);
            recipe.sharpening = Sharpening(kind == "noise" ? 0 : 95, 17, 3);
            if (adjustNoise || noiseCheck) recipe.noiseReduction = NoiseReduction(50, 75, 2);
            if (self || args[1] == "geometry" || args[1] == "ektar") {
                auto source = readPhotoForExport(library->assetsForPhoto(photo), variant.recipe, variant.source);
                check(source.source && source.hasManagedRgb(), "Missing geometry fixture.");
                const auto size = source.fullRasterSize();
                const auto crop = [&](CropEdges edges) {
                    return Crop::forSource(edges, size.width(), size.height(), source.source->asset,
                        digest, source.interpretation);
                };
                if (!self && args[1] == "ektar") {
                    CropEdges patch { 1770, 1450, 1790, 1550 };
                    recipe.crop = crop({ 1825, 1165, 3585, 2315 });
                    recipe.negative.emplace(NegativeMode::Color, sampleFilmBase(source, patch),
                        FilmNegative::Stops { -944, 482, 377 }, FilmNegative::Stops { 26222, 40825, 79930 },
                        patch, size.width(), size.height(), source.source->asset, digest, source.interpretation,
                        negativeProfileKey(source.source->inputProfile, bool(source.rawRaster)));
                } else {
                    recipe.crop = crop({ 3, 4, size.width()-6, size.height()-5 });
                    recipe.straightening = StraighteningAngle(250);
                    recipe.rotation = UserRotation::Clockwise90;
                }
            }
            library->setVariantRecipe(variant.key.id, recipe);
            if (self) {
                const auto copy = library->createVirtualCopy(variant.key.id);
                auto other = recipe;
                other.sharpening = Sharpening(200, 30, 0);
                other.rotation = UserRotation {};
                other.exposure = ExposureAdjustment(-5);
                library->setVariantRecipe(copy.key.id, other);
            }
            library.reset();
            const auto dpr = view.devicePixelRatioF();
            view.setFixedSize(qRound(requested.width() / dpr), qRound(requested.height() / dpr));
            window.resize(view.width()+550, view.height()+240);
            window.show();
            check(window.openCatalog(displayPath(catalog)).isEmpty(), "Cannot open native study catalog.");
            authoritative(initialValue());
            std::cout << "BEGIN dpr=" << view.devicePixelRatioF() << " view=" << view.width()
                << "x" << view.height() << " peak=" << peakBytes() << std::endl;
            const auto loads = window.previewLoader_->sourceLoadCount();
            auto draft = recipe;
            if (adjustNoise) draft.noiseReduction = NoiseReduction(50, 90, 2);
            else draft.sharpening = Sharpening(150, 17, 3);
            const auto base = reference(false);
            const auto adjusted = reference(false, &draft);
            const Mode modes[] = { Mode::Legacy, Mode::Uncached, Mode::Adaptive };
            for (; repetition < repetitions; ++repetition) {
                if (adjustNoise) {
                    for (int i = 0; i < 2; ++i)
                        arm((i + repetition) % 2 ? Mode::Adaptive : Mode::Legacy, base, adjusted);
                } else {
                    for (int i = 0; i < 3; ++i)
                        arm(modes[(i + repetition) % 3], base, adjusted);
                }
            }
            if (!repetitions)
                arm(Mode::Adaptive, base, adjusted);
            screenshots(base);
            compare(base, adjusted);
            check(window.previewLoader_->sourceLoadCount() == loads, "Inspection reloaded the source.");
            if (self) {
                if (noiseCheck) noiseControls(base);
                else fitRoundTrip(base);
                boundaries(base, adjusted);
                exportCheck(root, catalog, photo);
                memoryChecks(base);
                hold();
                view.setNativeZoom(true);
                queued();
                switching = true;
                window.variantSelector_->setCurrentIndex(1);
                release();
                authoritative(200);
                switching = false;
                begin(reference(false));
                view.setNativeZoom(true);
                view.update();
                finish("variant");
                view.setNativeZoom(false);
                hold();
                view.setNativeZoom(true);
                queued();
                switchCatalog(root);
            } else {
                settleRealCommit(adjusted);
            }
            window.closeCatalog();
            release();
            check(Sha256FileHasher {}.hashFile(path) == digest, "Native study modified original.");
            std::cout << "PASS peak=" << peakBytes() << std::endl;
        }
    };

    int runProductionNativeStudy(StudyApplication& app, const QStringList& args)
    {
        ProductionNativeStudy study(app);
        study.run(args);
        return 0;
    }
}
