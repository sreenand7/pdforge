#include "PdfFixtures.h"
#include "ui/MainWindow.h"
#include "ui/PageView.h"

#include <QAction>
#include <QApplication>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QSet>
#include <QSizeF>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>
#include <QtTest>

#include <memory>

namespace {

QString fixtureWorkerPath()
{
    return QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("worker-test-fixture"));
}

QColor viewportCenterColor(PageView *view)
{
    const QPixmap pixmap = view->viewport()->grab();
    const QImage image = pixmap.toImage();
    if (image.isNull() || image.width() < 2 || image.height() < 2) {
        return {};
    }
    return image.pixelColor(image.width() / 2, image.height() / 2);
}

bool waitForPageTiles(PageView *view)
{
    return QTest::qWaitFor(
        [view]() {
            return view->hasDocument() && !view->isRendering()
                && view->cachedTileCount() > 0;
        },
        5000);
}

QByteArray readFileBytes(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

void dragOnPageView(PageView *view, const QPoint &start, const QPoint &end)
{
    QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, start);
    for (int step = 1; step < 4; ++step) {
        const QPoint point(
            start.x() + (end.x() - start.x()) * step / 4,
            start.y() + (end.y() - start.y()) * step / 4);
        QTest::mouseMove(view->viewport(), point);
    }
    QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, end);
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
    void navigatesPagesAndUpdatesStatus();
    void zoomsAndFitsPages();
    void addsAnnotationsAndSavesAsWithoutOverwritingSource();
    void textNoteDialogAddsAnnotationAndCancelKeepsDocumentClean();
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

    auto *pageStatus = window.findChild<QLabel *>(QStringLiteral("pageStatusLabel"));
    QVERIFY(pageStatus != nullptr);
    QCOMPARE(pageStatus->text(), QStringLiteral("Page - / -"));

    auto *zoomStatus = window.findChild<QLabel *>(QStringLiteral("zoomStatusLabel"));
    QVERIFY(zoomStatus != nullptr);
    QCOMPARE(zoomStatus->text(), QStringLiteral("Zoom: -"));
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
        QStringLiteral("actionGoToPage"),
        QStringLiteral("actionZoomIn"),
        QStringLiteral("actionZoomOut"),
        QStringLiteral("actionResetZoom"),
        QStringLiteral("actionFitPage"),
        QStringLiteral("actionFitWidth"),
    };

    for (const QString &name : disabledActionNames) {
        auto *action = window.findChild<QAction *>(name);
        QVERIFY2(action != nullptr, qPrintable(name));
        QVERIFY2(!action->isEnabled(), qPrintable(name));
        QVERIFY2(!action->shortcuts().isEmpty(), qPrintable(name));
    }

    auto *previous = window.findChild<QAction *>(QStringLiteral("actionPreviousPage"));
    auto *next = window.findChild<QAction *>(QStringLiteral("actionNextPage"));
    QCOMPARE(previous->shortcut(), QKeySequence(Qt::Key_PageUp));
    QCOMPARE(next->shortcut(), QKeySequence(Qt::Key_PageDown));
    auto *goTo = window.findChild<QAction *>(QStringLiteral("actionGoToPage"));
    QCOMPARE(goTo->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_G));
    auto *resetZoom = window.findChild<QAction *>(QStringLiteral("actionResetZoom"));
    QCOMPARE(resetZoom->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_2));
    auto *fitPage = window.findChild<QAction *>(QStringLiteral("actionFitPage"));
    QCOMPARE(fitPage->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_0));
    auto *fitWidth = window.findChild<QAction *>(QStringLiteral("actionFitWidth"));
    QCOMPARE(fitWidth->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_1));

    auto *spinBox = window.findChild<QSpinBox *>(QStringLiteral("pageNumberSpinBox"));
    QVERIFY(spinBox != nullptr);
    QVERIFY(!spinBox->isEnabled());
    QCOMPARE(spinBox->minimum(), 1);
    QCOMPARE(spinBox->maximum(), 1);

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
    auto *previousAction = window.findChild<QAction *>(QStringLiteral("actionPreviousPage"));
    auto *nextAction = window.findChild<QAction *>(QStringLiteral("actionNextPage"));
    auto *resetZoomAction = window.findChild<QAction *>(QStringLiteral("actionResetZoom"));
    auto *fitWidthAction = window.findChild<QAction *>(QStringLiteral("actionFitWidth"));
    auto *fitPageAction = window.findChild<QAction *>(QStringLiteral("actionFitPage"));
    QVERIFY(openAction != nullptr);
    QVERIFY(previousAction != nullptr);
    QVERIFY(nextAction != nullptr);
    QVERIFY(resetZoomAction != nullptr);
    QVERIFY(fitWidthAction != nullptr);
    QVERIFY(fitPageAction != nullptr);
    QVERIFY(toolBar->actions().contains(openAction));
    QVERIFY(toolBar->actions().contains(previousAction));
    QVERIFY(toolBar->actions().contains(nextAction));
    QVERIFY(toolBar->actions().contains(resetZoomAction));
    QVERIFY(toolBar->actions().contains(fitWidthAction));
    QVERIFY(toolBar->actions().contains(fitPageAction));
    QVERIFY(viewMenu->actions().contains(previousAction));
    QVERIFY(viewMenu->actions().contains(nextAction));
    QVERIFY(viewMenu->actions().contains(resetZoomAction));

    auto *spinBox = toolBar->findChild<QSpinBox *>(QStringLiteral("pageNumberSpinBox"));
    QVERIFY(spinBox != nullptr);
}

