#include "thumbnail_cache.hpp"
#include "core/file_hasher.hpp"
#include "core/file_publication.hpp"
#include "core/preview_memory.hpp"
#include "imaging/color_management.hpp"
#include "managed_render.hpp"
#include "photo_preview.hpp"
#include "qt_path.hpp"

#include <QBuffer>
#include <QColorSpace>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QImageReader>
#include <QLockFile>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QThread>

#include <exception>
#include <limits>
#include <queue>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#endif

namespace afterimage::frontend {
    namespace {
        class ThumbnailHashProviderError final : public std::runtime_error {
        public:
            using std::runtime_error::runtime_error;
        };

        class ThumbnailDigest final {
        public:
            explicit ThumbnailDigest(SourceHashBackend backend)
            {
#ifdef _WIN32
                if (backend == SourceHashBackend::Windows
                    && BCryptOpenAlgorithmProvider(&provider_, BCRYPT_SHA256_ALGORITHM,
                        MS_PRIMITIVE_PROVIDER, 0) >= 0) {
                    if (BCryptCreateHash(provider_, &native_, nullptr, 0, nullptr, 0, 0) >= 0)
                        return;
                }
                if (backend == SourceHashBackend::Windows) {
                    if (provider_)
                        BCryptCloseAlgorithmProvider(provider_, 0);
                    throw ThumbnailHashProviderError("Could not create a CNG SHA-256 hash.");
                }
#else
                if (backend == SourceHashBackend::Windows)
                    throw ThumbnailHashProviderError("CNG SHA-256 requires Windows.");
#endif
                qt_.emplace(QCryptographicHash::Sha256);
            }

            ~ThumbnailDigest()
            {
#ifdef _WIN32
                if (native_)
                    BCryptDestroyHash(native_);
                if (provider_)
                    BCryptCloseAlgorithmProvider(provider_, 0);
#endif
            }

            void add(const char* data, int size)
            {
#ifdef _WIN32
                if (native_) {
                    if (BCryptHashData(native_, reinterpret_cast<PUCHAR>(const_cast<char*>(data)),
                            static_cast<ULONG>(size), 0) < 0)
                        throw ThumbnailHashProviderError("CNG rejected SHA-256 input.");
                    return;
                }
#endif
                qt_->addData(data, size);
            }

            FileHash finish()
            {
                FileHash::Digest value {};
#ifdef _WIN32
                if (native_) {
                    if (BCryptFinishHash(native_, value.data(), static_cast<ULONG>(value.size()), 0) < 0)
                        throw ThumbnailHashProviderError("CNG could not finish SHA-256.");
                    return { HashAlgorithm::Sha256, value };
                }
#endif
                const auto bytes = qt_->result();
                if (bytes.size() != static_cast<int>(value.size()))
                    throw std::runtime_error("Unexpected SHA-256 digest length.");
                std::copy(bytes.cbegin(), bytes.cend(), value.begin());
                return { HashAlgorithm::Sha256, value };
            }

        private:
            std::optional<QCryptographicHash> qt_;
#ifdef _WIN32
            BCRYPT_ALG_HANDLE provider_ {};
            BCRYPT_HASH_HANDLE native_ {};
#endif
        };
        constexpr qint64 maxPngBytes = 128 * 1024;
        constexpr qint64 maxRetainedSourceBytes = 8 * 1024 * 1024;
        constexpr auto stamp = "DarkroomSourceThumbnail";

        QString hex(const FileHash& hash) { return QString::fromStdString(hash.toHex()); }

        bool digestName(const QString& name)
        {
            return name.size() == 64
                && FileHash::fromHex(HashAlgorithm::Sha256, name.toStdString()).has_value();
        }

        bool bounded(QSize size, int edge)
        {
            return edge > 0 && edge <= sourceThumbnailEdge && !size.isEmpty()
                && size.width() <= edge && size.height() <= edge;
        }

        QString record(const FileHash& key, QSize size)
        {
            return QStringLiteral("%1:%2x%3").arg(hex(key)).arg(size.width()).arg(size.height());
        }

        QString filePath(const QString& root, const QString& nameSpace, const FileHash& key)
        {
            if (root.isEmpty() || !digestName(nameSpace)) {
                return { };
            }
            const auto directory = QDir(root).filePath(nameSpace);
            if (QFileInfo(root).isSymLink() || QFileInfo(directory).isSymLink()) {
                return { };
            }
            return QDir(directory).filePath(hex(key) + QStringLiteral(".png"));
        }

