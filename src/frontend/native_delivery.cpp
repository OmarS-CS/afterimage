#include "native_delivery.hpp"
#include "native_region.hpp"

#include <QCoreApplication>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <utility>

namespace afterimage::frontend {
    namespace {
        using Clock = std::chrono::steady_clock;
        constexpr auto poll = std::chrono::milliseconds(100);

        std::vector<QRect> patches(QRect visible)
        {
            std::vector<QRect> list;
            constexpr int w = NativeRegionEvaluator::patchWidth, h = NativeRegionEvaluator::patchHeight;
            for (int y = visible.top(); y <= visible.bottom(); y += h)
                for (int x = visible.left(); x <= visible.right(); x += w)
                    list.push_back(visible.intersected(QRect(x, y, w, h)));
            const auto centre = visible.center();
            std::stable_sort(list.begin(), list.end(), [centre](QRect a, QRect b) {
                if (a.contains(centre) != b.contains(centre)) return a.contains(centre);
                return (a.center() - centre).manhattanLength() < (b.center() - centre).manhattanLength();
            });
            return list;
        }
    }

    struct NativeDelivery::Mailbox {
        QObject* receiver;
        std::function<void()> ready;
        Sample sample;
        Allocate allocate;
        std::mutex mutex;
        std::condition_variable changed;
        std::atomic<quint64> ticket {};
        Clock::time_point cancelledAt;
        bool stopping {}, purge {}, posted {};
        std::optional<Request> latest;
        std::deque<Patch> output;
        Stats counters;

        // The GUI and producer agree on a single admission point. No image
        // enters Qt's event queue. Even after cancellation a pending wake can
        // service the replacement request, without adding another event.
        void replace(std::optional<Request> request, bool clear)
        {
            if (latest) ++counters.coalesced;
            cancelledAt = Clock::now();
            ++ticket;
            purge |= clear;
            latest = std::move(request);
            output.clear();
            counters.queueBytes = counters.queueCount = 0;
            changed.notify_one();
        }

        bool publish(quint64 serial, Patch patch, NativeRegionEvaluator& evaluator,
            memory::PreviewMemory& budget)
        {
            const auto size = quint64(patch.pixels.sizeInBytes());
            std::unique_lock<std::mutex> lock(mutex);
            while (serial == ticket && (output.size() >= queueLimit || counters.queueBytes + size > queueByteLimit)) {
                changed.wait_for(lock, poll);
                lock.unlock();
                evaluator.maintain();
                lock.lock();
                counters.chargedBytes = budget.charged();
            }
            if (serial != ticket) return false;
            output.push_back(std::move(patch));
            counters.queueBytes += size;
            counters.queueCount = output.size();
            counters.peakQueueBytes = std::max(counters.peakQueueBytes, counters.queueBytes);
            counters.peakQueueCount = std::max(counters.peakQueueCount, counters.queueCount);
            if (!posted) posted = QMetaObject::invokeMethod(receiver, ready, Qt::QueuedConnection);
            return true;
        }

        void process(quint64 serial, const Request& job, NativeRegionEvaluator& evaluator,
            memory::PreviewMemory& budget)
        {
            if (!evaluator.begin(*job.after, job.visible, job.before.get(),
                    job.before ? job.visible : QRect {}, job.epoch, job.cache)) {
                publish(serial, {job.generation, false, job.visible, {}}, evaluator, budget);
                return;
            }
            const imaging::ProfileInput fallback;
            const auto& profile = job.monitor ? *job.monitor : fallback;
            // The evaluator handles a drain by restarting uncached. Only a
            // replacement request invalidates the pixels themselves.
            const auto cancelled = [&] { return serial != ticket; };
            for (const QRect patch : patches(job.visible)) {
                for (int pane = 0; pane < (job.before ? 2 : 1); ++pane) {
                    if (serial != ticket) return;
                    // A narrow newly exposed edge only needs the uncovered
                    // span plus filter support. Bound fragmentation to one
                    // rectangular result per requested grid cell.
                    const auto missing = (QRegion(patch) - job.retained[pane]).boundingRect();
                    if (missing.isEmpty()) continue;
                    NativeRegionResult result;
                    do {
                        evaluator.maintain();
                        if (serial != ticket) return;
                        result = evaluator.render(pane != 0, missing, profile, cancelled);
                        std::lock_guard<std::mutex> lock(mutex);
                        counters.prepareMs += result.prepareMs;
                        counters.filterMs += result.filterMs;
                        counters.displayMs += result.displayMs;
                        counters.hits += result.hits;
                        counters.misses += result.misses;
                        counters.evictions += result.evictions;
                        counters.chargedBytes = result.chargedBytes;
                        counters.rejected += result.rejected || result.fallback;
                    } while (serial == ticket && budget.drainRequested());
                    if (serial != ticket) return;
                    const bool failed = result.image.isNull();
                    if (!publish(serial, {job.generation, pane != 0, missing, std::move(result.image)}, evaluator, budget)
                        || failed) return;
                }
            }
        }

