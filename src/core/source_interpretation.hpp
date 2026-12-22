#pragma once

namespace afterimage {

    enum class SourceInterpretationVersion { LegacyEightBit = 1, LegacyLinearRgb = 2, RawNativeV1 = 3 };
    enum class RawSourceMode { Canonical = 0, Companion = 1, Embedded = 2 };
    enum class EncodedColorVersion { Legacy = 0, IccV1 = 1 };

    struct SourceInterpretation final {
        SourceInterpretationVersion version { SourceInterpretationVersion::RawNativeV1 };
        RawSourceMode mode { RawSourceMode::Canonical };
        EncodedColorVersion encodedColor { EncodedColorVersion::IccV1 };

        [[nodiscard]] bool managesEncodedRgb() const noexcept
        {
            return version == SourceInterpretationVersion::RawNativeV1
                && encodedColor == EncodedColorVersion::IccV1;
        }

        friend bool operator==(SourceInterpretation lhs, SourceInterpretation rhs) noexcept
        {
            return lhs.version == rhs.version && lhs.mode == rhs.mode
                && lhs.encodedColor == rhs.encodedColor;
        }

        friend bool operator!=(SourceInterpretation lhs, SourceInterpretation rhs) noexcept
        {
            return !(lhs == rhs);
        }
    };

} // namespace afterimage
