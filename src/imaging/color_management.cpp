#include "color_management.hpp"
#include "core/file_hasher.hpp"

#include <lcms2.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace afterimage::imaging {
    namespace {
        static_assert(LCMS_VERSION == 2190,
            "Qualify a new color-transform version before updating LittleCMS");
        static_assert(
            std::is_standard_layout<LinearRgb>::value && sizeof(LinearRgb) == 3 * sizeof(float),
            "LittleCMS uses packed RGB float triples");

        struct DeleteContext {
            void operator()(cmsContext context) const { cmsDeleteContext(context); }
        };
        struct CloseProfile {
            void operator()(void* profile) const { cmsCloseProfile(profile); }
        };
        struct DeleteTransform {
            void operator()(void* transform) const { cmsDeleteTransform(transform); }
        };
        struct FreeCurve {
            void operator()(cmsToneCurve* curve) const { cmsFreeToneCurve(curve); }
        };

        using Context = std::unique_ptr<std::remove_pointer_t<cmsContext>, DeleteContext>;
        using Profile = std::unique_ptr<void, CloseProfile>;
        using Transform = std::unique_ptr<void, DeleteTransform>;

        std::uint32_t be32(const std::uint8_t* bytes)
        {
            return (std::uint32_t { bytes[0] } << 24) | (std::uint32_t { bytes[1] } << 16)
                | (std::uint32_t { bytes[2] } << 8) | bytes[3];
        }

        Profile openRgbProfile(cmsContext context, const IccBytes& bytes)
        {
            if (bytes.size() < 132 || bytes.size() > maxIccBytes) {
                return { };
            }
            const auto length = be32(bytes.data());
            const auto tags = be32(bytes.data() + 128);
            if (length < 132 || length > bytes.size() || tags > (length - 132) / 12 || tags > 4096
                || (bytes[8] != 2 && bytes[8] != 4)) {
                return { };
            }
            const auto tagEnd = 132 + tags * 12;
            for (std::uint32_t pos = 132; pos < tagEnd; pos += 12) {
                const auto start = be32(bytes.data() + pos + 4);
                const auto size = be32(bytes.data() + pos + 8);
                if (start < tagEnd || start > length || size > length - start) {
                    return { };
                }
            }
            Profile result { cmsOpenProfileFromMemTHR(context, bytes.data(), length) };
            if (!result || cmsGetColorSpace(result.get()) != cmsSigRgbData) {
                return { };
            }
            const auto type = cmsGetDeviceClass(result.get());
            const auto pcs = cmsGetPCS(result.get());
            if ((type != cmsSigInputClass && type != cmsSigDisplayClass && type != cmsSigOutputClass
                    && type != cmsSigColorSpaceClass)
                || (pcs != cmsSigXYZData && pcs != cmsSigLabData)) {
                return { };
            }
            return result;
        }

        bool finiteRgb(LinearRgb p)
        {
            return std::isfinite(p.red) && std::isfinite(p.green) && std::isfinite(p.blue);
        }

        IccBytes makeWorkingProfile()
        {
            Context context { cmsCreateContext(nullptr, nullptr) };
            if (!context) {
                throw std::runtime_error("Could not initialize LittleCMS.");
            }
            const cmsCIExyY white { .3457, .3585, 1 };
            const cmsCIExyYTRIPLE primaries { { .7347, .2653, 1 }, { .1596, .8404, 1 },
                { .0366, .0001, 1 } };
            const std::unique_ptr<cmsToneCurve, FreeCurve> linear { cmsBuildGamma(
                context.get(), 1) };
            if (!linear) {
                throw std::runtime_error("Could not build the linear working curve.");
            }
            cmsToneCurve* curves[] = { linear.get(), linear.get(), linear.get() };
            Profile profile { cmsCreateRGBProfileTHR(context.get(), &white, &primaries, curves) };
            if (!profile) {
                throw std::runtime_error("Could not build the linear ROMM profile.");
            }
            cmsSetProfileVersion(profile.get(), 4.3);
            cmsSetHeaderRenderingIntent(profile.get(), INTENT_RELATIVE_COLORIMETRIC);
            cmsUInt32Number size = 0;
            if (!cmsSaveProfileToMem(profile.get(), nullptr, &size) || size < 132
                || size > maxIccBytes) {
                throw std::runtime_error("Could not measure the linear ROMM profile.");
            }
            IccBytes bytes(size);
            if (!cmsSaveProfileToMem(profile.get(), bytes.data(), &size) || size != bytes.size()) {
                throw std::runtime_error("Could not serialize the linear ROMM profile.");
            }
            // Use a fixed v1 epoch and a platform-neutral ICC header.
            constexpr std::uint8_t epoch[] { 0x07, 0xea, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0 };
            std::copy(std::begin(epoch), std::end(epoch), bytes.begin() + 24);
            std::fill_n(bytes.begin() + 40, 4, std::uint8_t { 0 });
            return bytes;
        }
    } // namespace

    struct IccTransform::Impl final {
        Context context;
        Transform transform;
    };

    IccTransform::IccTransform(std::unique_ptr<Impl> impl) : impl_ { std::move(impl) } { }
    IccTransform::IccTransform(IccTransform&&) noexcept = default;
    IccTransform& IccTransform::operator=(IccTransform&&) noexcept = default;
    IccTransform::~IccTransform() = default;

    std::optional<IccTransform> IccTransform::create(
        const IccBytes& input, const IccBytes& output, bool blackPointCompensation)
    {
        if (cmsGetEncodedCMMversion() != LCMS_VERSION) {
            return { };
        }
        auto impl = std::make_unique<Impl>();
        impl->context.reset(cmsCreateContext(nullptr, nullptr));
        if (!impl->context) {
            return { };
        }
        const auto context = impl->context.get();
        const auto source = openRgbProfile(context, input);
        const auto destination = openRgbProfile(context, output);
        if (!source || !destination
            || !cmsIsIntentSupported(source.get(), INTENT_RELATIVE_COLORIMETRIC, LCMS_USED_AS_INPUT)
            || !cmsIsIntentSupported(
                destination.get(), INTENT_RELATIVE_COLORIMETRIC, LCMS_USED_AS_OUTPUT)) {
            return { };
        }
        const auto flags = cmsFLAGS_NOOPTIMIZE | cmsFLAGS_NOCACHE
            | (blackPointCompensation ? cmsFLAGS_BLACKPOINTCOMPENSATION : 0u);
        impl->transform.reset(cmsCreateTransformTHR(context, source.get(), TYPE_RGB_FLT,
            destination.get(), TYPE_RGB_FLT, INTENT_RELATIVE_COLORIMETRIC, flags));
        if (!impl->transform) {
            return { };
        }
        IccTransform result { std::move(impl) };
        std::array<LinearRgb, 9> probes { LinearRgb { 0, 0, 0 }, { .01f, .01f, .01f },
            { .5f, .5f, .5f }, { .99f, .99f, .99f }, { 1, 1, 1 }, { 1, 0, 0 }, { 0, 1, 0 },
            { 0, 0, 1 }, { .8f, .2f, .6f } };
        if (!result.apply(probes.data(), probes.size())) {
            return { };
        }
        return result;
    }

    bool IccTransform::apply(LinearRgb* row, std::size_t count) const
    {
        if (!count) {
            return true;
        }
        if (!impl_ || !row || count > std::numeric_limits<cmsUInt32Number>::max()
            || !std::all_of(row, row + count, finiteRgb)) {
            return false;
        }
        cmsDoTransform(impl_->transform.get(), row, row, static_cast<cmsUInt32Number>(count));
        return std::all_of(row, row + count, finiteRgb);
    }

    const IccBytes& canonicalSrgbProfile()
    {
        static const IccBytes bytes {
#include "embedded_srgb.inc"
        };
        return bytes;
    }

    const IccBytes& workingRommProfile()
    {
        static const auto bytes = makeWorkingProfile();
        return bytes;
    }

    const FileHash& canonicalSrgbFingerprint()
    {
        const auto& bytes = canonicalSrgbProfile();
        static const auto hash = hashBytes(bytes.data(), bytes.size());
        return hash;
    }

    const FileHash& workingRommFingerprint()
    {
        const auto& bytes = workingRommProfile();
        static const auto hash = hashBytes(bytes.data(), bytes.size());
        return hash;
    }

    SourceColorConversion sourceColorConversion(const ProfileInput& embedded)
    {
        if (embedded.present) {
            if (auto transform
                = IccTransform::create(embedded.bytes, workingRommProfile(), false)) {
                return { { InputProfileStatus::EmbeddedProfile,
                             hashBytes(embedded.bytes.data(), embedded.bytes.size()) },
                    std::move(*transform) };
            }
        }
        auto transform = IccTransform::create(canonicalSrgbProfile(), workingRommProfile(), false);
        if (!transform) {
            throw std::runtime_error("The pinned sRGB-to-ROMM transform could not be created.");
        }
        return { { embedded.present ? InputProfileStatus::InvalidProfileFallbackSRGB
                                    : InputProfileStatus::AssumedSRGB,
                     canonicalSrgbFingerprint() },
            std::move(*transform) };
    }

    MonitorColorConversion monitorColorConversion(const ProfileInput& associated)
    {
        if (associated.present) {
            if (auto transform
                = IccTransform::create(workingRommProfile(), associated.bytes, true)) {
                Context context { cmsCreateContext(nullptr, nullptr) };
                const auto profile = openRgbProfile(context.get(), associated.bytes);
                std::array<char, 512> name { };
                if (profile) {
                    cmsGetProfileInfoASCII(profile.get(), cmsInfoDescription, "en", "US",
                        name.data(), static_cast<cmsUInt32Number>(name.size()));
                    name.back() = '\0';
                }
                return { DisplayTransformVersion::IccV1, MonitorProfileStatus::AssociatedProfile,
                    hashBytes(associated.bytes.data(), associated.bytes.size()), name.data(),
                    std::move(*transform) };
            }
        }
        auto transform = IccTransform::create(workingRommProfile(), canonicalSrgbProfile(), true);
        if (!transform) {
            throw std::runtime_error("The pinned ROMM-to-sRGB transform could not be created.");
        }
        return { DisplayTransformVersion::IccV1,
            associated.present ? MonitorProfileStatus::InvalidFallbackSRGB
                               : MonitorProfileStatus::MissingFallbackSRGB,
            canonicalSrgbFingerprint(), "sRGB", std::move(*transform) };
    }

    OutputColorConfiguration jpegOutputColor(OutputTransformVersion version)
    {
        const bool managed = version == OutputTransformVersion::IccV1;
        return { version, canonicalSrgbFingerprint(), RenderingIntent::MediaRelativeColorimetric,
            managed, true,
            managed ? qualifiedCmm : std::string_view { "Afterimage sRGB compatibility" } };
    }
} // namespace afterimage::imaging
