#pragma once

#include "core/file_hash.hpp"
#include "linear_rgb.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace afterimage::imaging {

    using IccBytes = std::vector<std::uint8_t>;
    inline constexpr std::size_t maxIccBytes = 32 * 1024 * 1024;
    inline constexpr std::string_view qualifiedCmm = "LittleCMS 2.19";

    enum class InputProfileStatus { EmbeddedProfile, AssumedSRGB, InvalidProfileFallbackSRGB };
    enum class MonitorProfileStatus { AssociatedProfile, MissingFallbackSRGB, InvalidFallbackSRGB };
    enum class RenderingIntent { MediaRelativeColorimetric };
    enum class DisplayTransformVersion { IccV1 = 1 };
    enum class OutputTransformVersion { LegacySrgb = 1, IccV1 = 2 };

    struct ProfileInput final {
        bool present { false };
        IccBytes bytes;
    };

    struct InputProfileIdentity final {
        InputProfileStatus status;
        FileHash fingerprint;

        friend bool operator==(const InputProfileIdentity& lhs, const InputProfileIdentity& rhs)
        {
            return lhs.status == rhs.status && lhs.fingerprint == rhs.fingerprint;
        }
    };

    struct OutputColorConfiguration final {
        OutputTransformVersion version;
        FileHash destination;
        RenderingIntent intent;
        bool blackPointCompensation;
        bool embedDestination;
        std::string_view engine;
    };

    class IccTransform final {
    public:
        IccTransform(IccTransform&&) noexcept;
        IccTransform& operator=(IccTransform&&) noexcept;
        ~IccTransform();

        [[nodiscard]] static std::optional<IccTransform> create(
            const IccBytes& input, const IccBytes& output, bool blackPointCompensation);
        // Transforms a private float scanline. A caller discards the destination when false.
        [[nodiscard]] bool apply(LinearRgb* row, std::size_t count) const;

    private:
        struct Impl;
        explicit IccTransform(std::unique_ptr<Impl> impl);
        std::unique_ptr<Impl> impl_;
    };

    struct SourceColorConversion final {
        InputProfileIdentity identity;
        IccTransform transform;
    };

    struct MonitorColorConversion final {
        DisplayTransformVersion version { DisplayTransformVersion::IccV1 };
        MonitorProfileStatus status;
        FileHash destination;
        std::string name;
        IccTransform transform;
    };

    [[nodiscard]] const IccBytes& canonicalSrgbProfile();
    [[nodiscard]] const IccBytes& workingRommProfile();
    [[nodiscard]] const FileHash& canonicalSrgbFingerprint();
    [[nodiscard]] const FileHash& workingRommFingerprint();
    [[nodiscard]] SourceColorConversion sourceColorConversion(const ProfileInput& embedded);
    [[nodiscard]] MonitorColorConversion monitorColorConversion(const ProfileInput& associated);
    [[nodiscard]] OutputColorConfiguration jpegOutputColor(OutputTransformVersion version);

} // namespace afterimage::imaging
