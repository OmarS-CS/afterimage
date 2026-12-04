#include "xmp_sidecar_discovery.hpp"
#include "core/file_hasher.hpp"
#include "core/metadata_filter.hpp"
#include "core/photo_file_type.hpp"
#include "library_session.hpp"
#include "metadata_reader.hpp"
#include "move_source_cleanup.hpp"

#include <algorithm>
#include <fstream>
#include <set>

namespace darkroom {
    namespace {
        namespace fs = std::filesystem;

        struct Association {
            SidecarStatus status;
            fs::path path;
        };

        bool xmpExtension(const fs::path& path)
        {
            const auto extension = path.extension().native();
            return extension.size() == 4 && extension[0] == '.'
                && (extension[1] == 'x' || extension[1] == 'X')
                && (extension[2] == 'm' || extension[2] == 'M')
                && (extension[3] == 'p' || extension[3] == 'P');
        }

        Association associate(const fs::path& image, bool raw,
            const std::optional<SidecarSnapshot>& previous, const std::function<bool()>& cancelled)
        {
            std::error_code error;
            const auto parent = fs::canonical(
                image.has_parent_path() ? image.parent_path() : fs::path("."), error);
            auto expected = image;
            expected += ".xmp";
            if (error)
                return { SidecarStatus::Unavailable, expected };
            expected = parent / expected.filename();
            fs::path exact, stem;
            unsigned exactCount = 0, stemCount = 0, rawCount = 0;
            bool currentRaw = false, stemQualifiedElsewhere = false;
            for (fs::directory_iterator it(parent, error), end; !error && it != end;
                it.increment(error)) {
                if (cancelled && cancelled())
                    return { SidecarStatus::Unavailable, expected };
                const auto& path = it->path();
                const bool exactName = path.stem() == image.filename();
                const bool stemName = raw && path.stem() == image.stem();
                if ((exactName || stemName) && xmpExtension(path)) {
                    if (exactName) {
                        exact = path;
                        ++exactCount;
                    }
                    else {
                        stem = path;
                        ++stemCount;
                    }
                    continue;
                }
                if (!raw || (!stemName && path.filename() != image.stem()))
                    continue;
                const auto type = classifyPhotoFile(path);
                if (type != PhotoFileType::Raw && type != PhotoFileType::Jpeg)
                    continue;
                const auto state = it->symlink_status(error);
                if (error)
                    break;
                if (!fs::is_regular_file(state))
                    continue;
                if (path.filename() == image.stem())
                    stemQualifiedElsewhere = true;
                if (stemName && type == PhotoFileType::Raw) {
                    ++rawCount;
                    currentRaw |= path.filename() == image.filename();
                }
            }
            if (error)
                return { SidecarStatus::Unavailable, expected };
            if (exactCount > 1 || (exactCount == 0 && stemCount > 1))
                return { SidecarStatus::Ambiguous, expected };
            if (exactCount == 1)
                return { SidecarStatus::Ready, exact };
            if (stemCount == 1 && !stemQualifiedElsewhere) {
                if (rawCount > 1 || (rawCount == 1 && !currentRaw))
                    return { SidecarStatus::Ambiguous, expected };
                if (currentRaw || (previous && previous->path == stem))
                    return { SidecarStatus::Ready, stem };
            }
            return { SidecarStatus::Missing, previous ? previous->path : expected };
        }

        std::optional<MoveSourceState> sidecarFileState(const fs::path& path)
        {
            std::error_code error;
            const auto state = fs::symlink_status(path, error);
            if (error || !fs::is_regular_file(state))
                return { };
            return readMoveSourceState(path);
        }
    }

    void discoverXmpSidecar(LibrarySession& session, const Asset& asset, bool retry,
        const std::function<bool()>& cancelled)
    {
        const auto type = classifyPhotoFile(asset.path());
        if (type != PhotoFileType::Raw && type != PhotoFileType::Jpeg)
            return;
        const auto interrupted = [&] { return cancelled && cancelled(); };
        const auto previous = session.sidecarMetadata(asset);
        const bool raw = type == PhotoFileType::Raw;
        const auto association = associate(asset.path(), raw, previous, cancelled);
        const auto save = [&](SidecarMetadata data, std::optional<FileHash> digest = { }) {
            if (!interrupted())
                session.saveSidecarMetadata(asset,
                    { association.path, std::move(digest), sidecarDiscoveryVersion,
                        std::move(data) });
        };
        if (association.status != SidecarStatus::Ready) {
            if (previous || association.status == SidecarStatus::Ambiguous)
                save({ association.status, { } });
            return;
        }
        const auto before = sidecarFileState(association.path);
        if (!before) {
            save({ SidecarStatus::Unavailable, { } });
            return;
        }
        if (before->size > maxMetadataHeaderBytes) {
            save({ SidecarStatus::Malformed, { } });
            return;
        }
        std::string bytes(static_cast<std::size_t>(before->size), '\0');
        std::ifstream input(association.path, std::ios::binary);
        if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))
            || input.peek() != std::char_traits<char>::eof() || input.bad()) {
            save({ SidecarStatus::Unavailable, { } });
            return;
        }
        const auto digest = hashBytes(bytes.data(), bytes.size());
        const auto stable = [&] {
            if (interrupted() || !(sidecarFileState(association.path) == before))
                return false;
            const auto current = associate(asset.path(), raw, previous, cancelled);
            return current.status == SidecarStatus::Ready && current.path == association.path;
        };
        if (!stable()) {
            save({ SidecarStatus::Unavailable, { } });
            return;
        }
        if (!retry && previous && previous->path == association.path
            && previous->contentHash == digest
            && previous->discoveryVersion == sidecarDiscoveryVersion
            && (previous->metadata.status == SidecarStatus::Ready
                || previous->metadata.status == SidecarStatus::Malformed))
            return;
        auto parsed = readXmpSidecar(bytes);
        if (stable())
            save(std::move(parsed), digest);
        else
            save({ SidecarStatus::Unavailable, { } });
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
