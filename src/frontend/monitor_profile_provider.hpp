#pragma once

#include "imaging/color_management.hpp"

class QScreen;

namespace afterimage::frontend {
    class MonitorProfileProvider {
    public:
        virtual ~MonitorProfileProvider() = default;
        [[nodiscard]] virtual imaging::ProfileInput profile(const QScreen& screen) const = 0;
    };

    [[nodiscard]] std::unique_ptr<MonitorProfileProvider> systemMonitorProfiles();
}
