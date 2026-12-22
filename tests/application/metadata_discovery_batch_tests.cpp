#include <gtest/gtest.h>

#include "application/asset_metadata_discovery.hpp"
#include "application/library_session.hpp"
#include "application/metadata_discovery_batch.hpp"
#include "core/file_hasher.hpp"
#include "core/file_inspector.hpp"
#include "persistence/sqlite_catalog_repository.hpp"
#include "metadata_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>

using namespace afterimage;
using namespace afterimage::test;

namespace {
    PhotoId photoId(int number)
    {
        return *PhotoId::parse("00000000-0000-0000-0000-00000000" + std::to_string(1000 + number));
    }

    struct BatchFixture final {
        const std::filesystem::path directory = std::filesystem::temp_directory_path()
            / ("afterimage-batch-metadata-" + Uuid::generate().toString());
        const std::filesystem::path catalog = directory / "catalog.db";

        BatchFixture() { std::filesystem::create_directory(directory); }
        ~BatchFixture()
        {
            std::error_code error;
            std::filesystem::remove_all(directory, error);
        }

        std::filesystem::path write(std::filesystem::path name, std::string_view bytes) const
        {
            const auto path = directory / name;
            std::filesystem::create_directories(path.parent_path());
            std::ofstream file(path, std::ios::binary);
            file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            file.close();
            if (!file)
                throw std::runtime_error("Could not create metadata batch fixture.");
            return path;
        }

        Asset image(const PhotoId& photo, const std::filesystem::path& path,
            AssetRole role = AssetRole::Primary, AssetId id = AssetId::generate()) const
        {
            const Sha256FileHasher hasher;
            return { id, photo, path, role, FileInspector(hasher).inspect(path) };
        }
    };

    std::string jpeg(std::string_view model = "Batch camera")
    {
        return metadataJpeg(metadataXmp("<tiff:Make>Nikon</tiff:Make><tiff:Model>"
            + std::string(model) + "</tiff:Model>"
            "<exif:DateTimeOriginal>2026-01-03T23:30:00-08:00</exif:DateTimeOriginal>"
            "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">Winter sunset</rdf:li></rdf:Alt></dc:title>"
            "<dc:subject><rdf:Bag><rdf:li>coast</rdf:li></rdf:Bag></dc:subject>"));
    }

    std::string sidecar(std::string_view value)
    {
        return xmpPacket("<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">"
            + std::string(value) + "</rdf:li></rdf:Alt></dc:title>"
            "<dc:subject><rdf:Bag><rdf:li>snow</rdf:li></rdf:Bag></dc:subject>");
    }

    std::string value(const DiscoveredMetadata& metadata, MetadataField field)
    {
        for (const auto& entry : metadata.values) {
            if (entry.field == field)
                return entry.value;
        }
        return {};
    }
}

