#include "adaptive_admission.hpp"
#include "core/preview_memory.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <future>
#include <iostream>
#include <thread>
#include <vector>

namespace afterimage::qualification::memory {
    namespace {
        using namespace std::chrono_literals;
        struct FakeClock final : Clock {
            Time time {};
            Time now() const override { return time; }
        };

        Reading constrained()
        {
            return { 2048 * MiB, 768 * MiB, 1024 * MiB, 1024 * MiB, {},
                Accounting::Windows, false, true, "simulation" };
        }
        constexpr Reservations future { 256 * MiB, 256 * MiB };

        TEST(AdaptiveAdmission, GuidedPatchLimitResetsWithTheActivePlan)
        {
            FakeClock clock;
            Admission ledger(clock);
            const auto healthy = Observation { clock.now(), constrained() };
            // On a 64-pixel rebase grid, an interior 256x192 output at
            // (200,200) with both radii at maximum needs 413x349 input.
            const Bytes large = 413 * 349 * 12 + entryOverhead;
            const Plan guided { 2, 2 * large, 1, large };
            ASSERT_EQ(ledger.update(healthy, future, guided).target, guided.bytes);
            EXPECT_FALSE(ledger.acquire(large + 1));
            auto lease = ledger.acquire(large);
            ASSERT_TRUE(lease);
            lease->filled();
            EXPECT_EQ(ledger.charged(), large);
            lease.reset();

            const auto sharp = regionPlan(960, 640);
            ASSERT_GE(ledger.update(healthy, future, sharp).target, large);
            EXPECT_FALSE(ledger.acquire(large));
            EXPECT_TRUE(ledger.acquire(patchCost));
        }

        TEST(AdaptiveAdmission, ProductionReservationsCloseTheGateAndWaitForFinalOwner)
        {
            std::promise<void> requested;
            auto wake = requested.get_future();
            PreviewMemory memory([&] { requested.set_value(); }, [](const Clock& clock) {
                return Observation { clock.now(), constrained() };
            });
            const auto plan = regionPlan(960, 640);
            ASSERT_GT(memory.refresh(plan, future), 0u);
            auto held = memory.acquire(patchCost);
            ASSERT_TRUE(held);
            held->filled();
            auto pinned = held;
            std::atomic_bool started { false };
            {
                // A single known envelope fits without sacrificing warm hits.
                EssentialWork bounded({ MiB, MiB });
                EXPECT_FALSE(memory.drainRequested());
                EXPECT_FALSE(memory.acquire(patchCost));
                EXPECT_EQ(memory.charged(), patchCost);
                std::thread exportWorker([&] {
                    EssentialWork unknown;
                    started = true;
                });
                EXPECT_EQ(wake.wait_for(2s), std::future_status::ready);
                EXPECT_TRUE(memory.drainRequested());
                EXPECT_EQ(memory.refresh(plan, future), 0u);
                held.reset();
                EXPECT_FALSE(started.load());
                EXPECT_EQ(memory.charged(), patchCost);
                pinned.reset();
                memory.drained();
                exportWorker.join();
                EXPECT_TRUE(started.load());
                EXPECT_FALSE(memory.drainRequested());
                EXPECT_FALSE(memory.acquire(patchCost));
            }
            EXPECT_EQ(memory.entries(), 0u);
            EXPECT_FALSE(memory.acquire(patchCost)); // Need a post-operation sample.
            EXPECT_GT(memory.refresh(plan, future), 0u);
            EXPECT_TRUE(memory.acquire(patchCost));
        }

        TEST(AdaptiveAdmission, EssentialWorkCannotMaskInsufficientCombinedScratch)
        {
            const auto simulated = [](const Clock& clock) {
                auto reading = constrained();
                reading.available = 63 * MiB;
                return Observation { clock.now(), reading };
            };
            const auto plan = regionPlan(960, 640);
            const Reservations display { 37 * MiB, 37 * MiB };
            EssentialWork exportWork;
            PreviewMemory retiring({}, simulated);
            EXPECT_EQ(retiring.refresh(plan, display), 0u);
            EXPECT_TRUE(retiring.scratchAllowed());
            PreviewMemory next({}, simulated);
            EXPECT_EQ(next.refresh(plan, display), 0u);
            EXPECT_FALSE(next.scratchAllowed());
            EXPECT_EQ(retiring.refresh(plan, display), 0u);
            EXPECT_FALSE(retiring.scratchAllowed());
            retiring.refresh({});
            EXPECT_EQ(next.refresh(plan, display), 0u);
            EXPECT_TRUE(next.scratchAllowed());
            EXPECT_FALSE(next.acquire(patchCost));
        }

