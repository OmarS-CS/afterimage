#include <gtest/gtest.h>

#include "application/asset_metadata_discovery.hpp"
#include "application/library_session.hpp"
#include "application/metadata_reader.hpp"
#include "application/xmp_sidecar_discovery.hpp"
#include "core/file_hasher.hpp"
#include "core/metadata_normalization.hpp"
#include "core/uuid.hpp"
#include "persistence/catalog_schema.hpp"
#include "persistence/sqlite_catalog_repository.hpp"
#include "../persistence/catalog_schema_fixture.hpp"
#include "metadata_fixture.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <fstream>
#include <map>

using namespace afterimage;
using namespace afterimage::test;

namespace {
    using Field = MetadataField;
    using Standard = MetadataStandard;

    DiscoveredMetadata read(std::string segments)
    {
        const auto input = metadataJpeg(std::move(segments));
        return jpegMetadataReader()->read(input.data(), input.size());
    }

    const MetadataValue& field(const DiscoveredMetadata& result, Field name)
    {
        const auto value = std::find_if(result.values.begin(), result.values.end(),
            [name](const MetadataValue& item) { return item.field == name; });
        if (value == result.values.end())
            throw std::runtime_error("Expected a metadata field");
        return *value;
    }

    struct TemporaryCatalog final {
        const std::filesystem::path directory = std::filesystem::temp_directory_path()
            / ("afterimage-metadata-" + Uuid::generate().toString());
        const std::filesystem::path catalog = directory / "catalog.db";
        const std::filesystem::path jpeg = directory / "original.jpg";

        TemporaryCatalog() { std::filesystem::create_directory(directory); }
        ~TemporaryCatalog()
        {
            std::error_code error;
            std::filesystem::remove_all(directory, error);
        }

        void write(const std::string& data) const
        {
            std::ofstream file(jpeg, std::ios::binary);
            file.write(data.data(), static_cast<std::streamsize>(data.size()));
            if (!file)
                throw std::runtime_error("Could not write the JPEG fixture");
        }
    };
}

TEST(AssetMetadata, ResolvesFieldsWithSeparateStandardsAndDeterministicProvenance)
{
    const auto segments = metadataExif()
        + metadataIptc(iptcDataset(25, "Overlap") + iptcDataset(25, "IPTC keyword")
            + iptcDataset(80, "IPTC creator") + iptcDataset(120, "IPTC caption")
            + iptcDataset(55, "20261127") + iptcDataset(60, "130000-0400"))
        + metadataXmp(R"xml(
            <tiff:Make>Different camera</tiff:Make>
            <exif:DateTimeOriginal>2026-11-27T15:00:00Z</exif:DateTimeOriginal>
            <exif:FNumber>2.8</exif:FNumber>
            <dc:title><rdf:Alt><rdf:li xml:lang="x-default">A title</rdf:li></rdf:Alt></dc:title>
            <dc:description><rdf:Alt><rdf:li xml:lang="x-default">XMP caption</rdf:li></rdf:Alt></dc:description>
            <dc:rights><rdf:Alt><rdf:li xml:lang="x-default">XMP copyright</rdf:li></rdf:Alt></dc:rights>
            <dc:subject><rdf:Bag><rdf:li>Overlap</rdf:li><rdf:li>overlap</rdf:li></rdf:Bag></dc:subject>
            <lr:hierarchicalSubject><rdf:Bag><rdf:li>Places|Canada</rdf:li></rdf:Bag></lr:hierarchicalSubject>
            <xmp:Rating>4</xmp:Rating><xmp:Label>Blue</xmp:Label>)xml");
    const auto first = read(segments);
    ASSERT_EQ(first.status, MetadataStatus::Ready);
    const std::map<Field, std::string> expected { { Field::Captured,
                                                      "2026-11-27T14:32:17.0120+05:45" },
        { Field::CameraMake, "Nikon" }, { Field::CameraModel, "D40" }, { Field::LensMake, "Nikon" },
        { Field::LensModel, "50 mm prime" }, { Field::ExposureTime, "1/250" },
        { Field::Aperture, "14/5" }, { Field::Iso, "400" }, { Field::FocalLength, "50" },
        { Field::ExposureCompensation, "-1/3" }, { Field::Flash, "1" }, { Field::Title, "A title" },
        { Field::Caption, "XMP caption" }, { Field::Creator, "IPTC creator" },
        { Field::Copyright, "XMP copyright" }, { Field::Rating, "4" }, { Field::Label, "Blue" },
        { Field::Latitude, "43.5" }, { Field::Longitude, "-79.25" }, { Field::Altitude, "-12.5" },
        { Field::HierarchicalKeyword, "Places|Canada" } };
    for (const auto& item : expected)
        EXPECT_EQ(field(first, item.first).value, item.second);
    EXPECT_EQ(field(first, Field::Caption).winner.property, "dc:description");
    EXPECT_EQ(field(first, Field::Creator).winner.standard, Standard::Iptc);
    EXPECT_EQ(field(first, Field::CameraMake).winner.standard, Standard::Exif);
    for (const auto id : { Field::Caption, Field::Creator, Field::CameraMake, Field::Captured }) {
        EXPECT_TRUE(field(first, id).conflict);
        EXPECT_FALSE(field(first, id).otherOrigins.empty());
    }
    EXPECT_FALSE(field(first, Field::Aperture).conflict);
    const auto keyword = [&](std::string_view value) {
        return std::find_if(first.values.begin(), first.values.end(),
            [&](const auto& item) { return item.field == Field::Keyword && item.value == value; });
    };
    const auto overlap = keyword("Overlap");
    ASSERT_NE(overlap, first.values.end());
    EXPECT_EQ(overlap->winner.standard, Standard::Xmp);
    ASSERT_EQ(overlap->otherOrigins.size(), 1u);
    EXPECT_EQ(overlap->otherOrigins[0].standard, Standard::Iptc);
    EXPECT_NE(keyword("overlap"), first.values.end());
    EXPECT_NE(keyword("IPTC keyword"), first.values.end());
    const auto repeated = read(segments);
    ASSERT_EQ(repeated.values.size(), first.values.size());
    for (std::size_t index = 0; index < first.values.size(); ++index) {
        EXPECT_EQ(first.values[index].value, repeated.values[index].value);
        EXPECT_EQ(first.values[index].winner, repeated.values[index].winner);
        EXPECT_EQ(first.values[index].otherOrigins, repeated.values[index].otherOrigins);
        EXPECT_EQ(first.values[index].conflict, repeated.values[index].conflict);
    }
}

TEST(AssetMetadata, PreservesWallClockSubsecondsAndKnownOffset)
{
    for (const auto& offset : { "-04:30", "+05:45", "", "+00:00", "+99:00" }) {
        const auto result = read(metadataExif(offset));
        const auto valid = std::string_view(offset) != "+99:00";
        const auto suffix = !valid ? "" : std::string_view(offset) == "+00:00" ? "Z" : offset;
        EXPECT_EQ(result.status, valid ? MetadataStatus::Ready : MetadataStatus::Malformed);
        EXPECT_EQ(
            field(result, Field::Captured).value, std::string("2026-11-27T14:32:17.0120") + suffix);
    }
    const auto xmp = read(
        metadataXmp("<exif:DateTimeOriginal>2024-02-29T00:01:02.123Z</exif:DateTimeOriginal>"));
    EXPECT_EQ(field(xmp, Field::Captured).value, "2024-02-29T00:01:02.123Z");
    const auto iptc
        = read(metadataIptc(iptcDataset(55, "20261127") + iptcDataset(60, "130000-0400")));
    EXPECT_EQ(field(iptc, Field::Captured).value, "2026-11-27T13:00:00-04:00");
}

TEST(AssetMetadata, BoundsMalformedSegmentsStructuresAndValues)
{
    EXPECT_EQ(read("").status, MetadataStatus::Absent);
    for (const auto& bad : { std::string("\xff\xe1\xff\xff", 4),
             jpegSegment(0xe1, std::string("Exif\0\0II\x2a\0", 10) + integerBytes(0xffffffff, 4)),
             jpegSegment(0xe1, std::string("http://ns.adobe.com/xap/1.0/") + '\0' + "<broken"),
             metadataIptc(std::string("\x1c\x02\x78\xff\xff", 5)),
             metadataXmp("<exif:FNumber>NaN</exif:FNumber>"),
             metadataXmp("<xmp:Label>" + std::string(8500, 'a') + "</xmp:Label>"),
             metadataXmp(std::string("<xmp:Label>\xc0\xaf</xmp:Label>")),
             metadataExif("+01:00", 0) }) {
        EXPECT_EQ(read(bad).status, MetadataStatus::Malformed);
    }
    const auto xml = std::string("http://ns.adobe.com/xap/1.0/") + '\0'
        + "<!DOCTYPE a [<!ENTITY injected SYSTEM 'file:///source'>]><a>&injected;</a>";
    EXPECT_EQ(read(jpegSegment(0xe1, xml) + metadataExif()).status, MetadataStatus::Malformed);
    const std::string badFile = "not a JPEG";
    EXPECT_EQ(jpegMetadataReader()->read(badFile.data(), badFile.size()).status,
        MetadataStatus::Unsupported);
}

TEST(AssetMetadata, ReadsReferencedExtendedXmpAndRejectsGapsOrDigestMismatch)
{
    const std::string packet
        = R"xml(<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#"><rdf:Description rdf:about="" xmlns:xmp="http://ns.adobe.com/xap/1.0/" xmp:Label="Extended"/></rdf:RDF>)xml";
    const std::string digest = "59761059E2D3279D811B63572E43BD1E";
    const auto primary = metadataXmp("<n:HasExtendedXMP xmlns:n=\"http://ns.adobe.com/xmp/note/\">"
        + digest + "</n:HasExtendedXMP><xmp:Rating>2.5</xmp:Rating>");
    const auto chunk = [&](unsigned offset, const std::string& content) {
        return jpegSegment(0xe1,
            std::string("http://ns.adobe.com/xmp/extension/") + '\0' + digest
                + integerBytes(static_cast<std::uint32_t>(packet.size()), 4, false)
                + integerBytes(offset, 4, false) + content);
    };
    const auto result
        = read(chunk(64, packet.substr(64)) + primary + chunk(0, packet.substr(0, 64)));
    ASSERT_EQ(result.status, MetadataStatus::Ready);
    EXPECT_EQ(field(result, Field::Rating).value, "2.5");
    EXPECT_EQ(field(result, Field::Label).value, "Extended");
    EXPECT_EQ(read(primary + chunk(1, packet.substr(1))).status, MetadataStatus::Malformed);
    auto damaged = packet;
    damaged.back() = '!';
    const auto partial = read(primary + chunk(0, damaged));
    EXPECT_EQ(partial.status, MetadataStatus::Malformed);
    EXPECT_EQ(field(partial, Field::Rating).value, "2.5");
}

TEST(AssetMetadata, DiscoversLazilyAndPersistsByExactAssetContent)
{
    TemporaryCatalog root;
    root.write(metadataJpeg(metadataExif() + metadataXmp("<xmp:Rating>4</xmp:Rating>")));
    auto session = LibrarySession::create(root.catalog);
    const auto result = session->importPlan(session->previewImport({ root.jpeg }));
    ASSERT_EQ(result.imported.size(), 1u);
    const auto photo = result.imported.front().result.photoId;
    const auto asset = session->assetsForPhoto(photo).front();
    EXPECT_FALSE(session->assetMetadata(asset.id()));
    session.reset();
    {
        SqliteDatabase schema11(root.catalog);
        removeAssetMetadataStorage(schema11);
        schema11.execute("PRAGMA user_version = 11;");
    }
    session = LibrarySession::open(root.catalog);
    EXPECT_FALSE(session->assetMetadata(asset.id()));
    const auto originalHash = Sha256FileHasher { }.hashFile(root.jpeg);
    const auto discovered = discoverAssetMetadata(root.catalog, asset, false);
    ASSERT_EQ(discovered.status, MetadataStatus::Ready);
    EXPECT_EQ(field(discovered, Field::Rating).value, "4");
    EXPECT_EQ(Sha256FileHasher { }.hashFile(root.jpeg), originalHash);
    const auto saved = LibrarySession::open(root.catalog)->assetMetadata(asset.id());
    ASSERT_TRUE(saved);
    EXPECT_EQ(saved->discoveryVersion, metadataDiscoveryVersion);
    EXPECT_EQ(saved->contentHash, originalHash);
    EXPECT_EQ(field(saved->metadata, Field::Rating).winner.property, "xmp:Rating");
    auto invalid = *saved;
    invalid.metadata.values.back().field = static_cast<Field>(99);
    EXPECT_THROW(session->saveAssetMetadata(asset, invalid), SqliteError);
    EXPECT_EQ(
        session->assetMetadata(asset.id())->metadata.values.size(), saved->metadata.values.size());
    auto staleParser = *saved;
    ++staleParser.discoveryVersion;
    staleParser.metadata = { MetadataStatus::Absent, { } };
    session->saveAssetMetadata(asset, staleParser);
    EXPECT_EQ(discoverAssetMetadata(root.catalog, asset, false).status, MetadataStatus::Ready);
    const auto variant = session->variantsForPhoto(photo).front();
    (void)session->createVirtualCopy(variant.key.id);
    EXPECT_EQ(discoverAssetMetadata(root.catalog, asset, false).status, MetadataStatus::Ready);

    root.write(metadataJpeg(metadataExif("-04:00") + metadataXmp("<xmp:Rating>1</xmp:Rating>")));
    const auto revised = discoverAssetMetadata(root.catalog, asset, false);
    EXPECT_EQ(field(revised, Field::Rating).value, "1");
    const auto refreshed = LibrarySession::open(root.catalog)->assetMetadata(asset.id());
    ASSERT_TRUE(refreshed);
    EXPECT_NE(refreshed->contentHash, originalHash);
    EXPECT_EQ(session->assetsForPhoto(photo).front().fingerprint(), asset.fingerprint());
    root.write(metadataJpeg(metadataExif("+99:00")));
    EXPECT_EQ(discoverAssetMetadata(root.catalog, asset, true).status, MetadataStatus::Malformed);
    EXPECT_EQ(session->listPhotos().size(), 1u);
    std::filesystem::remove(root.jpeg);
    EXPECT_EQ(
        discoverAssetMetadata(root.catalog, asset, false).status, MetadataStatus::Unavailable);
}

