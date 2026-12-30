#include "sqlite_catalog_repository.hpp"

#include "catalog_schema.hpp"
#include "core/metadata_normalization.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <tuple>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace afterimage {

    namespace {
        int serializePickState(PickState state)
        {
            switch (state) {

            case PickState::None:
                return 0;

            case PickState::Picked:
                return 1;

            case PickState::Rejected:
                return 2;
            }

            throw std::runtime_error("Unknown PickState value.");
        }

        PickState deserializePickState(int value)
        {
            switch (value) {

            case 0:
                return PickState::None;

            case 1:
                return PickState::Picked;

            case 2:
                return PickState::Rejected;

            default:
                throw std::runtime_error("Invalid pick state stored in catalog.");
            }
        }

        // Both browsing queries share the same filter and parameter positions.
        constexpr auto photoFilterSql = " AND (?2 IS NULL OR rating = ?2)"
                                        " AND (?3 = 0 OR favourite = 1)"
                                        " AND (?4 IS NULL OR pick_state = ?4)";

        const char* collectionScopeJoin(const CatalogPhotoFilter& filter)
        {
            if (filter.collection && filter.roll)
                throw std::invalid_argument("Choose one Library scope.");
            if (filter.roll)
                return " JOIN film_roll_memberships rm ON rm.roll_id = ?17 AND rm.photo_id = photos.id";
            return filter.collection
                ? " JOIN collection_memberships cm ON cm.collection_id = ?17 AND cm.photo_id = photos.id"
                : "";
        }

        std::string rollOrderKey(const char* alias)
        {
            const auto frame = std::string(alias) + ".frame_number";
            return "(CASE WHEN " + frame + " IS NULL THEN '1' ELSE '0' || printf('%010d', " + frame + ") END)";
        }

        enum class MetadataEvaluation { Match, KnownNonMatch, Unknown, Unavailable, Malformed };

        std::string metadataIndexProbe(
            const char* asset, const std::string& field, const char* bound)
        {
            return std::string("EXISTS (SELECT 1 FROM asset_metadata_values v WHERE v.asset_id = ")
                + asset + " AND v.field IN (0, 1, 2, 17) AND v.field = " + field
                + " AND darkroom_metadata_key_v1(v.field, v.value) " + bound + ")";
        }

        constexpr std::array facetCriteria { std::tuple { 0, "?11", "BETWEEN ?11 AND ?12" },
            std::tuple { 1, "?8", "= ?8" }, std::tuple { 2, "?9", "= ?9" } };

        const std::string metadataCriteria = [] {
            std::string jpeg;
            std::string raw;
            for (const auto& [field, parameter, bound] : facetCriteria) {
                if (!jpeg.empty())
                    jpeg += " AND ";
                jpeg += std::string("(") + parameter + " IS NULL OR "
                    + metadataIndexProbe("m.jpeg_id", std::to_string(field), bound) + ")";
                raw += " WHEN " + std::to_string(field) + " THEN CASE WHEN " + parameter
                    + " IS NULL THEN 2 WHEN NOT f.known THEN 1 WHEN "
                    + metadataIndexProbe("f.asset_id", "f.field", bound) + " THEN 2 ELSE 0 END";
            }
            // The JPEG-only policy needs one source assessment. The RAW branch reduces active
            // fields from the shared resolver, ordering false before unknown before true.
            return "(CASE WHEN ?8 IS NULL AND ?9 IS NULL AND ?11 IS NULL THEN 1"
                   " WHEN m.raw_id IS NULL"
                   " THEN CASE WHEN m.jpeg_ready THEN "
                + jpeg
                + " END"
                  " ELSE (SELECT CASE min(CASE f.field"
                + raw
                + " END) WHEN 2 THEN 1 WHEN 0 THEN 0 END"
                  " FROM photo_metadata_fields_v3 f WHERE f.photo_id = photos.id) END)";
        }();

        const std::string keywordCriteria =
            "(CASE WHEN s.has_keywords THEN EXISTS (SELECT 1 FROM asset_xmp_values v"
            " WHERE v.asset_id = s.asset_id AND v.field = 17"
            " AND darkroom_metadata_key_v1(v.field, v.value) = ?10)"
            " WHEN m.jpeg_ready THEN " + metadataIndexProbe("m.jpeg_id", "17", "= ?10") + " END)";

        constexpr auto descriptiveMatch
            = "photos.id IN (SELECT photo_id FROM descriptive_documents WHERE rowid IN"
              " (SELECT rowid FROM descriptive_fts WHERE descriptive_fts MATCH ?16))";

        std::string metadataEvaluationSql(const MetadataFilter& filter)
        {
            auto result = filter.facetsActive() ? metadataCriteria : "1";
            if (!filter.flatKeyword.empty())
                result += " AND " + keywordCriteria;
            if (!filter.descriptive.tokens().empty())
                result += std::string(" AND (CASE WHEN ") + descriptiveMatch
                    + " THEN 1 WHEN d.complete THEN 0 END)";
            return result;
        }

        std::string metadataMatchSql(const MetadataFilter& filter)
        {
            if (!filter.active())
                return { };
            auto result = filter.facetsActive() ? " AND " + metadataCriteria : std::string { };
            if (!filter.flatKeyword.empty())
                result += " AND " + keywordCriteria;
            if (!filter.descriptive.tokens().empty())
                result += std::string(" AND ") + descriptiveMatch;
            return result;
        }

        const char* metadataSourcesJoin(const MetadataFilter& filter)
        {
            if (!filter.flatKeyword.empty())
                return " JOIN photo_metadata_sources_v3 m ON m.photo_id = photos.id"
                       " JOIN photo_xmp_v1 s ON s.photo_id = photos.id";
            return filter.facetsActive()
                ? " JOIN photo_metadata_sources_v3 m ON m.photo_id = photos.id"
                : "";
        }

        bool captureOrder(LibraryPhotoOrder order) { return order != LibraryPhotoOrder::ByPhotoId; }

        const char* timeDirection(LibraryPhotoOrder order)
        {
            return order == LibraryPhotoOrder::CaptureNewestFirst ? " DESC" : " ASC";
        }

        std::string capturePageSql(
            const CatalogPhotoFilter& filter, const std::optional<CatalogPhotoCursor>& after)
        {
            const auto* direction = timeDirection(filter.order);
            const auto constraints
                = std::string(collectionScopeJoin(filter)) + metadataSourcesJoin(filter.metadata);
            const auto matches = std::string(photoFilterSql) + metadataMatchSql(filter.metadata);
            std::string ctes = "WITH ";
            std::string ranges;
            const auto addRange = [&](const std::string& name, const std::string& predicate) {
                if (!ranges.empty()) {
                    ctes += ", ";
                    ranges += " UNION ALL ";
                }
                ranges += "SELECT * FROM " + name;
                ctes += name
                    + " AS (SELECT photos.id, rating, favourite, pick_state,"
                      " o.undated, o.local_time FROM photo_capture_order_v1 o"
                      " JOIN photos ON photos.id = o.photo_id"
                    + constraints + " WHERE " + predicate + matches + " ORDER BY o.local_time"
                    + direction + ", o.photo_id LIMIT ?5)";
            };
            // Separate index ranges for the rest of a tie, the remaining dates and
            // undated rows. Every branch is bounded in the same SQLite read snapshot.
            if (!after) {
                addRange("dated", "o.undated = 0");
            }
            else if (!after->localCaptureKey.empty()) {
                addRange("ties", "o.undated = 0 AND o.local_time = ?18 AND o.photo_id > ?1");
                const char* comparison
                    = filter.order == LibraryPhotoOrder::CaptureNewestFirst ? " < " : " > ";
                addRange(
                    "dated", std::string("o.undated = 0 AND o.local_time") + comparison + "?18");
            }
            const bool afterUndated = after && after->localCaptureKey.empty();
            addRange("undated",
                afterUndated ? "o.undated = 1 AND o.local_time = '' AND o.photo_id > ?1"
                             : "o.undated = 1 AND o.local_time = ''");
            return ctes + ", page AS (" + ranges + " ORDER BY undated, local_time" + direction
                + ", id LIMIT ?5)";
        }

        void bindMetadataFilter(SqliteStatement& query, const MetadataFilter& filter)
        {
            if (!filter.active())
                return;
            const auto bindTextKey = [&](int position, const std::string& text) {
                if (text.empty())
                    return;
                const auto key = metadataTextKeyV1(text);
                if (!key)
                    throw std::invalid_argument("Metadata filter text is not valid UTF-8.");
                query.bindText(position, *key);
            };
            bindTextKey(8, filter.cameraMake);
            bindTextKey(9, filter.cameraModel);
            bindTextKey(10, filter.flatKeyword);
            if (!filter.descriptive.tokens().empty()) {
                std::string expression;
                for (const auto& token : filter.descriptive.tokens()) {
                    // Only tokens from Afterimage's letter/mark/number tokenizer reach MATCH.
                    if (!expression.empty())
                        expression += " AND ";
                    expression += '"' + token + '"';
                }
                query.bindText(16, expression);
            }
            if (!filter.fromDate.empty() || !filter.throughDate.empty()) {
                const std::string from = filter.fromDate.empty() ? "0001-01-01" : filter.fromDate;
                const std::string through
                    = filter.throughDate.empty() ? "9999-12-31" : filter.throughDate;
                if (!isLocalMetadataDate(from) || !isLocalMetadataDate(through) || from > through)
                    throw std::invalid_argument(
                        "Use an ordered capture date range in YYYY-MM-DD format.");
                query.bindText(11, from);
                query.bindText(12, through);
            }
        }

        void bindPhotoFilter(SqliteStatement& statement, const CatalogPhotoFilter& filter)
        {
            if (filter.collection)
                statement.bindText(17, filter.collection->toString());
            if (filter.roll)
                statement.bindText(17, filter.roll->toString());
            if (filter.rating) {
                statement.bindInt(2, *filter.rating);
            }
            statement.bindInt(3, filter.favouritesOnly ? 1 : 0);
            if (filter.pickState) {
                statement.bindInt(4, serializePickState(*filter.pickState));
            }
        }

        int serializeAssetRole(AssetRole role)
        {
            switch (role) {

            case AssetRole::Primary:
                return 0;

            case AssetRole::Companion:
                return 1;
            }

            throw std::runtime_error("Unknown AssetRole value.");
        }

        AssetRole deserializeAssetRole(int value)
        {
            switch (value) {

            case 0:
                return AssetRole::Primary;

            case 1:
                return AssetRole::Companion;

            default:
                throw std::runtime_error("Invalid asset role stored in catalog.");
            }
        }

        int serializeAvailability(AssetAvailability availability)
        {
            switch (availability) {

            case AssetAvailability::Available:
                return 0;

            case AssetAvailability::Missing:
                return 1;

            case AssetAvailability::ModifiedExternally:
                return 2;

            case AssetAvailability::Unknown:
                return 3;
            }

            throw std::runtime_error("Unknown AssetAvailability value.");
        }

        AssetAvailability deserializeAvailability(int value)
        {
            switch (value) {

            case 0:
                return AssetAvailability::Available;

            case 1:
                return AssetAvailability::Missing;

            case 2:
                return AssetAvailability::ModifiedExternally;

            case 3:
                return AssetAvailability::Unknown;

            default:
                throw std::runtime_error("Invalid asset availability stored "
                                         "in catalog.");
            }
        }

        int serializeHashAlgorithm(HashAlgorithm algorithm)
        {
            switch (algorithm) {

            case HashAlgorithm::Sha256:
                return 1;
            }

            throw std::runtime_error("Unknown hash algorithm.");
        }

        HashAlgorithm deserializeHashAlgorithm(int value)
        {
            switch (value) {

            case 1:
                return HashAlgorithm::Sha256;

            default:
                throw std::runtime_error("Invalid hash algorithm stored "
                                         "in catalog.");
            }
        }

        template <typename Id> Id parseCatalogId(const std::string& text, const char* fieldName)
        {
            auto id = Id::parse(text);

            if (!id) {
                throw std::runtime_error(
                    std::string { "Invalid " } + fieldName + " stored in catalog.");
            }

            return std::move(*id);
        }

        std::string pathToUtf8(const std::filesystem::path& path) { return path.u8string(); }

        std::filesystem::path pathFromUtf8(const std::string& value)
        {
            return std::filesystem::u8path(value);
        }

        void bindContentHash(SqliteStatement& statement, const FileHash& hash)
        {
            statement.bindInt(1, serializeHashAlgorithm(hash.algorithm()));
            statement.bindBlob(2, hash.digest().data(), hash.digest().size());
        }

        SqliteStatement prepareDuplicateLookup(SqliteDatabase& database)
        {
            // Legacy catalogs can contain repeated hashes. Keep the same ID ordering as the
            // public asset query while retrieving just the IDs needed for a duplicate report.
            return database.prepare("SELECT photo_id, id FROM assets "
                                    "WHERE hash_algorithm = ?1 AND content_hash = ?2 "
                                    "ORDER BY id LIMIT 1;");
        }

        std::optional<CatalogDuplicate> lookupDuplicate(
            SqliteStatement& statement, const FileHash& hash)
        {
            bindContentHash(statement, hash);
            if (statement.step()) {
                return CatalogDuplicate { parseCatalogId<PhotoId>(
                                              statement.columnText(0), "photo ID"),
                    parseCatalogId<AssetId>(statement.columnText(1), "asset ID") };
            }
            return std::nullopt;
        }

        std::optional<CatalogDuplicate> findDuplicate(
            SqliteDatabase& database, const std::vector<Asset>& assets)
        {
            auto statement = prepareDuplicateLookup(database);
            for (const auto& asset : assets) {
                if (auto duplicate = lookupDuplicate(statement, asset.fingerprint().contentHash)) {
                    return duplicate;
                }
                statement.reset();
            }
            return std::nullopt;
        }

        void validatePhotoAssets(const Photo& photo, const std::vector<Asset>& assets)
        {
            if (assets.empty()) {
                throw std::invalid_argument("A photo must contain at least "
                                            "one asset.");
            }

            std::size_t primaryCount = 0;

            for (const Asset& asset : assets) {

                if (asset.photoId() != photo.id()) {
                    throw std::invalid_argument("Asset belongs to a different photo.");
                }

                if (asset.role() == AssetRole::Primary) {
                    ++primaryCount;
                }
            }

            if (primaryCount != 1) {
                throw std::invalid_argument("A photo must contain exactly "
                                            "one primary asset.");
            }
        }

        std::int64_t checkedFileSize(std::uint64_t size)
        {
            constexpr auto MAX_SQLITE_INTEGER
                = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());

            if (size > MAX_SQLITE_INTEGER) {
                throw std::overflow_error("Asset file size cannot be "
                                          "represented by SQLite.");
            }

            return static_cast<std::int64_t>(size);
        }

        Photo deserializePhoto(SqliteStatement& statement)
        {
            Photo photo { parseCatalogId<PhotoId>(statement.columnText(0), "photo ID") };
            photo.setRating(statement.columnInt(1));
            photo.setFavourite(statement.columnInt(2) != 0);
            photo.setPickState(deserializePickState(statement.columnInt(3)));
            return photo;
        }

        Asset deserializeAsset(SqliteStatement& statement, int offset = 0)
        {
            const AssetId assetId
                = parseCatalogId<AssetId>(statement.columnText(offset + 0), "asset ID");

            const PhotoId photoId
                = parseCatalogId<PhotoId>(statement.columnText(offset + 1), "photo ID");

            const std::int64_t size = statement.columnInt64(offset + 5);

            if (size < 0) {
                throw std::runtime_error("Negative asset size stored "
                                         "in catalog.");
            }

            const auto digestBytes = statement.columnBlob(offset + 8);

            if (digestBytes.size() != FileHash::Digest { }.size()) {
                throw std::runtime_error("Invalid content hash size "
                                         "stored in catalog.");
            }

            FileHash::Digest digest { };

            std::copy(digestBytes.begin(), digestBytes.end(), digest.begin());

            const FileHash hash { deserializeHashAlgorithm(statement.columnInt(offset + 7)),
                digest };

            const FileFingerprint fingerprint { static_cast<std::uint64_t>(size),
                statement.columnInt64(offset + 6), hash };

            Asset asset { assetId, photoId, pathFromUtf8(statement.columnText(offset + 2)),
                deserializeAssetRole(statement.columnInt(offset + 3)), fingerprint };

            asset.setAvailability(deserializeAvailability(statement.columnInt(offset + 4)));

            return asset;
        }

        constexpr std::string_view variantColumns
            = "id, photo_id, copy_number, exposure_tenths, recipe_version, "
              "rendered_red_thousandths, rendered_green_thousandths, rendered_blue_thousandths, "
              "master_curve_points, source_version, raw_source_mode, encoded_color_version, crop, rotation_v1, "
              "straightening_v1, highlights_v1, shadows_v1, saturation_v1, vibrance_v1, negative_v1, "
              "sharpen_amount_v1, sharpen_radius_v1, sharpen_threshold_v1, "
              "noise_luminance_v1, noise_chrominance_v1, noise_radius_v1";

        Variant deserializeVariant(SqliteStatement& statement)
        {
            const auto id = VariantId::parse(statement.columnText(0));
            const auto photoId = PhotoId::parse(statement.columnText(1));
            if (!id || !photoId) {
                throw std::runtime_error("The catalog contains an invalid variant identifier.");
            }
            const auto version = static_cast<RecipeVersion>(statement.columnInt(4));
            if (version != RecipeVersion::Legacy && version != RecipeVersion::LinearRgb
                && version != RecipeVersion::RenderedRgbWhiteBalance
                && version != RecipeVersion::MasterPointCurve) {
                throw std::runtime_error("The variant has an unsupported render recipe version.");
            }
            const auto crop = statement.columnText(12);
            const auto savedRotation = statement.columnInt64(13);
            if (savedRotation < 0 || savedRotation > 3)
                throw std::runtime_error("The variant has an invalid saved rotation.");
            const auto rotation = static_cast<UserRotation>(savedRotation);
            const auto savedAngle = statement.columnInt64(14);
            if (savedAngle < -StraighteningAngle::maximum || savedAngle > StraighteningAngle::maximum)
                throw std::runtime_error("The variant has an invalid saved straightening angle.");
            const auto angle = StraighteningAngle(static_cast<int>(savedAngle));
            const auto highlights = statement.columnInt64(15), shadows = statement.columnInt64(16);
            if (highlights < -100 || highlights > 100 || shadows < -100 || shadows > 100)
                throw std::runtime_error("The variant has invalid saved highlights or shadows.");
            const auto saturation = statement.columnInt64(17), vibrance = statement.columnInt64(18);
            if (saturation < -100 || saturation > 100 || vibrance < -100 || vibrance > 100)
                throw std::runtime_error("The variant has invalid saved saturation or vibrance.");
            const auto amount = statement.columnInt64(20), radius = statement.columnInt64(21), threshold = statement.columnInt64(22);
            if (amount < 0 || amount > 200 || radius < 5 || radius > 30 || threshold < 0 || threshold > 20)
                throw std::runtime_error("The variant has invalid saved sharpening.");
            const auto luminance = statement.columnInt64(23), chrominance = statement.columnInt64(24);
            const auto noiseRadius = statement.columnInt64(25);
            if (luminance < 0 || luminance > 100 || chrominance < 0 || chrominance > 100
                || noiseRadius < 1 || noiseRadius > NoiseReduction::maximumRadius)
                throw std::runtime_error("The variant has invalid saved noise reduction.");
            const auto parsedCrop = crop.empty() ? std::nullopt : Crop::fromText(crop);
            if (parsedCrop && angle.centidegrees()) {
                const auto edges = parsedCrop->edges();
                if (!straighteningGeometry(edges.right - edges.left, edges.bottom - edges.top, angle))
                    throw std::runtime_error("The saved crop cannot support this straightening angle.");
            }
            return Variant { { *photoId, *id }, statement.columnInt64(2),
                EditRecipe { ExposureAdjustment { statement.columnInt(3) }, version,
                    RenderedRgbGains {
                        statement.columnInt(5), statement.columnInt(6), statement.columnInt(7) },
                    MasterToneCurve::fromText(statement.columnText(8)),
                    parsedCrop, rotation, angle,
                    HighlightsShadows(static_cast<int>(highlights), static_cast<int>(shadows)),
                    SaturationVibrance(static_cast<int>(saturation), static_cast<int>(vibrance)),
                    statement.columnText(19).empty() ? std::nullopt : std::optional<FilmNegative>(FilmNegative::fromText(statement.columnText(19))),
                    Sharpening(static_cast<int>(amount), static_cast<int>(radius), static_cast<int>(threshold)),
                    NoiseReduction(static_cast<int>(luminance), static_cast<int>(chrominance),
                        static_cast<int>(noiseRadius)) },
                { static_cast<SourceInterpretationVersion>(statement.columnInt(9)),
                    static_cast<RawSourceMode>(statement.columnInt(10)),
                    static_cast<EncodedColorVersion>(statement.columnInt(11)) } };
        }
    } // namespace

    SqliteCatalogRepository::SqliteCatalogRepository(SqliteDatabase database)
        : SqliteCatalogRepository { std::move(database), false }
    {
    }

    SqliteCatalogRepository::SqliteCatalogRepository(
        const std::filesystem::path& existingCatalog, bool verifySearchIndex)
        : SqliteCatalogRepository {
              SqliteDatabase { existingCatalog, SqliteOpenMode::OpenExisting }, true
          }
    {
        if (verifySearchIndex)
            verifyDescriptiveSearchIndex(database_);
    }

    SqliteCatalogRepository::SqliteCatalogRepository(SqliteDatabase database, bool requireExisting)
        : database_ { std::move(database) }
    {
        if (requireExisting) {
            openExistingCatalogSchema(database_);
        }
        else {
            initializeCatalogSchema(database_);
        }
    }

    void SqliteCatalogRepository::addPhotoWithAssets(
        const Photo& photo, const std::vector<Asset>& assets)
    {
        (void)writePhotoWithAssets(photo, assets, false);
    }

    std::optional<CatalogDuplicate> SqliteCatalogRepository::addImportedPhotoWithAssets(
        const Photo& photo, const std::vector<Asset>& assets)
    {
        return writePhotoWithAssets(photo, assets, true);
    }

    std::optional<CatalogDuplicate> SqliteCatalogRepository::writePhotoWithAssets(
        const Photo& photo, const std::vector<Asset>& assets, bool rejectExistingContent)
    {
        validatePhotoAssets(photo, assets);

        SqliteTransaction transaction { database_ };

        if (rejectExistingContent) {
            if (auto duplicate = findDuplicate(database_, assets)) {
                return duplicate;
            }
        }

        {
            auto statement = database_.prepare("INSERT INTO photos("
                                               "id,"
                                               "rating,"
                                               "favourite,"
                                               "pick_state"
                                               ") VALUES("
                                               "?1, ?2, ?3, ?4"
                                               ");");

            statement.bindText(1, photo.id().toString());

            statement.bindInt(2, static_cast<int>(photo.rating()));

            statement.bindInt(3, photo.favourite() ? 1 : 0);

            statement.bindInt(4, serializePickState(photo.pickState()));

            static_cast<void>(statement.step());
        }

        auto statement = database_.prepare("INSERT INTO assets("
                                           "id,"
                                           "photo_id,"
                                           "path,"
                                           "role,"
                                           "availability,"
                                           "size_bytes,"
                                           "modified_time_utc_ns,"
                                           "hash_algorithm,"
                                           "content_hash"
                                           ") VALUES("
                                           "?1, ?2, ?3, ?4, ?5, "
                                           "?6, ?7, ?8, ?9"
                                           ");");

        for (const Asset& asset : assets) {

            statement.bindText(1, asset.id().toString());

            statement.bindText(2, asset.photoId().toString());

            const std::string path = pathToUtf8(asset.path());

            statement.bindText(3, path);

            statement.bindInt(4, serializeAssetRole(asset.role()));

            statement.bindInt(5, serializeAvailability(asset.availability()));

            statement.bindInt64(6, checkedFileSize(asset.fingerprint().sizeBytes));

            statement.bindInt64(7, asset.fingerprint().modifiedTimeUtcNs);

            statement.bindInt(
                8, serializeHashAlgorithm(asset.fingerprint().contentHash.algorithm()));

            const auto& digest = asset.fingerprint().contentHash.digest();

            statement.bindBlob(9, digest.data(), digest.size());

            static_cast<void>(statement.step());

            statement.reset();
        }

        auto journal = database_.prepare(
            "UPDATE managed_imports SET catalog_committed = 1 WHERE photo_id = ?;");
        journal.bindText(1, photo.id().toString());
        (void)journal.step();

        transaction.commit();
        return std::nullopt;
    }

    void SqliteCatalogRepository::beginManagedImport(const ManagedImportRecoveryRecord& record)
    {
        if (record.files.empty()) {
            throw std::invalid_argument("A managed import must have at least one file.");
        }
        SqliteTransaction transaction { database_ };
        auto journal = database_.prepare(
            "INSERT INTO managed_imports(photo_id, staging_file, move_sources) VALUES (?, ?, ?);");
        const auto id = record.photoId.toString();
        journal.bindText(1, id);
        journal.bindText(2, pathToUtf8(record.stagingFile));
        journal.bindInt(3, record.moveSources ? 1 : 0);
        (void)journal.step();

        auto files = database_.prepare(
            "INSERT INTO managed_import_files"
            "(photo_id, ordinal, source, destination, source_recovery, destination_recovery)"
            " VALUES (?, ?, ?, ?, ?, ?);");
        for (std::size_t index = 0; index < record.files.size(); ++index) {
            const auto& file = record.files[index];
            files.bindText(1, id);
            files.bindInt64(2, static_cast<std::int64_t>(index));
            files.bindText(3, pathToUtf8(file.source));
            files.bindText(4, pathToUtf8(file.destination));
            files.bindText(5, pathToUtf8(file.sourceRecovery));
            files.bindText(6, pathToUtf8(file.destinationRecovery));
            (void)files.step();
            files.reset();
        }
        transaction.commit();
    }

    void SqliteCatalogRepository::finishManagedImport(const PhotoId& photoId)
    {
        auto statement = database_.prepare(
            "DELETE FROM managed_imports WHERE photo_id = ? AND catalog_committed = 1;");
        statement.bindText(1, photoId.toString());
        (void)statement.step();
    }

    bool SqliteCatalogRepository::hasPendingManagedImports()
    {
        auto statement = database_.prepare("SELECT 1 FROM managed_imports LIMIT 1;");
        return statement.step();
    }

    std::vector<ManagedImportRecoveryRecord> SqliteCatalogRepository::pendingManagedImports()
    {
        auto statement = database_.prepare(
            "SELECT i.photo_id, i.staging_file, i.move_sources, i.catalog_committed,"
            " f.source, f.destination, f.source_recovery, f.destination_recovery"
            " FROM managed_imports i"
            " JOIN managed_import_files f ON f.photo_id = i.photo_id"
            " ORDER BY i.photo_id, f.ordinal;");
        std::vector<ManagedImportRecoveryRecord> records;
        while (statement.step()) {
            auto id = parseCatalogId<PhotoId>(statement.columnText(0), "managed import photo ID");
            if (records.empty() || records.back().photoId != id) {
                records.push_back({ id, pathFromUtf8(statement.columnText(1)),
                    statement.columnInt(2) != 0, statement.columnInt(3) != 0, { } });
            }
            records.back().files.push_back(
                { pathFromUtf8(statement.columnText(4)), pathFromUtf8(statement.columnText(5)),
                    pathFromUtf8(statement.columnText(6)), pathFromUtf8(statement.columnText(7)) });
        }
        return records;
    }

    void SqliteCatalogRepository::acknowledgeManagedImportRecovery(const PhotoId& photoId)
    {
        auto statement = database_.prepare("DELETE FROM managed_imports WHERE photo_id = ?;");
        statement.bindText(1, photoId.toString());
        (void)statement.step();
    }

    std::optional<Photo> SqliteCatalogRepository::findPhoto(const PhotoId& id)
    {
        auto statement = database_.prepare("SELECT "
                                           "id,"
                                           "rating,"
                                           "favourite,"
                                           "pick_state "
                                           "FROM photos "
                                           "WHERE id = ?1;");

        statement.bindText(1, id.toString());

        if (!statement.step()) {
            return std::nullopt;
        }

        return deserializePhoto(statement);
    }

    std::vector<Variant> SqliteCatalogRepository::findVariantsForPhoto(const PhotoId& id)
    {
        auto statement = database_.prepare("SELECT " + std::string { variantColumns }
            + " FROM photo_variants WHERE photo_id = ?1 ORDER BY copy_number;");
        statement.bindText(1, id.toString());
        std::vector<Variant> variants;
        while (statement.step()) {
            variants.push_back(deserializeVariant(statement));
        }
        if (variants.empty() ? findPhoto(id).has_value() : !variants.front().isDefault()) {
            throw std::runtime_error("The photo is missing its default variant.");
        }
        return variants;
    }

    std::optional<Variant> SqliteCatalogRepository::findVariant(const VariantId& id)
    {
        auto statement = database_.prepare(
            "SELECT " + std::string { variantColumns } + " FROM photo_variants WHERE id = ?1;");
        statement.bindText(1, id.toString());
        if (!statement.step()) {
            return std::nullopt;
        }
        return deserializeVariant(statement);
    }

    std::optional<Variant> SqliteCatalogRepository::createVirtualCopy(const VariantId& id)
    {
        SqliteTransaction transaction { database_ };
        auto statement = database_.prepare(
            "INSERT INTO photo_variants(photo_id, copy_number, exposure_tenths, recipe_version, "
            "rendered_red_thousandths, rendered_green_thousandths, rendered_blue_thousandths, "
            "master_curve_points, source_version, raw_source_mode, encoded_color_version, crop, rotation_v1, "
            "straightening_v1, highlights_v1, shadows_v1, saturation_v1, vibrance_v1, negative_v1, "
            "sharpen_amount_v1, sharpen_radius_v1, sharpen_threshold_v1, "
            "noise_luminance_v1, noise_chrominance_v1, noise_radius_v1) "
            "SELECT source.photo_id, "
            "(SELECT MAX(copy_number) + 1 FROM photo_variants WHERE photo_id = source.photo_id), "
            "exposure_tenths, recipe_version, rendered_red_thousandths, "
            "rendered_green_thousandths, rendered_blue_thousandths, master_curve_points, "
            "source_version, raw_source_mode, encoded_color_version, crop, rotation_v1, straightening_v1, "
            "highlights_v1, shadows_v1, saturation_v1, vibrance_v1, negative_v1, "
            "sharpen_amount_v1, sharpen_radius_v1, sharpen_threshold_v1, "
            "noise_luminance_v1, noise_chrominance_v1, noise_radius_v1 "
            "FROM photo_variants source WHERE source.id = ?1 RETURNING "
            + std::string { variantColumns } + ";");
        statement.bindText(1, id.toString());
        if (!statement.step()) {
            return std::nullopt;
        }
        auto copy = deserializeVariant(statement);
        (void)statement.step();
        transaction.commit();
        return copy;
    }

    bool SqliteCatalogRepository::setVariantRecipe(const VariantId& id, const EditRecipe& recipe)
    {
        if (!recipe.sharpening.neutral() || !recipe.noiseReduction.neutral()) {
            const auto current = findVariant(id);
            if (!current) return false;
            if (!current->source.managesEncodedRgb())
                throw std::invalid_argument("Spatial edits require the managed ROMM RGB interpretation.");
        }
        if (recipe.crop && recipe.straightening.centidegrees()) {
            const auto edges = recipe.crop->edges();
            if (!straighteningGeometry(edges.right - edges.left, edges.bottom - edges.top, recipe.straightening))
                throw std::invalid_argument("The crop cannot support this straightening angle.");
        }
        auto statement = database_.prepare(
            "UPDATE photo_variants SET exposure_tenths = ?2, recipe_version = ?3, "
            "rendered_red_thousandths = ?4, rendered_green_thousandths = ?5, "
            "rendered_blue_thousandths = ?6, master_curve_points = ?7, crop = ?8, rotation_v1 = ?9, "
            "straightening_v1 = ?10, highlights_v1 = ?11, shadows_v1 = ?12, saturation_v1 = ?13, "
            "vibrance_v1 = ?14, negative_v1 = ?15, sharpen_amount_v1 = ?16, sharpen_radius_v1 = ?17, "
            "sharpen_threshold_v1 = ?18, noise_luminance_v1 = ?19, noise_chrominance_v1 = ?20, "
            "noise_radius_v1 = ?21 "
            "WHERE id = ?1 RETURNING id;");
        statement.bindText(1, id.toString());
        statement.bindInt(2, recipe.exposure.tenths());
        statement.bindInt(3, static_cast<int>(recipe.version));
        statement.bindInt(4, recipe.whiteBalance.red());
        statement.bindInt(5, recipe.whiteBalance.green());
        statement.bindInt(6, recipe.whiteBalance.blue());
        statement.bindText(7, recipe.masterCurve.toText());
        statement.bindText(8, recipe.crop ? recipe.crop->toText() : std::string {});
        statement.bindInt(9, static_cast<int>(recipe.rotation));
        statement.bindInt(10, recipe.straightening.centidegrees());
        statement.bindInt(11, recipe.highlightsShadows.highlights());
        statement.bindInt(12, recipe.highlightsShadows.shadows());
        statement.bindInt(13, recipe.saturationVibrance.saturation());
        statement.bindInt(14, recipe.saturationVibrance.vibrance());
        statement.bindText(15, recipe.negative ? recipe.negative->toText() : std::string {});
        statement.bindInt(16, recipe.sharpening.amount());
        statement.bindInt(17, recipe.sharpening.radiusTenths());
        statement.bindInt(18, recipe.sharpening.thresholdThousandths());
        statement.bindInt(19, recipe.noiseReduction.luminance());
        statement.bindInt(20, recipe.noiseReduction.chrominance());
        statement.bindInt(21, recipe.noiseReduction.radius());
        const auto updated = statement.step();
        if (updated) {
            // Finish the write before reporting success.
            (void)statement.step();
        }
        return updated;
    }

    void SqliteCatalogRepository::applyVariantRecipes(const std::vector<VariantRecipeChange>& changes,
        const std::function<bool()>& stillCurrent, RecipeChangePurpose purpose)
    {
        SqliteTransaction transaction { database_ };
        std::set<std::string> seen;
        for (const auto& change : changes) {
            const auto& expected = change.expected;
            const auto current = findVariant(expected.key.id);
            if (!seen.insert(expected.key.id.toString()).second || !current
                || current->key != expected.key || current->copyNumber != expected.copyNumber
                || current->source != expected.source || current->recipe != expected.recipe)
                throw std::runtime_error("Batch review is stale. Review the targets again.");
            const auto& replacement = change.replacement;
            if (purpose == RecipeChangePurpose::Paste
                && (replacement.version != expected.recipe.version || !(replacement.crop == expected.recipe.crop)
                || replacement.rotation != expected.recipe.rotation || replacement.straightening != expected.recipe.straightening))
                throw std::invalid_argument("Batch edit cannot change recipe semantics or geometry.");
            if (purpose == RecipeChangePurpose::Paste && !(replacement.negative == expected.recipe.negative)) {
                if (!change.verifiedPrimary || !replacement.negative || !expected.recipe.negative
                    || !(replacement.negative == expected.recipe.negative->withEndpoints(
                        replacement.negative->black(), replacement.negative->white())))
                    throw std::invalid_argument("Batch edit cannot change film-base provenance or conversion mode.");
            }
            if (purpose == RecipeChangePurpose::HistoryRestore
                && (hasSourceBoundRecipe(expected.recipe) || hasSourceBoundRecipe(replacement))) {
                if (!change.verifiedPrimary
                    || !matchesRecipeSource(expected.recipe, change.verifiedPrimary->id(),
                        change.verifiedPrimary->fingerprint().contentHash, expected.source)
                    || !matchesRecipeSource(replacement, change.verifiedPrimary->id(),
                        change.verifiedPrimary->fingerprint().contentHash, expected.source))
                    throw std::invalid_argument("History source binding is invalid.");
            }
            if (change.verifiedPrimary) {
                const auto& primary = *change.verifiedPrimary;
                const auto assets = findAssetsForPhoto(expected.key.photoId);
                const auto found = std::find_if(assets.begin(), assets.end(), [&](const Asset& asset) {
                    return asset.role() == primary.role()
                        && (purpose == RecipeChangePurpose::HistoryRestore || asset.role() == AssetRole::Primary)
                        && asset.id() == primary.id()
                        && asset.path() == primary.path() && asset.fingerprint() == primary.fingerprint()
                        && asset.availability() == primary.availability();
                });
                if (found == assets.end()) throw std::runtime_error("Batch source binding changed.");
            }
            if (expected.recipe != change.replacement && !setVariantRecipe(expected.key.id, change.replacement))
                throw std::runtime_error("Batch target disappeared.");
        }
        if (stillCurrent && !stillCurrent()) throw std::runtime_error("Batch source changed during application.");
        transaction.commit();
    }

    bool SqliteCatalogRepository::setVariantRawSourceMode(const VariantId& id, RawSourceMode mode)
    {
        auto statement = database_.prepare("UPDATE photo_variants SET raw_source_mode = ?2 "
                                           "WHERE id = ?1 AND source_version = 3 RETURNING id;");
        statement.bindText(1, id.toString());
        statement.bindInt(2, static_cast<int>(mode));
        const auto updated = statement.step();
        if (updated) {
            (void)statement.step();
        }
        return updated;
    }

    std::optional<Photo> SqliteCatalogRepository::updatePhotoCulling(
        const PhotoId& id, const PhotoCullingChange& change)
    {
        auto statement = database_.prepare(
            "UPDATE photos SET rating = COALESCE(?2, rating), "
            "favourite = COALESCE(?3, favourite), pick_state = COALESCE(?4, pick_state) "
            "WHERE id = ?1 RETURNING id, rating, favourite, pick_state;");
        statement.bindText(1, id.toString());
        if (change.rating) {
            Photo { id }.setRating(*change.rating);
            statement.bindInt(2, *change.rating);
        }
        if (change.favourite) {
            statement.bindInt(3, *change.favourite ? 1 : 0);
        }
        if (change.pickState) {
            statement.bindInt(4, serializePickState(*change.pickState));
        }
        if (!statement.step()) {
            return std::nullopt;
        }
        auto photo = deserializePhoto(statement);
        // Complete the statement before reporting a committed edit.
        (void)statement.step();
        return photo;
    }

    std::uint32_t SqliteCatalogRepository::countPhotosThrough(
        const PhotoId& id, const CatalogPhotoFilter& filter)
    {
        std::string from = "SELECT COUNT(*) FROM photos";
        std::string boundary = "photos.id <= ?1";
        if (filter.roll) {
            from += " JOIN film_roll_memberships anchor ON anchor.photo_id = ?1 AND anchor.roll_id = ?17";
            const auto key = rollOrderKey("rm"), anchor = rollOrderKey("anchor");
            boundary = "(" + key + " < " + anchor + " OR (" + key + " = " + anchor + " AND photos.id <= ?1))";
        } else if (captureOrder(filter.order)) {
            from += " JOIN photo_capture_order_v1 o ON o.photo_id = photos.id"
                    " JOIN photo_capture_order_v1 anchor ON anchor.photo_id = ?1";
            const char* before
                = filter.order == LibraryPhotoOrder::CaptureNewestFirst ? " > " : " < ";
            boundary = std::string("(o.undated < anchor.undated OR"
                                   " (o.undated = anchor.undated AND (o.local_time")
                + before
                + "anchor.local_time OR (o.local_time = anchor.local_time AND o.photo_id <= ?1))))";
        }
        auto statement = database_.prepare(from + collectionScopeJoin(filter)
            + metadataSourcesJoin(filter.metadata) + " WHERE " + boundary + photoFilterSql
            + metadataMatchSql(filter.metadata));
        statement.bindText(1, id.toString());
        bindPhotoFilter(statement, filter);
        bindMetadataFilter(statement, filter.metadata);
        if (!statement.step()) {
            throw std::runtime_error("The catalog did not return a photo count.");
        }
        const auto count = statement.columnInt64(0);
        if (count >= std::numeric_limits<int>::max()) {
            throw std::length_error("The filtered photo list is too large to select that row.");
        }
        return static_cast<std::uint32_t>(count);
    }

    std::vector<CatalogPhotoSummary> SqliteCatalogRepository::listPhotoSummaries(
        std::uint32_t limit, const std::optional<CatalogPhotoCursor>& after,
        const CatalogPhotoFilter& filter)
    {
        // Limit photos before looking up assets, and keep photos with no primary in the page.
        const bool chronological = !filter.roll && captureOrder(filter.order);
        const auto page = filter.roll ? std::string("WITH page AS (SELECT photos.id, rating, favourite, pick_state, ")
                + rollOrderKey("rm") + " AS local_time, rm.frame_number FROM photos"
                + collectionScopeJoin(filter) + metadataSourcesJoin(filter.metadata)
                + " WHERE (" + rollOrderKey("rm") + " > ?18 OR (" + rollOrderKey("rm") + " = ?18 AND photos.id > ?1))"
                + photoFilterSql + metadataMatchSql(filter.metadata) + " ORDER BY local_time, photos.id LIMIT ?5)"
            : chronological ? capturePageSql(filter, after)
                                        : std::string { R"sql(
            WITH page AS (
                SELECT id, rating, favourite, pick_state, '' AS local_time FROM photos)sql" }
                + collectionScopeJoin(filter) + metadataSourcesJoin(filter.metadata)
                + " WHERE id > ?1" + photoFilterSql + metadataMatchSql(filter.metadata)
                + " ORDER BY id LIMIT ?5)";
        auto statement = database_.prepare(page + R"sql(
            SELECT p.id, p.rating, p.favourite, p.pick_state,
                   a.id, a.photo_id, a.path, a.role, a.availability, a.size_bytes,
                   a.modified_time_utc_ns, a.hash_algorithm, a.content_hash, c.path, c.id, p.local_time, )sql"
            + (filter.roll ? "p.frame_number" : "NULL") + R"sql( FROM page p
            LEFT JOIN assets a ON a.id = (
                SELECT candidate.id FROM assets candidate
                WHERE candidate.photo_id = p.id AND candidate.role = ?6
                ORDER BY candidate.id LIMIT 1
            )
            LEFT JOIN assets c ON c.photo_id = p.id AND c.role = ?7
            ORDER BY )sql"
            + (filter.roll ? std::string("p.local_time, ") : chronological
                    ? std::string("p.undated, p.local_time") + timeDirection(filter.order) + ", "
                    : std::string { })
            + "p.id, c.id;");
        statement.bindText(1, after ? after->photo.toString() : std::string { });
        if (chronological && after && !after->localCaptureKey.empty())
            statement.bindText(18, after->localCaptureKey);
        if (filter.roll)
            statement.bindText(18, after ? after->localCaptureKey : std::string{});
        bindPhotoFilter(statement, filter);
        bindMetadataFilter(statement, filter.metadata);
        statement.bindInt64(5, limit);
        statement.bindInt(6, serializeAssetRole(AssetRole::Primary));
        statement.bindInt(7, serializeAssetRole(AssetRole::Companion));

        std::vector<CatalogPhotoSummary> photos;
        std::string previousId;
        while (statement.step()) {
            auto id = statement.columnText(0);
            if (photos.empty() || id != previousId) {
                CatalogPhotoSummary summary { deserializePhoto(statement), std::nullopt, { } };
                summary.localCaptureKey = statement.columnText(15);
                if (!statement.columnIsNull(16))
                    summary.frameNumber = statement.columnInt(16);
                if (!statement.columnIsNull(4)) {
                    summary.primaryAsset = deserializeAsset(statement, 4);
                }
                photos.push_back(std::move(summary));
                previousId = std::move(id);
            }
            if (!statement.columnIsNull(13)) {
                const auto assetId = AssetId::parse(statement.columnText(14));
                if (!assetId) {
                    throw std::runtime_error("Invalid companion asset ID in catalog.");
                }
                photos.back().companions.push_back(
                    { *assetId, pathFromUtf8(statement.columnText(13)) });
            }
        }
        return photos;
    }

    MetadataFilterCounts SqliteCatalogRepository::metadataFilterCounts(
        const CatalogPhotoFilter& filter)
    {
        if (!filter.metadata.active())
            return { };
        auto query = database_.prepare(std::string { R"sql(
            SELECT evaluation, count(*) FROM (
                SELECT CASE evaluation WHEN 1 THEN 0 WHEN 0 THEN 1 ELSE
                    CASE WHEN jpeg_unavailable OR (?15 AND raw_unavailable)
                                   OR search_unavailable THEN 3
                         WHEN jpeg_malformed OR (?15 AND raw_malformed)
                                   OR search_malformed THEN 4 ELSE 2 END
                    END AS evaluation
                FROM (
                    SELECT )sql" }
            + (filter.metadata.facetsActive()
                    ? "m.jpeg_unavailable, m.raw_unavailable, m.jpeg_malformed, m.raw_malformed, "
                    : "0 AS jpeg_unavailable, 0 AS raw_unavailable, 0 AS jpeg_malformed,"
                      " 0 AS raw_malformed, ")
            + (filter.metadata.descriptive.tokens().empty()
                    ? "0 AS search_unavailable, 0 AS search_malformed, "
                    : "d.unavailable AS search_unavailable, d.malformed AS search_malformed, ")
            + metadataEvaluationSql(filter.metadata) + " AS evaluation FROM photos"
            + collectionScopeJoin(filter)
            + metadataSourcesJoin(filter.metadata)
            + (filter.metadata.descriptive.tokens().empty()
                    ? ""
                    : " LEFT JOIN descriptive_documents d ON d.photo_id = photos.id")
            + " WHERE 1" + photoFilterSql + ")) GROUP BY evaluation");
        query.bindInt(15,
            !filter.metadata.cameraMake.empty() || !filter.metadata.cameraModel.empty()
                || !filter.metadata.fromDate.empty() || !filter.metadata.throughDate.empty());
        bindPhotoFilter(query, filter);
        bindMetadataFilter(query, filter.metadata);
        MetadataFilterCounts counts;
        while (query.step()) {
            const auto count = query.columnInt64(1);
            switch (static_cast<MetadataEvaluation>(query.columnInt(0))) {
            case MetadataEvaluation::Match:
                counts.matched += count;
                break;
            case MetadataEvaluation::KnownNonMatch:
                counts.knownNonMatch += count;
                break;
            case MetadataEvaluation::Unavailable:
                counts.unavailable += count;
                counts.unknown += count;
                break;
            case MetadataEvaluation::Malformed:
                counts.malformed += count;
                counts.unknown += count;
                break;
            case MetadataEvaluation::Unknown:
                counts.unknown += count;
                break;
            }
        }
        return counts;
    }

    std::vector<std::string> SqliteCatalogRepository::metadataFacetOptions(
        MetadataField field, const std::optional<CollectionId>& collection, const std::optional<RollId>& roll)
    {
        if (field != MetadataField::CameraMake && field != MetadataField::CameraModel
            && field != MetadataField::Keyword) {
            return { };
        }
        if (collection && roll) throw std::invalid_argument("Choose one Library scope.");
        const std::string scope = roll
            ? " JOIN film_roll_memberships rm ON rm.roll_id = ?2 AND rm.photo_id = "
            : collection
            ? " JOIN collection_memberships cm ON cm.collection_id = ?2 AND cm.photo_id = "
            : "";
        const auto join = [&](const char* photo) { return collection || roll ? scope + photo : scope; };
        const auto keywords = std::string(R"sql(
            SELECT min(value), darkroom_metadata_key_v1(17, value) AS key FROM (
                SELECT v.value FROM photo_xmp_v1 s
            )sql") + join("s.photo_id") + R"sql(
                JOIN asset_xmp_values v ON v.asset_id = s.asset_id AND v.field = 17
                WHERE s.has_keywords AND v.value <> ''
                UNION ALL
                SELECT v.value FROM photo_xmp_v1 s
            )sql" + join("s.photo_id") + R"sql(
                JOIN photo_metadata_fields_v3 m ON m.photo_id = s.photo_id AND m.field = 17
                JOIN asset_metadata_values v ON v.asset_id = m.asset_id AND v.field = 17
                WHERE NOT s.has_keywords AND v.value <> ''
            ) GROUP BY key ORDER BY key LIMIT 100
        )sql";
        auto query = database_.prepare(field == MetadataField::Keyword ? keywords : std::string(R"sql(
            SELECT min(v.value), darkroom_metadata_key_v1(v.field, v.value) AS key
            FROM photo_metadata_fields_v3 m
        )sql") + join("m.photo_id") + R"sql(
            JOIN asset_metadata_values v ON v.asset_id = m.asset_id AND v.field = m.field
            WHERE v.field IN (0, 1, 2, 17) AND m.field = ?1 AND key IS NOT NULL
            GROUP BY key ORDER BY key LIMIT 100
        )sql");
        if (field != MetadataField::Keyword)
            query.bindInt(1, static_cast<int>(field));
        if (collection)
            query.bindText(2, collection->toString());
        if (roll)
            query.bindText(2, roll->toString());
        std::vector<std::string> values;
        while (query.step())
            values.push_back(query.columnText(0));
        return values;
    }

    std::vector<Collection> SqliteCatalogRepository::listCollections()
    {
        auto query = database_.prepare("SELECT id, display_name, name_key FROM collections"
                                       " ORDER BY name_key");
        std::vector<Collection> collections;
        while (query.step()) {
            auto id = CollectionId::parse(query.columnText(0));
            if (!id)
                throw std::runtime_error("Invalid Collection ID in catalog.");
            collections.push_back({ *id, { query.columnText(1), query.columnText(2) } });
        }
        return collections;
    }

    Collection SqliteCatalogRepository::createCollection(std::string_view input)
    {
        Collection collection { CollectionId::generate(), collectionNameV1(input) };
        auto query = database_.prepare("INSERT INTO collections VALUES (?1, ?2, ?3)"
                                       " ON CONFLICT(name_key) DO NOTHING RETURNING id");
        query.bindText(1, collection.id.toString());
        query.bindText(2, collection.name.display);
        query.bindText(3, collection.name.key);
        if (!query.step())
            throw std::invalid_argument("A collection with that name already exists.");
        (void)query.step();
        return collection;
    }

    bool SqliteCatalogRepository::renameCollection(const CollectionId& id, std::string_view input)
    {
        const auto name = collectionNameV1(input);
        auto query = database_.prepare("UPDATE collections SET display_name = ?2, name_key = ?3"
                                       " WHERE id = ?1 RETURNING id");
        query.bindText(1, id.toString());
        query.bindText(2, name.display);
        query.bindText(3, name.key);
        try {
            const bool renamed = query.step();
            if (renamed)
                (void)query.step();
            return renamed;
        }
        catch (const SqliteError& error) {
            if (error.code() != SQLITE_CONSTRAINT_UNIQUE)
                throw;
            throw std::invalid_argument("A collection with that name already exists.");
        }
    }

    bool SqliteCatalogRepository::deleteCollection(const CollectionId& id)
    {
        auto query = database_.prepare("DELETE FROM collections WHERE id = ?1 RETURNING id");
        query.bindText(1, id.toString());
        const bool removed = query.step();
        if (removed)
            (void)query.step();
        return removed;
    }

    namespace {
        void writeMembership(SqliteDatabase& database, std::string_view id,
            const std::vector<PhotoId>& photos, const char* sql)
        {
            if (photos.empty())
                return;
            SqliteTransaction transaction(database);
            auto query = database.prepare(sql);
            for (const auto& photo : photos) {
                query.bindText(1, id);
                query.bindText(2, photo.toString());
                (void)query.step();
                query.reset();
            }
            transaction.commit();
        }
    }

    void SqliteCatalogRepository::addCollectionPhotos(
        const CollectionId& id, const std::vector<PhotoId>& photos)
    {
        writeMembership(database_, id.toString(), photos,
            "INSERT INTO collection_memberships VALUES (?1, ?2)"
            " ON CONFLICT(collection_id, photo_id) DO NOTHING");
    }

    void SqliteCatalogRepository::removeCollectionPhotos(
        const CollectionId& id, const std::vector<PhotoId>& photos)
    {
        writeMembership(database_, id.toString(), photos,
            "DELETE FROM collection_memberships WHERE collection_id = ?1 AND photo_id = ?2");
    }

    std::int64_t SqliteCatalogRepository::collectionPhotoCount(const CollectionId& id)
    {
        auto query = database_.prepare(
            "SELECT count(*) FROM collection_memberships WHERE collection_id = ?1");
        query.bindText(1, id.toString());
        if (!query.step())
            throw std::runtime_error("The catalog did not return a collection count.");
        return query.columnInt64(0);
    }

    namespace {
        FilmRollMetadata validatedRollMetadata(FilmRollMetadata metadata)
        {
            const auto first = metadata.name.find_first_not_of(" \t\r\n");
            if (first == std::string::npos)
                throw std::invalid_argument("Enter a roll name.");
            metadata.name = metadata.name.substr(first, metadata.name.find_last_not_of(" \t\r\n") - first + 1);
            const auto validate = [](const std::string& text, std::size_t limit) {
                if (text.size() > limit || text.find('\0') != std::string::npos
                    || (!text.empty() && !metadataTextKeyV1(text)))
                    throw std::invalid_argument("Invalid film roll text or length.");
            };
            validate(metadata.name, 256);
            validate(metadata.stock, 256);
            validate(metadata.format, 256);
            validate(metadata.notes, 4096);
            if (metadata.nominalIso && *metadata.nominalIso <= 0)
                throw std::invalid_argument("Nominal ISO must be positive.");
            return metadata;
        }

        FilmRollMember readRollMember(SqliteStatement& row)
        {
            const auto photo = PhotoId::parse(row.columnText(0));
            const auto roll = RollId::parse(row.columnText(1));
            if (!photo || !roll) throw std::runtime_error("Invalid film roll membership identity.");
            return {*photo, *roll, row.columnIsNull(2) ? std::nullopt : std::optional<int>{row.columnInt(2)}};
        }

        void bindRollMetadata(SqliteStatement& query, const RollId& id, const FilmRollMetadata& metadata)
        {
            query.bindText(1, id.toString());
            query.bindText(2, metadata.name);
            query.bindText(3, metadata.stock);
            query.bindText(4, metadata.format);
            if (metadata.nominalIso) query.bindInt(5, *metadata.nominalIso);
            query.bindText(6, metadata.notes);
        }
    }

    std::vector<FilmRoll> SqliteCatalogRepository::listFilmRolls()
    {
        auto query = database_.prepare("SELECT id,name,stock,format,nominal_iso,notes FROM film_rolls ORDER BY name,id");
        std::vector<FilmRoll> result;
        while (query.step()) {
            const auto id = RollId::parse(query.columnText(0));
            if (!id) throw std::runtime_error("Invalid film roll identity.");
            result.push_back({*id, {query.columnText(1), query.columnText(2), query.columnText(3),
                query.columnIsNull(4) ? std::nullopt : std::optional<int>{query.columnInt(4)}, query.columnText(5)}});
        }
        return result;
    }

    FilmRoll SqliteCatalogRepository::createFilmRoll(FilmRollMetadata metadata)
    {
        FilmRoll roll{RollId::generate(), validatedRollMetadata(std::move(metadata))};
        auto query = database_.prepare("INSERT INTO film_rolls VALUES (?1,?2,?3,?4,?5,?6)");
        bindRollMetadata(query, roll.id, roll.metadata);
        (void)query.step();
        return roll;
    }

    bool SqliteCatalogRepository::updateFilmRoll(const RollId& id, FilmRollMetadata metadata)
    {
        auto query = database_.prepare("UPDATE film_rolls SET name=?2,stock=?3,format=?4,nominal_iso=?5,notes=?6 WHERE id=?1 RETURNING id");
        bindRollMetadata(query, id, validatedRollMetadata(std::move(metadata)));
        const bool updated = query.step();
        if (updated) (void)query.step();
        return updated;
    }

    bool SqliteCatalogRepository::deleteFilmRoll(const RollId& id)
    {
        auto query = database_.prepare("DELETE FROM film_rolls WHERE id=?1 RETURNING id");
        query.bindText(1, id.toString());
        const bool removed = query.step();
        if (removed) (void)query.step();
        return removed;
    }

    std::vector<FilmRollMember> SqliteCatalogRepository::filmRollMembers(const RollId& id)
    {
        auto query = database_.prepare("SELECT photo_id,roll_id,frame_number FROM film_roll_memberships WHERE roll_id=?1 ORDER BY frame_number IS NULL,frame_number,photo_id");
        query.bindText(1, id.toString());
        std::vector<FilmRollMember> result;
        while(query.step()) result.push_back(readRollMember(query));
        return result;
    }

    std::optional<FilmRollMember> SqliteCatalogRepository::filmRollMember(const PhotoId& id)
    {
        auto query = database_.prepare("SELECT photo_id,roll_id,frame_number FROM film_roll_memberships WHERE photo_id=?1");
        query.bindText(1, id.toString());
        if (!query.step()) return {};
        return readRollMember(query);
    }

    void SqliteCatalogRepository::assignFilmRoll(const RollId& roll, const std::vector<PhotoId>& photos, bool allowMove)
    {
        if (photos.empty()) return;
        SqliteTransaction transaction(database_);
        auto query = database_.prepare("INSERT INTO film_roll_memberships(photo_id,roll_id) VALUES(?1,?2)"
            " ON CONFLICT(photo_id) DO UPDATE SET roll_id=excluded.roll_id, frame_number=NULL WHERE roll_id<>excluded.roll_id");
        for (const auto& photo : photos) {
            const auto existing = filmRollMember(photo);
            if (existing && existing->roll != roll && !allowMove)
                throw std::invalid_argument("A selected photo belongs to another roll. Confirm moving it first.");
            query.bindText(1, photo.toString());
            query.bindText(2, roll.toString());
            (void)query.step();
            query.reset();
        }
        transaction.commit();
    }

    void SqliteCatalogRepository::removeFilmRollPhotos(const RollId& roll, const std::vector<PhotoId>& photos)
    {
        writeMembership(database_, roll.toString(), photos,
            "DELETE FROM film_roll_memberships WHERE roll_id=?1 AND photo_id=?2");
    }

    void SqliteCatalogRepository::setFilmRollFrames(const RollId& roll, const std::vector<FrameAssignment>& frames)
    {
        if (frames.empty()) return;
        SqliteTransaction transaction(database_);
        std::set<std::string> selected;
        std::set<int> numbers;
        for (const auto& frame : frames) {
            const auto existing = filmRollMember(frame.photo);
            if (!existing || existing->roll != roll || existing->frame != frame.previous
                || !selected.insert(frame.photo.toString()).second)
                throw std::invalid_argument("Frame assignments changed or contain invalid membership. Preview again.");
            if (frame.frame && (*frame.frame < 0 || !numbers.insert(*frame.frame).second))
                throw std::invalid_argument("Frame numbers must be nonnegative and unique.");
        }
        for (const auto& member : filmRollMembers(roll)) {
            if (member.frame && numbers.count(*member.frame) && !selected.count(member.photo.toString()))
                throw std::invalid_argument("A proposed frame number belongs to an unselected photo.");
        }
        auto clear = database_.prepare("UPDATE film_roll_memberships SET frame_number=NULL WHERE photo_id=?1");
        auto assign = database_.prepare("UPDATE film_roll_memberships SET frame_number=?2 WHERE photo_id=?1");
        for (const auto& frame : frames) {
            clear.bindText(1, frame.photo.toString());
            (void)clear.step();
            clear.reset();
        }
        for (const auto& frame : frames) {
            if (!frame.frame) continue;
            assign.bindText(1, frame.photo.toString());
            assign.bindInt(2, *frame.frame);
            (void)assign.step();
            assign.reset();
        }
        transaction.commit();
    }

    std::optional<AssetMetadataSnapshot> SqliteCatalogRepository::findAssetMetadata(
        const AssetId& id)
    {
        auto query = database_.prepare(R"sql(
            SELECT m.content_hash, m.discovery_version, m.status,
                   v.position, v.field, v.value, v.standard, v.location, v.property, v.conflict,
                   o.standard, o.location, o.property, m.container, v.sensitivity_kind,
                   m.capture_settings_malformed
            FROM asset_metadata m
            LEFT JOIN asset_metadata_values v ON v.asset_id = m.asset_id
            LEFT JOIN asset_metadata_origins o ON o.asset_id = v.asset_id AND o.position = v.position
            WHERE m.asset_id = ?1 ORDER BY v.position, o.ordinal
        )sql");
        query.bindText(1, id.toString());
        if (!query.step())
            return { };
        const auto hash = query.columnBlob(0);
        FileHash::Digest digest { };
        if (hash.size() != digest.size())
            return { };
        std::copy(hash.begin(), hash.end(), digest.begin());
        AssetMetadataSnapshot result { id, FileHash(HashAlgorithm::Sha256, digest),
            query.columnInt(1),
            { static_cast<MetadataStatus>(query.columnInt(2)), { }, query.columnInt(15) != 0 },
            static_cast<MetadataContainer>(query.columnInt(13)) };
        const auto origin = [&](int column) {
            return MetadataOrigin { static_cast<MetadataStandard>(query.columnInt(column)),
                static_cast<MetadataLocation>(query.columnInt(column + 1)),
                query.columnText(column + 2) };
        };
        int last = -1;
        do {
            if (query.columnIsNull(3))
                break;
            const auto position = query.columnInt(3);
            if (position != last) {
                result.metadata.values.push_back({ static_cast<MetadataField>(query.columnInt(4)),
                    query.columnText(5), origin(6), query.columnInt(9) != 0, { },
                    static_cast<SensitivityKind>(query.columnInt(14)) });
                last = position;
            }
            if (!query.columnIsNull(10))
                result.metadata.values.back().otherOrigins.push_back(origin(10));
        } while (query.step());
        if (result.container == MetadataContainer::Raw && result.discoveryVersion >= 3) {
            auto lens = database_.prepare(
                "SELECT key, value FROM asset_lens_evidence WHERE asset_id = ?1 ORDER BY key");
            lens.bindText(1, id.toString());
            while (lens.step()) {
                if (!result.metadata.lens)
                    result.metadata.lens.emplace();
                auto& evidence = *result.metadata.lens;
                const auto key = static_cast<LensEvidenceKey>(lens.columnInt(0));
                if (key == LensEvidenceKey::State)
                    evidence.identity = static_cast<LensIdentity>(lens.columnInt(1));
                else if (key == LensEvidenceKey::Malformed)
                    evidence.malformed = true;
                else
                    evidence.observations.emplace_back(key, lens.columnText(1));
            }
        }
        return result;
    }

    std::optional<AssetId> SqliteCatalogRepository::metadataJpeg(const PhotoId& id, bool ready)
    {
        auto query = database_.prepare("SELECT jpeg_id FROM photo_metadata_sources_v3"
                                       " WHERE photo_id = ?1 AND (NOT ?2 OR jpeg_ready)");
        query.bindText(1, id.toString());
        query.bindInt(2, ready);
        if (!query.step() || query.columnIsNull(0))
            return { };
        return AssetId::parse(query.columnText(0));
    }

    std::optional<PhotoMetadataContributors> SqliteCatalogRepository::metadataContributors(
        const PhotoId& id)
    {
        auto query = database_.prepare("SELECT raw_id, jpeg_id FROM photo_metadata_sources_v3"
                                       " WHERE photo_id = ?1");
        query.bindText(1, id.toString());
        if (!query.step())
            return { };
        if (query.columnIsNull(0) && query.columnIsNull(1))
            return PhotoMetadataContributors { };
        const auto assets = findAssetsForPhoto(id);
        const auto assetAt = [&](int column) -> std::optional<Asset> {
            if (query.columnIsNull(column))
                return { };
            const auto assetId = AssetId::parse(query.columnText(column));
            const auto asset = std::find_if(assets.begin(), assets.end(),
                [&](const Asset& candidate) { return candidate.id() == assetId; });
            if (asset == assets.end())
                throw std::runtime_error("Missing Asset in metadata contributor selection.");
            return *asset;
        };
        return PhotoMetadataContributors { assetAt(0), assetAt(1) };
    }

    bool SqliteCatalogRepository::commitPhotoMetadata(const PhotoId& id,
        const PhotoMetadataContributors& expected,
        const std::vector<EmbeddedMetadataUpdate>& embedded,
        const std::optional<SidecarSnapshot>& sidecar, const std::function<bool()>& stillCurrent)
    {
        SqliteTransaction transaction(database_);
        const auto current = metadataContributors(id);
        const auto matches
            = [](const std::optional<Asset>& left, const std::optional<Asset>& right) {
                  return left && right ? left->id() == right->id() && left->path() == right->path()
                          && left->fingerprint() == right->fingerprint()
                          && left->availability() == right->availability()
                          && left->role() == right->role()
                                       : !left && !right;
              };
        if (!current || !matches(current->raw, expected.raw)
            || !matches(current->jpeg, expected.jpeg))
            return false;
        for (const auto& change : embedded) {
            const Asset* asset = current->raw && current->raw->id() == change.asset ? &*current->raw
                : current->jpeg && current->jpeg->id() == change.asset ? &*current->jpeg
                                                                       : nullptr;
            if (!asset
                || (change.replacement
                    && (change.replacement->asset != asset->id()
                        || change.replacement->metadata.status > MetadataStatus::Malformed)))
                throw std::logic_error("Invalid embedded metadata batch update.");
            if (change.replacement)
                writeAssetMetadata(*asset, *change.replacement);
            else
                setAssetMetadataUnavailable(*asset, change.unavailable);
        }
        if (sidecar) {
            if (!current->sidecarOwner())
                throw std::logic_error("Invalid sidecar metadata batch update.");
            writeSidecarMetadata(*current->sidecarOwner(), *sidecar);
        }
        if (!stillCurrent())
            return false;
        transaction.commit();
        return true;
    }

    PhotoLensMetadata SqliteCatalogRepository::resolvedLensMetadata(const PhotoId& id)
    {
        auto query = database_.prepare(
            "SELECT raw_id, jpeg_id, raw_current, jpeg_ready FROM photo_metadata_sources_v3"
            " WHERE photo_id = ?1 AND raw_id IS NOT NULL");
        query.bindText(1, id.toString());
        if (!query.step())
            return { };
        const auto candidate
            = [&](int column, int available) -> std::optional<AssetMetadataSnapshot> {
            if (!query.columnInt(available) || query.columnIsNull(column))
                return { };
            const auto id = AssetId::parse(query.columnText(column));
            return id ? findAssetMetadata(*id) : std::nullopt;
        };
        auto raw = candidate(0, 2);
        if (raw && raw->discoveryVersion != rawMetadataDiscoveryVersion)
            raw.reset();
        return resolvePhotoLens(std::move(raw), candidate(1, 3));
    }

    std::vector<PhotoMetadataField> SqliteCatalogRepository::resolvedCaptureMetadata(
        const PhotoId& id)
    {
        auto query = database_.prepare(R"sql(
            SELECT field, asset_id, companion_id FROM photo_metadata_fields_v3
            WHERE photo_id = ?1 AND field <> 17 AND asset_id IS NOT NULL ORDER BY field
        )sql");
        query.bindText(1, id.toString());
        std::vector<PhotoMetadataField> values;
        while (query.step()) {
            const auto field = static_cast<MetadataField>(query.columnInt(0));
            const auto candidate = [&](int column) -> std::optional<ResolvedMetadataValue> {
                if (query.columnIsNull(column))
                    return { };
                const auto asset = AssetId::parse(query.columnText(column));
                if (!asset)
                    throw std::runtime_error("Invalid Asset ID in metadata resolver");
                const auto snapshot = findAssetMetadata(*asset);
                if (!snapshot)
                    return { };
                const auto value = std::find_if(snapshot->metadata.values.begin(),
                    snapshot->metadata.values.end(),
                    [field](const auto& item) { return item.field == field; });
                if (value == snapshot->metadata.values.end())
                    return { };
                return ResolvedMetadataValue { *asset, snapshot->container, *value };
            };
            if (auto selected = candidate(1)) {
                auto companion = candidate(2);
                if (companion)
                    selected->value.conflict
                        |= !equivalentMetadata(selected->value, companion->value);
                values.push_back({ std::move(*selected), std::move(companion) });
            }
        }
        return values;
    }

    void SqliteCatalogRepository::setAssetMetadataUnavailable(const Asset& asset, bool unavailable)
    {
        constexpr auto current
            = "SELECT id FROM assets WHERE id = ?1 AND path = ?2 AND content_hash = ?3";
        const std::string sql = unavailable
            ? std::string("INSERT OR IGNORE INTO asset_metadata_unavailable ") + current
            : std::string("DELETE FROM asset_metadata_unavailable WHERE asset_id IN (") + current
                + ")";
        auto query = database_.prepare(sql);
        query.bindText(1, asset.id().toString());
        query.bindText(2, pathToUtf8(asset.path()));
        const auto& expected = asset.fingerprint().contentHash.digest();
        query.bindBlob(3, expected.data(), expected.size());
        (void)query.step();
    }

    bool SqliteCatalogRepository::isAssetMetadataUnavailable(const AssetId& id)
    {
        auto query
            = database_.prepare("SELECT 1 FROM asset_metadata_unavailable WHERE asset_id = ?1");
        query.bindText(1, id.toString());
        return query.step();
    }

    std::optional<SidecarSnapshot> SqliteCatalogRepository::findSidecarMetadata(const Asset& asset)
    {
        auto query = database_.prepare(R"sql(
            SELECT s.path, s.content_hash, s.discovery_version, s.status, v.field, v.value, v.property
            FROM asset_xmp_sidecars s
            JOIN assets a ON a.id = s.asset_id AND a.path = s.image_path
            LEFT JOIN asset_xmp_values v ON v.asset_id = s.asset_id AND s.status = 0
            WHERE s.asset_id = ?1 AND s.image_path = ?2 ORDER BY v.position
        )sql");
        query.bindText(1, asset.id().toString());
        query.bindText(2, pathToUtf8(asset.path()));
        if (!query.step())
            return { };
        SidecarSnapshot result { pathFromUtf8(query.columnText(0)), { }, query.columnInt(2),
            { static_cast<SidecarStatus>(query.columnInt(3)), { } } };
        if (!query.columnIsNull(1)) {
            const auto bytes = query.columnBlob(1);
            FileHash::Digest hash { };
            if (bytes.size() != hash.size())
                throw std::runtime_error("Invalid XMP sidecar SHA-256");
            std::copy(bytes.begin(), bytes.end(), hash.begin());
            result.contentHash.emplace(HashAlgorithm::Sha256, hash);
        }
        do {
            if (query.columnIsNull(4))
                break;
            result.metadata.values.push_back({ static_cast<MetadataField>(query.columnInt(4)),
                query.columnText(5),
                { MetadataStandard::Xmp, MetadataLocation::Sidecar, query.columnText(6) },
                false, { } });
        } while (query.step());
        return result;
    }

    void SqliteCatalogRepository::saveSidecarMetadata(
        const Asset& asset, const SidecarSnapshot& snapshot)
    {
        const auto assetId = asset.id().toString();
        const auto imagePath = pathToUtf8(asset.path());
        SqliteTransaction transaction(database_);
        auto current = database_.prepare("SELECT 1 FROM assets WHERE id = ?1 AND path = ?2");
        current.bindText(1, assetId);
        current.bindText(2, imagePath);
        if (!current.step())
            return;
        writeSidecarMetadata(asset, snapshot);
        transaction.commit();
    }

    void SqliteCatalogRepository::writeSidecarMetadata(
        const Asset& asset, const SidecarSnapshot& snapshot)
    {
        const auto assetId = asset.id().toString();
        const auto imagePath = pathToUtf8(asset.path());
        const auto sidecarPath = pathToUtf8(snapshot.path);
        if (snapshot.metadata.status == SidecarStatus::Ready) {
            // A reassociation must retire the old override in the same commit.
            auto retire = database_.prepare(
                "UPDATE asset_xmp_sidecars SET status = 1 WHERE path = ?1 AND asset_id <> ?2"
                " AND status = 0");
            retire.bindText(1, sidecarPath);
            retire.bindText(2, assetId);
            (void)retire.step();
        }
        auto remove = database_.prepare("DELETE FROM asset_xmp_sidecars WHERE asset_id = ?1");
        remove.bindText(1, assetId);
        (void)remove.step();
        auto header = database_.prepare("INSERT INTO asset_xmp_sidecars VALUES (?1, ?2, ?3, ?4, ?5, ?6)");
        header.bindText(1, assetId);
        header.bindText(2, imagePath);
        header.bindText(3, sidecarPath);
        if (snapshot.contentHash) {
            const auto& digest = snapshot.contentHash->digest();
            header.bindBlob(4, digest.data(), digest.size());
        }
        header.bindInt(5, snapshot.discoveryVersion);
        header.bindInt(6, static_cast<int>(snapshot.metadata.status));
        (void)header.step();
        if (snapshot.metadata.status == SidecarStatus::Ready) {
            auto insert = database_.prepare("INSERT INTO asset_xmp_values VALUES (?1, ?2, ?3, ?4, ?5)");
            int position = 0;
            for (const auto& value : snapshot.metadata.values) {
                insert.bindText(1, assetId);
                insert.bindInt(2, position++);
                insert.bindInt(3, static_cast<int>(value.field));
                insert.bindText(4, value.value);
                insert.bindText(5, value.winner.property);
                (void)insert.step();
                insert.reset();
            }
        }
    }

    void SqliteCatalogRepository::saveAssetMetadata(
        const Asset& asset, const AssetMetadataSnapshot& snapshot)
    {
        if (asset.id() != snapshot.asset || snapshot.metadata.status > MetadataStatus::Malformed)
            return;
        SqliteTransaction transaction(database_);
        {
            auto current = database_.prepare(
                "SELECT 1 FROM assets WHERE id = ?1 AND path = ?2 AND content_hash = ?3;");
            current.bindText(1, asset.id().toString());
            current.bindText(2, pathToUtf8(asset.path()));
            const auto& expected = asset.fingerprint().contentHash.digest();
            current.bindBlob(3, expected.data(), expected.size());
            if (!current.step())
                return;
        }
        writeAssetMetadata(asset, snapshot);
        transaction.commit();
    }

    void SqliteCatalogRepository::writeAssetMetadata(
        const Asset& asset, const AssetMetadataSnapshot& snapshot)
    {
        setAssetMetadataUnavailable(asset, false);
        auto remove = database_.prepare("DELETE FROM asset_metadata WHERE asset_id = ?1;");
        remove.bindText(1, asset.id().toString());
        (void)remove.step();
        auto insert
            = database_.prepare("INSERT INTO asset_metadata VALUES (?1, ?2, ?3, ?4, ?5, ?6);");
        insert.bindText(1, asset.id().toString());
        const auto& digest = snapshot.contentHash.digest();
        insert.bindBlob(2, digest.data(), digest.size());
        insert.bindInt(3, snapshot.discoveryVersion);
        insert.bindInt(4, static_cast<int>(snapshot.metadata.status));
        insert.bindInt(5, static_cast<int>(snapshot.container));
        insert.bindInt(6, snapshot.metadata.captureSettingsMalformed);
        (void)insert.step();
        if (snapshot.container == MetadataContainer::Raw && snapshot.metadata.lens) {
            const auto& evidence = *snapshot.metadata.lens;
            auto lens = database_.prepare("INSERT INTO asset_lens_evidence VALUES (?1, ?2, ?3)");
            const auto save = [&](LensEvidenceKey key, const std::string& value) {
                lens.bindText(1, asset.id().toString());
                lens.bindInt(2, static_cast<int>(key));
                lens.bindText(3, value);
                (void)lens.step();
                lens.reset();
            };
            save(LensEvidenceKey::State, std::to_string(static_cast<int>(evidence.identity)));
            if (evidence.malformed)
                save(LensEvidenceKey::Malformed, "1");
            for (const auto& [key, value] : evidence.observations)
                save(key, value);
        }
        auto value = database_.prepare(
            "INSERT INTO asset_metadata_values VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9);");
        auto source = database_.prepare(
            "INSERT INTO asset_metadata_origins VALUES (?1, ?2, ?3, ?4, ?5, ?6);");
        const auto bindOrigin
            = [](SqliteStatement& statement, int index, const MetadataOrigin& origin) {
                  statement.bindInt(index, static_cast<int>(origin.standard));
                  statement.bindInt(index + 1, static_cast<int>(origin.location));
                  statement.bindText(index + 2, origin.property);
              };
        int position = 0;
        for (const auto& field : snapshot.metadata.values) {
            value.bindText(1, asset.id().toString());
            value.bindInt(2, position);
            value.bindInt(3, static_cast<int>(field.field));
            value.bindText(4, field.value);
            bindOrigin(value, 5, field.winner);
            value.bindInt(8, field.conflict);
            value.bindInt(9, static_cast<int>(field.sensitivityKind));
            (void)value.step();
            value.reset();
            int ordinal = 0;
            for (const auto& origin : field.otherOrigins) {
                source.bindText(1, asset.id().toString());
                source.bindInt(2, position);
                source.bindInt(3, ordinal++);
                bindOrigin(source, 4, origin);
                (void)source.step();
                source.reset();
            }
            ++position;
        }
    }

    std::vector<Asset> SqliteCatalogRepository::findAssetsForPhoto(const PhotoId& photoId)
    {
        auto statement = database_.prepare("SELECT "
                                           "id,"
                                           "photo_id,"
                                           "path,"
                                           "role,"
                                           "availability,"
                                           "size_bytes,"
                                           "modified_time_utc_ns,"
                                           "hash_algorithm,"
                                           "content_hash "
                                           "FROM assets "
                                           "WHERE photo_id = ?1 "
                                           "ORDER BY role, id;");

        statement.bindText(1, photoId.toString());

        std::vector<Asset> assets;

        while (statement.step()) {
            assets.push_back(deserializeAsset(statement));
        }

        return assets;
    }

    bool SqliteCatalogRepository::relinkAsset(const Asset& expected, const Asset& replacement)
    {
        const auto& fingerprint = expected.fingerprint();
        auto statement = database_.prepare(
            "UPDATE assets SET path = ?1, modified_time_utc_ns = ?2, availability = ?3 "
            "WHERE id = ?4 AND photo_id = ?5 AND path = ?6 AND role = ?7 AND availability = ?8 "
            "AND size_bytes = ?9 AND modified_time_utc_ns = ?10 AND hash_algorithm = ?11 "
            "AND content_hash = ?12 RETURNING id;");
        statement.bindText(1, pathToUtf8(replacement.path()));
        statement.bindInt64(2, replacement.fingerprint().modifiedTimeUtcNs);
        statement.bindInt(3, serializeAvailability(replacement.availability()));
        statement.bindText(4, expected.id().toString());
        statement.bindText(5, expected.photoId().toString());
        statement.bindText(6, pathToUtf8(expected.path()));
        statement.bindInt(7, serializeAssetRole(expected.role()));
        statement.bindInt(8, serializeAvailability(expected.availability()));
        statement.bindInt64(9, checkedFileSize(fingerprint.sizeBytes));
        statement.bindInt64(10, fingerprint.modifiedTimeUtcNs);
        statement.bindInt(11, serializeHashAlgorithm(fingerprint.contentHash.algorithm()));
        statement.bindBlob(
            12, fingerprint.contentHash.digest().data(), fingerprint.contentHash.digest().size());
        const bool changed = statement.step();
        if (changed) {
            // Finish the statement so any commit error is raised before reporting success.
            (void)statement.step();
        }
        return changed;
    }

    std::vector<Asset> SqliteCatalogRepository::findAssetsByContentHash(const FileHash& hash)
    {
        auto statement = database_.prepare("SELECT "
                                           "id,"
                                           "photo_id,"
                                           "path,"
                                           "role,"
                                           "availability,"
                                           "size_bytes,"
                                           "modified_time_utc_ns,"
                                           "hash_algorithm,"
                                           "content_hash "
                                           "FROM assets "
                                           "WHERE hash_algorithm = ?1 "
                                           "AND content_hash = ?2 "
                                           "ORDER BY id;");

        bindContentHash(statement, hash);

        std::vector<Asset> assets;

        while (statement.step()) {
            assets.push_back(deserializeAsset(statement));
        }

        return assets;
    }

    std::optional<CatalogDuplicate> SqliteCatalogRepository::findDuplicateByContentHash(
        const FileHash& hash)
    {
        auto statement = prepareDuplicateLookup(database_);
        return lookupDuplicate(statement, hash);
    }

} // namespace afterimage
