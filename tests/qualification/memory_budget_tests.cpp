#include "adaptive_admission.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <iostream>
#include <limits>
#include <string>

namespace afterimage::qualification::memory {
    namespace {
        using namespace std::chrono_literals;
        constexpr Bytes GiB = 1024 * MiB;
        constexpr Bytes maximum = (std::numeric_limits<Bytes>::max)();
        constexpr Time sampled = Time {} + 10s;

        Reading availableMemory(Bytes total = 2 * GiB)
        {
            Reading reading;
            reading.total = total;
            reading.available = total * 3 / 8;
            reading.systemCommit = total / 2;
            reading.processCommit = total / 2;
            reading.accounting = Accounting::Windows;
            reading.valid = true;
            return reading;
        }

        void expectClosed(const Decision& decision, Reason reason)
        {
            EXPECT_EQ(reason, decision.reason);
            EXPECT_EQ(0u, decision.target);
            EXPECT_EQ(0u, decision.growth);
        }
    }

    TEST(MemoryBudget, CountsPartialPatchesMaximumSupportAndDistinctPanes)
    {
        // Independent sum by actual patch extents. Large extents only exercise arithmetic.
        struct View {
            Bytes width, height, count;
        };
        for (const View view : { View { 1, 1, 1 }, View { 257, 193, 4 }, View { 960, 640, 16 },
                 View { 1600, 900, 35 }, View { 1920, 1080, 48 }, View { 2560, 1440, 80 },
                 View { 7680, 4320, 690 } }) {
            Bytes payload = 0;
            for (Bytes y = 0; y < view.height; y += 192) {
                for (Bytes x = 0; x < view.width; x += 256) {
                    payload += (std::min<Bytes>(256, view.width - x) + 18)
                        * (std::min<Bytes>(192, view.height - y) + 18) * 12;
                }
            }
            const auto single = regionPlan(view.width, view.height);
            const auto pair = regionPlan(view.width, view.height, 2);
            EXPECT_EQ(view.count, single.count);
            EXPECT_EQ(payload + view.count * (1024 + 4096), single.bytes);
            EXPECT_EQ(single.count * 2, pair.count);
            EXPECT_EQ(single.bytes * 2, pair.bytes);
            EXPECT_EQ(std::min<Bytes>(view.count, 2), single.inFlight);
            EXPECT_EQ(2u, pair.inFlight);
            std::cout << "Plan " << view.width << 'x' << view.height << " patches=" << single.count
                      << " payload=" << payload << " single=" << single.bytes
                      << " distinct pair=" << pair.bytes << '\n';
        }
        EXPECT_ANY_THROW(regionPlan(0, 1));
        EXPECT_ANY_THROW(regionPlan(1, 0));
        EXPECT_ANY_THROW(regionPlan(256, 192, 0));
        EXPECT_ANY_THROW(regionPlan(256, 192, 3));
        EXPECT_ANY_THROW(regionPlan(maximum, 1));
        EXPECT_ANY_THROW(regionPlan(1, maximum));
        EXPECT_ANY_THROW(regionPlan(GiB, 2 * GiB));
    }

    TEST(MemoryBudget, ComparesRatesAndDemandAcrossSimulatedSystems)
    {
        // Fixed byte oracles for the review's scenarios. No backing allocations.
        struct Scenario {
            Bytes gib, room, at5, at10, at15;
        };
        const Scenario cases[] {
            { 2, 268435456, 13421772, 26843545, 40265318 },
            { 8, 2523293286, 126164664, 252329328, 378493992 },
            { 12, 3919157657, 195957882, 391915765, 587873648 },
            { 16, 5315022028, 265751101, 531502202, 797253304 },
            { 32, 10898479513, 544923975, 1089847951, 1634771926 },
            { 64, 22065394483, 1103269724, 2206539448, 3309809172 },
            { 128, 44399224422, 2219961221, 4439922442, 6659883663 },
        };
        const auto demand = regionPlan(2560, 1440).bytes;
        for (const auto& row : cases) {
            SCOPED_TRACE(row.gib);
            const Observation snapshot { sampled, availableMemory(row.gib * GiB) };
            const Reservations pending { 256 * MiB, 256 * MiB };
            const auto budget = [&](unsigned rate) {
                const auto decision = evaluate(snapshot, sampled, pending, 0, row.gib * GiB, rate);
                EXPECT_EQ(Reason::Eligible, decision.reason);
                EXPECT_EQ(row.room, decision.room);
                EXPECT_EQ(rate, decision.rate);
                EXPECT_EQ(decision.target, decision.growth);
                return decision.target;
            };
            const auto small = budget(5);
            const auto medium = budget(10);
            const auto large = budget(15);
            EXPECT_EQ(row.at5, small);
            EXPECT_EQ(row.at10, medium);
            EXPECT_EQ(row.at15, large);
            const auto limited = evaluate(snapshot, sampled, pending, 0, demand, 10);
            EXPECT_EQ(std::min(medium, demand), limited.target);
            std::cout << "Simulated " << row.gib << " GiB room=" << row.room
                      << " rates 5/10/15=" << small << '/' << medium << '/' << large
                      << " limited10=" << limited.target << '\n';
        }

        auto ample = availableMemory(8 * GiB);
        ample.available = ample.total;
        const auto capped = evaluate({ sampled, ample }, sampled, {}, 0, GiB, 15);
        EXPECT_EQ(ample.total / 20, capped.target);
        const auto landscape = regionPlan(1600, 900).bytes;
        EXPECT_LT(cases[0].at5, landscape);
        EXPECT_GE(cases[0].at10, landscape);
        EXPECT_LT(cases[0].at10, regionPlan(1920, 1080).bytes);
        EXPECT_GE(cases[0].at15, regionPlan(1920, 1080).bytes);
    }

