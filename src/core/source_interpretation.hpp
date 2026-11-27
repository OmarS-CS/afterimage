#pragma once

namespace darkroom {

    enum class SourceInterpretationVersion { LegacyEightBit = 1, LegacyLinearRgb = 2, RawNativeV1 = 3 };
    enum class RawSourceMode { Canonical = 0, Companion = 1, Embedded = 2 };

    struct SourceInterpretation final {
        SourceInterpretationVersion version { SourceInterpretationVersion::RawNativeV1 };
        RawSourceMode mode { RawSourceMode::Canonical };

        friend bool operator==(SourceInterpretation lhs, SourceInterpretation rhs) noexcept
        {
            return lhs.version == rhs.version && lhs.mode == rhs.mode;
        }

        friend bool operator!=(SourceInterpretation lhs, SourceInterpretation rhs) noexcept
        {
            return !(lhs == rhs);
        }
    };

} // namespace darkroom
