#include "main_window.hpp"

#include <QApplication>
#include <QTextStream>
#include <cstdio>

int main(int argc, char** argv)
{
    QApplication application { argc, argv };
    application.setApplicationName(QStringLiteral("Afterimage"));
    application.setApplicationVersion(QStringLiteral(AFTERIMAGE_DISPLAY_VERSION));
    application.setApplicationDisplayName(QStringLiteral("Afterimage %1 — MVP Preview").arg(application.applicationVersion()));
    if (application.arguments().contains(QStringLiteral("--version"))) {
        QTextStream(stdout) << application.applicationName() << ' ' << application.applicationVersion() << Qt::endl;
        return 0;
    }
    afterimage::frontend::MainWindow window;
    window.show();
    return application.exec();
}
