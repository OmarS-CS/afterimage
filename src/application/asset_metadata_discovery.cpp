#include "asset_metadata_discovery.hpp"
#include "library_session.hpp"
#include "metadata_reader.hpp"
#include "move_source_cleanup.hpp"
#include "xmp_sidecar_discovery.hpp"
#include "core/file_hasher.hpp"
#include "core/photo_file_type.hpp"

#ifdef DARKROOM_NATIVE_METADATA
#include "imaging/raw_asset_metadata.hpp"
#endif

namespace darkroom {
    DiscoveredMetadata discoverAssetMetadata(const std::filesystem::path& catalog,
        const Asset& asset, bool retry, const std::function<bool()>& cancelled)
    {
        const auto interrupted = [&] { return cancelled && cancelled(); };
        const auto kind = classifyPhotoFile(asset.path());
        const bool raw = kind == PhotoFileType::Raw;
#ifndef DARKROOM_NATIVE_METADATA
        if (raw)
            return { MetadataStatus::Unsupported, { } };
#endif
        if (!raw && kind != PhotoFileType::Jpeg) {
            return { MetadataStatus::Unsupported, { } };
        }
        const auto unavailable = [&] {
            if (!interrupted())
                LibrarySession::open(catalog, false)->setAssetMetadataUnavailable(asset, true);
            return DiscoveredMetadata { MetadataStatus::Unavailable, { } };
        };
        std::error_code error;
        const auto resolved = std::filesystem::canonical(asset.path(), error);
        const auto before
            = error ? std::optional<MoveSourceState> { } : readMoveSourceState(resolved);
        if (!before || interrupted())
            return unavailable();
        std::vector<char> data;
        std::optional<FileHash> hash;
        const auto stable = [&] {
            if (interrupted())
                return false;
            const auto current = std::filesystem::canonical(asset.path(), error);
            return !error && current == resolved && readMoveSourceState(resolved) == before;
        };
        auto session = LibrarySession::open(catalog, false);
        const auto container = raw ? MetadataContainer::Raw : MetadataContainer::Jpeg;
        const auto version = raw ? rawMetadataDiscoveryVersion : metadataDiscoveryVersion;
        const auto existing = retry ? std::nullopt : session->assetMetadata(asset.id());
        const bool reusable
            = existing && existing->discoveryVersion == version && existing->container == container;
        auto bytesToKeep = maxMetadataHeaderBytes;
#ifdef DARKROOM_NATIVE_METADATA
        if (raw) {
            if (before->size > imaging::maxRawMetadataBytes)
                return unavailable();
            bytesToKeep = static_cast<std::size_t>(before->size);
        }
#endif
        try {
            if (raw && !reusable)
                data.reserve(bytesToKeep);
            hash = Sha256FileHasher { }.hashFileWithPrefix(
                resolved, raw && reusable ? 0 : bytesToKeep, data, cancelled);
            if (!hash || !stable())
                return unavailable();
            if (reusable && existing->contentHash == *hash) {
                session->setAssetMetadataUnavailable(asset, false);
                return existing->metadata;
            }
            if (raw && reusable) {
                data.reserve(bytesToKeep);
                hash = Sha256FileHasher { }.hashFileWithPrefix(
                    resolved, bytesToKeep, data, cancelled);
                if (!hash || !stable())
                    return unavailable();
            }
        }
        catch (const std::runtime_error&) {
            return unavailable();
        }
        catch (const std::bad_alloc&) {
            return unavailable();
        }
        DiscoveredMetadata result;
        if (!raw)
            result = jpegMetadataReader()->read(data.data(), data.size());
#ifdef DARKROOM_NATIVE_METADATA
        else
            result = imaging::readRawAssetMetadata(data.data(), data.size());
#endif
        if (result.status == MetadataStatus::Unavailable)
            return unavailable();
        if (!stable())
            return unavailable();
        if (result.status == MetadataStatus::Unsupported)
            result.status = MetadataStatus::Malformed;
        session->saveAssetMetadata(asset, { asset.id(), *hash, version, result, container });
        return result;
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
