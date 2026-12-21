#include "pdf/WorkerClient.h"
#include "ui/PageView.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QScrollBar>
#include <QSignalSpy>
#include <QSize>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest>

#include <initializer_list>
#include <cmath>

namespace {

QString fixtureWorkerPath()
{
    return QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("worker-test-fixture"));
}

QRectF pageRectInViewport(const PageView &view)
{
    if (!view.hasDocument() || view.pagePixelSize().isEmpty()) {
        return {};
    }
    const qreal dpr = view.devicePixelRatioF() > 0.0 ? view.devicePixelRatioF() : 1.0;
    const qreal logicalWidth = view.pagePixelSize().width() / dpr;
    const qreal logicalHeight = view.pagePixelSize().height() / dpr;
    const QRect viewportRect = view.viewport()->rect();
    const qreal contentWidth = std::ceil(logicalWidth) + 32.0;
    const qreal contentHeight = std::ceil(logicalHeight) + 32.0;
    const qreal x = contentWidth <= viewportRect.width()
        ? (viewportRect.width() - logicalWidth) / 2.0
        : 16.0 - view.horizontalScrollBar()->value();
    const qreal y = contentHeight <= viewportRect.height()
        ? (viewportRect.height() - logicalHeight) / 2.0
        : 16.0 - view.verticalScrollBar()->value();
    return QRectF(x, y, logicalWidth, logicalHeight);
}

QPoint viewportPoint(const PageView &view, const offlinepdf::protocol::PageSize &page,
                     qreal x, qreal y)
{
    const QRectF pageRect = pageRectInViewport(view);
    const qreal fx = x / page.width;
    const qreal fy = 1.0 - y / page.height;
    return QPoint(qRound(pageRect.left() + fx * pageRect.width()),
                  qRound(pageRect.top() + fy * pageRect.height()));
}

void dragOnPage(PageView &view, const QPoint &start, const QPoint &end)
{
    QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
    const int steps = 4;
    for (int step = 1; step < steps; ++step) {
        const QPoint point(
            start.x() + (end.x() - start.x()) * step / steps,
            start.y() + (end.y() - start.y()) * step / steps);
        QTest::mouseMove(view.viewport(), point);
    }
    QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, end);
}

struct TileRequestLog {
    int pageIndex = 0;
    int pageWidth = 0;
    int pageHeight = 0;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    quint64 requestId = 0;
};

QStringList logLines(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

QList<TileRequestLog> tileRequests(const QString &path)
{
    QList<TileRequestLog> result;
    for (const QString &line : logLines(path)) {
        const QStringList fields = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (fields.size() != 9 || fields.at(0) != QStringLiteral("tile")) {
            continue;
        }
        TileRequestLog entry;
        entry.pageIndex = fields.at(1).toInt();
        entry.pageWidth = fields.at(2).toInt();
        entry.pageHeight = fields.at(3).toInt();
        entry.x = fields.at(4).toInt();
        entry.y = fields.at(5).toInt();
        entry.width = fields.at(6).toInt();
        entry.height = fields.at(7).toInt();
        entry.requestId = fields.at(8).toULongLong();
        result.append(entry);
    }
    return result;
}

QList<TileRequestLog> requestsForGeometry(const QString &path, int pageIndex,
                                          const QSize &pageSize)
{
    QList<TileRequestLog> result;
    for (const TileRequestLog &entry : tileRequests(path)) {
        if (entry.pageIndex == pageIndex && entry.pageWidth == pageSize.width()
            && entry.pageHeight == pageSize.height()) {
            result.append(entry);
        }
    }
    return result;
}

offlinepdf::protocol::DocumentMetadata makeMetadata(int pageCount = 1)
{
    offlinepdf::protocol::DocumentMetadata metadata;
    metadata.pageCount = pageCount;
    for (int index = 0; index < pageCount; ++index) {
        metadata.pages.append(offlinepdf::protocol::PageSize{400.0, 300.0});
    }
    return metadata;
}

offlinepdf::protocol::DocumentMetadata
makeMetadata(std::initializer_list<offlinepdf::protocol::PageSize> pages)
{
    offlinepdf::protocol::DocumentMetadata metadata;
    metadata.pageCount = static_cast<int>(pages.size());
    metadata.pages = pages;
    return metadata;
}

bool startReadyClient(WorkerClient &client, QSignalSpy &readySpy)
{
    if (!client.start()) {
        return false;
    }
    return QTest::qWaitFor([&readySpy]() { return readySpy.count() >= 1; }, 3000);
}

void shutdownClient(WorkerClient &client)
{
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);
    if (client.isReady()) {
        client.shutdown();
    }
    const bool stopped = QTest::qWaitFor([&stoppedSpy]() { return stoppedSpy.count() >= 1; }, 3000);
    Q_UNUSED(stopped);
}

} // namespace

