#include "ui/MainWindow.h"

#include <QApplication>

int main(int argc, char *argv[])
{
    QApplication application(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Offline PDF"));
    QApplication::setApplicationVersion(QStringLiteral(OFFLINE_PDF_VERSION));
    QApplication::setDesktopFileName(QStringLiteral("org.offlinepdf.OfflinePdf"));

    MainWindow window;
    window.show();

    return application.exec();
}