TEST(MetadataDiscoveryBatch, ReusesIndependentSnapshotsAndPublishesAllLibraryViews)
{
    BatchFixture fixture;
    auto session = LibrarySession::create(fixture.catalog);
    SqliteCatalogRepository repo(fixture.catalog);
    const auto id = photoId(1);
    const auto image = fixture.image(id, fixture.write("portrait.jpg", jpeg()));
    const auto packet = fixture.write("portrait.jpg.xmp", sidecar("Snow portrait"));
    const Sha256FileHasher hasher;
    const auto jpegHash = hasher.hashFile(image.path());
    const auto xmpHash = hasher.hashFile(packet);
    repo.addPhotoWithAssets(Photo(id), { image });
    const auto collection = session->createCollection("Winter");
    session->addCollectionPhotos(collection.id, { id });
    CatalogPhotoFilter filter;
    filter.collection = collection.id;
    filter.order = LibraryPhotoOrder::CaptureNewestFirst;
    filter.metadata.cameraModel = "Batch camera";
    filter.metadata.flatKeyword = "snow";
    filter.metadata.descriptive = DescriptiveSearch("snow portrait");
    EXPECT_EQ(session->metadataFilterCounts(filter).unknown, 1);
    const auto first = discoverSelectedMetadata(*session, { id, id });
    ASSERT_TRUE(first.fatalError.empty()) << first.fatalError;
    EXPECT_EQ(first.selected, 1u);
    EXPECT_EQ(first.refreshed, 1u);
    EXPECT_EQ(first.jpegParses, 1u);
    EXPECT_EQ(first.sidecarParses, 1u);
    EXPECT_EQ(first.remaining(), 0u);
    const auto saved = session->assetMetadata(image.id());
    ASSERT_TRUE(saved);
    const auto details = resolveAssetDetails(*session, image, false, saved->metadata);
    EXPECT_EQ(value(details, MetadataField::Title), "Snow portrait");
    EXPECT_EQ(value(details, MetadataField::Keyword), "snow");
    EXPECT_EQ(value(details, MetadataField::CameraModel), "Batch camera");
    EXPECT_EQ(session->metadataFilterCounts(filter).matched, 1);
    const auto page = session->listPhotos(1, {}, filter);
    ASSERT_EQ(page.size(), 1u);
    EXPECT_EQ(page.front().localCaptureKey, "2026-01-03T23:30:00.000000000000000000");
    EXPECT_EQ(hasher.hashFile(image.path()), jpegHash);
    EXPECT_EQ(hasher.hashFile(packet), xmpHash);

    session = LibrarySession::open(fixture.catalog);
    const auto second = discoverSelectedMetadata(*session, { id });
    EXPECT_EQ(second.current, 1u);
    EXPECT_EQ(second.snapshotsReused, 2u);
    EXPECT_EQ(second.jpegParses + second.sidecarParses, 0u);

    fixture.write("portrait.jpg.xmp", sidecar("Fresh title"));
    const auto sidecarOnly = discoverSelectedMetadata(*session, { id });
    EXPECT_EQ(sidecarOnly.jpegParses, 0u);
    EXPECT_EQ(sidecarOnly.sidecarParses, 1u);
    EXPECT_EQ(sidecarOnly.snapshotsReused, 1u);
    EXPECT_EQ(session->metadataFilterCounts(filter).knownNonMatch, 1);
    filter.metadata.descriptive = DescriptiveSearch("fresh title");
    EXPECT_EQ(session->metadataFilterCounts(filter).matched, 1);

    auto old = *session->assetMetadata(image.id());
    ++old.discoveryVersion;
    session->saveAssetMetadata(image, old);
    const auto version = discoverSelectedMetadata(*session, { id });
    EXPECT_EQ(version.jpegParses, 1u);
    EXPECT_EQ(version.sidecarParses, 0u);
    fixture.write("portrait.jpg", jpeg("Changed camera"));
    const auto changed = discoverSelectedMetadata(*session, { id });
    EXPECT_EQ(changed.jpegParses, 1u);
    EXPECT_EQ(changed.sidecarParses, 0u);
    EXPECT_EQ(session->metadataFilterCounts(filter).knownNonMatch, 1);
    filter.metadata.cameraModel = "Changed camera";
    EXPECT_EQ(session->metadataFilterCounts(filter).matched, 1);
}