void MainWindowTest::opensDisplaysClosesAndReopensDocument()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QSizeF firstSize(200.0, 100.0);
    const QString path = directory.filePath(QStringLiteral("sample report.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        path,
        offlinepdf::test::makePdfWithPageContents(
            QList<QSizeF>{firstSize, QSizeF(300.0, 150.0)},
            QList<QByteArray>{offlinepdf::test::solidPageContent(firstSize, 220, 30, 30),
                              QByteArray()})));

    MainWindow window;
    window.show();

    auto *emptyState = window.findChild<QWidget *>(QStringLiteral("emptyState"));
    auto *documentInfo = window.findChild<QWidget *>(QStringLiteral("documentInfo"));
    auto *pageDisplayArea = window.findChild<QWidget *>(QStringLiteral("pageDisplayArea"));
    auto *pageView = window.findChild<PageView *>(QStringLiteral("pageView"));
    auto *nameLabel = window.findChild<QLabel *>(QStringLiteral("documentNameLabel"));
    auto *metadataLabel = window.findChild<QLabel *>(QStringLiteral("documentMetadataLabel"));
    auto *statusLabel = window.findChild<QLabel *>(QStringLiteral("documentStatusLabel"));
    auto *errorLabel = window.findChild<QLabel *>(QStringLiteral("documentErrorLabel"));
    auto *closeAction = window.findChild<QAction *>(QStringLiteral("actionClose"));
    auto *openAction = window.findChild<QAction *>(QStringLiteral("actionOpen"));
    QVERIFY(emptyState != nullptr);
    QVERIFY(documentInfo != nullptr);
    QVERIFY(pageDisplayArea != nullptr);
    QVERIFY(pageView != nullptr);
    QVERIFY(nameLabel != nullptr);
    QVERIFY(metadataLabel != nullptr);
    QVERIFY(statusLabel != nullptr);
    QVERIFY(errorLabel != nullptr);
    QVERIFY(closeAction != nullptr);
    QVERIFY(openAction != nullptr);
    QVERIFY(!pageDisplayArea->isVisible());

    window.openDocument(path);
    QTRY_VERIFY_WITH_TIMEOUT(documentInfo->isVisible(), 5000);
    QVERIFY(waitForPageTiles(pageView));
    QVERIFY(pageDisplayArea->isVisible());
    QVERIFY(pageView->isVisible());
    const QSize renderedSize = pageView->pagePixelSize();
    QVERIFY(renderedSize.width() > 0);
    QVERIFY(renderedSize.height() > 0);
    QVERIFY(qAbs(double(renderedSize.width()) / renderedSize.height() - 2.0) < 0.05);
    QTRY_VERIFY_WITH_TIMEOUT(
        viewportCenterColor(pageView).red() > 180
            && viewportCenterColor(pageView).green() < 80,
        3000);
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
    QVERIFY(!pageView->isVisible());
    QVERIFY(!pageView->hasDocument());
    QCOMPARE(pageView->cachedTileCount(), qsizetype(0));
    QCOMPARE(window.windowTitle(), QStringLiteral("PDForge"));
    QCOMPARE(statusLabel->text(), QStringLiteral("No document open"));
    QVERIFY(!closeAction->isEnabled());
    QVERIFY(openAction->isEnabled());

    window.openDocument(path);
    QTRY_VERIFY_WITH_TIMEOUT(documentInfo->isVisible(), 5000);
    QVERIFY(waitForPageTiles(pageView));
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
    auto *pageView = window.findChild<PageView *>(QStringLiteral("pageView"));
    auto *nameLabel = window.findChild<QLabel *>(QStringLiteral("documentNameLabel"));
    auto *metadataLabel = window.findChild<QLabel *>(QStringLiteral("documentMetadataLabel"));
    auto *statusLabel = window.findChild<QLabel *>(QStringLiteral("documentStatusLabel"));
    auto *closeAction = window.findChild<QAction *>(QStringLiteral("actionClose"));
    QVERIFY(emptyState != nullptr);
    QVERIFY(documentInfo != nullptr);
    QVERIFY(pageView != nullptr);
    QVERIFY(nameLabel != nullptr);
    QVERIFY(metadataLabel != nullptr);
    QVERIFY(statusLabel != nullptr);
    QVERIFY(closeAction != nullptr);

    window.openDocument(firstPath);
    QTRY_VERIFY_WITH_TIMEOUT(documentInfo->isVisible(), 5000);
    QVERIFY(waitForPageTiles(pageView));
    QCOMPARE(nameLabel->text(), QStringLiteral("first.pdf"));
    QCOMPARE(statusLabel->text(), QStringLiteral("1 page"));
    QVERIFY(metadataLabel->text().contains(QStringLiteral("100 x 100 pt")));
    {
        const QSize size = pageView->pagePixelSize();
        QVERIFY(qAbs(double(size.width()) / size.height() - 1.0) < 0.05);
        QTRY_VERIFY_WITH_TIMEOUT(
            viewportCenterColor(pageView).red() > 200
                && viewportCenterColor(pageView).blue() < 50,
            3000);
    }

    window.openDocument(secondPath);
    QTRY_COMPARE_WITH_TIMEOUT(nameLabel->text(), QStringLiteral("second.pdf"), 5000);
    QVERIFY(waitForPageTiles(pageView));
    QCOMPARE(statusLabel->text(), QStringLiteral("3 pages"));
    QVERIFY(metadataLabel->text().contains(QStringLiteral("400 x 500 pt")));
    QVERIFY(documentInfo->isVisible());
    QVERIFY(closeAction->isEnabled());
    {
        const QSize size = pageView->pagePixelSize();
        QVERIFY(size.height() > size.width());
        QVERIFY(qAbs(double(size.height()) / size.width() - 1.25) < 0.05);
        QTRY_VERIFY_WITH_TIMEOUT(
            viewportCenterColor(pageView).blue() > 200
                && viewportCenterColor(pageView).red() < 50,
            3000);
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
    auto *pageView = window.findChild<PageView *>(QStringLiteral("pageView"));
    auto *errorLabel = window.findChild<QLabel *>(QStringLiteral("documentErrorLabel"));
    auto *statusLabel = window.findChild<QLabel *>(QStringLiteral("documentStatusLabel"));
    auto *openAction = window.findChild<QAction *>(QStringLiteral("actionOpen"));
    QVERIFY(emptyState != nullptr);
    QVERIFY(documentInfo != nullptr);
    QVERIFY(pageView != nullptr);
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
    QVERIFY(waitForPageTiles(pageView));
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
    auto *pageView = window.findChild<PageView *>(QStringLiteral("pageView"));
    auto *renderStatus = window.findChild<QLabel *>(QStringLiteral("renderStatusLabel"));
    auto *errorLabel = window.findChild<QLabel *>(QStringLiteral("documentErrorLabel"));
    auto *closeAction = window.findChild<QAction *>(QStringLiteral("actionClose"));
    auto *openAction = window.findChild<QAction *>(QStringLiteral("actionOpen"));
    QVERIFY(emptyState != nullptr);
    QVERIFY(documentInfo != nullptr);
    QVERIFY(pageView != nullptr);
    QVERIFY(renderStatus != nullptr);
    QVERIFY(errorLabel != nullptr);
    QVERIFY(closeAction != nullptr);
    QVERIFY(openAction != nullptr);

    window.openDocument(validPath);
    QTRY_VERIFY_WITH_TIMEOUT(documentInfo->isVisible(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(errorLabel->isVisible(), 5000);
    QVERIFY2(errorLabel->text().contains(QStringLiteral("Could not render page 1")),
             qPrintable(errorLabel->text()));
    QVERIFY(errorLabel->text().contains(QStringLiteral("could not be rendered")));
    QVERIFY(renderStatus->isVisible());
    QVERIFY(renderStatus->text().contains(QStringLiteral("Page 1 could not be rendered")));
    QVERIFY(documentInfo->isVisible());
    QVERIFY(!emptyState->isVisible());
    QCOMPARE(pageView->cachedTileCount(), qsizetype(0));
    QVERIFY(closeAction->isEnabled());
    QVERIFY(openAction->isEnabled());

    window.closeDocument();
    QTRY_VERIFY_WITH_TIMEOUT(emptyState->isVisible(), 5000);
    QVERIFY(!errorLabel->isVisible());
    QVERIFY(!renderStatus->isVisible());
    QVERIFY(!documentInfo->isVisible());
}

void MainWindowTest::navigatesPagesAndUpdatesStatus()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QSizeF firstSize(200.0, 100.0);
    const QSizeF secondSize(200.0, 100.0);
    const QSizeF thirdSize(100.0, 200.0);
    const QString path = directory.filePath(QStringLiteral("three pages.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        path,
        offlinepdf::test::makePdfWithPageContents(
            QList<QSizeF>{firstSize, secondSize, thirdSize},
            QList<QByteArray>{offlinepdf::test::solidPageContent(firstSize, 220, 20, 20),
                              offlinepdf::test::solidPageContent(secondSize, 20, 220, 20),
                              offlinepdf::test::solidPageContent(thirdSize, 20, 20, 220)})));

    MainWindow window;
    window.show();

    auto *pageView = window.findChild<PageView *>(QStringLiteral("pageView"));
    auto *spinBox = window.findChild<QSpinBox *>(QStringLiteral("pageNumberSpinBox"));
    auto *pageStatus = window.findChild<QLabel *>(QStringLiteral("pageStatusLabel"));
    auto *zoomStatus = window.findChild<QLabel *>(QStringLiteral("zoomStatusLabel"));
    auto *previousAction = window.findChild<QAction *>(QStringLiteral("actionPreviousPage"));
    auto *nextAction = window.findChild<QAction *>(QStringLiteral("actionNextPage"));
    auto *goToAction = window.findChild<QAction *>(QStringLiteral("actionGoToPage"));
    QVERIFY(pageView != nullptr);
    QVERIFY(spinBox != nullptr);
    QVERIFY(pageStatus != nullptr);
    QVERIFY(zoomStatus != nullptr);
    QVERIFY(previousAction != nullptr);
    QVERIFY(nextAction != nullptr);
    QVERIFY(goToAction != nullptr);

    window.openDocument(path);
    QTRY_VERIFY_WITH_TIMEOUT(pageView->hasDocument(), 5000);
    QVERIFY(waitForPageTiles(pageView));
    QCOMPARE(pageView->currentPage(), 0);
    QCOMPARE(pageView->pageCount(), 3);
    QVERIFY(spinBox->isEnabled());
    QCOMPARE(spinBox->minimum(), 1);
    QCOMPARE(spinBox->maximum(), 3);
    QCOMPARE(spinBox->value(), 1);
    QCOMPARE(pageStatus->text(), QStringLiteral("Page 1 / 3"));
    QVERIFY(zoomStatus->text().startsWith(QStringLiteral("Zoom: ")));
    QVERIFY(!previousAction->isEnabled());
    QVERIFY(nextAction->isEnabled());
    QVERIFY(goToAction->isEnabled());

    nextAction->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(pageView->currentPage(), 1, 2000);
    QTRY_COMPARE_WITH_TIMEOUT(spinBox->value(), 2, 2000);
    QCOMPARE(pageStatus->text(), QStringLiteral("Page 2 / 3"));
    QVERIFY(previousAction->isEnabled());
    QVERIFY(nextAction->isEnabled());
    const auto greenCenter = [pageView]() {
        const QColor color = viewportCenterColor(pageView);
        return color.green() > 180 && color.red() < 80;
    };
    QTRY_VERIFY_WITH_TIMEOUT(greenCenter(), 4000);

    spinBox->setValue(3);
    QTRY_COMPARE_WITH_TIMEOUT(pageView->currentPage(), 2, 2000);
    QCOMPARE(pageStatus->text(), QStringLiteral("Page 3 / 3"));
    QVERIFY(previousAction->isEnabled());
    QVERIFY(!nextAction->isEnabled());
    const auto blueCenter = [pageView]() {
        const QColor color = viewportCenterColor(pageView);
        return color.blue() > 180 && color.red() < 80;
    };
    QTRY_VERIFY_WITH_TIMEOUT(blueCenter(), 4000);

    previousAction->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(pageView->currentPage(), 1, 2000);
    QTRY_COMPARE_WITH_TIMEOUT(spinBox->value(), 2, 2000);
    QCOMPARE(pageStatus->text(), QStringLiteral("Page 2 / 3"));

    pageView->setFocus();
    QTest::keyClick(pageView, Qt::Key_PageUp);
    QTRY_COMPARE_WITH_TIMEOUT(pageView->currentPage(), 0, 2000);
    QTRY_COMPARE_WITH_TIMEOUT(spinBox->value(), 1, 2000);
    QCOMPARE(pageStatus->text(), QStringLiteral("Page 1 / 3"));

    pageView->setFocus();
    QTest::keyClick(pageView, Qt::Key_PageDown);
    QTRY_COMPARE_WITH_TIMEOUT(pageView->currentPage(), 1, 2000);
    QCOMPARE(pageStatus->text(), QStringLiteral("Page 2 / 3"));

    goToAction->trigger();
    QCoreApplication::processEvents();
}

void MainWindowTest::zoomsAndFitsPages()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QSizeF pageSize(250.0, 500.0);
    const QString path = directory.filePath(QStringLiteral("zoom.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        path,
        offlinepdf::test::makePdfWithPageContents(
            QList<QSizeF>{pageSize},
            QList<QByteArray>{offlinepdf::test::solidPageContent(pageSize, 40, 40, 200)})));

    MainWindow window;
    window.show();

    auto *pageView = window.findChild<PageView *>(QStringLiteral("pageView"));
    auto *zoomStatus = window.findChild<QLabel *>(QStringLiteral("zoomStatusLabel"));
    auto *zoomInAction = window.findChild<QAction *>(QStringLiteral("actionZoomIn"));
    auto *zoomOutAction = window.findChild<QAction *>(QStringLiteral("actionZoomOut"));
    auto *resetZoomAction = window.findChild<QAction *>(QStringLiteral("actionResetZoom"));
    auto *fitWidthAction = window.findChild<QAction *>(QStringLiteral("actionFitWidth"));
    auto *fitPageAction = window.findChild<QAction *>(QStringLiteral("actionFitPage"));
    QVERIFY(pageView != nullptr);
    QVERIFY(zoomStatus != nullptr);
    QVERIFY(zoomInAction != nullptr);
    QVERIFY(zoomOutAction != nullptr);
    QVERIFY(resetZoomAction != nullptr);
    QVERIFY(fitWidthAction != nullptr);
    QVERIFY(fitPageAction != nullptr);

    window.openDocument(path);
    QTRY_VERIFY_WITH_TIMEOUT(pageView->hasDocument(), 5000);
    QVERIFY(waitForPageTiles(pageView));

    QCOMPARE(pageView->zoomMode(), PageView::ZoomMode::FitPage);
    const int fitPageZoom = pageView->zoomPercent();
    QCOMPARE(zoomStatus->text(), QStringLiteral("Zoom: %1%").arg(fitPageZoom));
    QVERIFY(resetZoomAction->isEnabled());
    QVERIFY(fitWidthAction->isEnabled());
    QVERIFY(fitPageAction->isEnabled());

    fitWidthAction->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(pageView->zoomMode(), PageView::ZoomMode::FitWidth, 2000);
    const int fitWidthZoom = pageView->zoomPercent();
    QVERIFY2(fitWidthZoom > fitPageZoom,
             qPrintable(QStringLiteral("%1 vs %2").arg(fitWidthZoom).arg(fitPageZoom)));
    QCOMPARE(zoomStatus->text(), QStringLiteral("Zoom: %1%").arg(fitWidthZoom));

    resetZoomAction->trigger();
    QCOMPARE(pageView->zoomMode(), PageView::ZoomMode::Custom);
    QCOMPARE(pageView->zoomPercent(), 100);
    QCOMPARE(zoomStatus->text(), QStringLiteral("Zoom: 100%"));
    QVERIFY(zoomInAction->isEnabled());
    QVERIFY(zoomOutAction->isEnabled());

    zoomInAction->trigger();
    QVERIFY(pageView->zoomPercent() > 100);
    QCOMPARE(zoomStatus->text(),
             QStringLiteral("Zoom: %1%").arg(pageView->zoomPercent()));

    const int zoomedIn = pageView->zoomPercent();
    zoomOutAction->trigger();
    QVERIFY(pageView->zoomPercent() < zoomedIn);
    QCOMPARE(zoomStatus->text(),
             QStringLiteral("Zoom: %1%").arg(pageView->zoomPercent()));

    resetZoomAction->trigger();
    QCOMPARE(pageView->zoomPercent(), 100);
    zoomOutAction->trigger();
    QCOMPARE(pageView->zoomPercent(), 75);
    QCOMPARE(zoomStatus->text(), QStringLiteral("Zoom: 75%"));
    zoomInAction->trigger();
    QCOMPARE(pageView->zoomPercent(), 100);

    fitPageAction->trigger();
    QTRY_COMPARE_WITH_TIMEOUT(pageView->zoomMode(), PageView::ZoomMode::FitPage, 2000);
    QCOMPARE(pageView->zoomPercent(), fitPageZoom);
    QCOMPARE(zoomStatus->text(), QStringLiteral("Zoom: %1%").arg(fitPageZoom));

    window.closeDocument();
    QTRY_COMPARE_WITH_TIMEOUT(zoomStatus->text(), QStringLiteral("Zoom: -"), 5000);
    QVERIFY(!pageView->hasDocument());
    QVERIFY(!zoomInAction->isEnabled());
    QVERIFY(!zoomOutAction->isEnabled());
    QVERIFY(!resetZoomAction->isEnabled());
    QVERIFY(!fitWidthAction->isEnabled());
    QVERIFY(!fitPageAction->isEnabled());
}