    TEST(MemoryBudget, ChargesObservedAllocationsOnceAndNeverAddsRetainedBytesToRoom)
    {
        auto reading = availableMemory(8 * GiB);
        const Reservations pending { 256 * MiB, 256 * MiB };
        const auto demand = regionPlan(2560, 1440).bytes;
        const auto initial = evaluate({ sampled, reading }, sampled, pending, 0, GiB, 10);
        constexpr auto held = 40 * MiB;
        reading.available -= held;
        *reading.processCommit -= held;
        *reading.systemCommit -= held;
        const auto again = evaluate({ sampled, reading }, sampled, pending, held, GiB, 10);
        EXPECT_EQ(initial.room - held, again.room);
        EXPECT_EQ(initial.target, again.target);
        EXPECT_EQ(initial.target - held, again.growth);
        EXPECT_EQ(demand - held,
            evaluate({ sampled, reading }, sampled, pending, held, demand, 10).growth);
        EXPECT_EQ(0u, evaluate({ sampled, reading }, sampled, pending, held, held / 2, 10).growth);
    }

    TEST(MemoryBudget, ReservesPhysicalAndCommitNeedsSeparatelyEvenWithContainment)
    {
        auto reading = availableMemory();
        const auto room = [&](Bytes physical, Bytes commit) {
            return evaluate({ sampled, reading }, sampled, { physical, commit }, 0, GiB, 10).room;
        };
        // 768 available, 1024 commit and 256 margin. Deduct each claim from its own side.
        EXPECT_EQ(512 * MiB, room(0, 0));
        EXPECT_EQ(448 * MiB, room(64 * MiB, 256 * MiB));
        EXPECT_EQ(256 * MiB, room(64 * MiB, 512 * MiB));
        reading.containment = 600 * MiB;
        EXPECT_EQ(280 * MiB, room(64 * MiB, 0));
        EXPECT_EQ(216 * MiB, room(64 * MiB, 128 * MiB));
        reading.processCommit = 512 * MiB;
        EXPECT_EQ(128 * MiB, room(64 * MiB, 128 * MiB));
        reading.systemCommit = 420 * MiB;
        EXPECT_EQ(36 * MiB, room(64 * MiB, 128 * MiB));
        reading = availableMemory(12 * GiB);
        reading.processCommit = 0;
        expectClosed(evaluate({ sampled, reading }, sampled, {}, 40 * MiB, GiB, 10),
            Reason::Exhausted);
        reading = availableMemory();
        expectClosed(evaluate({ sampled, reading }, sampled, { 512 * MiB, 0 }, 40 * MiB, GiB, 10),
            Reason::Exhausted);
        reading.pressure = true;
        expectClosed(evaluate({ sampled, reading }, sampled, {}, 40 * MiB, GiB, 10),
            Reason::Pressure);
    }

