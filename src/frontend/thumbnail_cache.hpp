#pragma once

#include "core/file_hash.hpp"
#include "core/file_hasher.hpp"
#include "core/photo_file_type.hpp"
#include "core/source_interpretation.hpp"
#include "core/strong_id.hpp"

#include <QColorSpace>
#include <QImage>
#include <filesystem>

namespace afterimage::frontend {
    inline constexpr int sourceThumbnailEdge = 128;

    struct SourceThumbnailSpec final {
        SourceInterpretation interpretation;
        int edge { sourceThumbnailEdge };
        int generation { 1 }; // JPEG scaled decode, EXIF orientation, RGB888 PNG
        int colorVersion { 1 }; // Encoded ICC v1 to pinned sRGB
    };

    [[nodiscard]] FileHash sourceThumbnailKey(const AssetId& asset, const FileHash& content,
        PhotoFileType decoder, const SourceThumbnailSpec& spec);
    [[nodiscard]] QColorSpace sourceThumbnailColorSpace();

    struct SourceThumbnailTiming final {
        qint64 verificationNs { };
        qint64 hashReadNs { };
        FileHashTiming fileHash;
        qint64 serviceNs {};
        qint64 diskLookupNs { };
        qint64 pngLoadNs {};
        qint64 jpegReadNs { };
        qint64 decodeNs { };
        qint64 colorNs { };
        qint64 storeNs { };
        qint64 publicationLockNs { };
        qint64 evictionNs { };
        int lockMisses { };
    };

    enum class SourceHashBackend { Portable, Qt, Windows };

    [[nodiscard]] FileHash hashThumbnailBytes(const QByteArray& bytes, SourceHashBackend backend);
    [[nodiscard]] std::optional<FileHash> verifyThumbnailSource(const std::filesystem::path& path,
        std::size_t prefixLimit, std::vector<char>& prefix, const std::function<bool()>& cancelled,
        SourceHashBackend backend, FileHashTiming* timing = nullptr,
        std::size_t bufferSize = 1024 * 1024);

    class ThumbnailCache final {
    public:
        static constexpr qint64 defaultBudget = qint64 { 1 } << 30;
        explicit ThumbnailCache(QString root, qint64 budget = defaultBudget);
        [[nodiscard]] static QString defaultRoot();
        [[nodiscard]] static QString catalogNamespace(const QString& catalogFile);

        [[nodiscard]] QImage load(const QString& nameSpace, const FileHash& key, int edge,
            SourceThumbnailTiming* timing = nullptr) const;
        void touch(const QString& nameSpace, const FileHash& key) const;
        bool store(const QString& nameSpace, const FileHash& key, int edge, QImage image,
            SourceThumbnailTiming* timing = nullptr) const;

    private:
        QString root_;
        qint64 budget_;
    };

    struct SourceThumbnail final {
        QImage image;
        std::optional<FileHash> key;
        bool diskHit { false };
    };

    [[nodiscard]] SourceThumbnail prepareSourceThumbnail(const ThumbnailCache& cache,
        const QString& nameSpace, const AssetId& asset, const std::filesystem::path& path,
        PhotoFileType decoder, const SourceThumbnailSpec& spec, SourceThumbnailTiming* timing,
        SourceHashBackend backend);
    bool publishSourceThumbnail(const ThumbnailCache& cache, const QString& nameSpace,
        const SourceThumbnail& source, int edge, SourceThumbnailTiming* timing);

    [[nodiscard]] SourceThumbnail loadSourceThumbnail(const ThumbnailCache& cache,
        const QString& nameSpace, const AssetId& asset, const std::filesystem::path& path,
        PhotoFileType decoder, const SourceThumbnailSpec& spec,
        SourceThumbnailTiming* timing = nullptr, SourceHashBackend backend = SourceHashBackend::Portable);
}
