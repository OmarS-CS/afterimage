#include "asset_metadata_discovery.hpp"
#include "library_session.hpp"
#include "metadata_reader.hpp"
#include "move_source_cleanup.hpp"
#include "xmp_sidecar_discovery.hpp"
#include "core/file_hasher.hpp"
#include "core/photo_file_type.hpp"

#ifdef AFTERIMAGE_NATIVE_METADATA
#include "imaging/raw_asset_metadata.hpp"
#endif

namespace afterimage {
    namespace {
        using ObservedSource = std::pair<std::filesystem::path, MoveSourceState>;

        std::optional<ObservedSource> observeSource(const std::filesystem::path& path)
        {
            std::error_code error;
            const auto resolved = std::filesystem::canonical(path, error);
            if (!error) {
                if (const auto state = readMoveSourceState(resolved))
                    return ObservedSource { resolved, *state };
            }
            return { };
        }
    }

    EmbeddedMetadataObservation observeAssetMetadata(LibrarySession& session, const Asset& asset,
        bool retry, const std::function<bool()>& cancelled)
    {
        EmbeddedMetadataObservation observation;
        observation.stillCurrent = [] { return true; };
        const auto interrupted = [&] { return cancelled && cancelled(); };
        const auto kind = classifyPhotoFile(asset.path());
        const bool raw = kind == PhotoFileType::Raw;
#ifndef AFTERIMAGE_NATIVE_METADATA
        if (raw) {
            observation.status = MetadataStatus::Unsupported;
            return observation;
        }
#endif
        if (!raw && kind != PhotoFileType::Jpeg) {
            observation.status = MetadataStatus::Unsupported;
            return observation;
        }
        const auto before = observeSource(asset.path());
        observation.stillCurrent
            = [path = asset.path(), before] { return observeSource(path) == before; };
        if (!before || interrupted())
            return observation;
        const auto& [resolved, stamp] = *before;
        std::vector<char> data;
        std::optional<FileHash> hash;
        const auto container = raw ? MetadataContainer::Raw : MetadataContainer::Jpeg;
        const auto version = raw ? rawMetadataDiscoveryVersion : metadataDiscoveryVersion;
        auto existing = retry ? std::nullopt : session.assetMetadata(asset.id());
        const bool reusable
            = existing && existing->discoveryVersion == version && existing->container == container;
        auto bytesToKeep = maxMetadataHeaderBytes;
#ifdef AFTERIMAGE_NATIVE_METADATA
        if (raw) {
            if (stamp.size > imaging::maxRawMetadataBytes)
                return observation;
            bytesToKeep = static_cast<std::size_t>(stamp.size);
        }
#endif
        try {
            if (raw && !reusable)
                data.reserve(bytesToKeep);
            hash = Sha256FileHasher { }.hashFileWithPrefix(
                resolved, raw && reusable ? 0 : bytesToKeep, data, cancelled);
            if (!hash || interrupted() || !observation.stillCurrent())
                return observation;
            if (reusable && existing->contentHash == *hash) {
                observation.status = existing->metadata.status;
                observation.snapshot = std::move(existing);
                observation.reused = true;
                return observation;
            }
            if (raw && reusable) {
                data.reserve(bytesToKeep);
                const auto withBytes = Sha256FileHasher { }.hashFileWithPrefix(
                    resolved, bytesToKeep, data, cancelled);
                if (withBytes != hash) {
                    if (withBytes)
                        observation.stillCurrent = [] { return false; };
                    return observation;
                }
            }
        }
        catch (const std::runtime_error&) {
            return observation;
        }
        catch (const std::bad_alloc&) {
            return observation;
        }
        if (interrupted() || !observation.stillCurrent())
            return observation;
        observation.parsed = true;
        DiscoveredMetadata result;
        if (!raw)
            result = jpegMetadataReader()->read(data.data(), data.size());
#ifdef AFTERIMAGE_NATIVE_METADATA
        else
            result = imaging::readRawAssetMetadata(data.data(), data.size());
#endif
        observation.status = result.status;
        if (result.status == MetadataStatus::Unavailable || interrupted()
            || !observation.stillCurrent())
            return observation;
        if (result.status == MetadataStatus::Unsupported)
            result.status = MetadataStatus::Malformed;
        observation.snapshot
            = AssetMetadataSnapshot { asset.id(), *hash, version, std::move(result), container };
        return observation;
    }

    DiscoveredMetadata discoverAssetMetadata(const std::filesystem::path& catalog,
        const Asset& asset, bool retry, const std::function<bool()>& cancelled)
    {
        auto session = LibrarySession::open(catalog, false);
        auto observation = observeAssetMetadata(*session, asset, retry, cancelled);
        const bool current = observation.stillCurrent();
        if (cancelled && cancelled())
            return { MetadataStatus::Unavailable, { } };
        if (current && observation.snapshot) {
            if (observation.reused)
                session->setAssetMetadataUnavailable(asset, false);
            else
                session->saveAssetMetadata(asset, *observation.snapshot);
            return std::move(observation.snapshot->metadata);
        }
        if (current && observation.status == MetadataStatus::Unsupported)
            return { MetadataStatus::Unsupported, { } };
        session->setAssetMetadataUnavailable(asset, true);
        return { MetadataStatus::Unavailable, { } };
    }

    DiscoveredMetadata readResolvedCaptureMetadata(LibrarySession& session, const PhotoId& id)
    {
        DiscoveredMetadata details;
        for (auto& field : session.resolvedCaptureMetadata(id))
            details.values.push_back(std::move(field.selected.value));
        auto lens = session.resolvedLensMetadata(id);
        if (lens.raw)
            details.lens = std::move(lens.raw->metadata.lens);
        for (auto& field : lens.fields)
            details.values.push_back(std::move(field.selected.value));
        if (!details.values.empty())
            details.status = MetadataStatus::Ready;
        return details;
    }

    DiscoveredMetadata resolveAssetDetails(
        LibrarySession& session, const Asset& asset, bool resolvePhoto, DiscoveredMetadata embedded)
    {
        if (resolvePhoto) {
            auto details = readResolvedCaptureMetadata(session, asset.photoId());
            if (const auto jpeg = session.metadataJpeg(asset.photoId(), true)) {
                if (auto representative = session.assetMetadata(*jpeg)) {
                    for (auto& value : representative->metadata.values) {
                        if (isSidecarDescriptiveField(value.field))
                            details.values.push_back(std::move(value));
                    }
                }
            }
            details.captureSettingsMalformed = embedded.captureSettingsMalformed;
            if (!details.values.empty())
                details.status = MetadataStatus::Ready;
            else
                details.status = embedded.status;
            embedded = std::move(details);
        }
        if (const auto snapshot = session.sidecarMetadata(asset))
            applyXmpSidecar(embedded, *snapshot);
        if (!embedded.values.empty() && embedded.status == MetadataStatus::Absent)
            embedded.status = MetadataStatus::Ready;
        return embedded;
    }
}