class PageViewTest final : public QObject
{
    Q_OBJECT

private slots:
    void cleanup();
    void reportsTileFailuresAndStopsRendering();
    void prioritizesVisibleTilesBeforePrefetch();
    void coalescesInFlightTileRequests();
    void discardsStaleTileAfterPageChange();
    void discardsStaleTileAfterZoomChange();
    void emitsAreaAnnotationsWithPdfCoordinatesAcrossZoomAndPages();
    void emitsInkAndTextAnnotationsAndRejectsInvalidGestures();
    void invalidatesCurrentPageAndResetsAnnotationInteraction();
};

void PageViewTest::cleanup()
{
    qunsetenv("OFFLINE_PDF_TEST_WORKER_MODE");
    qunsetenv("OFFLINE_PDF_TEST_TILE_LOG");
    qunsetenv("OFFLINE_PDF_TEST_TILE_DELAY_MS");
    qunsetenv("OFFLINE_PDF_TEST_TILE_FIRST_DELAY_MS");
}

void PageViewTest::reportsTileFailuresAndStopsRendering()
{
    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "render_error");
    WorkerClient client(fixtureWorkerPath());
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QVERIFY(startReadyClient(client, readySpy));

    PageView view(&client);
    view.resize(640, 480);
    view.show();
    QSignalSpy failedSpy(&view, &PageView::renderFailed);

    offlinepdf::protocol::DocumentMetadata metadata;
    metadata.pageCount = 1;
    metadata.pages = {offlinepdf::protocol::PageSize{100.0, 90.0}};
    view.setDocument(metadata);
    QTRY_COMPARE_WITH_TIMEOUT(failedSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = failedSpy.takeFirst();
        QCOMPARE(args.at(0).toInt(), 0);
        QCOMPARE(args.at(1).toString(), QStringLiteral("render_failed"));
        QVERIFY(args.at(2).toString().contains(QStringLiteral("Fixture")));
    }
    QTRY_VERIFY_WITH_TIMEOUT(!view.isRendering(), 2000);
    QCOMPARE(view.cachedTileCount(), qsizetype(0));
    QCOMPARE(view.cachedBytes(), qsizetype(0));

    shutdownClient(client);
}

