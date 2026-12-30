#pragma once

#include "memory_observation.hpp"

#include <memory>

namespace afterimage::memory {
    // 256 x 192 native regions, one RGB32F plane with the maximum sharpening halo.
    // Shared-key reference, list and ledger map nodes, lease/control block
    // and allocator headers, plus one x64 page for large-array rounding.
    constexpr Bytes recordAllowance = 1024;
    constexpr Bytes entryOverhead = recordAllowance + 4096;
    constexpr Bytes patchCost = (256 + 18) * (192 + 18) * 12 + entryOverhead;

    struct Plan {
        Bytes count = 0;
        Bytes bytes = 0;
        Bytes inFlight = 0;
        // The sharpening-only grid keeps its original bound. A guided plan
        // derives this limit from its largest checked upstream rectangle.
        Bytes maxEntry = patchCost;
    };

    // Distinct panes multiply storage only for non-shareable keys. One active plan
    // includes all readers. Old pinned entries consume its capacity too.
    Plan regionPlan(Bytes width, Bytes height, unsigned distinctPanes = 1);
    struct Reservations {
        Bytes physical = 0;
        Bytes commit = 0;
    };

    enum class Reason { Invalid, Pressure, Exhausted, Eligible };
    struct Decision {
        Reason reason = Reason::Invalid;
        Bytes room = 0;
        Bytes target = 0;
        Bytes growth = 0;
        unsigned rate = 0;
    };

    Decision evaluate(const Observation&, Time now, Reservations pending,
        Bytes accounted, Bytes demand, unsigned rate);

    enum class Startup { Conservative, Delayed };
    class Admission {
        struct State;

    public:
        // Every alias of a single allocation holds the same lease. Removing a cache
        // entry may leave its charge live until the last reader exits.
        class Charge {
            friend class Admission;
            std::shared_ptr<State> owner_;
            Bytes bytes_ = 0;
            bool pending_ = true;

        public:
            Charge() = default;
            Charge(const Charge&) = delete;
            Charge& operator=(const Charge&) = delete;
            ~Charge();
            void filled();
        };
        using Lease = std::shared_ptr<Charge>;

        explicit Admission(const Clock&, unsigned rate = 10,
            Startup startup = Startup::Conservative);
        // Replace the complete snapshot of essential costs not yet observed.
        Decision update(const Observation&, Reservations, Plan);
        Lease acquire(Bytes bytes);
        void allocationFailed();
        Bytes target() const;
        Bytes charged() const;
        Bytes entries() const;
        // Only for essential background work after closing the grant gate and
        // notifying optional workers. A pinned reader delays completion.
        void waitForEmpty() const;

    private:
        std::shared_ptr<State> state_;
    };
}
