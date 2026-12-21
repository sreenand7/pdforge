#include "PdfFixtures.h"
#include "ui/MainWindow.h"

#include <QAction>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QImage>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QSet>
#include <QSizeF>
#include <QTemporaryDir>
#include <QToolBar>
#include <QtTest>

namespace {

QString fixtureWorkerPath()
{
    return QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("worker-test-fixture"));
}

} // namespace

class MainWindowTest final : public QObject
{
    Q_OBJECT

private slots:
    void cleanup();
    void startsWithAnEmptyState();
    void documentActionsStartInExpectedState();
    void hasMenusAndToolbar();
    void opensDisplaysClosesAndReopensDocument();
    void replacesOpenDocument();
    void reportsDocumentErrors();
    void reportsRenderErrors();
};

void MainWindowTest::cleanup()
{
    qunsetenv("OFFLINE_PDF_TEST_WORKER_MODE");
}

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

void MainWindowTest::documentActionsStartInExpectedState()
{
    MainWindow window;

    auto *openAction = window.findChild<QAction *>(QStringLiteral("actionOpen"));
    QVERIFY(openAction != nullptr);
    QVERIFY(openAction->isEnabled());

    auto *closeAction = window.findChild<QAction *>(QStringLiteral("actionClose"));
    QVERIFY(closeAction != nullptr);
    QVERIFY(!closeAction->isEnabled());

    const QStringList disabledActionNames = {
        QStringLiteral("actionPreviousPage"),
        QStringLiteral("actionNextPage"),
        QStringLiteral("actionZoomIn"),
        QStringLiteral("actionZoomOut"),
        QStringLiteral("actionFitPage"),
        QStringLiteral("actionFitWidth"),
    };

    for (const QString &name : disabledActionNames) {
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

void MainWindowTest::opensDisplaysClosesAndReopensDocument()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QString path = directory.filePath(QStringLiteral("sample report.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        path,
        offlinepdf::test::makePdfWithPages(
            QList<QSizeF>{QSizeF(200.0, 100.0), QSizeF(300.0, 150.0)})));

    MainWindow window;
    window.show();

    auto *emptyState = window.findChild<QWidget *>(QStringLiteral("emptyState"));
    auto *documentInfo = window.findChild<QWidget *>(QStringLiteral("documentInfo"));
    auto *pageDisplayArea = window.findChild<QWidget *>(QStringLiteral("pageDisplayArea"));
    auto *pageImageLabel = window.findChild<QLabel *>(QStringLiteral("pageImageLabel"));
    auto *nameLabel = window.findChild<QLabel *>(QStringLiteral("documentNameLabel"));
    auto *metadataLabel = window.findChild<QLabel *>(QStringLiteral("documentMetadataLabel"));
    auto *statusLabel = window.findChild<QLabel *>(QStringLiteral("documentStatusLabel"));
    auto *errorLabel = window.findChild<QLabel *>(QStringLiteral("documentErrorLabel"));
    auto *closeAction = window.findChild<QAction *>(QStringLiteral("actionClose"));
    auto *openAction = window.findChild<QAction *>(QStringLiteral("actionOpen"));
    QVERIFY(emptyState != nullptr);
    QVERIFY(documentInfo != nullptr);
    QVERIFY(pageDisplayArea != nullptr);
    QVERIFY(pageImageLabel != nullptr);
    QVERIFY(nameLabel != nullptr);
    QVERIFY(metadataLabel != nullptr);
    QVERIFY(statusLabel != nullptr);
    QVERIFY(errorLabel != nullptr);
    QVERIFY(closeAction != nullptr);
    QVERIFY(openAction != nullptr);
    QVERIFY(!pageDisplayArea->isVisible());

    window.openDocument(path);
    QTRY_VERIFY_WITH_TIMEOUT(documentInfo->isVisible(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!pageImageLabel->pixmap().isNull(), 5000);
    QVERIFY(pageDisplayArea->isVisible());
    QVERIFY(pageImageLabel->isVisible());
    const QSize renderedSize = pageImageLabel->pixmap().size();
    QVERIFY(renderedSize.width() > 0);
    QVERIFY(renderedSize.height() > 0);
    QVERIFY(qAbs(double(renderedSize.width()) / renderedSize.height() - 2.0) < 0.05);
    QVERIFY(!emptyState->isVisible());
    QVERIFY(!errorLabel->isVisible());
    QCOMPARE(nameLabel->text(), QStringLiteral("sample report.pdf"));
    QVERIFY(window.windowTitle().contains(QStringLiteral("sample report.pdf")));
    QVERIFY(window.windowTitle().contains(QStringLiteral("PDForge")));
    QCOMPARE(statusLabel->text(), QStringLiteral("2 pages"));
    QVERIFY(metadataLabel->text().contains(QStringLiteral("2 pages")));
    QVERIFY(metadataLabel->text().contains(QStringLiteral("200")));
    QVERIFY(metadataLabel->text().contains(QStringLiteral("100")));
    QVERIFY(closeAction->isEnabled());
    QVERIFY(openAction->isEnabled());

    window.closeDocument();
    QTRY_VERIFY_WITH_TIMEOUT(emptyState->isVisible(), 5000);
    QVERIFY(!documentInfo->isVisible());
    QVERIFY(!pageDisplayArea->isVisible());
    QVERIFY(!pageImageLabel->isVisible());
    QVERIFY(pageImageLabel->pixmap().isNull());
    QCOMPARE(window.windowTitle(), QStringLiteral("PDForge"));
    QCOMPARE(statusLabel->text(), QStringLiteral("No document open"));
    QVERIFY(!closeAction->isEnabled());
    QVERIFY(openAction->isEnabled());

    window.openDocument(path);
    QTRY_VERIFY_WITH_TIMEOUT(documentInfo->isVisible(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!pageImageLabel->pixmap().isNull(), 5000);
    QCOMPARE(nameLabel->text(), QStringLiteral("sample report.pdf"));
    QVERIFY(closeAction->isEnabled());

    window.closeDocument();
    QTRY_VERIFY_WITH_TIMEOUT(emptyState->isVisible(), 5000);
}

void MainWindowTest::replacesOpenDocument()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QSizeF firstSize(100.0, 100.0);
    const QString firstPath = directory.filePath(QStringLiteral("first.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        firstPath,
        offlinepdf::test::makePdfWithPageContents(
            QList<QSizeF>{firstSize},
            QList<QByteArray>{offlinepdf::test::solidPageContent(firstSize, 255, 0, 0)})));

    const QSizeF secondSize(400.0, 500.0);
    const QString secondPath = directory.filePath(QStringLiteral("second.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        secondPath,
        offlinepdf::test::makePdfWithPageContents(
            QList<QSizeF>{secondSize, secondSize, secondSize},
            QList<QByteArray>{offlinepdf::test::solidPageContent(secondSize, 0, 0, 255),
                              offlinepdf::test::solidPageContent(secondSize, 0, 0, 255),
                              offlinepdf::test::solidPageContent(secondSize, 0, 0, 255)})));

    MainWindow window;
    window.show();

    auto *emptyState = window.findChild<QWidget *>(QStringLiteral("emptyState"));
    auto *documentInfo = window.findChild<QWidget *>(QStringLiteral("documentInfo"));
    auto *pageImageLabel = window.findChild<QLabel *>(QStringLiteral("pageImageLabel"));
    auto *nameLabel = window.findChild<QLabel *>(QStringLiteral("documentNameLabel"));
    auto *metadataLabel = window.findChild<QLabel *>(QStringLiteral("documentMetadataLabel"));
    auto *statusLabel = window.findChild<QLabel *>(QStringLiteral("documentStatusLabel"));
    auto *closeAction = window.findChild<QAction *>(QStringLiteral("actionClose"));
    QVERIFY(emptyState != nullptr);
    QVERIFY(documentInfo != nullptr);
    QVERIFY(pageImageLabel != nullptr);
    QVERIFY(nameLabel != nullptr);
    QVERIFY(metadataLabel != nullptr);
    QVERIFY(statusLabel != nullptr);
    QVERIFY(closeAction != nullptr);

    window.openDocument(firstPath);
    QTRY_VERIFY_WITH_TIMEOUT(documentInfo->isVisible(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!pageImageLabel->pixmap().isNull(), 5000);
    QCOMPARE(nameLabel->text(), QStringLiteral("first.pdf"));
    QCOMPARE(statusLabel->text(), QStringLiteral("1 page"));
    QVERIFY(metadataLabel->text().contains(QStringLiteral("100 x 100 pt")));
    {
        const QImage image = pageImageLabel->pixmap().toImage();
        const QColor color = image.pixelColor(image.width() / 2, image.height() / 2);
        QVERIFY(color.red() > 200);
        QVERIFY(color.blue() < 50);
        QVERIFY(qAbs(image.width() - image.height()) <= 1);
    }

    window.openDocument(secondPath);
    QTRY_COMPARE_WITH_TIMEOUT(nameLabel->text(), QStringLiteral("second.pdf"), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!pageImageLabel->pixmap().isNull(), 5000);
    QCOMPARE(statusLabel->text(), QStringLiteral("3 pages"));
    QVERIFY(metadataLabel->text().contains(QStringLiteral("400 x 500 pt")));
    QVERIFY(documentInfo->isVisible());
    QVERIFY(closeAction->isEnabled());
    {
        const QImage image = pageImageLabel->pixmap().toImage();
        const QColor color = image.pixelColor(image.width() / 2, image.height() / 2);
        QVERIFY(color.blue() > 200);
        QVERIFY(color.red() < 50);
        QVERIFY(image.height() > image.width());
        QVERIFY(qAbs(double(image.height()) / image.width() - 1.25) < 0.05);
    }

    window.closeDocument();
    QTRY_VERIFY_WITH_TIMEOUT(emptyState->isVisible(), 5000);
}

void MainWindowTest::reportsDocumentErrors()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QString missingPath = directory.filePath(QStringLiteral("missing.pdf"));

    const QString malformedPath = directory.filePath(QStringLiteral("malformed.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(malformedPath,
                                              offlinepdf::test::makeMalformedPdf()));

    const QString passwordPath = directory.filePath(QStringLiteral("password.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        passwordPath, offlinepdf::test::makePasswordProtectedPdf()));

    const QString securityPath = directory.filePath(QStringLiteral("security.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        securityPath, offlinepdf::test::makeUnsupportedSecurityPdf()));

    const QString validPath = directory.filePath(QStringLiteral("valid.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        validPath,
        offlinepdf::test::makePdfWithPages(QList<QSizeF>{QSizeF(120.0, 80.0)})));

    MainWindow window;
    window.show();

    auto *emptyState = window.findChild<QWidget *>(QStringLiteral("emptyState"));
    auto *documentInfo = window.findChild<QWidget *>(QStringLiteral("documentInfo"));
    auto *pageImageLabel = window.findChild<QLabel *>(QStringLiteral("pageImageLabel"));
    auto *errorLabel = window.findChild<QLabel *>(QStringLiteral("documentErrorLabel"));
    auto *statusLabel = window.findChild<QLabel *>(QStringLiteral("documentStatusLabel"));
    auto *openAction = window.findChild<QAction *>(QStringLiteral("actionOpen"));
    QVERIFY(emptyState != nullptr);
    QVERIFY(documentInfo != nullptr);
    QVERIFY(pageImageLabel != nullptr);
    QVERIFY(errorLabel != nullptr);
    QVERIFY(statusLabel != nullptr);
    QVERIFY(openAction != nullptr);

    struct ErrorCase {
        QString path;
        QString fileName;
        QString expectedFragment;
    };
    const QList<ErrorCase> cases = {
        {missingPath, QStringLiteral("missing.pdf"), QStringLiteral("does not exist")},
        {malformedPath, QStringLiteral("malformed.pdf"), QStringLiteral("not a valid PDF")},
        {passwordPath, QStringLiteral("password.pdf"), QStringLiteral("password-protected")},
        {securityPath, QStringLiteral("security.pdf"),
         QStringLiteral("unsupported security")},
    };

    QStringList messages;
    for (const ErrorCase &errorCase : cases) {
        window.openDocument(errorCase.path);
        QTRY_VERIFY_WITH_TIMEOUT(errorLabel->isVisible(), 5000);
        QVERIFY(errorLabel->text().contains(errorCase.fileName));
        QVERIFY(errorLabel->text().contains(errorCase.expectedFragment));
        QVERIFY(emptyState->isVisible());
        QVERIFY(!documentInfo->isVisible());
        QCOMPARE(statusLabel->text(), QStringLiteral("No document open"));
        QVERIFY(openAction->isEnabled());
        messages.append(errorLabel->text());
    }
    QSet<QString> uniqueMessages;
    for (const QString &message : messages) {
        uniqueMessages.insert(message);
    }
    QCOMPARE(uniqueMessages.size(), messages.size());

    window.openDocument(validPath);
    QTRY_VERIFY_WITH_TIMEOUT(documentInfo->isVisible(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!pageImageLabel->pixmap().isNull(), 5000);
    QVERIFY(!errorLabel->isVisible());
    QCOMPARE(statusLabel->text(), QStringLiteral("1 page"));

    window.closeDocument();
    QTRY_VERIFY_WITH_TIMEOUT(emptyState->isVisible(), 5000);
}

void MainWindowTest::reportsRenderErrors()
{
    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "render_error");

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString validPath = directory.filePath(QStringLiteral("valid.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        validPath, offlinepdf::test::makePdf(QSizeF(120.0, 80.0))));

    MainWindow window(fixtureWorkerPath());
    window.show();

    auto *emptyState = window.findChild<QWidget *>(QStringLiteral("emptyState"));
    auto *documentInfo = window.findChild<QWidget *>(QStringLiteral("documentInfo"));
    auto *pageImageLabel = window.findChild<QLabel *>(QStringLiteral("pageImageLabel"));
    auto *errorLabel = window.findChild<QLabel *>(QStringLiteral("documentErrorLabel"));
    auto *closeAction = window.findChild<QAction *>(QStringLiteral("actionClose"));
    auto *openAction = window.findChild<QAction *>(QStringLiteral("actionOpen"));
    QVERIFY(emptyState != nullptr);
    QVERIFY(documentInfo != nullptr);
    QVERIFY(pageImageLabel != nullptr);
    QVERIFY(errorLabel != nullptr);
    QVERIFY(closeAction != nullptr);
    QVERIFY(openAction != nullptr);

    window.openDocument(validPath);
    QTRY_VERIFY_WITH_TIMEOUT(documentInfo->isVisible(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(errorLabel->isVisible(), 5000);
    QVERIFY(errorLabel->text().contains(QStringLiteral("Could not render page 1")));
    QVERIFY(errorLabel->text().contains(QStringLiteral("could not be rendered")));
    QVERIFY(documentInfo->isVisible());
    QVERIFY(!emptyState->isVisible());
    QVERIFY(!pageImageLabel->isVisible());
    QVERIFY(pageImageLabel->pixmap().isNull());
    QVERIFY(closeAction->isEnabled());
    QVERIFY(openAction->isEnabled());

    window.closeDocument();
    QTRY_VERIFY_WITH_TIMEOUT(emptyState->isVisible(), 5000);
    QVERIFY(!errorLabel->isVisible());
    QVERIFY(!documentInfo->isVisible());
}

QTEST_MAIN(MainWindowTest)

#include "MainWindowTest.moc"