namespace {
    MetadataValue metadataValue(Field field, std::string value)
    {
        return { field, std::move(value), { Standard::Xmp, MetadataLocation::Embedded, "fixture" },
            false, { } };
    }

    Asset testAsset(const Photo& photo, const char* path, AssetRole role = AssetRole::Primary,
        AssetId id = AssetId::generate())
    {
        return { id, photo.id(), path, role,
            FileFingerprint { 0, 0, hashBytes(path, std::char_traits<char>::length(path)) } };
    }

    void saveFixture(SqliteCatalogRepository& catalog, const Asset& asset,
        std::vector<MetadataValue> fields, MetadataStatus status = MetadataStatus::Ready)
    {
        catalog.saveAssetMetadata(asset,
            { asset.id(), asset.fingerprint().contentHash, metadataDiscoveryVersion,
                { status, std::move(fields) } });
    }

    void setTimezone(const char* zone)
    {
#ifdef _WIN32
        _putenv_s("TZ", zone ? zone : "");
        _tzset();
#else
        if (zone)
            setenv("TZ", zone, 1);
        else
            unsetenv("TZ");
        tzset();
#endif
    }

    class RestoreTimezone final {
    public:
        RestoreTimezone()
        {
            if (const auto* previous = std::getenv("TZ"))
                zone_ = previous;
        }
        ~RestoreTimezone() { setTimezone(zone_ ? zone_->c_str() : nullptr); }

    private:
        std::optional<std::string> zone_;
    };
}

TEST(MetadataFilter, UsesCanonicalUnicodeAndFullLocaleIndependentFolding)
{
    const auto key = metadataTextKeyV1;
    EXPECT_EQ(key("NIKON CORPORATION"), key("Nikon Corporation"));
    EXPECT_EQ(key(u8"CAF\u00c9"), key(u8"Cafe\u0301"));
    EXPECT_EQ(key(u8"Stra\u00dfe"), key("STRASSE"));
    EXPECT_EQ(key(u8"\u039f\u03a3"), key(u8"\u03bf\u03c2"));
    EXPECT_EQ(key(u8"\u041a\u0418\u0407\u0412"), key(u8"\u043a\u0438\u0457\u0432"));
    EXPECT_NE(key(u8"Caf\u00e9"), key("Cafe"));
    EXPECT_NE(key(u8"\uff21"), key("A"));
    EXPECT_FALSE(key("\xc0\xaf"));
}

TEST(MetadataFilter, UsesOneRepresentativeAndAccountsForUnknowns)
{
    SqliteCatalogRepository catalog(SqliteDatabase::inMemory());
    const Photo jpeg { PhotoId::generate() };
    const auto primary = testAsset(jpeg, "primary.JPG");
    const auto alternate = testAsset(jpeg, "alternate.jpg", AssetRole::Companion);
    catalog.addPhotoWithAssets(jpeg, { primary, alternate });
    auto model = metadataValue(Field::CameraModel, "X-T1");
    model.conflict = true;
    model.winner = { Standard::Exif, MetadataLocation::Embedded, "Model" };
    model.otherOrigins.push_back({ Standard::Xmp, MetadataLocation::Embedded, "tiff:Model" });
    auto keyword = metadataValue(Field::Keyword, u8"Caf\u00e9");
    keyword.otherOrigins.push_back({ Standard::Iptc, MetadataLocation::Embedded, "2:25" });
    saveFixture(catalog, primary,
        { metadataValue(Field::CameraMake, "FUJIFILM"), model, keyword,
            metadataValue(Field::Keyword, "New York") });
    saveFixture(catalog, alternate, { metadataValue(Field::CameraModel, "Alternate") });

    const Photo raw { PhotoId::generate() };
    const auto first = testAsset(raw, "raw-first.JpE", AssetRole::Companion,
        *AssetId::parse("00000000-0000-0000-0000-000000000001"));
    const auto later = testAsset(raw, "raw-later.jpg", AssetRole::Companion,
        *AssetId::parse("00000000-0000-0000-0000-000000000002"));
    catalog.addPhotoWithAssets(raw,
        { testAsset(raw, "raw.NEF"), later, first,
            testAsset(raw, "raw.thm", AssetRole::Companion,
                *AssetId::parse("00000000-0000-0000-0000-000000000000")) });
    saveFixture(catalog, later, { metadataValue(Field::CameraModel, "X-T1") });

    const Photo absent { PhotoId::generate() };
    const auto empty = testAsset(absent, "empty.jpg");
    catalog.addPhotoWithAssets(absent, { empty });
    saveFixture(catalog, empty, { }, MetadataStatus::Absent);
    const Photo malformed { PhotoId::generate() };
    const auto broken = testAsset(malformed, "broken.jpg");
    catalog.addPhotoWithAssets(malformed, { broken });
    saveFixture(catalog, broken, { model }, MetadataStatus::Malformed);
    const Photo offline { PhotoId::generate() };
    const auto missing = testAsset(offline, "missing.jpg");
    catalog.addPhotoWithAssets(offline, { missing });
    saveFixture(catalog, missing, { model });
    catalog.setAssetMetadataUnavailable(missing, true);

    CatalogPhotoFilter filter;
    filter.metadata.cameraModel = "x-t1";
    auto counts = catalog.metadataFilterCounts(filter);
    EXPECT_EQ(counts.matched, 1);
    EXPECT_EQ(counts.knownNonMatch, 1);
    EXPECT_EQ(counts.unknown, 3);
    EXPECT_EQ(counts.malformed, 1);
    EXPECT_EQ(counts.unavailable, 1);
    const auto matching = catalog.listPhotoSummaries(1, { }, filter);
    ASSERT_EQ(matching.size(), 1u);
    EXPECT_EQ(matching.front().photo.id(), jpeg.id());

    filter.metadata.cameraModel = "Alternate";
    EXPECT_TRUE(catalog.listPhotoSummaries(10, { }, filter).empty());
    saveFixture(catalog, first, { metadataValue(Field::CameraModel, "D40") });
    filter.metadata.cameraModel = "D40";
    EXPECT_EQ(catalog.listPhotoSummaries(10, { }, filter).front().photo.id(), raw.id());
    filter.metadata = { "fujifilm", "X-T1", u8"cafe\u0301", { }, { } };
    EXPECT_EQ(catalog.metadataFilterCounts(filter).matched, 1);
    filter.metadata.flatKeyword = "York";
    EXPECT_EQ(catalog.metadataFilterCounts(filter).matched, 0);
    filter.metadata.flatKeyword = "Cafe";
    EXPECT_EQ(catalog.metadataFilterCounts(filter).matched, 0);
    const auto saved = catalog.findAssetMetadata(primary.id());
    ASSERT_TRUE(saved);
    EXPECT_EQ(field(saved->metadata, Field::Keyword).value, u8"Caf\u00e9");
    EXPECT_EQ(field(saved->metadata, Field::Keyword).otherOrigins.front().standard, Standard::Iptc);
    EXPECT_TRUE(field(saved->metadata, Field::CameraModel).conflict);
    EXPECT_EQ(catalog.metadataFacetOptions(Field::CameraModel),
        (std::vector<std::string> { "D40", "X-T1" }));
    EXPECT_EQ(catalog.metadataFacetOptions(Field::Keyword),
        (std::vector<std::string> { u8"Caf\u00e9", "New York" }));
}

TEST(MetadataFilter, UsesInclusiveLocalDatesAcrossOffsetsAndHostTimezones)
{
    const RestoreTimezone original;
    SqliteCatalogRepository catalog(SqliteDatabase::inMemory());
    for (const auto value : { "2026-11-01T00:02:00+14:00", "2026-11-30T23:59:59.999999-09:00",
             "2026-11-27T14:32:17Z", "2026-11-15T12:00:00", "2026-11-30",
             "2026-12-01T00:00:00+14:00", "2026-10-31T23:59:59-09:00", "", "undiscovered" }) {
        const Photo photo { PhotoId::generate() };
        const auto asset = testAsset(photo, "fixture.jpg");
        catalog.addPhotoWithAssets(photo, { asset });
        if (*value == '\0')
            saveFixture(catalog, asset, { });
        else if (std::string_view(value) != "undiscovered")
            saveFixture(catalog, asset, { metadataValue(Field::Captured, value) });
    }
    CatalogPhotoFilter filter;
    filter.metadata.fromDate = "2026-11-01";
    filter.metadata.throughDate = "2026-11-30";
    for (const auto zone : { "UTC0", "PST8PDT", "JST-9" }) {
        setTimezone(zone);
        const auto counts = catalog.metadataFilterCounts(filter);
        EXPECT_EQ(counts.matched, 5);
        EXPECT_EQ(counts.knownNonMatch, 3);
        EXPECT_EQ(counts.unknown, 1);
        EXPECT_EQ(catalog.listPhotoSummaries(10, { }, filter).size(), 5u);
    }
    filter.metadata.throughDate = "2026-11-31";
    EXPECT_THROW((void)catalog.metadataFilterCounts(filter), std::invalid_argument);
}

TEST(MetadataFilter, MigratesAndReopensWithoutReadingSourcesAndRefreshesObservedChanges)
{
    TemporaryCatalog root;
    const auto makeJpeg = [](const char* model) {
        return metadataJpeg(metadataXmp(std::string("<tiff:Model>") + model + "</tiff:Model>"));
    };
    root.write(makeJpeg("X-T1"));
    auto session = LibrarySession::create(root.catalog);
    const auto result = session->importPlan(session->previewImport({ root.jpeg }));
    ASSERT_EQ(result.imported.size(), 1u);
    const auto id = result.imported.front().result.photoId;
    auto asset = session->assetsForPhoto(id).front();
    ASSERT_EQ(discoverAssetMetadata(root.catalog, asset, false).status, MetadataStatus::Ready);
    std::filesystem::remove(root.jpeg);
    session.reset();
    {
        SqliteDatabase schema12(root.catalog);
        removeMetadataFilterStorage(schema12);
        schema12.execute("PRAGMA user_version = 12;");
    }
    session = LibrarySession::open(root.catalog);
    CatalogPhotoFilter filter;
    filter.metadata.cameraModel = "x-t1";
    EXPECT_EQ(session->listPhotos(10, { }, filter).size(), 1u);
    EXPECT_EQ(session->metadataFilterCounts(filter).matched, 1);
    const auto variant = session->variantsForPhoto(id).front();
    auto copy = session->createVirtualCopy(variant.key.id);
    copy.recipe.exposure = ExposureAdjustment { 12 };
    session->setVariantRecipe(copy.key.id, copy.recipe);
    EXPECT_EQ(session->listPhotos(10, { }, filter).size(), 1u);
    EXPECT_EQ(
        discoverAssetMetadata(root.catalog, asset, false).status, MetadataStatus::Unavailable);
    EXPECT_EQ(session->metadataFilterCounts(filter).unavailable, 1);
    root.write(makeJpeg("D40"));
    {
        SqliteDatabase database(root.catalog);
        auto update = database.prepare("UPDATE assets SET content_hash = ?1 WHERE id = ?2");
        const auto fingerprint = Sha256FileHasher { }.hashFile(root.jpeg);
        update.bindBlob(1, fingerprint.digest().data(), fingerprint.digest().size());
        update.bindText(2, asset.id().toString());
        (void)update.step();
    }
    EXPECT_EQ(session->metadataFilterCounts(filter).unknown, 1);
    EXPECT_FALSE(session->assetMetadata(asset.id()));
    asset = session->assetsForPhoto(id).front();
    ASSERT_EQ(discoverAssetMetadata(root.catalog, asset, false).status, MetadataStatus::Ready);
    EXPECT_EQ(session->metadataFilterCounts(filter).knownNonMatch, 1);
    filter.metadata.cameraModel = "D40";
    EXPECT_EQ(session->listPhotos(10, { }, filter).size(), 1u);
    EXPECT_EQ(session->countPhotosThrough(id, filter), 1u);
    {
        SqliteDatabase database(root.catalog);
        database.execute("UPDATE asset_metadata SET discovery_version = discovery_version + 1;");
    }
    EXPECT_EQ(session->metadataFilterCounts(filter).unknown, 1);
    EXPECT_TRUE(session->listPhotos(10, { }, filter).empty());
    ASSERT_EQ(discoverAssetMetadata(root.catalog, asset, false).status, MetadataStatus::Ready);
    EXPECT_EQ(session->metadataFilterCounts(filter).matched, 1);
}