        QImage readEntry(const QString& path, const FileHash& key, int edge,
            SourceThumbnailTiming* timing = nullptr)
        {
            const QFileInfo info(path);
            if (!info.isFile() || info.isSymLink() || info.size() > maxPngBytes) {
                return { };
            }
            QElapsedTimer elapsed;
            if (timing)
                elapsed.start();
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) {
                return { };
            }
            auto encoded = file.read(maxPngBytes + 1);
            if (encoded.size() > maxPngBytes
                || !encoded.endsWith(QByteArray::fromHex("0000000049454e44ae426082"))) {
                return { };
            }
            QBuffer buffer(&encoded);
            buffer.open(QIODevice::ReadOnly);
            QImageReader reader(&buffer, "png");
            const auto size = reader.size();
            if (!bounded(size, edge)) {
                return { };
            }
            auto image = reader.read();
            if (image.size() != size || image.text(QLatin1String(stamp)) != record(key, size)
                || image.colorSpace().iccProfile() != sourceThumbnailColorSpace().iccProfile()) {
                return { };
            }
            auto pixels = image.convertToFormat(QImage::Format_RGB888);
            if (timing)
                timing->pngLoadNs += elapsed.nsecsElapsed();
            return pixels;
        }

        bool removeCacheFile(const QString& path)
        {
            if (QFile::remove(path) || !QFileInfo::exists(path)) {
                return true;
            }
            qWarning() << "Could not remove Library thumbnail cache file" << path;
            return false;
        }

        std::filesystem::path publicationPath(const QString& path)
        {
#ifdef _WIN32
            // Qt opens these files with extended paths. Use the same Windows path form for rename.
            const auto native = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
            if (native.startsWith(QStringLiteral(R"(\\?\)"))) {
                return native.toStdWString();
            }
            return (native.startsWith(QStringLiteral(R"(\\)"))
                    ? QStringLiteral(R"(\\?\UNC\)") + native.mid(2)
                    : QStringLiteral(R"(\\?\)") + native)
                .toStdWString();
#else
            return nativePath(path);
#endif
        }

        bool makeRoom(const QString& root, qint64 available)
        {
            struct Entry final {
                QString path;
                qint64 modified;
                qint64 bytes;
            };
            // A cache read may update a file's recency during eviction. Compare
            // only the values observed at enumeration, so the heap order stays stable.
            const auto older = [](const Entry& left, const Entry& right) {
                if (left.modified == right.modified) {
                    return left.path < right.path;
                }
                return left.modified < right.modified;
            };
            // Bound the eviction working set even with a full cache in an x86 process.
            constexpr std::size_t evictionBatch = 128;
            for (;;) {
                std::priority_queue<Entry, std::vector<Entry>, decltype(older)> entries(
                    older);
                qint64 bytes = 0;
                QDirIterator directories(
                    root, QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
                while (directories.hasNext()) {
                    directories.next();
                    if (!digestName(directories.fileName())) {
                        continue;
                    }
                    QDirIterator files(directories.filePath(), QDir::Files | QDir::NoSymLinks);
                    while (files.hasNext()) {
                        files.next();
                        auto info = files.fileInfo();
                        if (info.fileName().startsWith(QStringLiteral("stage-"))
                            && info.suffix() == QLatin1String("tmp")) {
                            if (!removeCacheFile(info.filePath())) {
                                bytes += info.size();
                            }
                        }
                        else if (info.suffix() == QLatin1String("png")
                            && digestName(info.completeBaseName())) {
                            const auto modified = info.lastModified();
                            Entry entry { info.filePath(),
                                modified.isValid() ? modified.toMSecsSinceEpoch()
                                                   : std::numeric_limits<qint64>::min(),
                                info.size() };
                            bytes += entry.bytes;
                            if (entries.size() < evictionBatch || older(entry, entries.top())) {
                                if (entries.size() == evictionBatch) {
                                    entries.pop();
                                }
                                entries.push(std::move(entry));
                            }
                        }
                    }
                }
                if (bytes <= available) {
                    return true;
                }
                std::vector<Entry> oldest;
                oldest.reserve(entries.size());
                while (!entries.empty()) {
                    oldest.push_back(entries.top());
                    entries.pop();
                }
                const auto before = bytes;
                for (auto entry = oldest.rbegin(); entry != oldest.rend(); ++entry) {
                    if (removeCacheFile(entry->path)) {
                        bytes -= entry->bytes;
                        if (bytes <= available) {
                            return true;
                        }
                    }
                }
                if (bytes == before) {
                    return false;
                }
            }
        }
    }