#ifdef AFTERIMAGE_NATIVE_METADATA
TEST(MetadataDiscoveryBatch, UsesRawPrimaryRepresentativeJpegAndAuthoritativeSidecar)
{
    BatchFixture fixture;
    auto session = LibrarySession::create(fixture.catalog);
    SqliteCatalogRepository repo(fixture.catalog);
    const auto pair = photoId(1);
    const auto lone = photoId(2);
    const auto raw = fixture.image(pair, fixture.write("first.NEF", "verified raw bytes"));
    const auto single = fixture.image(lone, fixture.write("alone.DNG", "verified solo raw bytes"));
    const auto representative = fixture.image(pair, fixture.write("first.JPG", jpeg("Representative")),
        AssetRole::Companion, *AssetId::parse("00000000-0000-0000-0000-000000000001"));
    const auto other = fixture.image(pair, fixture.write("alternate.jpg", jpeg("Other JPEG")),
        AssetRole::Companion, *AssetId::parse("00000000-0000-0000-0000-000000000002"));
    const auto thumbnail = fixture.image(pair, fixture.write("first.THM", "ignored"),
        AssetRole::Companion);
    const auto packet = fixture.write("first.xmp", sidecar("RAW sidecar"));
    fixture.write("first.JPG.xmp", sidecar("Noncontributing JPEG sidecar"));
    fixture.write("alone.xmp", sidecar("Ambiguous packet"));
    fixture.write("alone.NEF", "competing asset on disk");
    repo.addPhotoWithAssets(Photo(pair), { raw, representative, other, thumbnail });
    repo.addPhotoWithAssets(Photo(lone), { single });
    for (const auto& asset : { raw, single }) {
        session->saveAssetMetadata(asset, { asset.id(), asset.fingerprint().contentHash,
            rawMetadataDiscoveryVersion, { MetadataStatus::Ready, {
                { MetadataField::CameraModel, "RAW model",
                    { MetadataStandard::LibRaw, MetadataLocation::Embedded, "Camera" }, false, {} }
            } }, MetadataContainer::Raw });
    }
    EXPECT_EQ(session->metadataContributors(pair)->jpeg->id(), representative.id());
    EXPECT_FALSE(session->metadataContributors(lone)->jpeg);
    const auto result = discoverSelectedMetadata(*session, { lone, pair });
    ASSERT_TRUE(result.fatalError.empty()) << result.fatalError;
    EXPECT_EQ(result.refreshed, 1u);
    EXPECT_EQ(result.partial, 1u);
    EXPECT_EQ(result.snapshotsReused, 2u);
    EXPECT_EQ(result.rawParses, 0u);
    EXPECT_EQ(result.jpegParses, 1u);
    EXPECT_EQ(result.sidecarParses, 1u);
    EXPECT_FALSE(session->assetMetadata(other.id()));
    EXPECT_FALSE(session->assetMetadata(thumbnail.id()));
    EXPECT_FALSE(session->sidecarMetadata(representative));
    ASSERT_TRUE(session->sidecarMetadata(raw));
    EXPECT_EQ(session->sidecarMetadata(raw)->path, std::filesystem::canonical(packet));
    const auto details = resolveAssetDetails(*session, raw, true);
    EXPECT_EQ(value(details, MetadataField::Title), "RAW sidecar");
    EXPECT_EQ(value(details, MetadataField::CameraModel), "RAW model");
    EXPECT_EQ(value(details, MetadataField::Captured), "2026-01-03T23:30:00-08:00");
    ASSERT_EQ(result.diagnostics.size(), 1u);
    EXPECT_EQ(result.diagnostics.front().photo, lone);
    EXPECT_EQ(result.diagnostics.front().issue, MetadataDiscoveryIssue::SidecarAmbiguous);
    EXPECT_EQ(Sha256FileHasher{}.hashFile(raw.path()), raw.fingerprint().contentHash);
    EXPECT_EQ(Sha256FileHasher{}.hashFile(packet), session->sidecarMetadata(raw)->contentHash);
}
#endif