TEST(DescriptiveSearch, TokenizesPlainUnicodeTextAndEnforcesLimits)
{
    const auto tokens
        = [](std::string text) { return DescriptiveSearch(std::move(text)).tokens(); };
    EXPECT_EQ(tokens(" ((Jean-Luc))  O'Connor\n f/2.8  * AND OR NOT NEAR "),
        (std::vector<std::string> {
            "jean", "luc", "o", "connor", "f", "2", "8", "and", "or", "not", "near" }));
    EXPECT_EQ(tokens(u8"STRASSE Stra\u00dfe CAFE\u0301 CAF\u00c9 Cafe \u042f\u041d\u0410 \u044f\u043d\u0430 \u6771\u4eac \u0915\u093f"),
        (std::vector<std::string> { u8"strasse", u8"caf\u00e9", "cafe", u8"\u044f\u043d\u0430", u8"\u6771\u4eac", u8"\u0915\u093f" }));
    EXPECT_EQ(tokens(u8"\u0301 z\u0301 7\u0301x"), (std::vector<std::string> { u8"\u017a", "7", "x" }));
    EXPECT_TRUE(tokens("  * (() / - ! \t").empty());
    EXPECT_TRUE(tokens("").empty());
    EXPECT_THROW(tokens(std::string("\xff", 1)), std::invalid_argument);
    EXPECT_THROW(tokens(std::string("a\0b", 3)), std::invalid_argument);
    EXPECT_THROW(tokens(std::string(4097, 'a')), std::invalid_argument);
    std::string repeated;
    for (int i = 0; i < 65; ++i)
        repeated += "a ";
    EXPECT_THROW(tokens(repeated), std::invalid_argument);
}

TEST(DescriptiveSearch, FindsResolvedWholeTokensAcrossFieldsAndCombinesFilters)
{
    SqliteCatalogRepository catalog(SqliteDatabase::inMemory());
    const Photo photo { PhotoId::generate() };
    const auto jpeg = testAsset(photo, "discovered.jpg");
    catalog.addPhotoWithAssets(photo, { jpeg });
    const Photo unknown { PhotoId::generate() };
    catalog.addPhotoWithAssets(unknown, { testAsset(unknown, "unknown.jpg") });
    saveFixture(catalog, jpeg,
        { metadataValue(Field::Title, u8"Stra\u00dfe Caf\u00e9 Sunset"),
            metadataValue(Field::Caption, u8"Sunset\nYosemite \u0444\u043e\u0442\u043e\u0433\u0440\u0430\u0444 \u6771\u4eac photography"),
            metadataValue(Field::Creator, "Ansel Adams"),
            metadataValue(Field::Copyright, "Jean-Luc O'Connor 2024 AND OR NOT NEAR"),
            metadataValue(Field::CameraMake, "Nikon"), metadataValue(Field::CameraModel, "D40"),
            metadataValue(Field::Keyword, "Street"),
            metadataValue(Field::Captured, "2024-06-01T12:00:00") });
    CatalogPhotoFilter filter;
    const auto evaluate = [&](std::string text) {
        filter.metadata.descriptive = DescriptiveSearch(std::move(text));
        return catalog.metadataFilterCounts(filter);
    };
    for (const auto& query : { "sunset", "ANSEL YOSEMITE", u8"STRASSE Cafe\u0301",
             u8"\u0424\u041e\u0422\u041e\u0413\u0420\u0410\u0424 \u6771\u4eac", "((Jean-Luc)) O'Connor 2024*", "AND OR NOT NEAR", "\"sunset\"" }) {
        const auto counts = evaluate(query);
        EXPECT_EQ(counts.matched, 1) << query;
        EXPECT_EQ(counts.unknown, 1) << query;
        const auto page = catalog.listPhotoSummaries(10, { }, filter);
        ASSERT_EQ(page.size(), 1u) << query;
        EXPECT_EQ(page.front().photo.id(), photo.id());
        EXPECT_EQ(catalog.countPhotosThrough(photo.id(), filter), 1u);
    }
    for (const auto& query : { "set", "yosem*", "photograph", "Cafe", "sunset absent", "street",
             "Nikon", "ansel OR missing" }) {
        const auto counts = evaluate(query);
        EXPECT_EQ(counts.knownNonMatch, 1) << query;
        EXPECT_EQ(counts.unknown, 1) << query;
        EXPECT_TRUE(catalog.listPhotoSummaries(10, { }, filter).empty());
    }
    (void)evaluate(" \"()* ");
    EXPECT_FALSE(filter.metadata.active());
    EXPECT_EQ(catalog.listPhotoSummaries(10, { }, filter).size(), 2u);
    filter.metadata.cameraMake = "nikon";
    filter.metadata.cameraModel = "D40";
    filter.metadata.flatKeyword = "street";
    filter.metadata.fromDate = "2024-06-01";
    filter.metadata.throughDate = "2024-06-01";
    EXPECT_EQ(evaluate("ansel").matched, 1);
    filter.metadata.cameraModel = "other";
    EXPECT_EQ(evaluate("ansel").knownNonMatch, 1);
    EXPECT_EQ(evaluate("ansel").unknown, 1);
    EXPECT_EQ(field(catalog.findAssetMetadata(jpeg.id())->metadata, Field::Title).value,
        u8"Stra\u00dfe Caf\u00e9 Sunset");
}

TEST(DescriptiveSearch, RebuildsPersistedWinnersAndTracksIncompleteObservations)
{
    TemporaryCatalog temp;
    auto session = LibrarySession::create(temp.catalog);
    const Photo photo { PhotoId::generate() };
    auto jpeg = testAsset(photo, "descriptive.jpg");
    jpeg.setPath(temp.directory / "descriptive.jpg");
    const auto xmp = temp.directory / "descriptive.jpg.xmp";
    const auto evaluate = [&](std::string text) {
        CatalogPhotoFilter filter;
        filter.metadata.descriptive = DescriptiveSearch(std::move(text));
        return session->metadataFilterCounts(filter);
    };
    {
        SqliteCatalogRepository repo(temp.catalog);
        repo.addPhotoWithAssets(photo, { jpeg });
        saveFixture(repo, jpeg,
            { metadataValue(Field::Caption, "Paris"), metadataValue(Field::Title, "Regatta") });
        SqliteDatabase legacy(temp.catalog);
        dropDescriptiveSearchStorage(legacy);
        legacy.execute("PRAGMA user_version = 17;");
    }
    session.reset();
    session = LibrarySession::open(temp.catalog); // Image does not exist during migration.
    EXPECT_EQ(evaluate("Paris Regatta").matched, 1);
    const auto original = session->variantsForPhoto(photo.id()).front();
    auto copy = session->createVirtualCopy(original.key.id);
    copy.recipe.exposure = ExposureAdjustment { 12 };
    session->setVariantRecipe(copy.key.id, copy.recipe);
    EXPECT_EQ(evaluate("Paris").matched, 1);

    auto value = metadataValue(Field::Caption, "London");
    value.winner = { MetadataStandard::Xmp, MetadataLocation::Sidecar, "dc:description" };
    const auto saveSidecar = [&](SidecarStatus status, std::vector<MetadataValue> fields) {
        SqliteCatalogRepository repo(temp.catalog);
        FileHash::Digest digest { };
        digest[0] = static_cast<std::uint8_t>(fields.empty() ? 1 : fields.front().value.size());
        repo.saveSidecarMetadata(jpeg,
            { xmp, FileHash(HashAlgorithm::Sha256, digest), sidecarDiscoveryVersion,
                { status, std::move(fields) } });
    };
    saveSidecar(SidecarStatus::Ready, { value });
    EXPECT_EQ(evaluate("Paris").knownNonMatch, 1);
    EXPECT_EQ(evaluate("London Regatta").matched, 1);
    value.value.clear();
    saveSidecar(SidecarStatus::Ready, { value });
    EXPECT_EQ(evaluate("London").knownNonMatch, 1);
    EXPECT_EQ(evaluate("Paris").knownNonMatch, 1);
    saveSidecar(SidecarStatus::Malformed, { });
    EXPECT_EQ(evaluate("Paris").matched, 1);
    EXPECT_EQ(evaluate("London").malformed, 1);
    saveSidecar(SidecarStatus::Unavailable, { });
    EXPECT_EQ(evaluate("London").unavailable, 1);
    saveSidecar(SidecarStatus::Missing, { });
    EXPECT_EQ(evaluate("London").knownNonMatch, 1);
    EXPECT_EQ(evaluate("Paris").matched, 1);

    session.reset();
    for (const char* damage :
        { "DROP TABLE descriptive_fts;", "UPDATE descriptive_search_version SET version = 2;",
            "INSERT INTO descriptive_fts(descriptive_fts) VALUES ('delete-all');" }) {
        {
            SqliteDatabase database(temp.catalog);
            database.execute(damage);
        }
        session = LibrarySession::open(temp.catalog);
        EXPECT_EQ(evaluate("Paris").matched, 1) << damage;
        EXPECT_EQ(evaluate("London").knownNonMatch, 1) << damage;
        session.reset();
    }
    session = LibrarySession::open(temp.catalog);
    {
        SqliteDatabase database(temp.catalog);
        database.execute("UPDATE asset_metadata SET discovery_version = discovery_version + 1;");
    }
    EXPECT_EQ(evaluate("Paris").unknown, 1);
    {
        SqliteCatalogRepository repo(temp.catalog);
        saveFixture(repo, jpeg, { metadataValue(Field::Caption, "Paris") });
        repo.setAssetMetadataUnavailable(jpeg, true);
    }
    EXPECT_EQ(evaluate("Paris").unavailable, 1);
    {
        SqliteDatabase database(temp.catalog);
        database.execute("UPDATE assets SET content_hash = zeroblob(32);");
    }
    EXPECT_EQ(evaluate("Paris").unknown, 1);
    EXPECT_EQ(evaluate("Paris").matched, 0);
}

TEST(ManualCollections, NamesAndIdentitySurviveRenameAndReopen)
{
    TemporaryCatalog temp;
    auto library = LibrarySession::create(temp.catalog);
    const auto travel = library->createCollection(u8"\u00a0Travel \u3000");
    EXPECT_EQ(travel.name.display, "Travel");
    EXPECT_EQ(travel.name.key, "travel");
    EXPECT_THROW((void)library->createCollection("TRAVEL"), std::invalid_argument);
    const auto street = library->createCollection(u8"Stra\u00dfe");
    EXPECT_THROW((void)library->createCollection("STRASSE"), std::invalid_argument);
    const auto accented = library->createCollection(u8"Caf\u00e9");
    const auto unaccented = library->createCollection("Cafe");
    EXPECT_NE(accented.id, unaccented.id);
    EXPECT_THROW((void)library->createCollection(u8"Cafe\u0301"), std::invalid_argument);
    for (const auto& name : { "", " \t \n ", u8"\u3000", " ALL PHOTOS ", "\xff" })
        EXPECT_THROW((void)library->createCollection(name), std::invalid_argument);
    EXPECT_THROW((void)library->createCollection(std::string(257, 'x')), std::invalid_argument);
    EXPECT_THROW((void)library->createCollection(std::string("a\0b", 3)), std::invalid_argument);
    EXPECT_THROW((void)library->renameCollection(travel.id, "strasse"), std::invalid_argument);
    const auto before = library->listCollections();
    ASSERT_EQ(before.size(), 4u);
    EXPECT_EQ(before.back().name.display, "Travel");
    EXPECT_TRUE(library->renameCollection(travel.id, "  Road  Trips  "));
    EXPECT_TRUE(library->deleteCollection(street.id));
    EXPECT_NE(library->createCollection("STRASSE").id, street.id);
    library = LibrarySession::open(temp.catalog);
    const auto reopened = library->listCollections();
    const auto found = std::find_if(reopened.begin(), reopened.end(),
        [&](const Collection& collection) { return collection.id == travel.id; });
    ASSERT_NE(found, reopened.end());
    EXPECT_EQ(found->name.display, "Road  Trips");
    EXPECT_EQ(found->name.key, "road  trips");
    EXPECT_EQ(CollectionId::parse(found->id.toString()), travel.id);
}

