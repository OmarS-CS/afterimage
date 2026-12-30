#include "adaptive_admission.hpp"

#include <algorithm>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <map>
#include <stdexcept>

namespace afterimage::memory {
    namespace {
        using namespace std::chrono_literals;
        constexpr Bytes maximum = std::numeric_limits<Bytes>::max();

        Bytes add(Bytes a, Bytes b)
        {
            if (b > maximum - a)
                throw std::overflow_error("Region size overflow");
            return a + b;
        }

        Bytes multiply(Bytes a, Bytes b)
        {
            if (a && b > maximum / a)
                throw std::overflow_error("Region size overflow");
            return a * b;
        }

        Bytes difference(Bytes available, Bytes cost)
        {
            return available > cost ? available - cost : 0;
        }

        Bytes percent(Bytes value, unsigned rate)
        {
            return value / 100 * rate + value % 100 * rate / 100;
        }

        bool fresh(Time sampled, Time now)
        {
            return sampled >= Time {} && now >= sampled && now - sampled <= 2s;
        }
    }

    Plan regionPlan(Bytes width, Bytes height, unsigned distinctPanes)
    {
        if (!width || !height || !distinctPanes || distinctPanes > 2)
            throw std::invalid_argument("Invalid comparison plan");
        const Bytes cols = 1 + (width - 1) / 256;
        const Bytes rows = 1 + (height - 1) / 192;
        const Bytes count = multiply(multiply(cols, rows), distinctPanes);
        // Sum the Cartesian patch grid including partial final rows and columns.
        // Clipping the outer halo at a true composition edge can only reduce this.
        const Bytes pixels = multiply(add(width, multiply(cols, 18)), add(height, multiply(rows, 18)));
        const Bytes bytes = add(multiply(pixels, 12 * distinctPanes), multiply(count, entryOverhead));
        return { count, bytes, std::min<Bytes>(count, 2) };
    }

    Decision evaluate(const Observation& observation, Time now, Reservations pending,
        Bytes accounted, Bytes demand, unsigned rate)
    {
        const auto& r = observation.value;
        if (!fresh(observation.sampled, now) || !r.valid || !r.total || r.available > r.total
            || (rate != 5 && rate != 10 && rate != 15))
            return {};
        switch (r.accounting) {
        case Accounting::Windows:
            if (!r.processCommit || !r.systemCommit)
                return {};
            break;
        case Accounting::Strict:
            if (!r.systemCommit)
                return {};
            break;
        case Accounting::Heuristic:
        case Accounting::Always:
            rate = 5;
            break;
        default:
            return {};
        }
        if (r.pressure)
            return { Reason::Pressure };

        const Bytes safety = std::max(256 * MiB, r.total / 20 + (r.total % 20 != 0));
        if (pending.physical > maximum - safety || pending.commit > maximum - safety)
            return {};
        const Bytes physical = std::min(r.available, r.containment.value_or(maximum));
        Bytes commit = std::min(r.processCommit.value_or(maximum), r.containment.value_or(maximum));
        if (r.accounting == Accounting::Strict || r.accounting == Accounting::Windows)
            commit = std::min(commit, *r.systemCommit);
        const Bytes room = std::min(difference(physical, pending.physical + safety),
            difference(commit, pending.commit + safety));
        if (!room)
            return { Reason::Exhausted };
        if (accounted > maximum - room)
            return {};
        const Bytes target = std::min({ demand, r.total / 20, percent(room + accounted, rate) });
        return { Reason::Eligible, room, target, std::min(room, difference(target, accounted)), rate };
    }

    struct Admission::State {
        State(const Clock& clock, unsigned rate, Startup startup)
            : clock(clock), rate(rate), startup(startup)
        {
        }

        const Clock& clock;
        const unsigned rate;
        const Startup startup;
        std::mutex lock;
        std::condition_variable drained;
        std::map<const Charge*, std::pair<Bytes, std::optional<Time>>> active;
        Bytes used = 0, pending = 0, limit = 0;
        Plan plan;
        std::optional<Time> sample, vote, failed;
        unsigned healthy = 0;
        Bytes low = maximum;
        bool first = true;

        void resetVotes()
        {
            healthy = 0;
            low = maximum;
            vote.reset();
        }

        void stop()
        {
            first = false;
            limit = 0;
            resetVotes();
        }

        void expire(Time now)
        {
            if (sample && !fresh(*sample, now))
                stop();
        }

