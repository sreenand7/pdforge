#include "ui/MainWindow.h"

#include <QApplication>

int main(int argc, char *argv[])
{
    QApplication application(argc, argv);
    QApplication::setApplicationName(QStringLiteral("PDForge"));
    QApplication::setApplicationDisplayName(QStringLiteral("PDForge"));
    QApplication::setApplicationVersion(QStringLiteral(OFFLINE_PDF_VERSION));
    QApplication::setDesktopFileName(QStringLiteral("org.pdforge.PDForge"));

    MainWindow window;
    window.show();

    return application.exec();
}