        TEST(AdaptiveAdmission, SeparatesInitialCreditFromGrowthAndRecovery)
        {
            FakeClock clock;
            Admission immediate(clock), delayed(clock, 10, Startup::Delayed);
            auto reading = constrained();
            const auto plan = regionPlan(2560, 1440);
            auto observe = [&](Admission& book) {
                return book.update({ clock.now(), reading }, future, plan).target;
            };
            const Bytes initial = 256 * MiB / 20;
            EXPECT_EQ(observe(immediate), initial);
            EXPECT_EQ(observe(delayed), 0u);
            for (int i = 0; i < 8; ++i) {
                clock.time += 100ms;
                EXPECT_EQ(observe(delayed), 0u);
                EXPECT_EQ(observe(immediate), initial);
            }
            clock.time += 200ms;
            EXPECT_EQ(observe(immediate), initial);
            EXPECT_EQ(observe(delayed), 0u);
            clock.time += 1s;
            EXPECT_EQ(observe(delayed), 256 * MiB / 10);
            EXPECT_EQ(observe(immediate), delayed.target());
            // Sub-threshold ordinary fluctuations do not re-enable growth.
            reading.available += 8 * MiB;
            for (int i = 0; i < 4; ++i) {
                clock.time += 1s;
                EXPECT_EQ(observe(immediate), 256 * MiB / 10);
            }
            for (int i = 0; i < 10; ++i) {
                clock.time += 1s;
                reading.pressure = i % 2 == 0;
                EXPECT_EQ(observe(immediate), 0u);
            }
            clock.time += 1s;
            EXPECT_EQ(observe(immediate), 0u);
            clock.time += 1s;
            EXPECT_GT(observe(immediate), 0u);
            for (int i = 0; i < 60; ++i) {
                clock.time += 1s;
                reading.available = 384 * MiB;
                EXPECT_EQ(observe(immediate), 0u);
                EXPECT_FALSE(immediate.acquire(1));
            }
        }

        TEST(AdaptiveAdmission, ChargesSharedStorageOnceAndKeepsPinnedOldGenerations)
        {
            FakeClock clock;
            Admission ledger(clock);
            const auto plan = regionPlan(256, 192);
            const auto sample = constrained();
            ledger.update({ clock.now(), sample }, future, plan);
            auto cache = ledger.acquire(patchCost);
            ASSERT_TRUE(cache);
            cache->filled();
            auto pinned = cache;
            auto secondReader = pinned;
            EXPECT_EQ(ledger.charged(), patchCost);
            cache.reset();
            EXPECT_FALSE(ledger.acquire(1));
            auto high = sample;
            high.pressure = true;
            ledger.update({ clock.now(), high }, future, plan);
            EXPECT_EQ(ledger.target(), 0u);
            EXPECT_EQ(ledger.charged(), patchCost);
            pinned.reset();
            EXPECT_EQ(ledger.entries(), 1u);
            secondReader.reset();
            EXPECT_EQ(ledger.charged(), 0u);
            EXPECT_FALSE(ledger.acquire(patchCost));
        }

        TEST(AdaptiveAdmission, ReconcilesOnlySettledPreSampleLeasesAndPendingReservations)
        {
            FakeClock clock;
            Admission ledger(clock);
            const auto plan = regionPlan(2560, 1440);
            auto r = constrained();
            auto observe = [&](Reservations pending) {
                return ledger.update({ clock.now(), r }, pending, plan);
            };
            for (int i = 0; i < 2; ++i) {
                observe(future);
                clock.time += 1s;
            }
            const auto baseline = observe(future);
            auto lease = ledger.acquire(patchCost);
            ASSERT_TRUE(lease);
            EXPECT_EQ(observe(future).growth, baseline.target - patchCost);
            lease->filled();
            EXPECT_EQ(observe(future).growth, baseline.target - patchCost);
            clock.time += 1s;
            r.available -= patchCost;
            *r.systemCommit -= patchCost;
            EXPECT_EQ(observe(future).target, baseline.target);
            r.available -= 128 * MiB;
            EXPECT_EQ(observe({ 128 * MiB, future.commit }).target, baseline.target);
            // An immediate essential reservation preempts optional retention.
            EXPECT_EQ(observe({ 128 * MiB, 768 * MiB }).reason, Reason::Exhausted);
            EXPECT_EQ(ledger.target(), 0u);
            EXPECT_FALSE(ledger.acquire(1));
            EXPECT_EQ(ledger.charged(), patchCost);
        }

