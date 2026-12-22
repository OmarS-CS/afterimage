#include "metadata_discovery_batch.hpp"
#include "asset_metadata_discovery.hpp"
#include "library_session.hpp"
#include "xmp_sidecar_discovery.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <utility>

namespace afterimage {
    std::vector<PhotoId> metadataBatchSelection(std::vector<PhotoId> selected)
    {
        std::sort(selected.begin(), selected.end(), [](const PhotoId& a, const PhotoId& b) {
            return a.value().bytes() < b.value().bytes();
        });
        selected.erase(std::unique(selected.begin(), selected.end()), selected.end());
        return selected;
    }

    namespace {
        bool discoverPhoto(LibrarySession& session, const PhotoId& photo,
            MetadataBatchResult& result, const std::function<bool()>& cancelled)
        {
            const auto contributors = session.metadataContributors(photo);
            std::vector<MetadataBatchDiagnostic> diagnostics;
            const auto note
                = [&](MetadataDiscoveryIssue issue, const std::filesystem::path& path = { }) {
                      diagnostics.push_back({ photo, issue, path });
                  };
            if (!contributors || !contributors->sidecarOwner()) {
                note(contributors ? MetadataDiscoveryIssue::UnsupportedAsset
                                  : MetadataDiscoveryIssue::PhotoMissing);
                result.diagnostics.insert(
                    result.diagnostics.end(), diagnostics.begin(), diagnostics.end());
                ++result.failed;
                return true;
            }

            bool useful = false;
            bool updated = false;
            std::vector<EmbeddedMetadataUpdate> embedded;
            std::vector<std::function<bool()>> validations;
            for (const auto* asset : std::array { &contributors->raw, &contributors->jpeg }) {
                if (cancelled())
                    return false;
                if (!*asset)
                    continue;
                auto observation = observeAssetMetadata(session, **asset, false, cancelled);
                result.snapshotsReused += observation.reused;
                (asset == &contributors->raw ? result.rawParses : result.jpegParses)
                    += observation.parsed;
                const auto metadata
                    = observation.snapshot ? &observation.snapshot->metadata : nullptr;
                useful |= observation.status <= MetadataStatus::Absent
                    || (metadata && (!metadata->values.empty() || metadata->lens));
                updated |= observation.parsed;
                switch (observation.status) {
                case MetadataStatus::Unavailable:
                    note(MetadataDiscoveryIssue::SourceUnavailable, (*asset)->path());
                    break;
                case MetadataStatus::Unsupported:
                    note(MetadataDiscoveryIssue::UnsupportedAsset, (*asset)->path());
                    break;
                case MetadataStatus::Malformed:
                    note(MetadataDiscoveryIssue::EmbeddedMalformed, (*asset)->path());
                    break;
                default:
                    if (metadata
                        && (metadata->captureSettingsMalformed
                            || (metadata->lens && metadata->lens->malformed)))
                        note(MetadataDiscoveryIssue::EmbeddedMalformed, (*asset)->path());
                    break;
                }
                if (observation.snapshot || observation.status == MetadataStatus::Unavailable) {
                    embedded.push_back(
                        { (*asset)->id(), observation.status == MetadataStatus::Unavailable,
                            observation.reused ? std::nullopt : std::move(observation.snapshot) });
                }
                validations.push_back(std::move(observation.stillCurrent));
            }

            if (cancelled())
                return false;
            auto sidecar
                = observeXmpSidecar(session, *contributors->sidecarOwner(), false, cancelled);
            result.snapshotsReused += sidecar.reused;
            result.sidecarParses += sidecar.parsed;
            updated |= sidecar.replacement.has_value();
            useful |= sidecar.status == SidecarStatus::Ready;
            switch (sidecar.status) {
            case SidecarStatus::Unavailable:
                note(MetadataDiscoveryIssue::SidecarUnavailable, sidecar.path);
                break;
            case SidecarStatus::Malformed:
                note(MetadataDiscoveryIssue::SidecarMalformed, sidecar.path);
                break;
            case SidecarStatus::Ambiguous:
                note(MetadataDiscoveryIssue::SidecarAmbiguous, sidecar.path);
                break;
            default:
                break;
            }
            validations.push_back(std::move(sidecar.stillCurrent));
            bool abandoned = false;
            const auto stillCurrent = [&] {
                if (cancelled()) {
                    abandoned = true;
                    return false;
                }
                const bool stable = std::all_of(validations.begin(), validations.end(),
                    [](const auto& validate) { return validate(); });
                abandoned = cancelled();
                return stable && !abandoned;
            };
            if (!stillCurrent()
                || !session.commitPhotoMetadata(
                    photo, *contributors, embedded, sidecar.replacement, stillCurrent)) {
                if (abandoned || cancelled())
                    return false;
                diagnostics.clear();
                note(MetadataDiscoveryIssue::RevisionChanged);
                useful = false;
            }
            if (!useful)
                ++result.failed;
            else if (!diagnostics.empty())
                ++result.partial;
            else if (updated)
                ++result.refreshed;
            else
                ++result.current;
            result.diagnostics.insert(
                result.diagnostics.end(), diagnostics.begin(), diagnostics.end());
            return true;
        }
    }

    MetadataBatchResult discoverSelectedMetadata(LibrarySession& session,
        std::vector<PhotoId> selected, const std::function<bool()>& cancelled,
        const std::function<void(std::size_t)>& progress)
    {
        selected = metadataBatchSelection(std::move(selected));
        const auto interrupted = [&] { return cancelled && cancelled(); };
        MetadataBatchResult result;
        result.selected = selected.size();
        for (const auto& photo : selected) {
            try {
                if (interrupted() || !discoverPhoto(session, photo, result, interrupted)) {
                    result.cancelled = true;
                    break;
                }
                if (progress)
                    progress(result.processed());
            }
            catch (const std::exception& error) {
                result.fatalPhoto = photo;
                result.fatalError = error.what();
                break;
            }
        }
        return result;
    }
}