    TEST(MemoryBudget, DistinguishesStrictAndNonStrictLinuxCommit)
    {
        auto reading = availableMemory();
        reading.accounting = Accounting::Strict;
        reading.processCommit.reset();
        const auto budget = [&](unsigned rate) {
            return evaluate({ sampled, reading }, sampled, {}, 0, GiB, rate);
        };
        EXPECT_EQ(10u, budget(10).rate);
        reading.systemCommit.reset();
        expectClosed(budget(10), Reason::Invalid);
        reading.systemCommit = 0;
        expectClosed(budget(10), Reason::Exhausted);
        for (const auto mode : { Accounting::Always, Accounting::Heuristic }) {
            reading.accounting = mode;
            reading.systemCommit = 0; // Advisory, even when the reported margin is exhausted.
            reading.processCommit.reset();
            EXPECT_EQ(5u, budget(15).rate);
            EXPECT_EQ(512 * MiB / 20, budget(10).target);
            reading.systemCommit.reset();
            EXPECT_EQ(512 * MiB / 20, budget(10).target);
            reading.processCommit = 384 * MiB;
            EXPECT_EQ(128 * MiB / 20, budget(10).target);
            reading.processCommit = 0;
            expectClosed(budget(10), Reason::Exhausted);
        }
    }

    TEST(MemoryBudget, InvalidReadingsRatesTimestampsAndArithmeticFailClosed)
    {
        auto reading = availableMemory();
        const auto reject = [&](Reading input) {
            expectClosed(evaluate({ sampled, input }, sampled, {}, 20 * MiB, GiB, 10),
                Reason::Invalid);
        };
        const Observation healthy { sampled, reading };
        EXPECT_EQ(Reason::Eligible, evaluate(healthy, sampled + 2s, {}, 0, GiB, 10).reason);
        for (const auto now : { sampled - 1ms, sampled + 2001ms })
            expectClosed(evaluate(healthy, now, {}, 0, GiB, 10), Reason::Invalid);
        for (const auto rate : { 0u, 8u, 100u })
            expectClosed(evaluate(healthy, sampled, {}, 0, GiB, rate), Reason::Invalid);
        expectClosed(evaluate(healthy, sampled, { maximum, 0 }, 0, GiB, 10), Reason::Invalid);
        expectClosed(evaluate(healthy, sampled, { 0, maximum }, 0, GiB, 10), Reason::Invalid);
        expectClosed(evaluate(healthy, sampled, {}, maximum, GiB, 10), Reason::Invalid);

        reading.valid = false;
        reject(reading);
        reading = healthy.value;
        reading.systemCommit.reset();
        reject(reading);
        reading = healthy.value;
        reading.processCommit.reset();
        reject(reading);
        reading = healthy.value;
        reading.accounting = Accounting::Unknown;
        reject(reading);
        reading = healthy.value;
        reading.available = reading.total + 1;
        reject(reading);
        reading.available = reading.total = 0;
        reject(reading);
    }

    TEST(MemoryBudget, ObservesCurrentPlatformWithoutAssumingSpareCapacity)
    {
        SteadyClock clock;
        Observer observer;
        const auto before = clock.now();
        const auto snapshot = observer.observe(clock);
        const auto after = clock.now();
        const auto& r = snapshot.value;
        const auto margin = [](const std::optional<Bytes>& bytes) {
            return bytes ? std::to_string(*bytes) : std::string("n/a");
        };
        std::cout << "Live observation " << (r.diagnostic ? r.diagnostic : "")
                  << " valid=" << r.valid << " pressure=" << r.pressure << " total=" << r.total
                  << " available=" << r.available << " systemCommit=" << margin(r.systemCommit)
                  << " processCommit=" << margin(r.processCommit)
                  << " containment=" << margin(r.containment) << '\n';
        ASSERT_TRUE(r.valid);
        EXPECT_TRUE(before <= snapshot.sampled && snapshot.sampled <= after);
        EXPECT_GT(r.total, 0u);
        EXPECT_LE(r.available, r.total);
#ifdef _WIN32
        EXPECT_EQ(Accounting::Windows, r.accounting);
        EXPECT_TRUE(r.systemCommit);
        EXPECT_TRUE(r.processCommit);
#else
        EXPECT_TRUE(r.accounting == Accounting::Strict || r.accounting == Accounting::Heuristic
            || r.accounting == Accounting::Always);
        if (r.accounting == Accounting::Strict) {
            EXPECT_TRUE(r.systemCommit);
        }
#endif
        const auto result
            = evaluate(snapshot, after, {}, 0, regionPlan(2560, 1440).bytes, 10);
        EXPECT_NE(Reason::Invalid, result.reason);
        EXPECT_LE(result.growth, result.room);
        EXPECT_LE(result.target, r.total / 20);
    }
}
