#pragma once

#include <QFile>
#include <QString>

#include <filesystem>

namespace afterimage::frontend {

    inline std::filesystem::path nativePath(const QString& path)
    {
#ifdef _WIN32
        return std::filesystem::path { path.toStdWString() }.lexically_normal();
#else
        return std::filesystem::path { QFile::encodeName(path).constData() }.lexically_normal();
#endif
    }

    inline QString displayPath(const std::filesystem::path& path)
    {
#ifdef _WIN32
        return QString::fromStdWString(path.native());
#else
        return QFile::decodeName(path.c_str());
#endif
    }

} // namespace afterimage::frontend
