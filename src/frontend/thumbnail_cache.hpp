#pragma once

#include "core/file_hash.hpp"
#include "core/photo_file_type.hpp"
#include "core/source_interpretation.hpp"
#include "core/strong_id.hpp"

#include <QColorSpace>
#include <QImage>
#include <filesystem>

namespace darkroom::frontend {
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

    class ThumbnailCache final {
    public:
        static constexpr qint64 defaultBudget = qint64 { 1 } << 30;
        explicit ThumbnailCache(QString root, qint64 budget = defaultBudget);
        [[nodiscard]] static QString defaultRoot();
        [[nodiscard]] static QString catalogNamespace(const QString& catalogFile);

        [[nodiscard]] QImage load(const QString& nameSpace, const FileHash& key, int edge) const;
        void touch(const QString& nameSpace, const FileHash& key) const;
        void store(const QString& nameSpace, const FileHash& key, int edge, QImage image) const;

    private:
        QString root_;
        qint64 budget_;
    };

    struct SourceThumbnail final {
        QImage image;
        std::optional<FileHash> key;
        bool diskHit { false };
    };

    [[nodiscard]] SourceThumbnail loadSourceThumbnail(const ThumbnailCache& cache,
        const QString& nameSpace, const AssetId& asset, const std::filesystem::path& path,
        PhotoFileType decoder, const SourceThumbnailSpec& spec);
}
