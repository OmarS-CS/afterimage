#include "batch_export.hpp"
#include "export_file.hpp"
#include "qt_path.hpp"
#include "core/file_hasher.hpp"
#include "core/preview_memory.hpp"
#include "core/metadata_filter.hpp"

#include <QFileInfo>
#include <QThread>

#include <algorithm>
#include <set>
#include <stdexcept>

namespace afterimage::frontend {
    namespace {
        QString fromError(const std::exception& error) { return QString::fromUtf8(error.what()); }

        std::string nameKey(const std::filesystem::path& filename)
        {
            const auto text = displayPath(filename).toUtf8().toStdString();
            return metadataTextKeyV1(text).value_or(text);
        }

        bool occupied(const std::filesystem::path& path)
        {
            std::error_code error;
            const auto status = std::filesystem::symlink_status(path, error);
            if (status.type() == std::filesystem::file_type::not_found)
                return false;
            if (error)
                throw std::filesystem::filesystem_error(
                    "Could not inspect export destination", path, error);
            return true;
        }

        bool sameAsset(const Asset& a, const Asset& b)
        {
            return a.id() == b.id() && a.photoId() == b.photoId() && a.role() == b.role()
                && a.path() == b.path() && a.fingerprint() == b.fingerprint();
        }

        std::optional<RollId> numberedRoll(
            const LibrarySession& library, const std::vector<PhotoId>& photos)
        {
            std::optional<RollId> roll;
            for (const auto& photo : photos) {
                const auto member = library.filmRollMember(photo);
                if (!member || !member->frame || (roll && *roll != member->roll))
                    return {};
                roll = member->roll;
            }
            return roll;
        }

        // Mirrors the source classes accepted by the canonical loader. The loader itself
        // chooses the first decodable reviewed candidate, including legacy RAW replay.
        bool possibleSource(
            const Asset& asset, const Asset& primary, SourceInterpretation interpretation)
        {
            const auto primaryType = classifyPhotoFile(primary.path());
            if (primaryType == PhotoFileType::Jpeg)
                return asset.id() == primary.id();
            if (primaryType != PhotoFileType::Raw)
                return false;
            if (interpretation.version != SourceInterpretationVersion::RawNativeV1)
                return asset.id() == primary.id()
                    || isJpegPreviewCandidate(primaryType, asset.role(), asset.path());
            if (interpretation.mode != RawSourceMode::Companion)
                return asset.id() == primary.id();
            const auto type = classifyPhotoFile(asset.path());
            return asset.role() == AssetRole::Companion
                && (type == PhotoFileType::Jpeg || type == PhotoFileType::Thumbnail);
        }

        void verifyCatalog(const LibrarySession& library, const BatchExportItem& item)
        {
            const auto current = library.variant(item.variant->key.id);
            if (!current.isDefault() || current.key != item.variant->key
                || current.recipe != item.variant->recipe || current.source != item.variant->source
                || thumbnailRecipeFingerprint(current.recipe) != *item.recipeFingerprint)
                throw std::runtime_error("The reviewed default Variant changed.");
            const auto assets = library.assetsForPhoto(item.photo);
            if (assets.size() != item.assets.size()
                || !std::equal(assets.begin(), assets.end(), item.assets.begin(), sameAsset))
                throw std::runtime_error("The reviewed source assets changed.");
        }

        bool admissibleEncodedSize(const BatchExportSource& source)
        {
            if (!source.observation.fingerprint) return false;
            const auto limit = classifyPhotoFile(source.asset.path()) == PhotoFileType::Raw
                ? imaging::maxRawFileBytes : static_cast<std::uint64_t>(maxEncodedJpegBytes);
            return source.observation.fingerprint->size > 0 && source.observation.fingerprint->size <= limit;
        }

        void verifySourceObservations(const BatchExportItem& item)
        {
            for (const auto& source : item.sources)
                if (!(stampThumbnailSource(source.asset.path()) == source.observation))
                    throw std::runtime_error("A reviewed source changed or became unavailable.");
        }

