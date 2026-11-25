#include "application/library_session.hpp"
#include "frontend/qt_path.hpp"

#include <QApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>
#include <QWidget>

#include <cstring>
#include <exception>
#include <filesystem>
#include <iostream>
#include <stdexcept>

using darkroom::frontend::nativePath;

int main(int argc, char** argv)
{
    QApplication application { argc, argv };
    try {
        if (std::strcmp(qVersion(), QT_VERSION_STR) != 0) {
            throw std::runtime_error("Qt runtime version differs from the build version.");
        }

        QTemporaryDir temporary;
        if (!temporary.isValid()) {
            throw std::runtime_error("Cannot create the temporary probe directory.");
        }
        const auto catalog = nativePath(temporary.filePath(QStringLiteral("catalog.db")));
        const auto sourceName = temporary.filePath(QStringLiteral("probe.jpg"));
        QFile source { sourceName };
        const QByteArray sample { "Digital Darkroom import probe" };
        if (!source.open(QIODevice::WriteOnly) || source.write(sample) != sample.size()
            || !source.flush()) {
            throw std::runtime_error("Cannot write the probe import file.");
        }
        source.close();

        {
            const auto library = darkroom::LibrarySession::create(catalog);
            const auto result
                = library->importPlan(library->previewImport({ nativePath(sourceName) }));
            if (result.imported.size() != 1 || !result.duplicates.empty()
                || !result.failures.empty() || !std::filesystem::exists(nativePath(sourceName))) {
                throw std::runtime_error("Qt-to-library import smoke failed.");
            }
        }
        const auto library = darkroom::LibrarySession::open(catalog);
        const auto photos = library->listPhotos(2);
        if (photos.size() != 1 || !photos.front().primaryAsset
            || photos.front().primaryAsset->path() != nativePath(sourceName)) {
            throw std::runtime_error("Reopened catalog did not contain the probe photo.");
        }

        QWidget window;
        window.setWindowTitle(QStringLiteral("Digital Darkroom Qt compatibility probe"));
        window.resize(320, 120);
        window.show();
        QTimer::singleShot(0, &application, [] { QCoreApplication::quit(); });
        std::cout << "Qt " << qVersion() << ", " << (8 * sizeof(void*)) << "-bit, "
                  << QApplication::platformName().toStdString() << std::endl;
        return application.exec();
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
