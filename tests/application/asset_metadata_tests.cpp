#include <gtest/gtest.h>

#include "application/asset_metadata_discovery.hpp"
#include "application/library_session.hpp"
#include "application/metadata_reader.hpp"
#include "core/file_hasher.hpp"
#include "core/uuid.hpp"
#include "../persistence/catalog_schema_fixture.hpp"
#include "metadata_fixture.hpp"

#include <algorithm>
#include <fstream>
#include <map>

using namespace darkroom;
using namespace darkroom::test;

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
            / ("darkroom-metadata-" + Uuid::generate().toString());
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
