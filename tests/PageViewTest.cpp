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

namespace {

QString fixtureWorkerPath()
{
    return QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("worker-test-fixture"));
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

QTEST_MAIN(PageViewTest)

#include "PageViewTest.moc"
