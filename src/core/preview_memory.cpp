#include "preview_memory.hpp"

#include <algorithm>
#include <limits>
#include <mutex>
#include <utility>
#include <vector>

namespace afterimage::memory {
    namespace {
        using namespace std::chrono_literals;

        bool accumulate(Bytes& sum, Bytes amount)
        {
            if (amount > std::numeric_limits<Bytes>::max() - sum)
                return false;
            sum += amount;
            return true;
        }
    }

    // The gate serializes checking reservations with granting a lease. Lease
    // release only needs Admission's internal lock. Neither lock is held while
    // developing pixels, draining owners or waiting for a GUI consumer.
    struct PreviewCoordinator {
        std::mutex gate;
        SteadyClock clock;
        Observer observer;
        std::optional<Observation> sample;
        std::optional<Admission> ledger;
        std::vector<PreviewMemory*> workers;
        std::size_t essential = 0;
        bool blocked = false;

        void notifyDrain()
        {
            if (!ledger->charged())
                return;
            for (auto* worker : workers) {
                if (!worker->drain_.exchange(true) && worker->wake_)
                    worker->wake_();
            }
        }

        bool scratchFits() const
        {
            const auto& r = sample->value;
            // An unavailable observer denies optional fills. The existing
            // admitted, bounded uncached path is still available in that case.
            if (!r.valid)
                return true;
            Reservations all;
            for (const auto* worker : workers) {
                if (!accumulate(all.physical, worker->pending_.physical)
                    || !accumulate(all.commit, worker->pending_.commit))
                    return false;
            }
            const auto fits = [](std::optional<Bytes> capacity, Bytes requested) {
                return !capacity || *capacity >= requested;
            };
            return r.available >= all.physical
                && fits(r.containment, std::max(all.physical, all.commit))
                && fits(r.processCommit, all.commit)
                && ((r.accounting != Accounting::Strict && r.accounting != Accounting::Windows)
                    || fits(r.systemCommit, all.commit));
        }

        Decision reassess(Reservations pending)
        {
            Plan plan;
            for (const auto* worker : workers) {
                if (!accumulate(plan.count, worker->demand_.count)
                    || !accumulate(plan.bytes, worker->demand_.bytes)
                    || !accumulate(pending.physical, worker->pending_.physical)
                    || !accumulate(pending.commit, worker->pending_.commit))
                    return {};
                plan.inFlight = std::min<Bytes>(2, plan.inFlight
                    + std::min<Bytes>(2, worker->demand_.inFlight));
                plan.maxEntry = std::max(plan.maxEntry, worker->demand_.maxEntry);
            }
            if (!sample || !plan.count)
                return {};
            return ledger->update(*sample, pending, plan);
        }
    };

    namespace {
        PreviewCoordinator& coordinator()
        {
            static PreviewCoordinator process;
            return process;
        }
    }

    PreviewMemory::PreviewMemory(std::function<void()> wake, Sample sample)
        : wake_(std::move(wake)), sample_(std::move(sample))
    {
        auto& c = coordinator();
        std::lock_guard<std::mutex> lock(c.gate);
        if (!c.ledger)
            c.ledger.emplace(c.clock);
        c.workers.push_back(this);
    }

    PreviewMemory::~PreviewMemory()
    {
        auto& c = coordinator();
        std::lock_guard<std::mutex> lock(c.gate);
        c.workers.erase(std::find(c.workers.begin(), c.workers.end(), this));
        c.sample.reset();
    }

    Bytes PreviewMemory::refresh(Plan demand, Reservations pending)
    {
        auto& c = coordinator();
        std::lock_guard<std::mutex> lock(c.gate);
        const bool grew = pending.physical > pending_.physical || pending.commit > pending_.commit;
        demand_ = demand;
        pending_ = pending;
        scratchAllowed_ = true;
        if (!demand.count)
            return 0;
        const auto now = c.clock.now();
        if (!c.sample || now - c.sample->sampled >= 1s) {
            try {
                c.sample.emplace(sample_ ? sample_(c.clock) : c.observer.observe(c.clock));
            } catch (...) {
                // Optional observation cannot take down photographic rendering.
                c.sample.emplace(Observation { now, {} });
            }
        }
        // Continue checking bounded scratch even during a long-running export.
        // Essential work never grants new optional admission from such a sample.
        scratchAllowed_ = c.scratchFits();
        if (c.essential) {
            const bool pressure = c.sample->value.pressure || !c.sample->value.valid;
            if (pressure)
                c.reassess({}); // Reset growth votes even if the guard exits immediately.
            if (!c.blocked && (grew || pressure || !scratchAllowed_ || !c.ledger->target())) {
                c.blocked = true;
                c.notifyDrain();
            }
            return c.blocked || drainRequested() ? 0 : c.ledger->target();
        }
        const auto current = c.reassess({});
        c.blocked = !current.target;
        if (c.blocked)
            c.notifyDrain();
        return drainRequested() ? 0 : current.target;
    }

    Admission::Lease PreviewMemory::acquire(Bytes bytes)
    {
        auto& c = coordinator();
        std::lock_guard<std::mutex> lock(c.gate);
        if (c.essential || c.blocked || !c.sample || drainRequested() || !demand_.count
            || bytes > demand_.maxEntry)
            return {};
        return c.ledger->acquire(bytes);
    }

    void PreviewMemory::allocationFailed()
    {
        auto& c = coordinator();
        std::lock_guard<std::mutex> lock(c.gate);
        c.ledger->allocationFailed();
        c.blocked = true;
        c.notifyDrain();
    }

    Bytes PreviewMemory::target() const
    {
        auto& c = coordinator();
        std::lock_guard<std::mutex> lock(c.gate);
        return c.blocked || drainRequested() || !demand_.count ? 0 : c.ledger->target();
    }

    Bytes PreviewMemory::charged() const
    {
        return coordinator().ledger->charged();
    }

    Bytes PreviewMemory::entries() const
    {
        return coordinator().ledger->entries();
    }

    EssentialWork::EssentialWork(Reservations bound)
    {
        auto& c = coordinator();
        std::unique_lock<std::mutex> lock(c.gate);
        ++c.essential; // Gate closed before checking for live owners.
        if (!c.ledger || !c.ledger->charged())
            return;
        // For a single bounded operation the last pre-operation observation
        // plus its full, as-yet unpaid peak is conservative. Do not charge that
        // peak again against later OS observations. Overlapping or unbounded
        // operations deliberately avoid guessing which costs have materialized.
        if (!c.blocked && c.essential == 1 && bound.physical && bound.commit
            && c.reassess(bound).target >= c.ledger->charged())
            return;
        c.blocked = true;
        c.notifyDrain();
        lock.unlock();
        c.ledger->waitForEmpty();
    }

    EssentialWork::~EssentialWork()
    {
        auto& c = coordinator();
        std::lock_guard<std::mutex> lock(c.gate);
        if (!--c.essential)
            c.sample.reset(); // No new fills until a post-operation observation.
    }
}
