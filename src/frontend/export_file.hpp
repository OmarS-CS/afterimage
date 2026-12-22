#pragma once

#include <filesystem>
#include <functional>

class QFile;
class QString;

namespace afterimage::frontend {

    // Close and validate a same-directory staging file before publishing without replacement.
    void publishExportFile(const std::filesystem::path& destination,
        const std::function<void(QFile&)>& encode,
        const std::function<void(const QString&)>& validate);

} // namespace afterimage::frontend
