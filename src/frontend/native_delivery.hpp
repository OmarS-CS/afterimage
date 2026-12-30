#pragma once

#include "core/preview_memory.hpp"
#include "imaging/color_management.hpp"

#include <QImage>
#include <QRegion>
#include <functional>
#include <memory>
#include <optional>

namespace afterimage::frontend {
    struct PhotoPreviewResult;
    // One mailbox per viewer. Only immutable snapshots enter the worker.
    class NativeDelivery final {
    public:
        static constexpr quint64 queueLimit = 4, queueByteLimit = queueLimit * 256 * 192 * 3;
        struct Request {
            quint64 generation, epoch;
            std::shared_ptr<const PhotoPreviewResult> after, before;
            std::shared_ptr<const imaging::ProfileInput> monitor;
            QRect visible;
            QRegion retained[2];
            bool cache;
        };
        struct Patch {
            quint64 generation;
            bool before;
            QRect region;
            QImage pixels;
        };
        struct Stats {
            quint64 hits {}, misses {}, evictions {}, cancellations {}, coalesced {}, rejected {};
            quint64 peakQueueBytes {}, peakQueueCount {}, chargedBytes {}, queueCount {}, queueBytes {};
            double prepareMs {}, filterMs {}, displayMs {}, cancelMs {};
        };
        using Sample = std::function<memory::Observation(const memory::Clock&)>;
        using Allocate = std::function<std::unique_ptr<imaging::LinearRgb[]>(std::size_t)>;
        NativeDelivery(QObject* receiver, std::function<void()> ready, Sample sample, Allocate allocate);
        ~NativeDelivery();
        NativeDelivery(const NativeDelivery&) = delete;
        NativeDelivery& operator=(const NativeDelivery&) = delete;
        void submit(Request request);
        void cancel(bool clearCache);
        [[nodiscard]] std::optional<Patch> take();
        [[nodiscard]] Stats stats() const;
    private:
        struct Mailbox;
        std::shared_ptr<Mailbox> box_;
    };
}