TEST(ManualCollections, MigratesAndMutatesOnlyOrganizationalState)
{
    TemporaryCatalog temp;
    const auto jpeg = temp.directory / "original.jpg";
    const auto raw = temp.directory / "original.NEF";
    const auto xmp = temp.directory / "original.xmp";
    for (const auto& path : { jpeg, raw, xmp }) {
        std::ofstream output(path, std::ios::binary);
        output << path.extension().string();
    }
    const Sha256FileHasher hasher;
    const auto jpgHash = hasher.hashFile(jpeg);
    const auto rawHash = hasher.hashFile(raw);
    const auto xmpHash = hasher.hashFile(xmp);
    const Photo first { PhotoId::generate() };
    const Photo second { PhotoId::generate() };
    const Photo third { PhotoId::generate() };
    auto asset = testAsset(first, "original.jpg");
    asset.setPath(jpeg);
    auto native = testAsset(second, "original.NEF");
    native.setPath(raw);
    {
        const auto created = LibrarySession::create(temp.catalog);
        SqliteCatalogRepository repo(temp.catalog);
        repo.addPhotoWithAssets(first, { asset });
        repo.addPhotoWithAssets(second, { native });
        repo.addPhotoWithAssets(third, { testAsset(third, "third.jpg") });
        saveFixture(repo, asset, { metadataValue(Field::Title, "Migration sentinel") });
        repo.saveSidecarMetadata(
            native, { xmp, xmpHash, sidecarDiscoveryVersion, { SidecarStatus::Ready, { } } });
        SqliteDatabase database(temp.catalog);
        dropCollectionStorage(database);
        database.execute("PRAGMA user_version = 18;");
    }
    auto library = LibrarySession::open(temp.catalog);
    EXPECT_TRUE(library->listCollections().empty());
    CatalogPhotoFilter search;
    search.metadata.descriptive = DescriptiveSearch("migration sentinel");
    EXPECT_EQ(library->metadataFilterCounts(search).matched, 1);
    const auto variant = library->variantsForPhoto(first.id()).front();
    const auto copy = library->createVirtualCopy(variant.key.id);
    const auto one = library->createCollection("One");
    const auto two = library->createCollection("Two");
    library->addCollectionPhotos(one.id, { first.id() });
    library->addCollectionPhotos(one.id, { first.id(), second.id() });
    library->addCollectionPhotos(two.id, { first.id(), third.id() });
    EXPECT_TRUE(library->renameCollection(one.id, "First"));
    EXPECT_EQ(library->collectionPhotoCount(one.id), 2);
    EXPECT_THROW(
        library->addCollectionPhotos(one.id, { third.id(), PhotoId::generate() }), SqliteError);
    EXPECT_EQ(library->collectionPhotoCount(one.id), 2);
    {
        SqliteDatabase database(temp.catalog);
        EXPECT_THROW(database.execute("INSERT INTO collections VALUES"
                                      " ('zzzzzzzz-zzzz-zzzz-zzzz-zzzzzzzzzzzz', 'Bad', 'bad')"),
            SqliteError);
        EXPECT_THROW(
            database.execute("INSERT INTO collections VALUES"
                             " ('12345678-1234-1234-1234-123456789abc', 'Bad', 'incorrect')"),
            SqliteError);
        const auto sql
            = "CREATE TRIGGER fixture_abort_remove BEFORE DELETE ON collection_memberships"
              " WHEN OLD.photo_id = '"
            + second.id().toString() + "' BEGIN SELECT RAISE(ABORT, 'fixture failure'); END;";
        database.execute(sql);
        EXPECT_THROW(
            library->removeCollectionPhotos(one.id, { first.id(), second.id() }), SqliteError);
        EXPECT_EQ(library->collectionPhotoCount(one.id), 2);
        database.execute("DROP TRIGGER fixture_abort_remove;");
    }
    library = LibrarySession::open(temp.catalog);
    search.collection = one.id;
    EXPECT_EQ(library->listPhotos(10, { }, search).front().photo.id(), first.id());
    library->removeCollectionPhotos(one.id, { first.id() });
    library->removeCollectionPhotos(one.id, { first.id(), second.id() });
    EXPECT_EQ(library->collectionPhotoCount(one.id), 0);
    EXPECT_EQ(library->collectionPhotoCount(two.id), 2);
    library->addCollectionPhotos(one.id, { first.id(), second.id() });
    EXPECT_TRUE(library->deleteCollection(one.id));
    EXPECT_EQ(library->collectionPhotoCount(one.id), 0);
    EXPECT_EQ(library->listCollections().size(), 1u);
    EXPECT_EQ(library->listPhotos().size(), 3u);
    const auto assets = library->assetsForPhoto(first.id());
    ASSERT_EQ(assets.size(), 1u);
    EXPECT_EQ(assets.front().id(), asset.id());
    ASSERT_TRUE(library->assetMetadata(asset.id()));
    const auto sidecar = library->sidecarMetadata(native);
    ASSERT_TRUE(sidecar);
    EXPECT_EQ(sidecar->contentHash, xmpHash);
    EXPECT_EQ(library->variant(copy.key.id).recipe, copy.recipe);
    EXPECT_EQ(library->variant(variant.key.id).recipe, variant.recipe);
    EXPECT_EQ(hasher.hashFile(jpeg), jpgHash);
    EXPECT_EQ(hasher.hashFile(raw), rawHash);
    EXPECT_EQ(hasher.hashFile(xmp), xmpHash);
    {
        SqliteDatabase database(temp.catalog);
        database.execute("DELETE FROM photos WHERE id = '" + first.id().toString() + "';");
    }
    EXPECT_EQ(library->collectionPhotoCount(two.id), 1);
}

TEST(FilmRollTests, ScopeSearchFacetsAndUnknownCounts)
{
    SqliteCatalogRepository repo(SqliteDatabase::inMemory());
    const Photo a{PhotoId::generate()}, b{PhotoId::generate()}, c{PhotoId::generate()};
    const auto aa=testAsset(a,"roll-a.jpg"), ba=testAsset(b,"roll-b.jpg"), ca=testAsset(c,"outside.jpg");
    repo.addPhotoWithAssets(a,{aa}); repo.addPhotoWithAssets(b,{ba}); repo.addPhotoWithAssets(c,{ca});
    saveFixture(repo,aa,{metadataValue(Field::Title,"Winter sunset"),metadataValue(Field::Keyword,"Street"),metadataValue(Field::CameraMake,"Nikon")});
    saveFixture(repo,ca,{metadataValue(Field::Title,"Winter sunset"),metadataValue(Field::Keyword,"Outside"),metadataValue(Field::CameraMake,"Canon")});
    const auto roll=repo.createFilmRoll({"Test roll",{},{},{},{}});
    repo.assignFilmRoll(roll.id,{a.id(),b.id()},false);
    CatalogPhotoFilter filter;filter.roll=roll.id;
    filter.metadata.descriptive=DescriptiveSearch("winter sunset");
    const auto page=repo.listPhotoSummaries(10,{},filter);
    ASSERT_EQ(page.size(),1u);EXPECT_EQ(page.front().photo.id(),a.id());
    const auto counts=repo.metadataFilterCounts(filter);
    EXPECT_EQ(counts.matched,1);EXPECT_EQ(counts.unknown,1);
    EXPECT_EQ(repo.metadataFacetOptions(Field::Keyword,{},roll.id),(std::vector<std::string>{"Street"}));
    EXPECT_EQ(repo.metadataFacetOptions(Field::CameraMake,{},roll.id),(std::vector<std::string>{"Nikon"}));
}

TEST(ManualCollections, ScopesPagingFacetsSearchAndUnknownCounts)
{
    SqliteCatalogRepository repo(SqliteDatabase::inMemory());
    const auto id = [](char digit) {
        return *PhotoId::parse(std::string("00000000-0000-0000-0000-00000000000") + digit);
    };
    for (char digit : { '1', '2', '3', '4', '5' }) {
        const Photo photo { id(digit) };
        const auto asset = testAsset(photo, "collection.jpg");
        repo.addPhotoWithAssets(photo, { asset });
        if (digit != '2' && digit != '5') {
            saveFixture(repo, asset,
                { metadataValue(Field::CameraMake, digit == '4' ? "Other brand" : "Nikon"),
                    metadataValue(Field::CameraModel, digit == '1' ? "D40" : "D50"),
                    metadataValue(Field::Keyword, digit == '4' ? "Elsewhere" : "Street"),
                    metadataValue(Field::Captured, "2026-11-01T01:02:03"),
                    metadataValue(
                        Field::Title, digit == '3' ? "Summer sunrise" : "Winter sunset") });
        }
    }
    const auto collection = repo.createCollection("Portfolio");
    repo.addCollectionPhotos(collection.id, { id('3'), id('2'), id('1'), id('1') });
    CatalogPhotoFilter filter;
    filter.collection = collection.id;
    ASSERT_EQ(repo.collectionPhotoCount(collection.id), 3);
    const auto firstPage = repo.listPhotoSummaries(2, { }, filter);
    ASSERT_EQ(firstPage.size(), 2u);
    EXPECT_EQ(firstPage[0].photo.id(), id('1'));
    EXPECT_EQ(firstPage[1].photo.id(), id('2'));
    EXPECT_EQ(
        repo.listPhotoSummaries(2, firstPage.back().cursor(), filter).front().photo.id(), id('3'));
    EXPECT_EQ(repo.countPhotosThrough(id('2'), filter), 2u);
    EXPECT_EQ(repo.metadataFacetOptions(Field::CameraMake, collection.id),
        (std::vector<std::string> { "Nikon" }));
    EXPECT_EQ(repo.metadataFacetOptions(Field::Keyword, collection.id),
        (std::vector<std::string> { "Street" }));
    for (const auto& query : { "sunset", "winter sunset", "absent" }) {
        filter.metadata.descriptive = DescriptiveSearch(query);
        const auto counts = repo.metadataFilterCounts(filter);
        const int matched = std::string_view(query) == "absent" ? 0 : 1;
        EXPECT_EQ(counts.matched, matched);
        EXPECT_EQ(counts.knownNonMatch, 2 - matched);
        EXPECT_EQ(counts.unknown, 1);
    }
    filter.metadata = { "nikon", "d40", "street", "2026-11-01", "2026-11-01",
        DescriptiveSearch("winter sunset") };
    auto counts = repo.metadataFilterCounts(filter);
    EXPECT_EQ(counts.matched, 1);
    EXPECT_EQ(counts.knownNonMatch, 1);
    EXPECT_EQ(counts.unknown, 1);
    filter.metadata.descriptive = DescriptiveSearch("summer");
    counts = repo.metadataFilterCounts(filter);
    EXPECT_EQ(counts.matched, 0);
    EXPECT_EQ(counts.knownNonMatch, 2);
    EXPECT_EQ(counts.unknown, 1);
}

namespace {
    PhotoId captureFixtureId(int number)
    {
        return *PhotoId::parse("00000000-0000-0000-0000-000000000" + std::to_string(100 + number));
    }

    std::vector<PhotoId> capturePageIds(const std::vector<CatalogPhotoSummary>& photos)
    {
        std::vector<PhotoId> ids;
        for (const auto& photo : photos)
            ids.push_back(photo.photo.id());
        return ids;
    }

    std::vector<PhotoId> captureFixtureIds(const std::vector<int>& numbers)
    {
        std::vector<PhotoId> ids;
        for (auto number : numbers)
            ids.push_back(captureFixtureId(number));
        return ids;
    }
}

