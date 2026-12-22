#pragma once

#include "asset_metadata.hpp"

#include <functional>

namespace afterimage {
    struct XmpAssociation final {
        SidecarStatus status { SidecarStatus::Missing };
        std::filesystem::path path { };
        bool extensionQualified { false };
        std::vector<std::filesystem::path> candidates { };
        std::vector<std::filesystem::path> rawOwners { };

        friend bool operator==(const XmpAssociation& a, const XmpAssociation& b)
        {
            return a.status == b.status && a.path == b.path
                && a.extensionQualified == b.extensionQualified && a.candidates == b.candidates
                && a.rawOwners == b.rawOwners;
        }
    };

    [[nodiscard]] XmpAssociation inspectXmpAssociation(const std::filesystem::path& image,
        const std::filesystem::path& previous = { }, const std::function<bool()>& cancelled = { });
}