    FileHash sourceThumbnailKey(const AssetId& asset, const FileHash& content,
        PhotoFileType decoder, const SourceThumbnailSpec& spec)
    {
        const auto source = spec.interpretation;
        const auto key = QStringLiteral("source-thumbnail:%1:%2:%3:%4:%5:%6:%7:%8:%9:%10")
                             .arg(QString::fromStdString(asset.toString()), hex(content))
                             .arg(static_cast<int>(decoder))
                             .arg(static_cast<int>(source.version))
                             .arg(static_cast<int>(source.mode))
                             .arg(static_cast<int>(source.encodedColor))
                             .arg(spec.edge)
                             .arg(spec.generation)
                             .arg(spec.colorVersion)
                             .arg(hex(imaging::canonicalSrgbFingerprint()))
                             .toLatin1();
        return hashBytes(key.constData(), key.size());
    }

    QColorSpace sourceThumbnailColorSpace()
    {
        const auto& icc = imaging::canonicalSrgbProfile();
        static const auto color = QColorSpace::fromIccProfile(
            QByteArray(reinterpret_cast<const char*>(icc.data()), static_cast<int>(icc.size())));
        return color;
    }

    ThumbnailCache::ThumbnailCache(QString root, qint64 budget)
        : root_(std::move(root)), budget_(budget)
    {
    }

    QString ThumbnailCache::defaultRoot()
    {
        const auto path = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
        return path.isEmpty() ? QString { }
                              : QDir(path).filePath(QStringLiteral("library-thumbnails"));
    }

    QString ThumbnailCache::catalogNamespace(const QString& catalogFile)
    {
        if (catalogFile.isEmpty()) {
            return { };
        }
        const QFileInfo info(catalogFile);
        const auto canonical = info.canonicalFilePath();
        const auto bytes = (canonical.isEmpty() ? info.absoluteFilePath() : canonical).toUtf8();
        return hex(hashBytes(bytes.constData(), bytes.size()));
    }

    QImage ThumbnailCache::load(const QString& nameSpace, const FileHash& key, int edge,
        SourceThumbnailTiming* timing) const
    {
        const auto path = filePath(root_, nameSpace, key);
        auto image = path.isEmpty() ? QImage { } : readEntry(path, key, edge, timing);
        if (!image.isNull()) {
            touch(nameSpace, key);
        }
        return image;
    }

    void ThumbnailCache::touch(const QString& nameSpace, const FileHash& key) const
    {
        const auto path = filePath(root_, nameSpace, key);
        const QFileInfo info(path);
        const auto now = QDateTime::currentDateTimeUtc();
        if (info.isFile() && !info.isSymLink() && info.lastModified().secsTo(now) >= 60) {
            QFile file(path);
            if (file.open(QIODevice::ReadWrite)
                && !file.setFileTime(now, QFileDevice::FileModificationTime)) {
                qWarning() << "Could not update Library thumbnail recency" << path;
            }
        }
    }