        TEST(AdaptiveAdmission, ConcurrentAttemptsCannotRepeatCreditOrOversubscribeFills)
        {
            FakeClock clock;
            Admission ledger(clock);
            const auto plan = regionPlan(512, 192);
            ledger.update({ clock.now(), constrained() }, future, plan);
            auto first = ledger.acquire(patchCost);
            ASSERT_TRUE(first);
            first->filled();
            std::array<Admission::Lease, 2> grants;
            std::array<std::thread, 2> workers;
            std::atomic<bool> start { false };
            for (std::size_t i = 0; i < workers.size(); ++i) {
                workers[i] = std::thread([&, i] {
                    while (!start.load())
                        std::this_thread::yield();
                    grants[i] = ledger.acquire(patchCost);
                });
            }
            start.store(true);
            for (auto& worker : workers)
                worker.join();
            unsigned accepted = 0;
            for (auto& grant : grants)
                accepted += bool(grant);
            EXPECT_EQ(accepted, 1u);
            EXPECT_EQ(ledger.charged(), plan.bytes);
            grants = {};
            const auto larger = regionPlan(960, 640, 2);
            ledger.update({ clock.now(), constrained() }, future, larger);
            EXPECT_EQ(ledger.target(), plan.bytes);
            auto a = ledger.acquire(patchCost);
            ASSERT_TRUE(a);
            EXPECT_FALSE(ledger.acquire(patchCost));
            auto sample = constrained();
            sample.available -= patchCost; // first filled before the next observation
            for (int i = 0; i < 2; ++i) {
                clock.time += 1s;
                ledger.update({ clock.now(), sample }, future, larger);
            }
            auto b = ledger.acquire(patchCost);
            ASSERT_TRUE(a && b);
            EXPECT_FALSE(ledger.acquire(1));
            b.reset(); // cancelled fill
            EXPECT_TRUE(ledger.acquire(patchCost));
        }

        TEST(AdaptiveAdmission, UnobservedFillExhaustsRemainingHeadroom)
        {
            FakeClock clock;
            Admission ledger(clock);
            const auto plan = regionPlan(1600, 900);
            const auto observation = Observation { clock.now(), constrained() };
            ledger.update(observation, future, plan);
            auto filling = ledger.acquire(patchCost);
            ASSERT_TRUE(filling);
            EXPECT_EQ(ledger.update(observation, { 512 * MiB - patchCost, 0 }, plan).reason,
                Reason::Exhausted);
            EXPECT_FALSE(ledger.acquire(1));
            EXPECT_EQ(ledger.charged(), patchCost);
            filling.reset();
            EXPECT_EQ(ledger.charged(), 0u);
        }

        TEST(AdaptiveAdmission, FailuresRevokeAdmissionAndRequireFreshHealthyRecovery)
        {
            FakeClock clock;
            auto r = constrained();
            const auto plan = regionPlan(1600, 900);
            Admission ledger(clock);
            const auto sample = [&] { return ledger.update({ clock.now(), r }, future, plan); };
            EXPECT_GT(sample().target, 0u);
            ledger.allocationFailed();
            for (int i = 0; i < 7; ++i) {
                EXPECT_EQ(sample().target, 0u);
                EXPECT_FALSE(ledger.acquire(1));
                clock.time += 1s;
            }
            EXPECT_GT(sample().target, 0u);
            clock.time += 2001ms;
            EXPECT_FALSE(ledger.acquire(1));
            EXPECT_EQ(sample().target, 0u);
            r.valid = false;
            EXPECT_EQ(sample().reason, Reason::Invalid);
            r.valid = true;
            EXPECT_EQ(ledger.update({ Time {}, r }, future, plan).reason, Reason::Invalid);
            EXPECT_EQ(ledger.target(), 0u);
        }