        void consider(Time when, Bytes proposed)
        {
            if (proposed <= limit) {
                limit = proposed;
                resetVotes();
                return;
            }
            if (limit && proposed < plan.bytes && proposed - limit < std::max(plan.maxEntry, limit / 10)) {
                resetVotes();
                return;
            }
            low = std::min(low, proposed);
            if (vote && when - *vote < 1s)
                return;
            vote = when;
            if (++healthy == 3) {
                limit = low;
                resetVotes();
            }
        }
    };

    Admission::Admission(const Clock& clock, unsigned rate, Startup startup)
        : state_(std::make_shared<State>(clock, rate, startup))
    {
    }

    Decision Admission::update(const Observation& observation, Reservations reservations, Plan plan)
    {
        auto& s = *state_;
        std::lock_guard<std::mutex> guard(s.lock);
        const Time now = s.clock.now();
        const Time when = observation.sampled;
        s.expire(now);
        // A grant still filling when the OS read started cannot safely be
        // credited as already paid. All leases still count against the limit.
        Bytes outstanding = 0;
        for (const auto& item : s.active) {
            const auto& [cost, filled] = item.second;
            if (!filled || *filled >= when)
                outstanding += cost;
        }
        if (reservations.physical > maximum - outstanding
            || reservations.commit > maximum - outstanding) {
            s.stop();
            return {};
        }
        reservations.physical += outstanding;
        reservations.commit += outstanding;
        auto result = evaluate(observation, now, reservations, s.used, plan.bytes, s.rate);
        if ((s.sample && when < *s.sample) || !plan.count || !plan.inFlight || !plan.bytes
            || plan.inFlight > 2 || plan.inFlight > plan.count)
            result = {};
        // Pressure and invalid readings also invalidate older in-flight samples.
        if (fresh(when, now) && (!s.sample || when > *s.sample))
            s.sample = when;
        if (result.reason != Reason::Eligible) {
            s.stop();
            return result;
        }
        s.plan = plan;
        if (s.first && s.startup == Startup::Conservative)
            s.limit = evaluate(observation, now, reservations, s.used, plan.bytes, 5).target;
        s.first = false;
        if (s.failed && (when < *s.failed || when - *s.failed < 5s)) {
            s.stop();
        } else {
            s.failed.reset();
            s.consider(when, result.target);
        }
        result.target = s.limit;
        result.growth = std::min(result.room, difference(s.limit, s.used));
        return result;
    }

    Admission::Lease Admission::acquire(Bytes bytes)
    {
        auto& s = *state_;
        std::lock_guard<std::mutex> guard(s.lock);
        s.expire(s.clock.now());
        if (!bytes || bytes > s.plan.maxEntry || bytes > difference(s.limit, s.used)
            || s.active.size() >= s.plan.count || s.pending >= s.plan.inFlight)
            return {};
        // Publish the owner only after the potentially throwing allocations.
        auto lease = std::make_shared<Charge>();
        s.active.emplace(lease.get(), std::make_pair(bytes, std::optional<Time> {}));
        lease->owner_ = state_;
        lease->bytes_ = bytes;
        s.used += bytes;
        ++s.pending;
        return lease;
    }

    void Admission::Charge::filled()
    {
        auto& s = *owner_;
        std::lock_guard<std::mutex> guard(s.lock);
        if (pending_) {
            s.active.at(this).second = s.clock.now();
            pending_ = false;
            --s.pending;
        }
    }

    Admission::Charge::~Charge()
    {
        if (!owner_)
            return;
        auto& s = *owner_;
        std::lock_guard<std::mutex> guard(s.lock);
        s.active.erase(this);
        s.used -= bytes_;
        if (pending_)
            --s.pending;
        if (!s.used)
            s.drained.notify_all();
    }

    void Admission::allocationFailed()
    {
        auto& s = *state_;
        std::lock_guard<std::mutex> guard(s.lock);
        s.failed = s.clock.now();
        s.stop();
    }

    Bytes Admission::target() const
    {
        std::lock_guard<std::mutex> guard(state_->lock);
        state_->expire(state_->clock.now());
        return state_->limit;
    }

    Bytes Admission::charged() const
    {
        std::lock_guard<std::mutex> guard(state_->lock);
        return state_->used;
    }

    Bytes Admission::entries() const
    {
        std::lock_guard<std::mutex> guard(state_->lock);
        return state_->active.size();
    }

    void Admission::waitForEmpty() const
    {
        std::unique_lock<std::mutex> guard(state_->lock);
        state_->drained.wait(guard, [&] { return !state_->used; });
    }
}