TEST(CaptureDateSort, PaginatesExactLocalTimeTiesAndUndatedInBothDirections)
{
    TemporaryCatalog temp;
    const auto verify = [](SqliteCatalogRepository& repo) {
        for (const auto order :
            { LibraryPhotoOrder::CaptureOldestFirst, LibraryPhotoOrder::CaptureNewestFirst }) {
            CatalogPhotoFilter filter;
            filter.order = order;
            const auto expected = captureFixtureIds(order == LibraryPhotoOrder::CaptureOldestFirst
                    ? std::vector<int> { 15, 14, 12, 10, 8, 6, 4, 5, 7, 9, 11, 13, 16, 17, 18, 19,
                          20, 1, 2, 3, 21, 22 }
                    : std::vector<int> { 20, 19, 13, 16, 17, 18, 4, 5, 7, 9, 11, 6, 8, 10, 12, 14,
                          15, 1, 2, 3, 21, 22 });
            EXPECT_EQ(capturePageIds(repo.listPhotoSummaries(100, { }, filter)), expected);
            for (std::uint32_t size : { 1u, 2u, 3u, 7u }) {
                std::vector<PhotoId> ids;
                std::optional<CatalogPhotoCursor> cursor;
                do {
                    const auto page = repo.listPhotoSummaries(size, cursor, filter);
                    if (page.empty())
                        break;
                    const auto next = capturePageIds(page);
                    ids.insert(ids.end(), next.begin(), next.end());
                    cursor = page.back().cursor();
                    EXPECT_EQ(repo.countPhotosThrough(cursor->photo, filter), ids.size());
                    ASSERT_LE(ids.size(), expected.size());
                } while (cursor);
                EXPECT_EQ(ids, expected);
            }
            filter.metadata.fromDate = "2026-12-04";
            filter.metadata.throughDate = "2026-12-04";
            auto localDay = expected;
            localDay.erase(std::remove_if(localDay.begin(), localDay.end(),
                               [](const PhotoId& id) {
                                   return id == captureFixtureId(15) || id == captureFixtureId(20)
                                       || id == captureFixtureId(21) || id == captureFixtureId(22)
                                       || id == captureFixtureId(1) || id == captureFixtureId(2)
                                       || id == captureFixtureId(3);
                               }),
                localDay.end());
            EXPECT_EQ(capturePageIds(repo.listPhotoSummaries(100, { }, filter)), localDay);
            EXPECT_EQ(repo.metadataFilterCounts(filter).matched, 15);
        }
    };
    {
        auto library = LibrarySession::create(temp.catalog);
        SqliteCatalogRepository repo(temp.catalog);
        const std::array dates { "", "", "", "2026-12-04T10:00:00.10-08:00",
            "2026-12-04T10:00:00.1", "2026-12-04T10:00:00.09",
            "2026-12-04T10:00:00.100000000000000000+05:00", "2026-12-04T10:00:00.01Z",
            "2026-12-04T10:00:00.1Z", "2026-12-04T10:00:00.001", "2026-12-04T10:00:00.10000",
            "2026-12-04T09:00:00-08:00", "2026-12-04T10:00:00.9", "2026-12-04",
            "2026-12-03T23:59:59.9-08:00", "2026-12-04T10:00:00.9", "2026-12-04T10:00:00.9",
            "2026-12-04T10:00:00.9", "2026-12-04T11:00:00+05:00", "2026-12-05T00:00:00+14:00", "",
            "2026-12-04T29:00:00" };
        for (int n = static_cast<int>(dates.size()); n >= 1; --n) {
            const Photo photo { captureFixtureId(n) };
            const auto jpeg = testAsset(photo, "off-disk.jpg");
            repo.addPhotoWithAssets(photo, { jpeg });
            if (n == 1)
                saveFixture(repo, jpeg, { }, MetadataStatus::Absent);
            else if (n == 3)
                saveFixture(repo, jpeg, { }, MetadataStatus::Malformed);
            else if (n == 21)
                repo.setAssetMetadataUnavailable(jpeg, true);
            else if (n != 2 && n != 22)
                saveFixture(repo, jpeg, { metadataValue(Field::Captured, dates[n - 1]) });
            else if (n == 22)
                repo.saveAssetMetadata(jpeg,
                    { jpeg.id(), jpeg.fingerprint().contentHash, metadataDiscoveryVersion + 1,
                        { MetadataStatus::Ready,
                            { metadataValue(Field::Captured, dates[n - 1]) } } });
        }
        verify(repo);
        SqliteDatabase legacy(temp.catalog);
        dropCaptureOrderStorage(legacy);
        legacy.execute("PRAGMA user_version = 19;");
    }
    SqliteCatalogRepository migrated(temp.catalog);
    const RestoreTimezone original;
    for (const auto zone : { "UTC0", "PST8PDT", "JST-9" }) {
        setTimezone(zone);
        verify(migrated);
    }
    EXPECT_EQ(captureLocalOrderKeyV1("2026-12-04T10:00:00.100000000000000001"),
        "2026-12-04T10:00:00.100000000000000001");
    EXPECT_TRUE(captureLocalOrderKeyV1("2026-12-04T29:00:00").empty());
}

