#pragma once

#include "adaptive_admission.hpp"

#include <atomic>
#include <functional>

namespace afterimage::memory {
    struct PreviewCoordinator;

    // One registration per serial native worker. The worker owns the cache and
    // destroys its entries before unregistering. The callback only signals its
    // condition variable, never waits for a consumer or re-enters this API.
    class PreviewMemory final {
    public:
        using Sample = std::function<Observation(const Clock&)>;
        explicit PreviewMemory(std::function<void()> wake = {}, Sample sample = {});
        ~PreviewMemory();
        PreviewMemory(const PreviewMemory&) = delete;
        PreviewMemory& operator=(const PreviewMemory&) = delete;

        // Replaces this worker's active plan and still-unobserved essential costs.
        // The native worker calls this between patches and on idle maintenance.
        Bytes refresh(Plan demand, Reservations pending = {});
        Admission::Lease acquire(Bytes bytes);
        void allocationFailed();
        Bytes target() const;
        Bytes charged() const;
        Bytes entries() const;
        bool drainRequested() const noexcept { return drain_.load(); }
        void drained() noexcept { drain_.store(false); }
        bool scratchAllowed() const noexcept { return scratchAllowed_; }

    private:
        friend struct PreviewCoordinator;
        std::function<void()> wake_;
        Sample sample_;
        Plan demand_;
        Reservations pending_;
        std::atomic_bool drain_ { false };
        bool scratchAllowed_ = true;
    };

    // Background threads only. Construct BEFORE acquiring photographic buffers
    // and release AFTER destroying them. An absent bound requires a full drain.
    class EssentialWork final {
    public:
        explicit EssentialWork(Reservations bound = {});
        ~EssentialWork();
        EssentialWork(const EssentialWork&) = delete;
        EssentialWork& operator=(const EssentialWork&) = delete;
    };
}
