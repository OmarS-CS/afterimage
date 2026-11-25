#include "main_window.hpp"

#include <QApplication>

int main(int argc, char** argv)
{
    QApplication application { argc, argv };
    application.setApplicationName(QStringLiteral("Digital Darkroom"));
    darkroom::frontend::MainWindow window;
    window.show();
    return application.exec();
}