void PageViewTest::prioritizesVisibleTilesBeforePrefetch()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString logPath = directory.filePath(QStringLiteral("tiles.log"));

    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "tile_render");
    qputenv("OFFLINE_PDF_TEST_TILE_LOG", logPath.toUtf8());
    qputenv("OFFLINE_PDF_TEST_TILE_DELAY_MS", "20");

    WorkerClient client(fixtureWorkerPath(), 5000);
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QVERIFY(startReadyClient(client, readySpy));

    PageView view(&client);
    view.resize(700, 500);
    view.show();
    QTest::qWait(20);

    view.setDocument(makeMetadata());
    view.resetZoom();
    view.zoomIn();
    view.zoomIn();
    view.zoomIn();
    QCOMPARE(view.zoomPercent(), 200);

    const QSize pagePixelSize = view.pagePixelSize();
    QVERIFY(pagePixelSize.width() > 1024);
    QVERIFY(pagePixelSize.height() > 512);

    QTRY_VERIFY_WITH_TIMEOUT(view.cachedTileCount() >= 6, 8000);

    QList<TileRequestLog> current;
    QTRY_VERIFY_WITH_TIMEOUT(
        [&]() {
            current = requestsForGeometry(logPath, 0, pagePixelSize);
            return current.size() >= 6;
        }(),
        3000);

    QVERIFY2(current.size() >= 6, qPrintable(QString::number(current.size())));
    const TileRequestLog &first = current.at(0);
    const TileRequestLog &second = current.at(1);
    QCOMPARE(first.x, 0);
    QCOMPARE(first.y, 0);
    QCOMPARE(first.width, 512);
    QCOMPARE(first.height, 512);
    QCOMPARE(second.x, 512);
    QCOMPARE(second.y, 0);

    for (int index = 2; index < current.size(); ++index) {
        const TileRequestLog &entry = current.at(index);
        const bool visibleTile = entry.y == 0 && (entry.x == 0 || entry.x == 512);
        QVERIFY2(!visibleTile, qPrintable(QStringLiteral("Prefetch requested before visible tile")));
    }
    QVERIFY(view.cachedBytes() > 0);
    QVERIFY(view.cachedBytes() <= 64 * 1024 * 1024);

    shutdownClient(client);
}

void PageViewTest::coalescesInFlightTileRequests()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString logPath = directory.filePath(QStringLiteral("tiles.log"));

    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "tile_render");
    qputenv("OFFLINE_PDF_TEST_TILE_LOG", logPath.toUtf8());
    qputenv("OFFLINE_PDF_TEST_TILE_DELAY_MS", "600");

    WorkerClient client(fixtureWorkerPath(), 5000);
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QVERIFY(startReadyClient(client, readySpy));

    PageView view(&client);
    view.resize(700, 500);
    view.show();
    QTest::qWait(20);

    view.setDocument(makeMetadata());
    view.resetZoom();
    view.zoomIn();
    view.zoomIn();
    view.zoomIn();
    QCOMPARE(view.zoomPercent(), 200);

    const QSize pagePixelSize = view.pagePixelSize();
    QList<TileRequestLog> before;
    QTRY_VERIFY_WITH_TIMEOUT(
        [&]() {
            before = requestsForGeometry(logPath, 0, pagePixelSize);
            return !before.isEmpty();
        }(),
        3000);
    QCOMPARE(before.size(), 1);

    view.resize(740, 520);
    view.verticalScrollBar()->setValue(120);
    view.horizontalScrollBar()->setValue(80);
    view.verticalScrollBar()->setValue(0);
    view.horizontalScrollBar()->setValue(0);
    QCoreApplication::processEvents();
    QTest::qWait(40);

    const QList<TileRequestLog> stillOne = requestsForGeometry(logPath, 0, pagePixelSize);
    QCOMPARE(stillOne.size(), 1);
    QCOMPARE(stillOne.at(0).requestId, before.at(0).requestId);

    QTRY_VERIFY_WITH_TIMEOUT(view.cachedTileCount() >= 1, 5000);
    shutdownClient(client);
}