        void verifyBytes(const BatchExportSource& source, const std::function<bool()>& cancelled)
        {
            std::vector<char> unused;
            const auto digest
                = Sha256FileHasher {}.hashFileWithPrefix(source.asset.path(), 0, unused, cancelled);
            if (!digest || *digest != source.asset.fingerprint().contentHash
                || !(stampThumbnailSource(source.asset.path()) == source.observation))
                throw std::runtime_error(
                    "The source bytes no longer match the reviewed catalog revision.");
        }
    }

    QString safeExportBasename(QString name)
    {
        const QString forbidden = QStringLiteral("<>:\"/\\|?*");
        for (int i = 0; i < name.size(); ++i) {
            const auto c = name.at(i);
            if (c.unicode() < 32 || c.unicode() == 127 || forbidden.contains(c))
                name[i] = QLatin1Char('_');
        }
        name = name.trimmed();
        // Bound both UTF-8 bytes and UTF-16 code units, preserving complete characters.
        while (name.toUtf8().size() > 180 || name.size() > 120) {
            const bool pair = name.size() >= 2 && name.at(name.size() - 1).isLowSurrogate()
                && name.at(name.size() - 2).isHighSurrogate();
            name.chop(pair ? 2 : 1);
        }
        while (name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' ')))
            name.chop(1);
        if (name.isEmpty())
            name = QStringLiteral("photo");
        const auto device = name.section(QLatin1Char('.'), 0, 0).trimmed().toUpper();
        const bool numberedDevice = device.size() == 4
            && (device.startsWith(QStringLiteral("COM"))
                || device.startsWith(QStringLiteral("LPT")))
            && QStringLiteral("123456789\u00b9\u00b2\u00b3").contains(device.at(3));
        if (numberedDevice || device == QStringLiteral("CON") || device == QStringLiteral("PRN")
            || device == QStringLiteral("AUX") || device == QStringLiteral("NUL")
            || device == QStringLiteral("CONIN$") || device == QStringLiteral("CONOUT$"))
            name.prepend(QLatin1Char('_'));
        return name;
    }

    bool canUseRollFrameNames(const LibrarySession& library, const std::vector<PhotoId>& photos)
    {
        return numberedRoll(library, photos).has_value();
    }

    BatchExportPlan planBatchExport(const LibrarySession& library, std::vector<PhotoId> photos,
        const std::filesystem::path& directory, JpegExportOptions options, BatchExportNaming naming,
        BatchExportCollision collision)
    {
        if (options.quality < 0 || options.quality > 100 || options.resizeEdge < 0
            || options.resizeEdge > JpegExportOptions::maxEdge)
            throw std::invalid_argument("Invalid JPEG export settings.");
        if (!directory.is_absolute()) throw std::invalid_argument("Choose an absolute export directory.");
        const auto dest = std::filesystem::canonical(directory);
        if (!std::filesystem::is_directory(dest))
            throw std::invalid_argument("Choose an existing export directory.");
        std::set<std::string> reserved;
        for (const auto& entry : std::filesystem::directory_iterator(dest))
            reserved.insert(nameKey(entry.path().filename()));
        std::sort(photos.begin(), photos.end(),
            [](const PhotoId& a, const PhotoId& b) { return a.toString() < b.toString(); });
        photos.erase(std::unique(photos.begin(), photos.end()), photos.end());
        for (const auto& photo : photos) {
            for (const auto& asset : library.assetsForPhoto(photo)) {
                std::error_code error;
                const auto parent = std::filesystem::canonical(asset.path().parent_path(), error);
                if (!error && parent == dest)
                    reserved.insert(nameKey(asset.path().filename()));
            }
        }
        QString rollName;
        std::optional<RollId> selectedRoll;
        if (naming == BatchExportNaming::RollFrame) {
            selectedRoll = numberedRoll(library, photos);
            if (!selectedRoll)
                throw std::invalid_argument("Roll naming requires numbered Photos from one roll.");
            for (const auto& candidate : library.listFilmRolls())
                if (candidate.id == *selectedRoll)
                    rollName = QString::fromStdString(candidate.metadata.name);
            if (rollName.isEmpty())
                throw std::runtime_error("The selected roll no longer exists.");
        }
        BatchExportPlan plan { library.catalogPath(), dest, options, {} };
        for (const auto& photo : photos) {
            BatchExportItem item { photo };
            try {
                item.variant = library.variantsForPhoto(photo).front();
                item.recipeFingerprint = thumbnailRecipeFingerprint(item.variant->recipe);
                item.assets = library.assetsForPhoto(photo);
                const auto primary = std::find_if(item.assets.begin(), item.assets.end(),
                    [](const Asset& asset) { return asset.role() == AssetRole::Primary; });
                if (primary == item.assets.end())
                    throw std::runtime_error("No primary source.");
                QString basename = displayPath(primary->path().stem());
                if (naming == BatchExportNaming::RollFrame) {
                    const auto member = library.filmRollMember(photo);
                    if (!member || !member->frame || member->roll != *selectedRoll)
                        throw std::runtime_error(
                            "The reviewed roll or frame number is unavailable.");
                    basename = rollName + QStringLiteral("-")
                        + QStringLiteral("%1").arg(*member->frame, 3, 10, QLatin1Char('0'));
                }
                basename = safeExportBasename(basename);
                auto filename = [&](int suffix) {
                    return nativePath(basename
                        + (suffix ? QStringLiteral("-%1").arg(suffix) : QString {})
                        + QStringLiteral(".jpg"));
                };
                int suffix = 0;
                item.destination = dest / filename(suffix);
                for (const auto& asset : item.assets)
                    if (possibleSource(asset, *primary, item.variant->source))
                        item.sources.push_back({ asset, stampThumbnailSource(asset.path()) });
                if (std::none_of(item.sources.begin(), item.sources.end(),
                        [](const BatchExportSource& source) {
                            return source.observation.fingerprint.has_value();
                        }))
                    throw std::runtime_error("No available source candidate.");
                if (std::any_of(item.sources.begin(), item.sources.end(), [](const BatchExportSource& source) {
                    return source.observation.fingerprint && source.observation.fingerprint->size != source.asset.fingerprint().sizeBytes;
                })) throw std::runtime_error("A source size differs from the catalog revision.");
                if (std::none_of(item.sources.begin(), item.sources.end(), admissibleEncodedSize))
                    throw std::runtime_error("No source candidate is within the established encoded-size limit.");
                if (std::none_of(item.sources.begin(), item.sources.end(),
                        [&](const BatchExportSource& source) {
                            const auto& recipe = item.variant->recipe;
                            const auto& hash = source.asset.fingerprint().contentHash;
                            return admissibleEncodedSize(source)
                                && (!recipe.crop
                                    || recipe.crop->matchesSource(
                                        source.asset.id(), hash, item.variant->source))
                                && (!recipe.negative
                                    || recipe.negative->matchesSource(
                                        source.asset.id(), hash, item.variant->source));
                        }))
                    throw std::runtime_error("Saved crop or film-base binding is incompatible with "
                                             "the reviewed source candidates.");
                while (reserved.count(nameKey(item.destination.filename()))
                    || occupied(item.destination)) {
                    if (collision == BatchExportCollision::Skip) {
                        item.issue = QObject::tr("Destination collision — skip");
                        break;
                    }
                    if (suffix == 100000)
                        throw std::runtime_error("Could not allocate a unique export filename.");
                    item.destination = dest / filename(++suffix);
                    item.disambiguated = true;
                }
                if (item.issue.isEmpty())
                    reserved.insert(nameKey(item.destination.filename()));
            }
            catch (const std::exception& error) {
                item.issue = fromError(error);
            }
            plan.items.push_back(std::move(item));
        }
        return plan;
    }

    std::vector<BatchExportItemResult> executeBatchExport(const BatchExportPlan& plan,
        const std::function<bool()>& cancelled, const BatchExportProgress& progress)
    {
        const auto stopping = [&] {
            return (cancelled && cancelled())
                || QThread::currentThread()->isInterruptionRequested();
        };
        std::vector<BatchExportItemResult> results;
        QString sharedFailure;
        std::unique_ptr<LibrarySession> library;
        try {
            library = LibrarySession::open(plan.catalog, false);
        }
        catch (const std::exception& error) {
            sharedFailure = fromError(error);
        }
        for (const auto& item : plan.items) {
            BatchExportItemResult result { item.photo, item.destination, BatchExportStatus::Failed,
                {} };
            if (!item.issue.isEmpty()) {
                result.status = BatchExportStatus::Skipped;
                result.detail = item.issue;
            }
            else if (stopping()) {
                result.status = BatchExportStatus::Cancelled;
                result.detail = QObject::tr("Cancelled");
            }
            else if (!sharedFailure.isEmpty())
                result.detail = sharedFailure;
            else {
                try {
                    if (!item.variant || !item.recipeFingerprint
                        || item.destination.parent_path() != plan.directory
                        || item.destination.filename().empty() || item.sources.empty())
                        throw std::runtime_error("Invalid reviewed export target.");
                    const auto checkDirectory = [&] {
                        std::error_code error;
                        if (!std::filesystem::is_directory(plan.directory, error) || error
                            || std::filesystem::canonical(plan.directory, error) != plan.directory
                            || error || !QFileInfo(displayPath(plan.directory)).isWritable()) {
                            sharedFailure
                                = QObject::tr("Export directory is unavailable or unwritable.");
                            throw std::runtime_error(sharedFailure.toStdString());
                        }
                    };
                    checkDirectory();
                    if (occupied(item.destination))
                        throw std::runtime_error("The reviewed destination is now occupied.");
                    verifyCatalog(*library, item);
                    verifySourceObservations(item);
                    // In a multi-candidate legacy/companion path, establish that earlier candidates
                    // did not change their decodability by changing bytes after the review.
                    if (item.sources.size() > 1)
                        for (const auto& candidate : item.sources)
                            if (admissibleEncodedSize(candidate))
                                verifyBytes(candidate, stopping);
                    // One independent reservation per sequential item. It spans
                    // development, encoding and destruction of the decoded source.
                    memory::EssentialWork exportWork;
                    auto decoded = readPhotoForExport(
                        item.assets, item.variant->recipe, item.variant->source);
                    if (!decoded.source || decoded.proxy)
                        throw std::runtime_error("No authoritative source could be decoded.");
                    const auto source = std::find_if(item.sources.begin(), item.sources.end(),
                        [&](const BatchExportSource& candidate) {
                            return candidate.asset.id() == decoded.source->asset
                                && admissibleEncodedSize(candidate)
                                && candidate.asset.fingerprint().contentHash
                                == decoded.source->contentHash;
                        });
                    if (source == item.sources.end())
                        throw std::runtime_error(
                            "The decoded source differs from the reviewed revision.");
                    verifySourceObservations(item);
                    if (stopping())
                        throw std::runtime_error("Cancelled.");
                    const auto exported = exportDecodedPhotoJpeg(
                        std::move(decoded), item.destination, plan.options, [&] {
                            if (stopping())
                                throw std::runtime_error("Cancelled.");
                            checkDirectory();
                            verifyBytes(*source, stopping);
                            verifySourceObservations(item);
                            verifyCatalog(*library, item);
                            if (stopping())
                                throw std::runtime_error("Cancelled.");
                        });
                    if (exported != JpegExportResult::Published)
                        throw std::runtime_error(
                            "Source binding or geometry is incompatible with the saved recipe.");
                    result.status = BatchExportStatus::Exported;
                }
                catch (const ExportDestinationError& error) {
                    result.status
                        = stopping() ? BatchExportStatus::Cancelled : BatchExportStatus::Failed;
                    result.detail = fromError(error);
                    sharedFailure = result.detail;
                }
                catch (const std::exception& error) {
                    result.status
                        = stopping() ? BatchExportStatus::Cancelled : BatchExportStatus::Failed;
                    result.detail = fromError(error);
                    std::error_code spaceError;
                    const auto space = std::filesystem::space(plan.directory, spaceError);
                    if (!std::filesystem::is_directory(plan.directory, spaceError)
                        || (!spaceError && space.available == 0))
                        sharedFailure = QObject::tr("Export directory is unavailable or full.");
                }
            }
            results.push_back(std::move(result));
            if (progress)
                progress(results.back());
        }
        return results;
    }
}
