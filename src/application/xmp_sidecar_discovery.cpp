#include "xmp_sidecar_discovery.hpp"
#include "core/file_hasher.hpp"
#include "core/metadata_filter.hpp"
#include "core/photo_file_type.hpp"
#include "core/xmp_association.hpp"
#include "library_session.hpp"
#include "metadata_reader.hpp"
#include "move_source_cleanup.hpp"

#include <algorithm>
#include <fstream>
#include <set>

namespace afterimage {
    namespace {
        namespace fs = std::filesystem;

        std::optional<MoveSourceState> sidecarFileState(const fs::path& path)
        {
            std::error_code error;
            const auto state = fs::symlink_status(path, error);
            if (error || !fs::is_regular_file(state))
                return { };
            return readMoveSourceState(path);
        }
    }

    SidecarMetadataObservation observeXmpSidecar(LibrarySession& session, const Asset& asset,
        bool retry, const std::function<bool()>& cancelled)
    {
        SidecarMetadataObservation observation;
        observation.stillCurrent = [] { return true; };
        const auto type = classifyPhotoFile(asset.path());
        if (type != PhotoFileType::Raw && type != PhotoFileType::Jpeg)
            return observation;
        const auto interrupted = [&] { return cancelled && cancelled(); };
        const auto previous = session.sidecarMetadata(asset);
        const auto previousPath = previous ? previous->path : fs::path { };
        const auto association = inspectXmpAssociation(asset.path(), previousPath, cancelled);
        observation.path = association.path;
        observation.status = association.status;
        const auto before = association.status == SidecarStatus::Ready
            ? sidecarFileState(association.path)
            : std::nullopt;
        observation.stillCurrent
            = [image = asset.path(), previousPath, association, before, cancelled] {
                  return inspectXmpAssociation(image, previousPath, cancelled) == association
                      && (association.status != SidecarStatus::Ready
                          || sidecarFileState(association.path) == before);
              };
        const auto stage = [&](SidecarMetadata data, std::optional<FileHash> digest = { }) {
            observation.status = data.status;
            if (retry || !previous || previous->path != association.path
                || previous->contentHash != digest
                || previous->discoveryVersion != sidecarDiscoveryVersion
                || previous->metadata.status != data.status || observation.parsed) {
                observation.replacement = SidecarSnapshot { association.path, std::move(digest),
                    sidecarDiscoveryVersion, std::move(data) };
            }
        };
        if (interrupted())
            return observation;
        if (association.status != SidecarStatus::Ready) {
            if (previous || association.status == SidecarStatus::Ambiguous)
                stage({ association.status, { } });
            return observation;
        }
        if (!before) {
            stage({ SidecarStatus::Unavailable, { } });
            return observation;
        }
        if (before->size > maxMetadataHeaderBytes) {
            stage({ SidecarStatus::Malformed, { } });
            return observation;
        }
        std::string bytes(static_cast<std::size_t>(before->size), '\0');
        std::ifstream input(association.path, std::ios::binary);
        if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))
            || input.peek() != std::char_traits<char>::eof() || input.bad()) {
            stage({ SidecarStatus::Unavailable, { } });
            return observation;
        }
        const auto digest = hashBytes(bytes.data(), bytes.size());
        if (interrupted() || !observation.stillCurrent())
            return observation;
        if (!retry && previous && previous->path == association.path
            && previous->contentHash == digest
            && previous->discoveryVersion == sidecarDiscoveryVersion
            && (previous->metadata.status == SidecarStatus::Ready
                || previous->metadata.status == SidecarStatus::Malformed)) {
            observation.status = previous->metadata.status;
            observation.reused = true;
            return observation;
        }
        observation.parsed = true;
        stage(readXmpSidecar(bytes), digest);
        return observation;
    }

    void discoverXmpSidecar(LibrarySession& session, const Asset& asset, bool retry,
        const std::function<bool()>& cancelled)
    {
        const auto observation = observeXmpSidecar(session, asset, retry, cancelled);
        const bool current = observation.stillCurrent();
        if (cancelled && cancelled())
            return;
        if (!current) {
            if (!observation.path.empty())
                session.saveSidecarMetadata(asset,
                    { observation.path, { }, sidecarDiscoveryVersion,
                        { SidecarStatus::Unavailable, { } } });
        }
        else if (observation.replacement) {
            session.saveSidecarMetadata(asset, *observation.replacement);
        }
    }

    void applyXmpSidecar(DiscoveredMetadata& embedded, const SidecarSnapshot& snapshot)
    {
        if (snapshot.discoveryVersion != sidecarDiscoveryVersion)
            return;
        embedded.sidecarStatus = snapshot.metadata.status;
        if (snapshot.metadata.status != SidecarStatus::Ready)
            return;
        const auto fieldValues = [](const auto& values, MetadataField field) {
            std::set<std::string> found;
            for (const auto& value : values) {
                if (value.field != field || value.value.empty())
                    continue;
                found.insert(field == MetadataField::Keyword
                        ? metadataTextKeyV1(value.value).value_or(value.value)
                        : value.value);
            }
            return found;
        };
        for (int index = static_cast<int>(MetadataField::Title);
            index <= static_cast<int>(MetadataField::Keyword); ++index) {
            const auto field = static_cast<MetadataField>(index);
            const auto selected = [&](const auto& value) { return value.field == field; };
            if (std::none_of(
                    snapshot.metadata.values.begin(), snapshot.metadata.values.end(), selected))
                continue;
            const auto old = fieldValues(embedded.values, field);
            const bool conflict
                = !old.empty() && old != fieldValues(snapshot.metadata.values, field);
            for (const auto& item : embedded.values) {
                if (selected(item))
                    embedded.sidecarEmbeddedCandidates.push_back(item);
            }
            embedded.values.erase(
                std::remove_if(embedded.values.begin(), embedded.values.end(), selected),
                embedded.values.end());
            for (auto value : snapshot.metadata.values) {
                if (!selected(value))
                    continue;
                value.conflict = conflict;
                embedded.values.push_back(std::move(value));
            }
        }
    }
}