void PageViewTest::discardsStaleTileAfterPageChange()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString logPath = directory.filePath(QStringLiteral("tiles.log"));

    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "tile_render");
    qputenv("OFFLINE_PDF_TEST_TILE_LOG", logPath.toUtf8());
    qputenv("OFFLINE_PDF_TEST_TILE_DELAY_MS", "50");
    qputenv("OFFLINE_PDF_TEST_TILE_FIRST_DELAY_MS", "800");

    WorkerClient client(fixtureWorkerPath(), 5000);
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy tileSpy(&client, &WorkerClient::tileRendered);
    QSignalSpy failedSpy(&client, &WorkerClient::errorOccurred);
    QVERIFY(startReadyClient(client, readySpy));

    PageView view(&client);
    view.resize(700, 500);
    view.show();
    QTest::qWait(20);
    QSignalSpy renderFailedSpy(&view, &PageView::renderFailed);

    view.setDocument(makeMetadata({offlinepdf::protocol::PageSize{400.0, 300.0},
                                   offlinepdf::protocol::PageSize{100.0, 100.0}}));
    QTRY_VERIFY_WITH_TIMEOUT(!tileRequests(logPath).isEmpty(), 3000);
    QCOMPARE(tileRequests(logPath).first().pageIndex, 0);

    view.goToPage(1);
    QCOMPARE(view.currentPage(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(tileRequests(logPath).size() >= 2, 3000);
    QCOMPARE(tileRequests(logPath).at(1).pageIndex, 1);

    QTRY_VERIFY_WITH_TIMEOUT(
        !view.isRendering() && view.cachedTileCount() == 1 && tileSpy.count() == 1, 3000);
    const qsizetype cachedBeforeStale = view.cachedTileCount();

    QTRY_VERIFY_WITH_TIMEOUT(tileSpy.count() >= 2, 3000);
    QCOMPARE(view.cachedTileCount(), cachedBeforeStale);
    QCOMPARE(renderFailedSpy.count(), 0);
    QCOMPARE(failedSpy.count(), 0);

    shutdownClient(client);
}

void PageViewTest::discardsStaleTileAfterZoomChange()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString logPath = directory.filePath(QStringLiteral("tiles.log"));

    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "tile_render");
    qputenv("OFFLINE_PDF_TEST_TILE_LOG", logPath.toUtf8());
    qputenv("OFFLINE_PDF_TEST_TILE_DELAY_MS", "50");
    qputenv("OFFLINE_PDF_TEST_TILE_FIRST_DELAY_MS", "800");

    WorkerClient client(fixtureWorkerPath(), 5000);
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy tileSpy(&client, &WorkerClient::tileRendered);
    QVERIFY(startReadyClient(client, readySpy));

    PageView view(&client);
    view.resize(700, 500);
    view.show();
    QTest::qWait(20);
    QSignalSpy renderFailedSpy(&view, &PageView::renderFailed);

    view.setDocument(makeMetadata());
    const QSize oldSize = view.pagePixelSize();
    QTRY_VERIFY_WITH_TIMEOUT(!tileRequests(logPath).isEmpty(), 3000);
    QCOMPARE(tileRequests(logPath).first().pageWidth, oldSize.width());

    view.resetZoom();
    QCOMPARE(view.zoomPercent(), 100);
    const QSize newSize = view.pagePixelSize();
    QVERIFY(newSize != oldSize);

    QTRY_VERIFY_WITH_TIMEOUT(
        !requestsForGeometry(logPath, 0, newSize).isEmpty(), 3000);

    QTRY_VERIFY_WITH_TIMEOUT(
        !view.isRendering() && view.cachedTileCount() >= 1, 3000);
    const qsizetype cachedBeforeStale = view.cachedTileCount();
    const int responsesBeforeStale = tileSpy.count();

    QTRY_VERIFY_WITH_TIMEOUT(tileSpy.count() > responsesBeforeStale, 3000);
    QCOMPARE(view.cachedTileCount(), cachedBeforeStale);
    QCOMPARE(renderFailedSpy.count(), 0);

    shutdownClient(client);
}