TEST(MetadataDiscoveryBatch, CancellationRollsBackOnlyTheCurrentPhotoAndKeepsCompletedWork)
{
    BatchFixture fixture;
    auto session = LibrarySession::create(fixture.catalog);
    SqliteCatalogRepository repo(fixture.catalog);
    std::vector<Asset> assets;
    for (int number = 1; number <= 4; ++number) {
        const auto id = photoId(number);
        const auto stem = "cancel-" + std::to_string(number);
        assets.push_back(fixture.image(id, fixture.write(stem + ".jpg", jpeg())));
        fixture.write(stem + ".jpg.xmp", sidecar("Saved packet"));
        repo.addPhotoWithAssets(Photo(id), { assets.back() });
    }
    const std::vector<PhotoId> selection { photoId(4), photoId(3), photoId(1), photoId(2) };
    const auto before = discoverSelectedMetadata(*session, selection, [] { return true; });
    EXPECT_TRUE(before.cancelled);
    EXPECT_EQ(before.remaining(), 4u);
    EXPECT_EQ(before.jpegParses, 0u);
    std::vector<std::size_t> progress;
    const auto mid = discoverSelectedMetadata(*session, selection,
        [&] { return session->assetMetadata(assets[2].id()).has_value(); },
        [&](std::size_t count) { progress.push_back(count); });
    EXPECT_TRUE(mid.cancelled);
    EXPECT_EQ(mid.processed(), 2u);
    EXPECT_EQ(mid.remaining(), 2u);
    EXPECT_EQ(mid.jpegParses, 3u);
    EXPECT_EQ(progress, (std::vector<std::size_t> { 1, 2 }));
    for (std::size_t i = 0; i < assets.size(); ++i) {
        EXPECT_EQ(session->assetMetadata(assets[i].id()).has_value(), i < 2);
        EXPECT_EQ(session->sidecarMetadata(assets[i]).has_value(), i < 2);
    }
    CatalogPhotoFilter filter;
    filter.metadata.descriptive = DescriptiveSearch("Saved packet");
    EXPECT_EQ(session->metadataFilterCounts(filter).matched, 2);
    bool cancel = false;
    auto afterCommit = discoverSelectedMetadata(*session, {photoId(3), photoId(4)},
        [&] { return cancel; }, [&](std::size_t) { cancel = true; });
    EXPECT_TRUE(afterCommit.cancelled);
    EXPECT_EQ(afterCommit.processed(), 1u);
    EXPECT_EQ(session->metadataFilterCounts(filter).matched, 3);
    cancel = false;
    const auto final = discoverSelectedMetadata(*session, {photoId(4)},
        [&] { return cancel; }, [&](std::size_t) { cancel = true; });
    EXPECT_FALSE(final.cancelled);
    EXPECT_EQ(final.remaining(), 0u);
}

TEST(MetadataDiscoveryBatch, IsolatesContributorErrorsAndStopsOnFatalStorageFailure)
{
    BatchFixture fixture;
    auto session = LibrarySession::create(fixture.catalog);
    SqliteCatalogRepository repo(fixture.catalog);
    std::vector<Asset> assets;
    for (int number = 1; number <= 7; ++number) {
        const auto id = photoId(number);
        const auto name = "error-" + std::to_string(number) + ".jpg";
        assets.push_back(fixture.image(id, fixture.write(name, number == 2 ? "broken JPEG" : jpeg())));
        if (number == 1)
            fixture.write(name + ".xmp", "<broken");
        else if (number == 3)
            std::filesystem::create_directory(fixture.directory / (name + ".xmp"));
        else if (number == 6)
            fixture.write(name + ".xmp", sidecar("Fails on publication"));
        if (number == 4)
            std::filesystem::remove(assets.back().path());
        repo.addPhotoWithAssets(Photo(id), { assets.back() });
    }
    SqliteDatabase database(fixture.catalog);
    database.execute("CREATE TRIGGER fail_metadata_batch BEFORE INSERT ON asset_xmp_values"
        " WHEN NEW.asset_id = '" + assets[5].id().toString()
        + "' BEGIN SELECT RAISE(ABORT, 'fixture write rejected'); END;");
    bool changed = false;
    const auto result = discoverSelectedMetadata(*session,
        { photoId(7), photoId(6), photoId(5), photoId(4), photoId(3), photoId(2), photoId(1), photoId(0) },
        [&] {
            if (!changed && session->assetMetadata(assets[4].id())) {
                fixture.write("error-5.jpg", jpeg("Late change"));
                changed = true;
            }
            return false;
        });
    EXPECT_EQ(result.fatalPhoto, photoId(6));
    EXPECT_NE(result.fatalError.find("fixture write rejected"), std::string::npos);
    EXPECT_EQ(result.processed(), 6u);
    EXPECT_EQ(result.remaining(), 2u);
    EXPECT_EQ(result.partial, 2u);
    EXPECT_EQ(result.failed, 4u);
    EXPECT_TRUE(session->assetMetadata(assets[0].id()));
    EXPECT_TRUE(session->assetMetadata(assets[2].id()));
    EXPECT_TRUE(session->isAssetMetadataUnavailable(assets[3].id()));
    EXPECT_FALSE(session->assetMetadata(assets[4].id()));
    EXPECT_FALSE(session->assetMetadata(assets[5].id()));
    EXPECT_FALSE(session->sidecarMetadata(assets[5]));
    EXPECT_FALSE(session->assetMetadata(assets[6].id()));
    ASSERT_EQ(result.diagnostics.size(), 6u);
    EXPECT_EQ(result.diagnostics.front().issue, MetadataDiscoveryIssue::PhotoMissing);
    EXPECT_EQ(result.diagnostics.back().issue, MetadataDiscoveryIssue::RevisionChanged);
    database.execute("DROP TRIGGER fail_metadata_batch;");
    session = LibrarySession::open(fixture.catalog);
    EXPECT_EQ(discoverSelectedMetadata(*session, { photoId(5), photoId(6), photoId(7) }).refreshed, 3u);
}