        void run()
        {
            memory::PreviewMemory budget([this] { changed.notify_one(); }, sample);
            // Two generations of up to 4M RGB888 display pixels (both panes
            // combined), padded scanlines, GUI handoff and mailbox metadata.
            constexpr auto display = 36 * memory::MiB;
            NativeRegionEvaluator evaluator(budget, {display, display}, allocate);
            for (;;) {
                std::unique_lock<std::mutex> lock(mutex);
                if (!stopping && !latest && !purge && !budget.drainRequested())
                    changed.wait_for(lock, poll);
                if (stopping) break;
                const auto serial = ticket.load();
                const bool clear = std::exchange(purge, false);
                auto job = std::exchange(latest, std::nullopt);
                lock.unlock();
                if (clear) evaluator.clear();
                evaluator.maintain();
                if (!job) {
                    lock.lock();
                    counters.chargedBytes = budget.charged();
                    continue;
                }
                try {
                    process(serial, *job, evaluator, budget);
                } catch (const std::exception&) {
                    evaluator.clear();
                    publish(serial, {job->generation, false, job->visible, {}}, evaluator, budget);
                }
                evaluator.release();
                lock.lock();
                if (serial != ticket) {
                    ++counters.cancellations;
                    counters.cancelMs = std::max(counters.cancelMs,
                        std::chrono::duration<double, std::milli>(Clock::now() - cancelledAt).count());
                }
            }
        }
    };

    NativeDelivery::NativeDelivery(QObject* receiver, std::function<void()> ready, Sample sample, Allocate allocate)
        : box_(std::make_shared<Mailbox>())
    {
        box_->receiver = receiver;
        box_->ready = std::move(ready);
        box_->sample = std::move(sample);
        box_->allocate = std::move(allocate);
        auto* worker = QThread::create([box = box_] { box->run(); });
        QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
        // No wait on view changes or destruction. Join a retiring worker only
        // if the entire application is already shutting down.
        QObject::connect(QCoreApplication::instance(), &QObject::destroyed, worker,
            [worker, weak = std::weak_ptr<Mailbox>(box_)] {
                if (auto box = weak.lock()) {
                    std::lock_guard<std::mutex> lock(box->mutex);
                    box->stopping = true;
                    box->replace({}, true);
                }
                worker->wait();
            }, Qt::DirectConnection);
        worker->start();
    }

    NativeDelivery::~NativeDelivery()
    {
        std::lock_guard<std::mutex> lock(box_->mutex);
        box_->stopping = true;
        box_->replace({}, true);
    }

    void NativeDelivery::submit(Request request)
    {
        std::lock_guard<std::mutex> lock(box_->mutex);
        box_->replace(std::move(request), false);
    }

    void NativeDelivery::cancel(bool clear)
    {
        std::lock_guard<std::mutex> lock(box_->mutex);
        box_->replace({}, clear);
    }

    std::optional<NativeDelivery::Patch> NativeDelivery::take()
    {
        std::lock_guard<std::mutex> lock(box_->mutex);
        if (box_->output.empty()) {
            box_->posted = false;
            return {};
        }
        auto item = std::move(box_->output.front());
        box_->output.pop_front();
        box_->counters.queueBytes -= item.pixels.sizeInBytes();
        --box_->counters.queueCount;
        box_->changed.notify_one();
        return item;
    }

    NativeDelivery::Stats NativeDelivery::stats() const
    {
        std::lock_guard<std::mutex> lock(box_->mutex);
        return box_->counters;
    }
}
