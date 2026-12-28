#include "export_file.hpp"
#include "qt_path.hpp"
#include "core/file_publication.hpp"
#include "core/uuid.hpp"

#include <QFile>
#include <QThread>

#include <stdexcept>
#include <system_error>

namespace afterimage::frontend {

    void publishExportFile(const std::filesystem::path& destination,
        const std::function<void(QFile&)>& encode,
        const std::function<void(const QString&)>& validate)
    {
        const auto temporary = destination.parent_path()
            / (".afterimage-export-" + Uuid::generate().toString() + ".tmp");
        QFile file { displayPath(temporary) };
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            throw ExportDestinationError(file.errorString().toUtf8().constData());
        }
        try {
            encode(file);
            if (!file.flush()) {
                throw ExportDestinationError(file.errorString().toUtf8().constData());
            }
            file.close();
            if (file.error() != QFileDevice::NoError) {
                throw ExportDestinationError(file.errorString().toUtf8().constData());
            }
            validate(file.fileName());
            if (QThread::currentThread()->isInterruptionRequested()) {
                throw std::runtime_error("Export was cancelled.");
            }
            publishFileNoReplace(temporary, destination);
        }
        catch (const std::exception& failure) {
            const bool writeFailed = file.error() != QFileDevice::NoError;
            file.close();
            std::error_code error;
            std::filesystem::remove(temporary, error);
            if (error) {
                throw std::runtime_error(
                    QStringLiteral("%1 Temporary export cleanup failed at %2. %3")
                        .arg(QString::fromLocal8Bit(failure.what()), file.fileName(),
                            QString::fromLocal8Bit(error.message().c_str()))
                        .toUtf8()
                        .constData());
            }
            if (writeFailed) throw ExportDestinationError(failure.what());
            throw;
        }
    }

} // namespace afterimage::frontend
