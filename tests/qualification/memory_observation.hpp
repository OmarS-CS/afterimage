#pragma once

#include <chrono>
#include <cstdint>
#include <optional>

namespace afterimage::qualification::memory {
    using Bytes = std::uint64_t;
    using Time = std::chrono::steady_clock::time_point;
    constexpr Bytes MiB = 1024 * 1024;

    struct Clock {
        virtual ~Clock() = default;
        virtual Time now() const = 0;
    };

    struct SteadyClock final : Clock {
        Time now() const override { return std::chrono::steady_clock::now(); }
    };

    enum class Accounting { Unknown, Windows, Strict, Heuristic, Always };

    // Byte counts. An omitted limit means known inapplicable only on a valid reading.
    struct Reading {
        Bytes total = 0;
        Bytes available = 0;
        std::optional<Bytes> systemCommit;
        std::optional<Bytes> processCommit;
        std::optional<Bytes> containment;
        Accounting accounting = Accounting::Unknown;
        bool pressure = false;
        bool valid = false;
        const char* diagnostic = "unknown";
    };

    struct Observation {
        const Time sampled;
        const Reading value;
    };

    // One observer per qualification run. Call on the observing thread only.
    class Observer {
    public:
        Observation observe(const Clock& clock);

    private:
        std::optional<Bytes> previousEvents_;
    };
}