TEST(MetadataDiscoveryBatch, MeasuresSelectedWorkAndFinalQuery)
{
    for (int count : { 100, 1000 }) {
        BatchFixture fixture;
        auto session = LibrarySession::create(fixture.catalog);
        SqliteCatalogRepository repo(fixture.catalog);
        std::vector<PhotoId> selection;
        const auto bytes = jpeg();
        const auto packet = sidecar("Batch title");
        const auto collection = session->createCollection("Batch fixture");
        for (int i = 1; i <= count; ++i) {
            const auto id = photoId(i);
            const auto name = std::filesystem::path(std::to_string(i / 32))
                / (std::to_string(i) + ".jpg");
            auto image = fixture.image(id, fixture.write(name, bytes));
            repo.addPhotoWithAssets(Photo(id), { image });
            selection.push_back(id);
        }
        session->addCollectionPhotos(collection.id, selection);
        CatalogPhotoFilter filter;
        filter.collection = collection.id;
        filter.order = LibraryPhotoOrder::CaptureNewestFirst;
        filter.metadata.cameraModel = "Batch camera";
        filter.metadata.descriptive = DescriptiveSearch("winter sunset");
        const auto measure = [&](const char* label, std::size_t jpegParses, std::size_t sidecarParses,
                                 std::size_t reused, int matched) {
            const auto start = std::chrono::steady_clock::now();
            const auto result = discoverSelectedMetadata(*session, selection);
            const auto finish = std::chrono::steady_clock::now();
            const auto page = session->listPhotos(101, {}, filter);
            const auto totals = session->metadataFilterCounts(filter);
            (void)session->metadataFacetOptions(MetadataField::CameraModel, filter.collection);
            const auto refreshed = std::chrono::steady_clock::now();
            ASSERT_TRUE(result.fatalError.empty()) << result.fatalError;
            EXPECT_EQ(result.processed(), selection.size());
            EXPECT_EQ(result.jpegParses, jpegParses);
            EXPECT_EQ(result.sidecarParses, sidecarParses);
            EXPECT_EQ(result.snapshotsReused, reused);
            EXPECT_EQ(totals.matched, matched);
            EXPECT_EQ(page.size(), static_cast<std::size_t>(std::min(matched, 101)));
            using Milliseconds = std::chrono::duration<double, std::milli>;
            std::cout << "Batch metadata [" << label << "], " << count << " photos: "
                      << Milliseconds(finish - start).count() << " ms, "
                      << result.snapshotsReused << " reused, "
                      << result.jpegParses << '/' << result.rawParses << '/' << result.sidecarParses
                      << " JPEG/RAW/XMP parses, final query "
                      << Milliseconds(refreshed - finish).count() << " ms\n";
        };
        measure("cold JPEG", count, 0, 0, count);
        measure("all current", 0, 0, count, count);
        fixture.write("0/1.jpg.xmp", packet);
        fixture.write("0/2.jpg", jpeg("Other model"));
        std::filesystem::remove(fixture.directory / "0/3.jpg");
        measure("mostly current plus changes and unavailable", 1, 1, count - 2, count - 3);
    }
}