void PageViewTest::emitsAreaAnnotationsWithPdfCoordinatesAcrossZoomAndPages()
{
    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "tile_render");
    qputenv("OFFLINE_PDF_TEST_TILE_DELAY_MS", "5");
    WorkerClient client(fixtureWorkerPath(), 5000);
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QVERIFY(startReadyClient(client, readySpy));

    PageView view(&client);
    view.resize(700, 500);
    view.show();
    QTest::qWait(20);

    QList<offlinepdf::protocol::Annotation> emitted;
    connect(&view, &PageView::annotationRequested, this,
            [&emitted](const offlinepdf::protocol::Annotation &annotation) {
                emitted.append(annotation);
            });

    const offlinepdf::protocol::PageSize page0{400.0, 300.0};
    const offlinepdf::protocol::PageSize page1{200.0, 400.0};
    view.setDocument(makeMetadata({page0, page1}));
    view.resetZoom();
    QCOMPARE(view.zoomPercent(), 100);

    view.setAnnotationTool(PageView::AnnotationTool::Highlight);
    dragOnPage(view, viewportPoint(view, page0, 100.0, 250.0),
               viewportPoint(view, page0, 300.0, 100.0));
    QCOMPARE(emitted.size(), 1);
    {
        const auto &annotation = emitted.first();
        QCOMPARE(annotation.pageIndex, 0);
        QCOMPARE(annotation.type, offlinepdf::protocol::AnnotationType::Highlight);
        QVERIFY2(std::abs(annotation.rect.left - 100.0) <= 2.0,
                 qPrintable(QString::number(annotation.rect.left)));
        QVERIFY2(std::abs(annotation.rect.bottom - 100.0) <= 2.0,
                 qPrintable(QString::number(annotation.rect.bottom)));
        QVERIFY2(std::abs(annotation.rect.right - 300.0) <= 2.0,
                 qPrintable(QString::number(annotation.rect.right)));
        QVERIFY2(std::abs(annotation.rect.top - 250.0) <= 2.0,
                 qPrintable(QString::number(annotation.rect.top)));
        QCOMPARE(annotation.color.red, quint8(255));
        QCOMPARE(annotation.color.green, quint8(235));
        QCOMPARE(annotation.color.blue, quint8(59));
        QCOMPARE(annotation.color.alpha, quint8(128));
        QVERIFY2(std::abs(annotation.borderWidth - 1.0) <= 1.0e-4,
                 qPrintable(QString::number(annotation.borderWidth)));
    }

    emitted.clear();
    view.setAnnotationTool(PageView::AnnotationTool::Underline);
    dragOnPage(view, viewportPoint(view, page0, 250.0, 50.0),
               viewportPoint(view, page0, 50.0, 200.0));
    QCOMPARE(emitted.size(), 1);
    {
        const auto &annotation = emitted.first();
        QCOMPARE(annotation.pageIndex, 0);
        QCOMPARE(annotation.type, offlinepdf::protocol::AnnotationType::Underline);
        QVERIFY2(std::abs(annotation.rect.left - 50.0) <= 2.0,
                 qPrintable(QString::number(annotation.rect.left)));
        QVERIFY2(std::abs(annotation.rect.bottom - 50.0) <= 2.0,
                 qPrintable(QString::number(annotation.rect.bottom)));
        QVERIFY2(std::abs(annotation.rect.right - 250.0) <= 2.0,
                 qPrintable(QString::number(annotation.rect.right)));
        QVERIFY2(std::abs(annotation.rect.top - 200.0) <= 2.0,
                 qPrintable(QString::number(annotation.rect.top)));
        QCOMPARE(annotation.color.alpha, quint8(255));
    }

    emitted.clear();
    view.zoomIn();
    view.zoomIn();
    view.zoomIn();
    QCOMPARE(view.zoomPercent(), 200);
    view.horizontalScrollBar()->setValue(150);
    view.verticalScrollBar()->setValue(100);
    QCoreApplication::processEvents();

    view.setAnnotationTool(PageView::AnnotationTool::Highlight);
    dragOnPage(view, viewportPoint(view, page0, 120.0, 180.0),
               viewportPoint(view, page0, 280.0, 90.0));
    QCOMPARE(emitted.size(), 1);
    {
        const auto &annotation = emitted.first();
        QCOMPARE(annotation.pageIndex, 0);
        QCOMPARE(annotation.type, offlinepdf::protocol::AnnotationType::Highlight);
        QVERIFY2(std::abs(annotation.rect.left - 120.0) <= 1.5,
                 qPrintable(QString::number(annotation.rect.left)));
        QVERIFY2(std::abs(annotation.rect.bottom - 90.0) <= 1.5,
                 qPrintable(QString::number(annotation.rect.bottom)));
        QVERIFY2(std::abs(annotation.rect.right - 280.0) <= 1.5,
                 qPrintable(QString::number(annotation.rect.right)));
        QVERIFY2(std::abs(annotation.rect.top - 180.0) <= 1.5,
                 qPrintable(QString::number(annotation.rect.top)));
    }

    emitted.clear();
    view.nextPage();
    QCOMPARE(view.currentPage(), 1);
    QCOMPARE(view.zoomPercent(), 200);
    view.setAnnotationTool(PageView::AnnotationTool::Underline);
    dragOnPage(view, viewportPoint(view, page1, 20.0, 350.0),
               viewportPoint(view, page1, 150.0, 250.0));
    QCOMPARE(emitted.size(), 1);
    {
        const auto &annotation = emitted.first();
        QCOMPARE(annotation.pageIndex, 1);
        QCOMPARE(annotation.type, offlinepdf::protocol::AnnotationType::Underline);
        QVERIFY2(std::abs(annotation.rect.left - 20.0) <= 1.5,
                 qPrintable(QString::number(annotation.rect.left)));
        QVERIFY2(std::abs(annotation.rect.bottom - 250.0) <= 1.5,
                 qPrintable(QString::number(annotation.rect.bottom)));
        QVERIFY2(std::abs(annotation.rect.right - 150.0) <= 1.5,
                 qPrintable(QString::number(annotation.rect.right)));
        QVERIFY2(std::abs(annotation.rect.top - 350.0) <= 1.5,
                 qPrintable(QString::number(annotation.rect.top)));
    }

    shutdownClient(client);
}