    bool ThumbnailCache::store(
        const QString& nameSpace, const FileHash& key, int edge, QImage image,
        SourceThumbnailTiming* timing) const
    {
        const auto path = filePath(root_, nameSpace, key);
        if (budget_ <= 0 || path.isEmpty() || !bounded(image.size(), edge)
            || !sourceThumbnailColorSpace().isValid() || !QDir().mkpath(root_)) {
            return false;
        }
        image.setText(QLatin1String(stamp), record(key, image.size()));
        image.setColorSpace(sourceThumbnailColorSpace());
        QByteArray encoded;
        QBuffer buffer(&encoded);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")
            || encoded.size() > maxPngBytes || encoded.size() > budget_) {
            return false;
        }
        // All producers share this short, best-effort publication and eviction lock.
        QLockFile publication(QDir(root_).filePath(QStringLiteral("publish.lock")));
        publication.setStaleLockTime(0);
        QElapsedTimer timer;
        if (timing)
            timer.start();
        const bool locked = publication.tryLock(0);
        if (timing) {
            timing->publicationLockNs += timer.nsecsElapsed();
            timing->lockMisses += !locked;
        }
        if (!locked) {
            return false;
        }
        if (!readEntry(path, key, edge).isNull()) {
            touch(nameSpace, key);
            return true;
        }
        if ((QFileInfo::exists(path) || QFileInfo(path).isSymLink()) && !removeCacheFile(path))
            return false;
        if (timing)
            timer.start();
        const bool room = makeRoom(root_, budget_ - encoded.size());
        if (timing)
            timing->evictionNs += timer.nsecsElapsed();
        if (!room || !QDir().mkpath(QFileInfo(path).absolutePath())) {
            return false;
        }
        QString stagedPath;
        bool written = false;
        {
            QTemporaryFile staged(
                QDir(QFileInfo(path).absolutePath()).filePath(QStringLiteral("stage-XXXXXX.tmp")));
            if (staged.open()) {
                written = staged.write(encoded) == encoded.size() && staged.flush();
                stagedPath = staged.fileName();
                staged.close();
                written = written && staged.error() == QFileDevice::NoError;
                staged.setAutoRemove(false);
            }
            // Qt can retain the native handle after close(). End its lifetime before publishing.
        }
        if (written && !readEntry(stagedPath, key, edge).isNull()) {
            try {
                publishFileNoReplace(publicationPath(stagedPath), publicationPath(path));
                return true;
            }
            catch (const std::exception& error) {
                qWarning() << "Could not publish Library thumbnail" << error.what();
            }
        }
        qWarning() << "Could not write Library thumbnail cache file" << path;
        if (!stagedPath.isEmpty()) {
            (void)removeCacheFile(stagedPath);
        }
        return false;
    }

    FileHash hashThumbnailBytes(const QByteArray& bytes, SourceHashBackend backend)
    {
        if (backend == SourceHashBackend::Portable)
            return hashBytes(bytes.constData(), bytes.size());
        ThumbnailDigest hash(backend);
        hash.add(bytes.constData(), bytes.size());
        return hash.finish();
    }

    std::optional<FileHash> verifyThumbnailSource(const std::filesystem::path& path,
        std::size_t prefixLimit, std::vector<char>& prefix, const std::function<bool()>& cancelled,
        SourceHashBackend backend, FileHashTiming* timing, std::size_t bufferSize)
    {
        if (backend == SourceHashBackend::Portable)
            return Sha256FileHasher{}.hashFileWithPrefix(path, prefixLimit, prefix, cancelled,
                timing, bufferSize);
        if (bufferSize == 0 || bufferSize > 1024 * 1024)
            throw std::invalid_argument("SHA-256 read buffer is outside its bounds.");
        prefix.clear();
        QElapsedTimer timer;
        if (timing)
            timer.start();
        QFile file(displayPath(path));
        if (!file.open(QIODevice::ReadOnly))
            throw std::runtime_error("Failed to open file for hashing.");
        if (timing)
            timing->readNs += timer.nsecsElapsed();
        ThumbnailDigest hash(backend);
        std::vector<char> buffer(bufferSize);
        for (;;) {
            if (cancelled && cancelled())
                return {};
            if (timing)
                timer.start();
            const auto count = file.read(buffer.data(), static_cast<qint64>(buffer.size()));
            if (timing)
                timing->readNs += timer.nsecsElapsed();
            if (count < 0)
                throw std::runtime_error("Failed while reading file for hashing.");
            if (count == 0)
                break;
            if (timing)
                timer.start();
            hash.add(buffer.data(), static_cast<int>(count));
            if (timing)
                timing->shaNs += timer.nsecsElapsed();
            const auto retained = std::min(static_cast<std::size_t>(count), prefixLimit - prefix.size());
            prefix.insert(prefix.end(), buffer.data(), buffer.data() + retained);
        }
        if (timing)
            timer.start();
        const auto digest = hash.finish();
        if (timing)
            timing->shaNs += timer.nsecsElapsed();
        return digest;
    }

    SourceThumbnail prepareSourceThumbnail(const ThumbnailCache& cache, const QString& nameSpace,
        const AssetId& asset, const std::filesystem::path& path, PhotoFileType decoder,
        const SourceThumbnailSpec& spec, SourceThumbnailTiming* timing, SourceHashBackend backend)
    {
        QElapsedTimer timer;
        if (timing)
            timer.start();
        const auto limit = decoder == PhotoFileType::Raw
            ? static_cast<qint64>(imaging::maxRawThumbnailFileBytes)
            : maxEncodedJpegBytes;
        const QFileInfo source(displayPath(path));
        if (!source.isFile() || source.size() <= 0 || source.size() > limit || spec.edge <= 0
            || spec.edge > sourceThumbnailEdge) {
            return { };
        }
        // Allow the 8 MiB retained JPEG prefix, verification buffers and a
        // bounded PNG hit. A miss may enter a third-party decoder, so require
        // a full drain before proceeding past the cache probe.
        memory::EssentialWork lookup({ 32 * memory::MiB, 32 * memory::MiB });
        std::vector<char> jpegBytes;
        std::optional<FileHash> sourceHash;
        if (!nameSpace.isEmpty()) {
            if (timing) {
                timing->verificationNs += timer.nsecsElapsed();
                timer.start();
            }
            try {
                const auto observedBytes = source.size();
                const auto prefixLimit = decoder == PhotoFileType::Jpeg
                        && observedBytes <= maxRetainedSourceBytes
                    ? static_cast<std::size_t>(observedBytes + 1) : 0;
                jpegBytes.reserve(prefixLimit);
                const auto cancelled = [] { return QThread::currentThread()->isInterruptionRequested(); };
                auto* hashTiming = timing ? &timing->fileHash : nullptr;
                try {
                    sourceHash = verifyThumbnailSource(path, prefixLimit, jpegBytes, cancelled,
                        backend, hashTiming);
                }
                catch (const ThumbnailHashProviderError&) {
                    sourceHash = verifyThumbnailSource(path, prefixLimit, jpegBytes, cancelled,
                        SourceHashBackend::Portable, hashTiming);
                }
                // One extra byte distinguishes a complete observed stream from a growing file.
                if (!sourceHash || jpegBytes.size() != static_cast<std::size_t>(observedBytes))
                    jpegBytes.clear();
            }
            catch (const std::exception&) {
                // Continue through the regular decoder if the preliminary read failed.
                jpegBytes.clear();
            }
            if (timing) {
                timing->hashReadNs += timer.nsecsElapsed();
                timer.start();
            }
            if (sourceHash) {
                const auto key = sourceThumbnailKey(asset, *sourceHash, decoder, spec);
                auto cached = cache.load(nameSpace, key, spec.edge, timing);
                if (timing)
                    timing->diskLookupNs += timer.nsecsElapsed();
                if (!cached.isNull()) {
                    return { std::move(cached), key, true };
                }
            }
        }
        if (QThread::currentThread()->isInterruptionRequested()) {
            return { };
        }
        PreviewStatus status { };
        std::optional<FileHash> decodedHash;
        memory::EssentialWork decode;
        imaging::ProfileInput profile;
        if (timing)
            timer.start();
        QImage image;
        if (!jpegBytes.empty()) {
            const auto bytes
                = QByteArray::fromRawData(jpegBytes.data(), static_cast<int>(jpegBytes.size()));
            image = decodeBoundedJpeg(bytes, spec.edge, profile);
            decodedHash = sourceHash;
        }
        else if (decoder == PhotoFileType::Raw) {
            image = readEmbeddedRawThumbnail(path, spec.edge, &decodedHash, &profile);
        }
        else {
            image = readBoundedJpeg(path, spec.edge, status, &decodedHash, &profile, timing);
        }
        if (timing) {
            if (decoder == PhotoFileType::Raw || !jpegBytes.empty())
                timing->decodeNs += timer.nsecsElapsed();
            timer.start();
        }
        if (image.isNull()) {
            return { };
        }
        image = convertSourceThumbnail(std::move(image), profile);
        if (timing)
            timing->colorNs += timer.nsecsElapsed();
        if (image.isNull()) {
            return { };
        }
        image.setColorSpace(sourceThumbnailColorSpace());
        if (!decodedHash) {
            return { std::move(image), { }, false };
        }
        const auto key = sourceThumbnailKey(asset, *decodedHash, decoder, spec);
        return { std::move(image), key, false };
    }

    bool publishSourceThumbnail(const ThumbnailCache& cache, const QString& nameSpace,
        const SourceThumbnail& source, int edge, SourceThumbnailTiming* timing)
    {
        if (!source.key || source.diskHit || QThread::currentThread()->isInterruptionRequested())
            return false;
        QElapsedTimer timer;
        if (timing)
            timer.start();
        const bool published = cache.store(nameSpace, *source.key, edge, source.image, timing);
        if (timing)
            timing->storeNs += timer.nsecsElapsed();
        return published;
    }

    SourceThumbnail loadSourceThumbnail(const ThumbnailCache& cache, const QString& nameSpace,
        const AssetId& asset, const std::filesystem::path& path, PhotoFileType decoder,
        const SourceThumbnailSpec& spec, SourceThumbnailTiming* timing, SourceHashBackend backend)
    {
        auto source = prepareSourceThumbnail(cache, nameSpace, asset, path, decoder, spec,
            timing, backend);
        publishSourceThumbnail(cache, nameSpace, source, spec.edge, timing);
        return source;
    }
}
