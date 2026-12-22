#pragma once

#include "core/strong_id.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

namespace afterimage {
    class LibrarySession;

    enum class MetadataDiscoveryIssue {
        PhotoMissing,
        UnsupportedAsset,
        SourceUnavailable,
        EmbeddedMalformed,
        SidecarUnavailable,
        SidecarMalformed,
        SidecarAmbiguous,
        RevisionChanged
    };

    struct MetadataBatchDiagnostic final {
        PhotoId photo;
        MetadataDiscoveryIssue issue;
        std::filesystem::path path;
    };

    struct MetadataBatchResult final {
        std::size_t selected { };
        std::size_t current { };
        std::size_t refreshed { };
        std::size_t partial { };
        std::size_t failed { };
        std::size_t snapshotsReused { };
        std::size_t jpegParses { };
        std::size_t rawParses { };
        std::size_t sidecarParses { };
        bool cancelled { };
        std::optional<PhotoId> fatalPhoto;
        std::string fatalError;
        std::vector<MetadataBatchDiagnostic> diagnostics;

        [[nodiscard]] std::size_t processed() const
        {
            return current + refreshed + partial + failed;
        }
        [[nodiscard]] std::size_t remaining() const { return selected - processed(); }
    };

    [[nodiscard]] std::vector<PhotoId> metadataBatchSelection(std::vector<PhotoId> selected);
    [[nodiscard]] MetadataBatchResult discoverSelectedMetadata(LibrarySession& session,
        std::vector<PhotoId> selected, const std::function<bool()>& cancelled = { },
        const std::function<void(std::size_t)>& progress = { });
}