void PageViewTest::emitsInkAndTextAnnotationsAndRejectsInvalidGestures()
{
    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "tile_render");
    qputenv("OFFLINE_PDF_TEST_TILE_DELAY_MS", "5");
    WorkerClient client(fixtureWorkerPath(), 5000);
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QVERIFY(startReadyClient(client, readySpy));

    PageView view(&client);
    view.resize(700, 500);
    view.show();
    QTest::qWait(20);

    QList<offlinepdf::protocol::Annotation> emitted;
    QList<int> textPages;
    QList<offlinepdf::protocol::AnnotationRect> textRects;
    connect(&view, &PageView::annotationRequested, this,
            [&emitted](const offlinepdf::protocol::Annotation &annotation) {
                emitted.append(annotation);
            });
    connect(&view, &PageView::textAnnotationRequested, this,
            [&textPages, &textRects](int pageIndex,
                                     const offlinepdf::protocol::AnnotationRect &rect) {
                textPages.append(pageIndex);
                textRects.append(rect);
            });

    const offlinepdf::protocol::PageSize page{400.0, 300.0};
    view.setDocument(makeMetadata({page}));
    view.resetZoom();
    QVERIFY(pageRectInViewport(view).top() > 2.0);

    view.setAnnotationTool(PageView::AnnotationTool::Text);
    QCOMPARE(view.viewport()->cursor().shape(), Qt::CrossCursor);
    QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier,
                      viewportPoint(view, page, 200.0, 150.0));
    QCOMPARE(textPages.size(), 1);
    QCOMPARE(textPages.first(), 0);
    {
        const auto &rect = textRects.first();
        QVERIFY2(std::abs(rect.left - 190.0) <= 2.0,
                 qPrintable(QString::number(rect.left)));
        QVERIFY2(std::abs(rect.bottom - 140.0) <= 2.0,
                 qPrintable(QString::number(rect.bottom)));
        QVERIFY2(std::abs(rect.right - 210.0) <= 2.0,
                 qPrintable(QString::number(rect.right)));
        QVERIFY2(std::abs(rect.top - 160.0) <= 2.0,
                 qPrintable(QString::number(rect.top)));
    }

    QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier,
                      viewportPoint(view, page, 2.0, 2.0));
    QCOMPARE(textRects.size(), 2);
    {
        const auto &rect = textRects.last();
        QVERIFY2(std::abs(rect.left - 0.0) <= 2.0,
                 qPrintable(QString::number(rect.left)));
        QVERIFY2(std::abs(rect.bottom - 0.0) <= 2.0,
                 qPrintable(QString::number(rect.bottom)));
        QVERIFY2(std::abs(rect.right - 20.0) <= 2.0,
                 qPrintable(QString::number(rect.right)));
        QVERIFY2(std::abs(rect.top - 20.0) <= 2.0,
                 qPrintable(QString::number(rect.top)));
    }

    QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier,
                      viewportPoint(view, page, 398.0, 298.0));
    QCOMPARE(textRects.size(), 3);
    {
        const auto &rect = textRects.last();
        QVERIFY2(std::abs(rect.left - 380.0) <= 2.0,
                 qPrintable(QString::number(rect.left)));
        QVERIFY2(std::abs(rect.bottom - 280.0) <= 2.0,
                 qPrintable(QString::number(rect.bottom)));
        QVERIFY2(std::abs(rect.right - 400.0) <= 2.0,
                 qPrintable(QString::number(rect.right)));
        QVERIFY2(std::abs(rect.top - 300.0) <= 2.0,
                 qPrintable(QString::number(rect.top)));
    }
    QCOMPARE(emitted.size(), 0);

    view.setAnnotationTool(PageView::AnnotationTool::Ink);
    dragOnPage(view, viewportPoint(view, page, 50.0, 50.0),
               viewportPoint(view, page, 180.0, 140.0));
    QCOMPARE(emitted.size(), 1);
    {
        const auto &annotation = emitted.first();
        QCOMPARE(annotation.pageIndex, 0);
        QCOMPARE(annotation.type, offlinepdf::protocol::AnnotationType::Ink);
        QCOMPARE(annotation.color.red, quint8(30));
        QCOMPARE(annotation.color.green, quint8(64));
        QCOMPARE(annotation.color.blue, quint8(175));
        QCOMPARE(annotation.color.alpha, quint8(255));
        QVERIFY2(std::abs(annotation.borderWidth - 2.0) <= 1.0e-4,
                 qPrintable(QString::number(annotation.borderWidth)));
        QCOMPARE(annotation.strokes.size(), 1);
        QVERIFY(annotation.strokes.first().size() >= 3);
        QVERIFY2(std::abs(annotation.rect.left - 49.0) <= 3.0,
                 qPrintable(QString::number(annotation.rect.left)));
        QVERIFY2(std::abs(annotation.rect.bottom - 49.0) <= 3.0,
                 qPrintable(QString::number(annotation.rect.bottom)));
        QVERIFY2(std::abs(annotation.rect.right - 181.0) <= 3.0,
                 qPrintable(QString::number(annotation.rect.right)));
        QVERIFY2(std::abs(annotation.rect.top - 141.0) <= 3.0,
                 qPrintable(QString::number(annotation.rect.top)));
        QVERIFY2(std::abs(annotation.strokes.first().first().x - 50.0) <= 3.0,
                 qPrintable(QString::number(annotation.strokes.first().first().x)));
        QVERIFY2(std::abs(annotation.strokes.first().first().y - 50.0) <= 3.0,
                 qPrintable(QString::number(annotation.strokes.first().first().y)));
        QVERIFY2(std::abs(annotation.strokes.first().last().x - 180.0) <= 3.0,
                 qPrintable(QString::number(annotation.strokes.first().last().x)));
        QVERIFY2(std::abs(annotation.strokes.first().last().y - 140.0) <= 3.0,
                 qPrintable(QString::number(annotation.strokes.first().last().y)));
    }

    QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier,
                      viewportPoint(view, page, 200.0, 150.0));
    QCOMPARE(emitted.size(), 1);

    view.setAnnotationTool(PageView::AnnotationTool::Highlight);
    const QPoint tinyStart = viewportPoint(view, page, 200.0, 150.0);
    QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, tinyStart);
    QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier,
                        tinyStart + QPoint(2, 1));
    QCOMPARE(emitted.size(), 1);

    view.setAnnotationTool(PageView::AnnotationTool::Text);
    QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(2, 2));
    QCOMPARE(textRects.size(), 3);
    view.setAnnotationTool(PageView::AnnotationTool::Highlight);
    QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(2, 2));
    QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(60, 60));
    QCOMPARE(emitted.size(), 1);

    view.setAnnotationTool(PageView::AnnotationTool::None);
    QCOMPARE(view.viewport()->cursor().shape(), Qt::ArrowCursor);

    shutdownClient(client);
}