void MainWindowTest::addsAnnotationsAndSavesAsWithoutOverwritingSource()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QSizeF pageSize(300.0, 200.0);
    const QString sourcePath =
        directory.filePath(QStringLiteral("annotated source.pdf"));
    const QByteArray originalBytes = offlinepdf::test::makePdfWithPageContents(
        QList<QSizeF>{pageSize},
        QList<QByteArray>{offlinepdf::test::solidPageContent(pageSize, 255, 255, 255)});
    QVERIFY(offlinepdf::test::writePdfFixture(sourcePath, originalBytes));

    MainWindow window;
    window.show();

    auto *pageView = window.findChild<PageView *>(QStringLiteral("pageView"));
    auto *emptyState = window.findChild<QWidget *>(QStringLiteral("emptyState"));
    auto *errorLabel = window.findChild<QLabel *>(QStringLiteral("documentErrorLabel"));
    auto *actionOpen = window.findChild<QAction *>(QStringLiteral("actionOpen"));
    auto *actionClose = window.findChild<QAction *>(QStringLiteral("actionClose"));
    auto *actionSaveAs = window.findChild<QAction *>(QStringLiteral("actionSaveAs"));
    auto *actionHighlight = window.findChild<QAction *>(QStringLiteral("actionHighlight"));
    auto *actionUnderline = window.findChild<QAction *>(QStringLiteral("actionUnderline"));
    auto *actionInk = window.findChild<QAction *>(QStringLiteral("actionInk"));
    auto *actionText = window.findChild<QAction *>(QStringLiteral("actionText"));
    auto *annotationMenu = window.findChild<QMenu *>(QStringLiteral("annotationMenu"));
    QVERIFY(pageView != nullptr);
    QVERIFY(emptyState != nullptr);
    QVERIFY(errorLabel != nullptr);
    QVERIFY(actionOpen != nullptr);
    QVERIFY(actionClose != nullptr);
    QVERIFY(actionSaveAs != nullptr);
    QVERIFY(actionHighlight != nullptr);
    QVERIFY(actionUnderline != nullptr);
    QVERIFY(actionInk != nullptr);
    QVERIFY(actionText != nullptr);
    QVERIFY(annotationMenu != nullptr);
    QVERIFY(annotationMenu->actions().contains(actionHighlight));
    QVERIFY(annotationMenu->actions().contains(actionUnderline));
    QVERIFY(annotationMenu->actions().contains(actionInk));
    QVERIFY(annotationMenu->actions().contains(actionText));

    QVERIFY(!actionSaveAs->isEnabled());
    QVERIFY(!actionHighlight->isEnabled());
    QVERIFY(!actionUnderline->isEnabled());
    QVERIFY(!actionInk->isEnabled());
    QVERIFY(!actionText->isEnabled());

    window.openDocument(sourcePath);
    QTRY_VERIFY_WITH_TIMEOUT(pageView->hasDocument(), 5000);
    QVERIFY(waitForPageTiles(pageView));
    QVERIFY(!window.hasUnsavedChanges());
    QCOMPARE(window.windowTitle(), QStringLiteral("annotated source.pdf - PDForge"));
    QVERIFY(actionSaveAs->isEnabled());
    QVERIFY(actionHighlight->isEnabled());
    QVERIFY(actionUnderline->isEnabled());
    QVERIFY(actionInk->isEnabled());
    QVERIFY(actionText->isEnabled());

    actionHighlight->trigger();
    QVERIFY(actionHighlight->isChecked());
    QCOMPARE(pageView->annotationTool(), PageView::AnnotationTool::Highlight);
    actionHighlight->trigger();
    QVERIFY(!actionHighlight->isChecked());
    QCOMPARE(pageView->annotationTool(), PageView::AnnotationTool::None);

    actionUnderline->trigger();
    QVERIFY(actionUnderline->isChecked());
    QCOMPARE(pageView->annotationTool(), PageView::AnnotationTool::Underline);
    actionInk->trigger();
    QVERIFY(actionInk->isChecked());
    QVERIFY(!actionUnderline->isChecked());
    QCOMPARE(pageView->annotationTool(), PageView::AnnotationTool::Ink);
    actionText->trigger();
    QVERIFY(actionText->isChecked());
    QCOMPARE(pageView->annotationTool(), PageView::AnnotationTool::Text);

    actionHighlight->trigger();
    QVERIFY(actionHighlight->isChecked());
    QCOMPARE(pageView->annotationTool(), PageView::AnnotationTool::Highlight);
    const QPoint center = pageView->viewport()->rect().center();
    dragOnPageView(pageView, center + QPoint(-80, -30), center + QPoint(80, 30));
    QTRY_VERIFY_WITH_TIMEOUT(window.hasUnsavedChanges(), 3000);
    QCOMPARE(window.windowTitle(), QStringLiteral("annotated source.pdf* - PDForge"));
    QVERIFY(!errorLabel->isVisible());
    QCOMPARE(readFileBytes(sourcePath), originalBytes);
    QTRY_VERIFY_WITH_TIMEOUT(
        !pageView->isRendering() && pageView->cachedTileCount() > 0, 5000);

    window.saveDocumentAs(sourcePath, true);
    QTRY_VERIFY_WITH_TIMEOUT(errorLabel->isVisible(), 3000);
    QVERIFY(errorLabel->text().contains(QStringLiteral("Could not save the document")));
    QVERIFY(errorLabel->text().contains(QStringLiteral("different file")));
    QVERIFY(window.hasUnsavedChanges());
    QCOMPARE(window.windowTitle(), QStringLiteral("annotated source.pdf* - PDForge"));
    QVERIFY(pageView->hasDocument());
    QVERIFY(actionOpen->isEnabled());
    QVERIFY(actionClose->isEnabled());
    QVERIFY(actionSaveAs->isEnabled());
    QCOMPARE(readFileBytes(sourcePath), originalBytes);

    const QString existingPath = directory.filePath(QStringLiteral("existing.pdf"));
    const QByteArray existingBytes("existing file contents");
    QVERIFY(offlinepdf::test::writePdfFixture(existingPath, existingBytes));
    window.saveDocumentAs(existingPath, false);
    QTRY_VERIFY_WITH_TIMEOUT(
        errorLabel->isVisible()
            && errorLabel->text().contains(QStringLiteral("already exists")),
        3000);
    QCOMPARE(readFileBytes(existingPath), existingBytes);
    QVERIFY(window.hasUnsavedChanges());
    QVERIFY(pageView->hasDocument());
    QCOMPARE(readFileBytes(sourcePath), originalBytes);

    const QString missingPath =
        directory.filePath(QStringLiteral("missing folder/out.pdf"));
    window.saveDocumentAs(missingPath, false);
    QTRY_VERIFY_WITH_TIMEOUT(
        errorLabel->isVisible()
            && errorLabel->text().contains(QStringLiteral("could not be written")),
        3000);
    QVERIFY(window.hasUnsavedChanges());
    QVERIFY(pageView->hasDocument());
    QVERIFY(!QFileInfo::exists(missingPath));
    QCOMPARE(readFileBytes(sourcePath), originalBytes);

    const QString savedPath =
        directory.filePath(QStringLiteral("saved annotated.pdf"));
    window.saveDocumentAs(savedPath, false);
    QTRY_VERIFY_WITH_TIMEOUT(!window.hasUnsavedChanges(), 5000);
    QCOMPARE(window.windowTitle(), QStringLiteral("annotated source.pdf - PDForge"));
    QVERIFY(!errorLabel->isVisible());
    QVERIFY(QFileInfo(savedPath).isFile());
    const QByteArray savedBytes = readFileBytes(savedPath);
    QVERIFY(!savedBytes.isEmpty());
    QVERIFY(savedBytes != originalBytes);
    QCOMPARE(readFileBytes(sourcePath), originalBytes);
    QVERIFY(actionSaveAs->isEnabled());

    window.closeDocument();
    QTRY_VERIFY_WITH_TIMEOUT(emptyState->isVisible(), 5000);
    window.openDocument(savedPath);
    QTRY_VERIFY_WITH_TIMEOUT(pageView->hasDocument(), 5000);
    QVERIFY(waitForPageTiles(pageView));
    QVERIFY(!errorLabel->isVisible());
    QCOMPARE(window.windowTitle(), QStringLiteral("saved annotated.pdf - PDForge"));
    QVERIFY(!window.hasUnsavedChanges());
    QTRY_VERIFY_WITH_TIMEOUT(
        [&]() {
            const QColor color = viewportCenterColor(pageView);
            return color.red() > 200 && color.green() > 200 && color.blue() < 220;
        }(),
        3000);

    window.closeDocument();
    QTRY_VERIFY_WITH_TIMEOUT(emptyState->isVisible(), 5000);
}

