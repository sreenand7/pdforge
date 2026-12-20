#include "ui/MainWindow.h"

#include <QAction>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QToolBar>
#include <QtTest>

class MainWindowTest final : public QObject
{
    Q_OBJECT

private slots:
    void startsWithAnEmptyState();
    void documentActionsStartDisabled();
    void hasMenusAndToolbar();
};

void MainWindowTest::startsWithAnEmptyState()
{
    MainWindow window;
    window.show();

    auto *emptyState = window.findChild<QWidget *>(QStringLiteral("emptyState"));
    QVERIFY(emptyState != nullptr);
    QVERIFY(emptyState->isVisible());

    auto *title = window.findChild<QLabel *>(QStringLiteral("emptyStateTitle"));
    QVERIFY(title != nullptr);
    QCOMPARE(title->text(), QStringLiteral("No document open"));

    auto *description = window.findChild<QLabel *>(QStringLiteral("emptyStateDescription"));
    QVERIFY(description != nullptr);
    QVERIFY(!description->text().isEmpty());

    auto *status = window.findChild<QLabel *>(QStringLiteral("documentStatusLabel"));
    QVERIFY(status != nullptr);
    QCOMPARE(status->text(), QStringLiteral("No document open"));
}

void MainWindowTest::documentActionsStartDisabled()
{
    MainWindow window;

    const QStringList actionNames = {
        QStringLiteral("actionOpen"),
        QStringLiteral("actionPreviousPage"),
        QStringLiteral("actionNextPage"),
        QStringLiteral("actionZoomIn"),
        QStringLiteral("actionZoomOut"),
        QStringLiteral("actionFitPage"),
        QStringLiteral("actionFitWidth"),
    };

    for (const QString &name : actionNames) {
        auto *action = window.findChild<QAction *>(name);
        QVERIFY2(action != nullptr, qPrintable(name));
        QVERIFY2(!action->isEnabled(), qPrintable(name));
    }

    auto *quitAction = window.findChild<QAction *>(QStringLiteral("actionQuit"));
    QVERIFY(quitAction != nullptr);
    QVERIFY(quitAction->isEnabled());

    auto *aboutAction = window.findChild<QAction *>(QStringLiteral("actionAbout"));
    QVERIFY(aboutAction != nullptr);
    QVERIFY(aboutAction->isEnabled());
}

void MainWindowTest::hasMenusAndToolbar()
{
    MainWindow window;

    auto *fileMenu = window.findChild<QMenu *>(QStringLiteral("fileMenu"));
    auto *viewMenu = window.findChild<QMenu *>(QStringLiteral("viewMenu"));
    auto *helpMenu = window.findChild<QMenu *>(QStringLiteral("helpMenu"));
    QVERIFY(fileMenu != nullptr);
    QVERIFY(viewMenu != nullptr);
    QVERIFY(helpMenu != nullptr);

    auto *toolBar = window.findChild<QToolBar *>(QStringLiteral("mainToolBar"));
    QVERIFY(toolBar != nullptr);
    QVERIFY(!toolBar->isMovable());

    auto *openAction = window.findChild<QAction *>(QStringLiteral("actionOpen"));
    QVERIFY(openAction != nullptr);
    QVERIFY(toolBar->actions().contains(openAction));
}

QTEST_MAIN(MainWindowTest)

#include "MainWindowTest.moc"