TEST(CaptureDateSort, SharesResolverAndRefreshesAcrossSourceAndMetadataChanges)
{
    TemporaryCatalog temp;
    auto library = LibrarySession::create(temp.catalog);
    SqliteCatalogRepository repo(temp.catalog);
    const Photo rawPhoto { captureFixtureId(1) };
    const Photo jpegPhoto { captureFixtureId(2) };
    auto raw = testAsset(rawPhoto, "raw.NEF");
    const auto companion = testAsset(rawPhoto, "raw.jpg", AssetRole::Companion,
        *AssetId::parse("00000000-0000-0000-0000-000000000001"));
    const auto other = testAsset(rawPhoto, "other.jpg", AssetRole::Companion,
        *AssetId::parse("00000000-0000-0000-0000-000000000002"));
    auto jpeg = testAsset(jpegPhoto, "standalone.jpg");
    raw.setPath(temp.directory / "raw.NEF");
    jpeg.setPath(temp.jpeg);
    const auto xmp = temp.directory / "raw.xmp";
    const auto packet = xmpPacket("<exif:DateTimeOriginal>1900-01-01T00:00:00</exif:DateTimeOriginal>"
        "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">Sidecar title</rdf:li></rdf:Alt></dc:title>");
    {
        std::ofstream rawFile(raw.path(), std::ios::binary);
        rawFile << "sensor fixture bytes";
        std::ofstream sidecar(xmp, std::ios::binary);
        sidecar << packet;
        temp.write(metadataJpeg(metadataExif()));
    }
    const Sha256FileHasher hasher;
    const std::array before { hasher.hashFile(raw.path()), hasher.hashFile(jpeg.path()), hasher.hashFile(xmp) };
    repo.addPhotoWithAssets(rawPhoto, { raw, companion, other });
    repo.addPhotoWithAssets(jpegPhoto, { jpeg });
    saveFixture(repo, jpeg, { metadataValue(Field::Captured, "2026-01-02") });
    saveFixture(repo, other, { metadataValue(Field::Captured, "1980-01-01") });
    saveFixture(repo, companion, { metadataValue(Field::Captured, "2026-01-03") });
    CatalogPhotoFilter filter;
    filter.order = LibraryPhotoOrder::CaptureOldestFirst;
    const auto page = [&] { return repo.listPhotoSummaries(2, { }, filter); };
    EXPECT_EQ(capturePageIds(page()), captureFixtureIds({ 2, 1 }));
    discoverXmpSidecar(*library, raw, true);
    ASSERT_TRUE(library->sidecarMetadata(raw));
    EXPECT_EQ(library->sidecarMetadata(raw)->metadata.status, SidecarStatus::Ready);
    EXPECT_EQ(capturePageIds(page()), captureFixtureIds({ 2, 1 }));
    const auto variant = library->variantsForPhoto(rawPhoto.id()).front();
    repo.saveAssetMetadata(raw,
        { raw.id(), raw.fingerprint().contentHash, rawMetadataDiscoveryVersion,
            { MetadataStatus::Ready, { metadataValue(Field::Captured, "2026-01-01T11:00:00") } },
            MetadataContainer::Raw });
    EXPECT_EQ(capturePageIds(page()), captureFixtureIds({ 1, 2 }));
    repo.setAssetMetadataUnavailable(raw, true);
    EXPECT_EQ(capturePageIds(page()), captureFixtureIds({ 2, 1 }));
    repo.setAssetMetadataUnavailable(companion, true);
    ASSERT_EQ(page().back().photo.id(), rawPhoto.id());
    EXPECT_TRUE(page().back().localCaptureKey.empty());
    repo.setAssetMetadataUnavailable(raw, false);
    EXPECT_EQ(capturePageIds(page()), captureFixtureIds({ 1, 2 }));
    {
        SqliteDatabase database(temp.catalog);
        auto revision
            = database.prepare("UPDATE assets SET content_hash = zeroblob(32) WHERE id = ?1");
        revision.bindText(1, raw.id().toString());
        (void)revision.step();
    }
    EXPECT_EQ(capturePageIds(page()), captureFixtureIds({ 2, 1 }));
    EXPECT_TRUE(page().back().localCaptureKey.empty());
    EXPECT_EQ(library->variant(variant.key.id).recipe, variant.recipe);
    EXPECT_EQ((std::array { hasher.hashFile(raw.path()), hasher.hashFile(jpeg.path()),
                  hasher.hashFile(xmp) }), before);
}

TEST(CaptureDateSort, ComposesWithOverlappingCollectionsFacetsAndSearch)
{
    SqliteCatalogRepository repo(SqliteDatabase::inMemory());
    const auto small = repo.createCollection("Small");
    const auto large = repo.createCollection("Large");
    for (int n = 1; n <= 12; ++n) {
        const Photo photo { captureFixtureId(n) };
        const auto asset = testAsset(photo, "overlap.jpg");
        repo.addPhotoWithAssets(photo, { asset });
        if (n != 5)
            saveFixture(repo, asset,
                { metadataValue(Field::CameraMake, "Nikon"),
                    metadataValue(Field::CameraModel, n % 2 == 0 ? "D40" : "D50"),
                    metadataValue(Field::Keyword, n < 9 ? "Street" : "Home"),
                    metadataValue(Field::Title, n < 11 ? "Winter sunset" : "Elsewhere"),
                    metadataValue(Field::Captured,
                        "2026-12-" + std::to_string(20 - n) + "T23:30:00-08:00") });
    }
    repo.addCollectionPhotos(small.id, captureFixtureIds({ 1, 2, 5, 7 }));
    repo.addCollectionPhotos(large.id, captureFixtureIds({ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 }));
    CatalogPhotoFilter filter;
    filter.order = LibraryPhotoOrder::CaptureOldestFirst;
    filter.collection = small.id;
    EXPECT_EQ(capturePageIds(repo.listPhotoSummaries(100, { }, filter)),
        captureFixtureIds({ 7, 2, 1, 5 }));
    filter.collection = large.id;
    filter.metadata = { "nikon", "d40", "street", "2026-12-12", "2026-12-18",
        DescriptiveSearch("winter sunset") };
    EXPECT_EQ(capturePageIds(repo.listPhotoSummaries(100, { }, filter)),
        captureFixtureIds({ 8, 6, 4, 2 }));
    const auto counts = repo.metadataFilterCounts(filter);
    EXPECT_EQ(counts.matched, 4);
    EXPECT_EQ(counts.unknown, 1);
    EXPECT_EQ(counts.knownNonMatch, 5);
    filter.order = LibraryPhotoOrder::ByPhotoId;
    EXPECT_EQ(capturePageIds(repo.listPhotoSummaries(100, { }, filter)),
        captureFixtureIds({ 2, 4, 6, 8 }));
    EXPECT_EQ(repo.metadataFilterCounts(filter).matched, counts.matched);
    EXPECT_EQ(repo.metadataFilterCounts(filter).unknown, counts.unknown);
}

TEST(MetadataFilter, MeasuresIndexedQueryOnTenThousandPhotos)
{
    SqliteCatalogRepository catalog(SqliteDatabase::inMemory());
    std::array<std::vector<PhotoId>, 3> members;
    int facetMatches = 0;
    int searchMatches = 0;
    int combinedMatches = 0;
    int unknownMembers = 0;
    for (int i = 0; i < 10000; ++i) {
        const Photo photo { PhotoId::generate() };
        const auto asset = testAsset(photo, "fixture.jpg");
        catalog.addPhotoWithAssets(photo, { asset });
        if (i % 200 == 1)
            members[0].push_back(photo.id());
        if (i % 7 == 0)
            members[1].push_back(photo.id());
        if (i % 10 != 9)
            members[2].push_back(photo.id());
        if (i % 7 == 0) {
            const bool discovered = i % 10 != 0;
            const bool facet = i % 6 == 0;
            const bool search = i % 4 == 0;
            unknownMembers += !discovered;
            facetMatches += discovered && facet;
            searchMatches += discovered && search;
            combinedMatches += discovered && facet && search;
        }
        if (i % 10 != 0) {
            std::vector<MetadataValue> values { metadataValue(Field::CameraMake, "NIKON"),
                metadataValue(Field::CameraModel, i % 3 == 0 ? "D40" : "D50"),
                metadataValue(Field::Keyword, i % 2 == 0 ? "Street" : "Portrait"),
                metadataValue(Field::Title, i % 4 == 0 ? "Winter sunset" : "City sunset"),
                metadataValue(Field::Caption, "Photographs from the river crossing"),
                metadataValue(Field::Creator, u8"Marta Szab\u00f3"),
                metadataValue(Field::Copyright, i % 101 == 0 ? "Archive" : "Contributor") };
            if (i % 13 != 0) {
                const auto twoDigits
                    = [](int value) { return std::to_string(value + 100).substr(1); };
                values.push_back(metadataValue(Field::Captured,
                    "2026-" + twoDigits((i / 28) % 12 + 1) + "-" + twoDigits(i % 28 + 1) + "T"
                        + twoDigits((i / 336) % 4 + 8) + ":30:00.05" + (i % 2 ? "-05:00" : "")));
            }
            saveFixture(catalog, asset, std::move(values));
        }
    }
    CatalogPhotoFilter filter;
    filter.metadata = { "nikon", "D40", "street", { }, { } };
    const auto start = std::chrono::steady_clock::now();
    const auto page = catalog.listPhotoSummaries(100, { }, filter);
    const auto paged = std::chrono::steady_clock::now();
    const auto counts = catalog.metadataFilterCounts(filter);
    const auto counted = std::chrono::steady_clock::now();
    EXPECT_EQ(page.size(), 100u);
    EXPECT_EQ(counts.matched, 1333);
    EXPECT_EQ(counts.unknown, 1000);
    EXPECT_EQ(counts.knownNonMatch, 7667);
    filter.metadata = { };
    for (const auto& [text, expected] :
        std::array { std::pair { "sunset", 9000 }, std::pair { "sunset winter", 2000 },
            std::pair { "Archive", 90 }, std::pair { "unrecorded", 0 } }) {
        filter.metadata.descriptive = DescriptiveSearch(text);
        const auto before = std::chrono::steady_clock::now();
        const auto searchPage = catalog.listPhotoSummaries(100, { }, filter);
        const auto afterPage = std::chrono::steady_clock::now();
        const auto totals = catalog.metadataFilterCounts(filter);
        const auto end = std::chrono::steady_clock::now();
        using Micros = std::chrono::microseconds;
        EXPECT_EQ(totals.matched, expected);
        EXPECT_EQ(totals.knownNonMatch, 9000 - expected);
        EXPECT_EQ(totals.unknown, 1000);
        EXPECT_EQ(searchPage.size(), static_cast<std::size_t>(std::min(expected, 100)));
        std::cout << "Descriptive search, 10,000 photos, [" << text << "], first page: "
                  << std::chrono::duration_cast<Micros>(afterPage - before).count()
                  << " us, exact counts: "
                  << std::chrono::duration_cast<Micros>(end - afterPage).count() << " us\n";
    }
    const auto micros = [](auto delta) {
        return std::chrono::duration_cast<std::chrono::microseconds>(delta).count();
    };
    const auto qualify = [&](const char* label, int expected, int unknown = 0) {
        const auto started = std::chrono::steady_clock::now();
        const auto collectionPage = catalog.listPhotoSummaries(100, { }, filter);
        const auto collectionPaged = std::chrono::steady_clock::now();
        if (filter.metadata.active()) {
            const auto scoped = catalog.metadataFilterCounts(filter);
            EXPECT_EQ(scoped.matched, expected);
            EXPECT_EQ(scoped.unknown, unknown);
            EXPECT_EQ(
                scoped.knownNonMatch, static_cast<int>(members[1].size()) - expected - unknown);
        }
        else {
            EXPECT_EQ(catalog.collectionPhotoCount(*filter.collection), expected);
        }
        const auto collectionCounted = std::chrono::steady_clock::now();
        EXPECT_EQ(collectionPage.size(), static_cast<std::size_t>(std::min(100, expected)));
        std::cout << "Manual collections, 10,000 photos, [" << label
                  << "], first page: " << micros(collectionPaged - started)
                  << " us, exact count: " << micros(collectionCounted - collectionPaged) << " us\n";
    };
    filter.metadata = { };
    const std::array names { "Small", "Medium", "Large" };
    for (std::size_t i = 0; i < names.size(); ++i) {
        filter.collection = catalog.createCollection(names[i]).id;
        catalog.addCollectionPhotos(*filter.collection, members[i]);
        qualify(names[i], static_cast<int>(members[i].size()));
    }
    const auto collections = catalog.listCollections();
    const auto medium = std::find_if(collections.begin(), collections.end(),
        [](const Collection& collection) { return collection.name.display == "Medium"; });
    ASSERT_NE(medium, collections.end());
    filter.collection = medium->id;
    filter.metadata = { "nikon", "D40", "street", { }, { } };
    qualify("Medium plus facets", facetMatches, unknownMembers);
    filter.metadata = { };
    filter.metadata.descriptive = DescriptiveSearch("winter sunset");
    qualify("Medium plus search", searchMatches, unknownMembers);
    filter.metadata.cameraModel = "D40";
    filter.metadata.flatKeyword = "street";
    qualify("Medium plus search and facets", combinedMatches, unknownMembers);
    filter.order = LibraryPhotoOrder::CaptureNewestFirst;
    qualify("Capture medium search and facets", combinedMatches, unknownMembers);
    filter.metadata.cameraModel.clear();
    filter.metadata.flatKeyword.clear();
    qualify("Capture medium search", searchMatches, unknownMembers);
    filter.metadata = { "nikon", "D40", "street", { }, { } };
    qualify("Capture medium facets", facetMatches, unknownMembers);
    filter.metadata = { };
    qualify("Capture medium", static_cast<int>(members[1].size()));
    filter.collection.reset();
    for (const auto& [order, label] :
        std::array { std::pair { LibraryPhotoOrder::ByPhotoId, "Photo ID" },
            std::pair { LibraryPhotoOrder::CaptureOldestFirst, "Oldest" },
            std::pair { LibraryPhotoOrder::CaptureNewestFirst, "Newest" } }) {
        filter.order = order;
        const auto prefix = catalog.listPhotoSummaries(8500, { }, filter);
        ASSERT_EQ(prefix.size(), 8500u);
        for (std::size_t boundary : { 0u, 100u, 5000u, 8500u }) {
            const auto start = std::chrono::steady_clock::now();
            const auto result = catalog.listPhotoSummaries(100,
                boundary ? std::optional { prefix[boundary - 1].cursor() } : std::nullopt, filter);
            const auto elapsed = std::chrono::steady_clock::now() - start;
            ASSERT_EQ(result.size(), 100u);
            if (boundary + result.size() <= prefix.size()) {
                EXPECT_EQ(result.front().photo.id(), prefix[boundary].photo.id());
                EXPECT_EQ(result.back().photo.id(), prefix[boundary + 99].photo.id());
            }
            std::cout << "Capture date sort, 10,000 photos, [" << label << "], after " << boundary
                      << ": " << micros(elapsed) << " us\n";
        }
    }
    std::cout << "Metadata filter, 10,000 photos, first 100 results: " << micros(paged - start)
              << " us, complete counts: " << micros(counted - paged) << " us\n";

    const auto roll = catalog.createFilmRoll({"36-frame roll", "HP5", "35 mm", 400, {}});
    const std::vector<PhotoId> rollPhotos(members[0].begin(), members[0].begin()+36);
    const auto rollStart = std::chrono::steady_clock::now();
    catalog.assignFilmRoll(roll.id, rollPhotos, false);
    std::vector<FrameAssignment> assignments;
    for(std::size_t i=0;i<rollPhotos.size();++i)
        assignments.push_back({rollPhotos[i], {}, static_cast<int>(i+1)});
    catalog.setFilmRollFrames(roll.id, assignments);
    const auto rollNumbered = std::chrono::steady_clock::now();
    filter = {};
    filter.roll = roll.id;
    const auto rollPage = catalog.listPhotoSummaries(36, {}, filter);
    const auto rollPaged = std::chrono::steady_clock::now();
    filter.metadata.descriptive = DescriptiveSearch("sunset");
    EXPECT_EQ(catalog.metadataFilterCounts(filter).matched,36);
    EXPECT_EQ(catalog.listPhotoSummaries(36,{},filter).size(),36u);
    const auto rollSearched = std::chrono::steady_clock::now();
    ASSERT_EQ(rollPage.size(),36u);
    EXPECT_EQ(rollPage.front().photo.id(),rollPhotos.front());
    EXPECT_EQ(rollPage.back().photo.id(),rollPhotos.back());
    std::cout << "Film roll, 10,000 photos, assign and number 36: " << micros(rollNumbered-rollStart)
              << " us, browse: " << micros(rollPaged-rollNumbered)
              << " us, search and count: " << micros(rollSearched-rollPaged) << " us\n";

    auto editSource = catalog.findVariantsForPhoto(rollPhotos.front()).front();
    editSource.recipe.exposure = ExposureAdjustment(15);
    editSource.recipe.highlightsShadows = HighlightsShadows(-20, 30);
    const EditClipboard clipboard(editSource, {true, true, true, true, true, true, true, false});
    for (const auto& photos : {rollPhotos, members[2]}) {
        const auto reviewStart = std::chrono::steady_clock::now();
        std::vector<VariantRecipeChange> changes;
        for (const auto& photo : photos) {
            const auto target = catalog.findVariantsForPhoto(photo).front();
            changes.push_back({target, clipboard.paste(target), {}});
        }
        const auto reviewed = std::chrono::steady_clock::now();
        EditHistory history;
        auto entry = history.prepare("Paste edits", changes);
        catalog.applyVariantRecipes(changes);
        history.record(std::move(entry));
        const auto committed = std::chrono::steady_clock::now();
        EXPECT_EQ(catalog.findVariant(changes.back().expected.key.id)->recipe, changes.back().replacement);
        std::cout << "Edit paste, 10,000-photo catalog, " << changes.size() << " targets: review "
                  << micros(reviewed-reviewStart) << " us, commit " << micros(committed-reviewed) << " us\n";
        const auto* undo = history.nextUndo();
        ASSERT_TRUE(undo);
        std::vector<VariantRecipeChange> restoration;
        restoration.reserve(undo->changes.size());
        for (const auto& item : undo->changes) {
            auto expected = item.before;
            expected.recipe = item.after;
            restoration.push_back({std::move(expected), item.before.recipe, {}});
        }
        catalog.applyVariantRecipes(restoration, {}, RecipeChangePurpose::HistoryRestore);
        history.didUndo();
        const auto undone = std::chrono::steady_clock::now();
        for (const auto& item : undo->changes)
            EXPECT_EQ(catalog.findVariant(item.before.key.id)->recipe, item.before.recipe);
        const auto redoStart = std::chrono::steady_clock::now();
        restoration.clear();
        for (const auto& item : history.nextRedo()->changes)
            restoration.push_back({item.before, item.after, {}});
        catalog.applyVariantRecipes(restoration, {}, RecipeChangePurpose::HistoryRestore);
        history.didRedo();
        const auto redone = std::chrono::steady_clock::now();
        std::cout << "Undo history, 10,000-photo catalog, " << undo->changes.size()
                  << " changed targets: undo " << micros(undone-committed) << " us, redo "
                  << micros(redone-redoStart) << " us, retained " << history.retainedBytes() << " bytes\n";
    }
}

TEST(RawMetadataResolution, ResolvesEachFieldAndRetainsCompanionCandidates)
{
    SqliteCatalogRepository catalog(SqliteDatabase::inMemory());
    const Photo photo { PhotoId::generate() };
    const auto raw = testAsset(photo, "camera.NEF");
    const auto jpeg = testAsset(photo, "camera.jpg", AssetRole::Companion,
        *AssetId::parse("00000000-0000-0000-0000-000000000001"));
    const auto alternate = testAsset(photo, "alternate.jpg", AssetRole::Companion,
        *AssetId::parse("00000000-0000-0000-0000-000000000002"));
    catalog.addPhotoWithAssets(photo, { raw, alternate, jpeg });
    saveFixture(catalog, alternate, { metadataValue(Field::CameraMake, "Alternate") });
    saveFixture(catalog, jpeg,
        { metadataValue(Field::CameraMake, "Camera A"),
            metadataValue(Field::CameraModel, "Shared model"),
            metadataValue(Field::Captured, "2026-11-27T12:00:00"),
            metadataValue(Field::Keyword, "Street") });
    EXPECT_EQ(catalog.metadataJpeg(photo.id()), jpeg.id());
    CatalogPhotoFilter filter;
    filter.metadata.cameraMake = "camera a";
    EXPECT_EQ(catalog.metadataFilterCounts(filter).matched, 1);
    const auto saveRaw
        = [&](std::vector<MetadataValue> values, MetadataStatus status = MetadataStatus::Ready,
              int version = rawMetadataDiscoveryVersion) {
              for (auto& field : values)
                  field.winner.standard = field.field == Field::Captured ? MetadataStandard::Exif
                                                                         : MetadataStandard::LibRaw;
              catalog.saveAssetMetadata(raw,
                  { raw.id(), raw.fingerprint().contentHash, version, { status, std::move(values) },
                      MetadataContainer::Raw });
          };
    auto make = metadataValue(Field::CameraMake, "Camera B");
    auto model = metadataValue(Field::CameraModel, "Shared model");
    saveRaw({ make, model });
    EXPECT_EQ(catalog.metadataFilterCounts(filter).knownNonMatch, 1);
    filter.metadata.cameraMake = "camera b";
    filter.metadata.flatKeyword = "street";
    filter.metadata.fromDate = "2026-11-27";
    filter.metadata.throughDate = "2026-11-27";
    EXPECT_EQ(catalog.listPhotoSummaries(10, { }, filter).size(), 1u);
    auto fields = catalog.resolvedCaptureMetadata(photo.id());
    ASSERT_EQ(fields.size(), 3u);
    EXPECT_EQ(fields[0].selected.asset, jpeg.id());
    EXPECT_EQ(fields[0].selected.container, MetadataContainer::Jpeg);
    EXPECT_EQ(fields[1].selected.asset, raw.id());
    EXPECT_EQ(fields[1].selected.container, MetadataContainer::Raw);
    EXPECT_TRUE(fields[1].selected.value.conflict);
    ASSERT_TRUE(fields[1].companion);
    EXPECT_EQ(fields[1].companion->asset, jpeg.id());
    EXPECT_EQ(fields[1].companion->value.value, "Camera A");
    EXPECT_FALSE(fields[2].selected.value.conflict);
    EXPECT_TRUE(fields[2].companion);

    saveRaw({ make, metadataValue(Field::CameraModel, "Native model"),
                metadataValue(Field::Captured, "2026-11-28T10:30:00+03:00") },
        MetadataStatus::Malformed);
    EXPECT_TRUE(catalog.listPhotoSummaries(10, { }, filter).empty());
    fields = catalog.resolvedCaptureMetadata(photo.id());
    ASSERT_EQ(fields.size(), 3u);
    EXPECT_TRUE(fields[0].selected.value.conflict);
    EXPECT_TRUE(fields[2].selected.value.conflict);
    EXPECT_EQ(fields[0].selected.asset, raw.id());
    EXPECT_EQ(fields[0].selected.value.winner.standard, MetadataStandard::Exif);

    catalog.setAssetMetadataUnavailable(raw, true);
    filter.metadata.cameraMake = "camera a";
    EXPECT_EQ(catalog.metadataFilterCounts(filter).matched, 1);
    catalog.setAssetMetadataUnavailable(jpeg, true);
    EXPECT_EQ(catalog.metadataFilterCounts(filter).unknown, 1);
    filter.metadata = { };
    filter.metadata.cameraMake = "camera b";
    saveRaw({ make });
    EXPECT_EQ(catalog.metadataFilterCounts(filter).matched, 1);
    saveRaw({ make }, MetadataStatus::Ready, rawMetadataDiscoveryVersion + 1);
    EXPECT_EQ(catalog.metadataFilterCounts(filter).unknown, 1);
    catalog.setAssetMetadataUnavailable(jpeg, false);
    EXPECT_EQ(catalog.metadataFilterCounts(filter).knownNonMatch, 1);
}

TEST(RawCaptureSettings, PreservesSchema14IdentityAndResolvesCurrentSettings)
{
    TemporaryCatalog temp;
    const Photo photo { PhotoId::generate() };
    const auto raw = testAsset(photo, "capture.DNG");
    const auto jpeg = testAsset(photo, "capture.jpg", AssetRole::Companion,
        *AssetId::parse("00000000-0000-0000-0000-000000000001"));
    const auto alternate = testAsset(photo, "alternate.jpg", AssetRole::Companion,
        *AssetId::parse("00000000-0000-0000-0000-000000000002"));
    auto sensitivity = metadataValue(Field::Iso, "400");
    sensitivity.sensitivityKind = SensitivityKind::RecommendedExposure;
    const auto rawMake = metadataValue(Field::CameraMake, "Native");
    const auto saveRaw = [&](SqliteCatalogRepository& catalog, int version,
                             std::vector<MetadataValue> values, bool settingsMalformed = false) {
        catalog.saveAssetMetadata(raw,
            { raw.id(), raw.fingerprint().contentHash, version,
                { MetadataStatus::Ready, std::move(values), settingsMalformed },
                MetadataContainer::Raw });
    };
    const auto path = temp.directory / "capture.db";
    {
        const auto created = LibrarySession::create(path);
        SqliteCatalogRepository catalog(path);
        catalog.addPhotoWithAssets(photo, { raw, jpeg, alternate });
        saveFixture(catalog, jpeg,
            { metadataValue(Field::ExposureTime, "4/1000"), metadataValue(Field::Aperture, "28/10"),
                metadataValue(Field::Iso, "400"), metadataValue(Field::FocalLength, "40") });
        saveFixture(catalog, alternate, { metadataValue(Field::FocalLength, "200") });
        saveRaw(catalog, 1, { rawMake, metadataValue(Field::FocalLength, "300") });
    }
    {
        SqliteDatabase database(path);
        dropCaptureSettingsStorage(database);
        database.execute("PRAGMA user_version = 14;");
    }
    CatalogPhotoFilter filter;
    filter.metadata.cameraMake = "native";
    {
        SqliteCatalogRepository catalog(path);
        EXPECT_EQ(catalog.metadataFilterCounts(filter).matched, 1);
        const auto old = catalog.resolvedCaptureMetadata(photo.id());
        ASSERT_EQ(old.size(), 5u);
        EXPECT_EQ(old.front().selected.asset, raw.id());
        EXPECT_EQ(old.back().selected.asset, jpeg.id());
        EXPECT_EQ(old.back().selected.value.value, "40");
        auto apex = metadataValue(Field::Aperture, "2.800000001");
        apex.winner.property = "ExifIFD:ApertureValue (APEX)";
        saveRaw(catalog, rawMetadataDiscoveryVersion,
            { rawMake, metadataValue(Field::ExposureTime, "1/250"), apex, sensitivity }, true);
    }
    SqliteCatalogRepository catalog(path);
    EXPECT_EQ(catalog.metadataFilterCounts(filter).matched, 1);
    const auto snapshot = catalog.findAssetMetadata(raw.id());
    ASSERT_TRUE(snapshot);
    EXPECT_TRUE(snapshot->metadata.captureSettingsMalformed);
    filter.metadata.fromDate = "2026-01-01";
    EXPECT_EQ(catalog.metadataFilterCounts(filter).knownNonMatch, 1);
    EXPECT_EQ(catalog.metadataFilterCounts(filter).unknown, 0);
    const auto resolved = catalog.resolvedCaptureMetadata(photo.id());
    ASSERT_EQ(resolved.size(), 5u);
    for (const auto index : { 1u, 2u, 3u }) {
        EXPECT_EQ(resolved[index].selected.asset, raw.id());
        ASSERT_TRUE(resolved[index].companion);
        EXPECT_EQ(resolved[index].companion->asset, jpeg.id());
        EXPECT_EQ(resolved[index].selected.value.conflict, index == 3);
    }
    EXPECT_EQ(resolved[3].selected.value.sensitivityKind, SensitivityKind::RecommendedExposure);
    EXPECT_EQ(resolved[3].companion->value.sensitivityKind, SensitivityKind::Legacy);
    EXPECT_EQ(resolved[4].selected.asset, jpeg.id());
    EXPECT_FALSE(resolved[4].companion);
    EXPECT_EQ(resolved[4].selected.value.value, "40");
    catalog.setAssetMetadataUnavailable(raw, true);
    const auto fallback = catalog.resolvedCaptureMetadata(photo.id());
    ASSERT_EQ(fallback.size(), 4u);
    EXPECT_EQ(fallback.front().selected.asset, jpeg.id());
    catalog.setAssetMetadataUnavailable(jpeg, true);
    EXPECT_TRUE(catalog.resolvedCaptureMetadata(photo.id()).empty());
}

TEST(RawLensMetadata, QualifiesOnlyUniqueContextualSyntheticIds)
{
    const std::vector<VendorLensCandidate> candidates { { "Fixture vendor", 17, 1, 2, "Model A" },
        { "Fixture vendor", 17, 1, 3, "Model B" }, { "Fixture vendor", 18, 1, 2, "Model C" },
        { "Fixture vendor", 18, 1, 2, "Model D" }, { "Other vendor", 17, 1, 2, "Model E" } };
    const auto unique = qualifyVendorLens("Fixture vendor", 17, 1, 2, false, candidates);
    EXPECT_EQ(unique.identity, LensIdentity::QualifiedId);
    EXPECT_EQ(unique.model, "Model A");
    EXPECT_EQ(qualifyVendorLens("Fixture vendor", 17, 1, 3, false, candidates).model, "Model B");
    EXPECT_EQ(qualifyVendorLens("Fixture vendor", 17, 1, 0, false, candidates).identity,
        LensIdentity::Ambiguous);
    EXPECT_EQ(qualifyVendorLens("Fixture vendor", 17, 1, 2, true, candidates).identity,
        LensIdentity::Ambiguous);
    EXPECT_EQ(qualifyVendorLens("Fixture vendor", 18, 1, 2, false, candidates).identity,
        LensIdentity::Ambiguous);
    EXPECT_EQ(qualifyVendorLens("Fixture vendor", 17, 1, 2, false, { }).identity,
        LensIdentity::UnqualifiedId);
}

TEST(RawLensMetadata, MigratesAndResolvesPairsWithoutMixingIncompatibleSources)
{
    TemporaryCatalog temp;
    const Photo photo { PhotoId::generate() };
    const auto raw = testAsset(photo, "lens.DNG");
    const auto jpeg = testAsset(photo, "lens.jpg", AssetRole::Companion,
        *AssetId::parse("00000000-0000-0000-0000-000000000001"));
    const auto other = testAsset(photo, "other.jpg", AssetRole::Companion,
        *AssetId::parse("00000000-0000-0000-0000-000000000002"));
    const auto path = temp.directory / "lens.db";
    {
        const auto created = LibrarySession::create(path);
        SqliteCatalogRepository catalog(path);
        catalog.addPhotoWithAssets(photo, { raw, other, jpeg });
        saveFixture(catalog, jpeg,
            { metadataValue(Field::LensMake, "JPEG Make"),
                metadataValue(Field::LensModel, u8"CAF\u00C9 50") });
        saveFixture(catalog, other,
            { metadataValue(Field::LensMake, "Alternate"),
                metadataValue(Field::LensModel, "Model B") });
        catalog.saveAssetMetadata(raw,
            { raw.id(), raw.fingerprint().contentHash, 2,
                { MetadataStatus::Ready, { metadataValue(Field::FocalLength, "50") } },
                MetadataContainer::Raw });
    }
    {
        SqliteDatabase database(path);
        dropLensEvidenceStorage(database);
        database.execute("PRAGMA user_version = 15;");
    }
    const auto saveRaw = [&](std::vector<MetadataValue> values, LensIdentity identity) {
        SqliteCatalogRepository catalog(path);
        LensEvidence evidence { identity, false,
            { { LensEvidenceKey::LensId, "18446744073709551614" },
                { LensEvidenceKey::AdapterId, "17" }, { LensEvidenceKey::Adapter, "Adapter A" },
                { LensEvidenceKey::TeleconverterId, "24" },
                { LensEvidenceKey::Teleconverter, "1.4x" },
                { LensEvidenceKey::Attachment, "Attachment A" } } };
        catalog.saveAssetMetadata(raw,
            { raw.id(), raw.fingerprint().contentHash, rawMetadataDiscoveryVersion,
                { MetadataStatus::Ready, std::move(values), false, evidence },
                MetadataContainer::Raw });
    };
    SqliteCatalogRepository catalog(path);
    const auto old = catalog.resolvedCaptureMetadata(photo.id());
    ASSERT_EQ(old.size(), 1u);
    EXPECT_EQ(old.front().selected.value.value, "50");
    EXPECT_EQ(old.front().selected.asset, raw.id());
    saveRaw({ metadataValue(Field::LensModel, "Model B") }, LensIdentity::Standard);
    const auto conflict = catalog.resolvedLensMetadata(photo.id());
    ASSERT_EQ(conflict.fields.size(), 1u);
    EXPECT_EQ(conflict.fields.front().selected.asset, raw.id());
    EXPECT_TRUE(conflict.fields.front().selected.value.conflict);
    ASSERT_TRUE(conflict.fields.front().companion);
    EXPECT_EQ(conflict.fields.front().companion->asset, jpeg.id());
    EXPECT_EQ(conflict.fields.front().selected.value.value, "Model B");
    saveRaw({ metadataValue(Field::LensModel, u8"Cafe\u0301 50") }, LensIdentity::Standard);
    const auto agreement = SqliteCatalogRepository(path).resolvedLensMetadata(photo.id());
    ASSERT_EQ(agreement.fields.size(), 2u);
    EXPECT_EQ(agreement.fields[0].selected.asset, jpeg.id());
    EXPECT_EQ(agreement.fields[1].selected.asset, raw.id());
    EXPECT_EQ(agreement.fields[1].selected.value.value, u8"Cafe\u0301 50");
    EXPECT_FALSE(agreement.fields[1].selected.value.conflict);
    saveRaw({ }, LensIdentity::Ambiguous);
    const auto fallback = catalog.resolvedLensMetadata(photo.id());
    ASSERT_TRUE(fallback.raw && fallback.raw->metadata.lens);
    EXPECT_EQ(fallback.raw->metadata.lens->identity, LensIdentity::Ambiguous);
    EXPECT_EQ(fallback.raw->metadata.lens->observations.size(), 6u);
    ASSERT_EQ(fallback.fields.size(), 2u);
    EXPECT_EQ(fallback.fields[1].selected.asset, jpeg.id());
}

TEST(XmpSidecar, ResolvesEveryDescriptiveFieldWithPresenceAndIndependentProvenance)
{
    const auto packet = xmpPacket(R"xml(
        <dc:title><rdf:Alt><rdf:li xml:lang="x-default">Title</rdf:li></rdf:Alt></dc:title>
        <dc:description><rdf:Alt><rdf:li xml:lang="x-default">Caption</rdf:li></rdf:Alt></dc:description>
        <dc:creator><rdf:Seq><rdf:li>Author</rdf:li><rdf:li>Second</rdf:li></rdf:Seq></dc:creator>
        <dc:rights><rdf:Alt><rdf:li xml:lang="x-default">Rights</rdf:li></rdf:Alt></dc:rights>
        <xmp:Rating>4</xmp:Rating><xmp:Label>Red</xmp:Label>
        <dc:subject><rdf:Bag><rdf:li>Caf&#xe9;</rdf:li><rdf:li>CAFE&#x301;</rdf:li></rdf:Bag></dc:subject>
        <exif:FNumber>5/1</exif:FNumber><tiff:Make>Ignored</tiff:Make>
    )xml");
    const auto parsed = readXmpSidecar(packet);
    ASSERT_EQ(parsed.status, SidecarStatus::Ready);
    const std::array expected { "Title", "Caption", "Author", "Rights", "4", "Red", u8"Caf\u00e9" };
    std::string observed;
    for (const auto& value : parsed.values)
        observed += '[' + value.value + ']';
    ASSERT_EQ(parsed.values.size(), expected.size()) << observed;
    const auto empty = readXmpSidecar(xmpPacket(R"xml(
        <dc:title><rdf:Alt/></dc:title><dc:description><rdf:Alt><rdf:li xml:lang="x-default"/></rdf:Alt></dc:description>
        <dc:creator><rdf:Seq/></dc:creator><dc:rights><rdf:Alt/></dc:rights>
        <xmp:Rating/><xmp:Label/><dc:subject><rdf:Bag/></dc:subject>
    )xml"));
    ASSERT_EQ(empty.status, SidecarStatus::Ready);
    ASSERT_EQ(empty.values.size(), expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto logical
            = static_cast<Field>(static_cast<int>(Field::Title) + static_cast<int>(i));
        ASSERT_EQ(parsed.values[i].field, logical);
        EXPECT_EQ(parsed.values[i].value, expected[i]);
        EXPECT_EQ(parsed.values[i].winner.location, MetadataLocation::Sidecar);
        EXPECT_TRUE(empty.values[i].value.empty());
        for (const char* original : { static_cast<const char*>(nullptr), expected[i], "old" }) {
            DiscoveredMetadata base;
            if (original)
                base.values.push_back(metadataValue(logical, original));
            auto resolved = base;
            applyXmpSidecar(resolved,
                { "source.xmp", { }, sidecarDiscoveryVersion,
                    { SidecarStatus::Ready, { parsed.values[i] } } });
            EXPECT_EQ(field(resolved, logical).value, expected[i]);
            EXPECT_EQ(
                field(resolved, logical).conflict, original && std::string_view(original) == "old");
            EXPECT_EQ(resolved.sidecarEmbeddedCandidates.size(), original ? 1u : 0u);
            applyXmpSidecar(base,
                { "source.xmp", { }, sidecarDiscoveryVersion,
                    { SidecarStatus::Ready, { empty.values[i] } } });
            EXPECT_TRUE(field(base, logical).value.empty());
            EXPECT_EQ(field(base, logical).conflict, original != nullptr);
        }
        DiscoveredMetadata fallback { MetadataStatus::Ready,
            { metadataValue(logical, "embedded") } };
        applyXmpSidecar(fallback,
            { "source.xmp", { }, sidecarDiscoveryVersion,
                readXmpSidecar(xmpPacket("<tiff:Make>Ignored</tiff:Make>")) });
        EXPECT_EQ(field(fallback, logical).value, "embedded");
    }
    EXPECT_EQ(readXmpSidecar("<broken").status, SidecarStatus::Malformed);
    EXPECT_EQ(readXmpSidecar(packet.substr(0, packet.size() - 5)).status, SidecarStatus::Malformed);
    EXPECT_EQ(
        readXmpSidecar(xmpPacket("<xmp:Label>\xff</xmp:Label>")).status, SidecarStatus::Malformed);
    EXPECT_EQ(readXmpSidecar("<!DOCTYPE x [<!ENTITY a 'test'>]><x>&a;</x>").status,
        SidecarStatus::Malformed);
    EXPECT_EQ(readXmpSidecar(std::string(maxMetadataHeaderBytes + 1, 'x')).status,
        SidecarStatus::Malformed);
    EXPECT_EQ(
        readXmpSidecar(xmpPacket("<xmp:Rating>99</xmp:Rating>")).status, SidecarStatus::Malformed);
    EXPECT_EQ(readXmpSidecar("<unrelated/>").status, SidecarStatus::Malformed);
    const auto authored = readXmpSidecar(std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>")
        + xmpPacket("<xmp:Label><![CDATA[&#xe9;]]>&#x1F4F7;</xmp:Label>"));
    ASSERT_EQ(authored.status, SidecarStatus::Ready);
    ASSERT_EQ(authored.values.size(), 1u);
    EXPECT_EQ(authored.values.front().value, u8"&#xe9;\U0001F4F7");
}

namespace {
    void writeSidecarFixture(const std::filesystem::path& path, const std::string& bytes)
    {
        std::ofstream file(path, std::ios::binary);
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!file)
            throw std::runtime_error("Could not write XMP test fixture");
    }

    std::string keywordPacket(std::string_view keyword)
    {
        return xmpPacket(std::string("<dc:subject><rdf:Bag><rdf:li>") + std::string(keyword)
            + "</rdf:li></rdf:Bag></dc:subject>");
    }
}

TEST(XmpSidecar, AssociatesExactNamesAndUnambiguousRawStemsOnly)
{
    TemporaryCatalog temp;
    const auto catalogPath = temp.catalog;
    auto library = LibrarySession::create(catalogPath);
    SqliteCatalogRepository repo(catalogPath);
    const Photo rawPhoto { PhotoId::generate() };
    const Photo jpegPhoto { PhotoId::generate() };
    auto raw = testAsset(rawPhoto, "frame.CR3");
    raw.setPath(temp.directory / "frame.CR3");
    auto jpeg = testAsset(jpegPhoto, "frame.JPG");
    jpeg.setPath(temp.directory / "frame.JPG");
    repo.addPhotoWithAssets(rawPhoto, { raw });
    repo.addPhotoWithAssets(jpegPhoto, { jpeg });
    writeSidecarFixture(raw.path(), "RAW source");
    writeSidecarFixture(jpeg.path(), "JPEG source");
    writeSidecarFixture(temp.directory / "frame.txt", "unrelated stem");
    const auto outside = temp.directory / "other";
    std::filesystem::create_directory(outside);
    writeSidecarFixture(outside / "frame.CR3.xmp", keywordPacket("Outside"));
    discoverXmpSidecar(*library, raw, false);
    EXPECT_FALSE(library->sidecarMetadata(raw));
    const auto stem = temp.directory / "frame.XMP";
    writeSidecarFixture(stem, keywordPacket("Stem"));
    discoverXmpSidecar(*library, raw, false);
    discoverXmpSidecar(*library, jpeg, false);
    ASSERT_TRUE(library->sidecarMetadata(raw));
    EXPECT_EQ(library->sidecarMetadata(raw)->path.filename(), stem.filename());
    EXPECT_FALSE(library->sidecarMetadata(jpeg));
    CatalogPhotoFilter keyword;
    keyword.metadata.flatKeyword = "Stem";
    EXPECT_EQ(library->metadataFilterCounts(keyword).matched, 1);
    const auto lowerStem = temp.directory / "frame.xmp";
    if (!std::filesystem::exists(lowerStem)) {
        writeSidecarFixture(lowerStem, keywordPacket("Ambiguous"));
        discoverXmpSidecar(*library, raw, false);
        EXPECT_EQ(library->sidecarMetadata(raw)->metadata.status, SidecarStatus::Ambiguous);
        std::filesystem::remove(lowerStem);
    }
    const auto exact = temp.directory / "frame.CR3.xmp";
    writeSidecarFixture(exact, keywordPacket("Exact"));
    writeSidecarFixture(temp.directory / "frame.JPG.XMP", keywordPacket("JPEG"));
    discoverXmpSidecar(*library, raw, false);
    discoverXmpSidecar(*library, jpeg, false);
    EXPECT_EQ(library->sidecarMetadata(raw)->metadata.values.front().value, "Exact");
    ASSERT_TRUE(library->sidecarMetadata(jpeg));
    EXPECT_EQ(library->sidecarMetadata(jpeg)->metadata.values.front().value, "JPEG");
    std::filesystem::remove(exact);
    writeSidecarFixture(temp.directory / "frame.NEF", "another RAW");
    discoverXmpSidecar(*library, raw, false);
    EXPECT_EQ(library->sidecarMetadata(raw)->metadata.status, SidecarStatus::Ambiguous);
    std::filesystem::remove(temp.directory / "frame.NEF");
    discoverXmpSidecar(*library, raw, false);
    EXPECT_EQ(library->sidecarMetadata(raw)->metadata.values.front().value, "Stem");
    std::filesystem::remove(raw.path());
    discoverXmpSidecar(*library, raw, false);
    EXPECT_EQ(library->sidecarMetadata(raw)->metadata.status, SidecarStatus::Ready);
    std::filesystem::remove(stem);
    std::filesystem::create_directory(stem);
    writeSidecarFixture(raw.path(), "RAW source");
    discoverXmpSidecar(*library, raw, false);
    EXPECT_EQ(library->sidecarMetadata(raw)->metadata.status, SidecarStatus::Unavailable);
    EXPECT_TRUE(std::filesystem::is_regular_file(raw.path()));
}

TEST(XmpSidecar, ReusesAndReplacesIndependentRevisionsAndUpdatesPhotoKeywordQueries)
{
    TemporaryCatalog temp;
    auto library = LibrarySession::create(temp.catalog);
    const Photo photo { PhotoId::generate() };
    auto raw = testAsset(photo, "frame.NEF");
    raw.setPath(temp.directory / "frame.NEF");
    auto jpeg = testAsset(photo, "frame.jpg", AssetRole::Companion);
    jpeg.setPath(temp.directory / "frame.jpg");
    const auto xmp = temp.directory / "frame.xmp";
    const auto imageBytes = std::string("original image revision");
    writeSidecarFixture(raw.path(), imageBytes);
    {
        SqliteCatalogRepository repo(temp.catalog);
        repo.addPhotoWithAssets(photo, { raw, jpeg });
        saveFixture(repo, jpeg,
            { metadataValue(Field::Keyword, "old"), metadataValue(Field::Rating, "2"),
                metadataValue(Field::Captured, "2024-06-01T12:00:00") });
    }
    {
        SqliteDatabase database(temp.catalog);
        dropSidecarStorage(database);
        database.execute("PRAGMA user_version = 16;");
    }
    library = LibrarySession::open(temp.catalog);
    const auto original = Sha256FileHasher { }.hashFile(raw.path());
    const auto variant = library->variantsForPhoto(photo.id()).front();
    const auto results = [&](std::string text, bool date = false) {
        CatalogPhotoFilter filter;
        filter.metadata.flatKeyword = std::move(text);
        if (date)
            filter.metadata.fromDate = "2024-01-01";
        return library->metadataFilterCounts(filter);
    };
    EXPECT_EQ(results("old").matched, 1);
    writeSidecarFixture(xmp, keywordPacket("New"));
    const auto fileHash = Sha256FileHasher { }.hashFile(xmp);
    discoverXmpSidecar(*library, raw, false);
    const auto stored = library->sidecarMetadata(raw);
    ASSERT_TRUE(stored);
    EXPECT_EQ(stored->contentHash, fileHash);
    EXPECT_EQ(results("old").knownNonMatch, 1);
    EXPECT_EQ(results("new", true).matched, 1);
    EXPECT_EQ(library->metadataFacetOptions(Field::Keyword), (std::vector<std::string> { "New" }));
    const auto details = resolveAssetDetails(*library, raw, true);
    EXPECT_EQ(field(details, Field::Keyword).value, "New");
    EXPECT_TRUE(field(details, Field::Keyword).conflict);
    ASSERT_EQ(details.sidecarEmbeddedCandidates.size(), 1u);
    EXPECT_EQ(details.sidecarEmbeddedCandidates.front().value, "old");
    EXPECT_EQ(Sha256FileHasher { }.hashFile(xmp), fileHash);
    auto cached = *stored;
    cached.metadata.values.front().value = "Saved sentinel";
    library->saveSidecarMetadata(raw, cached);
    library = LibrarySession::open(temp.catalog);
    discoverXmpSidecar(*library, raw, false);
    EXPECT_EQ(results("saved sentinel").matched, 1);
    discoverXmpSidecar(*library, raw, true);
    EXPECT_EQ(results("new").matched, 1);
    writeSidecarFixture(
        xmp, xmpPacket("<dc:subject><rdf:Bag/></dc:subject><xmp:Rating>5</xmp:Rating>"));
    discoverXmpSidecar(*library, raw, false);
    EXPECT_NE(library->sidecarMetadata(raw)->contentHash, fileHash);
    EXPECT_EQ(results("new").knownNonMatch, 1);
    EXPECT_EQ(results("old").knownNonMatch, 1);
    EXPECT_TRUE(library->metadataFacetOptions(Field::Keyword).empty());
    EXPECT_EQ(field(resolveAssetDetails(*library, raw, true), Field::Rating).value, "5");
    EXPECT_EQ(SqliteCatalogRepository(temp.catalog).findPhoto(photo.id())->rating(), 0);
    writeSidecarFixture(xmp, "<broken");
    discoverXmpSidecar(*library, raw, false);
    EXPECT_EQ(library->sidecarMetadata(raw)->metadata.status, SidecarStatus::Malformed);
    EXPECT_EQ(results("old").matched, 1);
    std::filesystem::remove(xmp);
    discoverXmpSidecar(*library, raw, false);
    EXPECT_EQ(library->sidecarMetadata(raw)->metadata.status, SidecarStatus::Missing);
    EXPECT_EQ(results("old").matched, 1);
    EXPECT_EQ(library->variantsForPhoto(photo.id()).front().key.id, variant.key.id);
    EXPECT_EQ(library->variantsForPhoto(photo.id()).front().recipe, variant.recipe);
    EXPECT_EQ(Sha256FileHasher { }.hashFile(raw.path()), original);
}