        TEST(AdaptiveAdmission, IgnoresHealthySamplesCapturedBeforePressure)
        {
            FakeClock clock;
            Admission ledger(clock);
            const auto plan = regionPlan(1600, 900);
            auto r = constrained();
            ledger.update({ clock.now(), r }, future, plan);
            clock.time += 1s;
            r.pressure = true;
            ledger.update({ clock.now(), r }, future, plan);
            r.pressure = false;
            EXPECT_EQ(ledger.update({ clock.time - 500ms, r }, future, plan).reason, Reason::Invalid);
            for (int i = 1; i <= 3; ++i) {
                clock.time += 1s;
                EXPECT_EQ(ledger.update({ clock.now(), r }, future, plan).target > 0, i == 3);
            }
        }

        TEST(AdaptiveAdmission, TwoPassCoverageDependsOnUsefulDemandAndAvailableRate)
        {
            // No pixel allocation. Use the exact interior halo cost including partial
            // last rows and columns. Hold separate leases for distinct pane keys.
            for (const auto& extent : { std::pair { 960, 640 }, { 1600, 900 }, { 1920, 1080 },
                     { 2560, 1440 }, { 7680, 4320 } }) {
                const auto [width, height] = extent;
                for (const auto rate : { 5u, 10u, 15u }) {
                    const auto plan = regionPlan(width, height);
                    FakeClock clock;
                    Admission ledger(clock, rate);
                    const auto r = constrained();
                    for (int i = 0; i < 3; ++i) {
                        ledger.update({ clock.now(), r }, future, plan);
                        clock.time += 1s;
                    }
                    std::vector<Admission::Lease> entries(plan.count);
                    Bytes demand = 0;
                    std::size_t hits = 0;
                    for (int pass = 0; pass < 2; ++pass) {
                        std::size_t index = 0;
                        for (int y = 0; y < height; y += 192) {
                            for (int x = 0; x < width; x += 256) {
                                const Bytes cost = entryOverhead + 12 * (18 + std::min(256, width - x))
                                    * (18 + std::min(192, height - y));
                                auto& slot = entries.at(index++);
                                if (pass == 0)
                                    demand += cost;
                                if (slot)
                                    ++hits;
                                else if ((slot = ledger.acquire(cost)))
                                    slot->filled();
                            }
                        }
                    }
                    EXPECT_EQ(plan.bytes, demand);
                    EXPECT_EQ(hits, ledger.entries());
                    EXPECT_LE(ledger.charged(), ledger.target());
                    EXPECT_EQ(hits == plan.count, plan.bytes <= 256 * MiB * rate / 100);
                    std::cout << "Constrained " << width << 'x' << height << " rate=" << rate
                              << " target=" << ledger.target() << " secondHits=" << hits << '/'
                              << plan.count << " charged=" << ledger.charged() << '\n';
                }
                FakeClock clock;
                Admission twoPanes(clock);
                const auto both = regionPlan(width, height, 2);
                Reading plenty = constrained();
                plenty.total = 128 * 1024 * MiB;
                plenty.available = 64 * 1024 * MiB;
                plenty.systemCommit = plenty.processCommit = plenty.available;
                EXPECT_EQ(twoPanes.update({ clock.now(), plenty }, future, both).target, both.bytes);
                std::vector<Admission::Lease> leases;
                for (int pane = 0; pane < 2; ++pane) {
                    for (int y = 0; y < height; y += 192) {
                        for (int x = 0; x < width; x += 256) {
                            const Bytes cost = entryOverhead + 12 * (18 + std::min(256, width - x))
                                * (18 + std::min(192, height - y));
                            auto slot = twoPanes.acquire(cost);
                            ASSERT_TRUE(slot);
                            slot->filled();
                            leases.push_back(std::move(slot));
                        }
                    }
                }
                EXPECT_EQ(twoPanes.charged(), both.bytes);
                EXPECT_EQ(leases.size(), both.count);
                EXPECT_FALSE(twoPanes.acquire(1));
            }
        }
    }
}