void PageViewTest::invalidatesCurrentPageAndResetsAnnotationInteraction()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString logPath = directory.filePath(QStringLiteral("tiles.log"));

    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "tile_render");
    qputenv("OFFLINE_PDF_TEST_TILE_LOG", logPath.toUtf8());
    qputenv("OFFLINE_PDF_TEST_TILE_DELAY_MS", "10");
    WorkerClient client(fixtureWorkerPath(), 5000);
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QVERIFY(startReadyClient(client, readySpy));

    PageView view(&client);
    view.resize(700, 500);
    view.show();
    QTest::qWait(20);

    QList<offlinepdf::protocol::Annotation> emitted;
    connect(&view, &PageView::annotationRequested, this,
            [&emitted](const offlinepdf::protocol::Annotation &annotation) {
                emitted.append(annotation);
            });

    const offlinepdf::protocol::PageSize page{400.0, 300.0};
    view.setDocument(makeMetadata({page, page}));
    view.resetZoom();
    QTRY_VERIFY_WITH_TIMEOUT(!view.isRendering() && view.cachedTileCount() > 0, 5000);

    QSet<quint64> initialRequestIds;
    for (const TileRequestLog &entry : tileRequests(logPath)) {
        initialRequestIds.insert(entry.requestId);
    }
    const QPoint start = viewportPoint(view, page, 100.0, 100.0);
    const QPoint end = viewportPoint(view, page, 300.0, 200.0);

    view.setAnnotationTool(PageView::AnnotationTool::Highlight);
    QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
    view.invalidateCurrentPage();
    QCOMPARE(view.cachedTileCount(), qsizetype(0));
    QCOMPARE(view.annotationTool(), PageView::AnnotationTool::Highlight);
    QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, end);
    QCOMPARE(emitted.size(), 0);

    QTRY_VERIFY_WITH_TIMEOUT(
        [&]() {
            for (const TileRequestLog &entry : tileRequests(logPath)) {
                if (!initialRequestIds.contains(entry.requestId)) {
                    return true;
                }
            }
            return false;
        }(),
        5000);
    QTRY_VERIFY_WITH_TIMEOUT(!view.isRendering() && view.cachedTileCount() > 0, 5000);

    QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
    view.setAnnotationTool(PageView::AnnotationTool::Underline);
    QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, end);
    QCOMPARE(emitted.size(), 0);

    view.setAnnotationTool(PageView::AnnotationTool::Highlight);
    QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
    view.nextPage();
    QCOMPARE(view.currentPage(), 1);
    QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, end);

    view.setAnnotationTool(PageView::AnnotationTool::Highlight);
    QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
    view.clearDocument();
    QCOMPARE(view.annotationTool(), PageView::AnnotationTool::None);
    QCOMPARE(view.viewport()->cursor().shape(), Qt::ArrowCursor);
    QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, end);
    QCOMPARE(emitted.size(), 0);

    shutdownClient(client);
}

QTEST_MAIN(PageViewTest)

#include "PageViewTest.moc"