void MainWindowTest::textNoteDialogAddsAnnotationAndCancelKeepsDocumentClean()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QSizeF pageSize(300.0, 200.0);
    const QString sourcePath = directory.filePath(QStringLiteral("text note source.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        sourcePath,
        offlinepdf::test::makePdfWithPageContents(
            QList<QSizeF>{pageSize},
            QList<QByteArray>{
                offlinepdf::test::solidPageContent(pageSize, 255, 255, 255)})));

    MainWindow window;
    window.show();
    auto *pageView = window.findChild<PageView *>(QStringLiteral("pageView"));
    auto *emptyState = window.findChild<QWidget *>(QStringLiteral("emptyState"));
    auto *errorLabel = window.findChild<QLabel *>(QStringLiteral("documentErrorLabel"));
    auto *actionText = window.findChild<QAction *>(QStringLiteral("actionText"));
    QVERIFY(pageView != nullptr);
    QVERIFY(emptyState != nullptr);
    QVERIFY(errorLabel != nullptr);
    QVERIFY(actionText != nullptr);

    window.openDocument(sourcePath);
    QTRY_VERIFY_WITH_TIMEOUT(pageView->hasDocument(), 5000);
    QVERIFY(waitForPageTiles(pageView));

    actionText->trigger();
    QVERIFY(actionText->isChecked());
    QCOMPARE(pageView->annotationTool(), PageView::AnnotationTool::Text);

    bool sawDialog = false;
    const auto scheduleDialog = [&](bool accept, const QString &text) {
        sawDialog = false;
        auto *timer = new QTimer(&window);
        timer->setInterval(10);
        auto attempts = std::make_shared<int>(0);
        QObject::connect(timer, &QTimer::timeout, &window,
                         [timer, accept, text, &sawDialog, attempts]() {
                             QInputDialog *dialog = qobject_cast<QInputDialog *>(
                                 QApplication::activeModalWidget());
                             if (dialog == nullptr) {
                                 for (QWidget *widget : QApplication::topLevelWidgets()) {
                                     auto *candidate = qobject_cast<QInputDialog *>(widget);
                                     if (candidate != nullptr && candidate->isVisible()) {
                                         dialog = candidate;
                                         break;
                                     }
                                 }
                             }
                             if (dialog == nullptr) {
                                 if (++(*attempts) > 300) {
                                     timer->stop();
                                     timer->deleteLater();
                                 }
                                 return;
                             }
                             sawDialog = true;
                             timer->stop();
                             timer->deleteLater();
                             if (accept) {
                                 dialog->setTextValue(text);
                                 dialog->accept();
                             } else {
                                 dialog->reject();
                             }
                         });
        QTimer::singleShot(3000, &window, []() {
            if (auto *dialog =
                    qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
                dialog->reject();
            }
        });
        timer->start();
    };

    const QPoint center = pageView->viewport()->rect().center();
    scheduleDialog(false, QString());
    QTest::mouseClick(pageView->viewport(), Qt::LeftButton, Qt::NoModifier, center);
    QVERIFY(sawDialog);
    QTest::qWait(100);
    QVERIFY(!window.hasUnsavedChanges());
    QVERIFY(!errorLabel->isVisible());
    QVERIFY(pageView->hasDocument());

    scheduleDialog(true, QStringLiteral("Remember this note"));
    QTest::mouseClick(pageView->viewport(), Qt::LeftButton, Qt::NoModifier, center);
    QVERIFY(sawDialog);
    QTRY_VERIFY_WITH_TIMEOUT(window.hasUnsavedChanges(), 3000);
    QCOMPARE(window.windowTitle(), QStringLiteral("text note source.pdf* - PDForge"));
    QVERIFY(!errorLabel->isVisible());
    QVERIFY(pageView->hasDocument());

    const QString savedPath = directory.filePath(QStringLiteral("text note saved.pdf"));
    window.saveDocumentAs(savedPath, false);
    QTRY_VERIFY_WITH_TIMEOUT(!window.hasUnsavedChanges(), 5000);
    QVERIFY(QFileInfo(savedPath).isFile());
    QVERIFY(!readFileBytes(savedPath).isEmpty());
    QVERIFY(!errorLabel->isVisible());

    window.closeDocument();
    QTRY_VERIFY_WITH_TIMEOUT(emptyState->isVisible(), 5000);
}

QTEST_MAIN(MainWindowTest)

#include "MainWindowTest.moc"
