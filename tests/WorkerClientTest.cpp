#include "PdfFixtures.h"
#include "pdf/WorkerClient.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QSizeF>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QString fixturePath()
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("worker-test-fixture"));
}

} // namespace

class WorkerClientTest final : public QObject
{
    Q_OBJECT

private slots:
    void cleanup();
    void handshakePingAndShutdown();
    void restartsAfterOrderlyShutdown();
    void reportsCrashAfterHandshake();
    void reportsMissingWorkerProgram();
    void rejectsIncompatibleProtocolVersion();
    void rejectsMalformedWorkerOutput();
    void reportsWorkerErrorResponse();
    void timesOutUnresponsiveWorker();
    void opensClosesAndReopensDocuments();
    void reportsDocumentOpenErrorsAndStaysReady();
    void rendersPagesAndReportsRenderErrors();
    void rendersTilesAndReportsTileErrors();
    void timesOutUnresponsiveRenderAndStopsWorker();
    void closesWhileRenderIsPending();
    void closesWhileTileIsPending();
    void createsListsAndSavesAnnotations();
    void reportsAnnotationAndSaveErrors();
};

void WorkerClientTest::cleanup()
{
    qunsetenv("OFFLINE_PDF_TEST_WORKER_MODE");
}

void WorkerClientTest::handshakePingAndShutdown()
{
    WorkerClient client;
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);
    QSignalSpy pongSpy(&client, &WorkerClient::pongReceived);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1, 3000);
    QVERIFY(client.isReady());
    QVERIFY(client.isRunning());
    QCOMPARE(errorSpy.count(), 0);

    const quint64 requestId = client.ping();
    QVERIFY(requestId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(pongSpy.count(), 1, 2000);
    QCOMPARE(pongSpy.takeFirst().at(0).toULongLong(), requestId);

    QVERIFY(client.shutdown());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);
    QCOMPARE(errorSpy.count(), 0);
    QVERIFY(!client.isRunning());
    QVERIFY(!client.isReady());
}

void WorkerClientTest::restartsAfterOrderlyShutdown()
{
    WorkerClient client;
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1, 3000);
    QVERIFY(client.shutdown());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);

    QVERIFY(client.start());
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 2, 3000);
    QVERIFY(client.isReady());
    QVERIFY(client.shutdown());
    QTRY_COMPARE_WITH_TIMEOUT(stoppedSpy.count(), 2, 3000);
    QCOMPARE(errorSpy.count(), 0);
}

void WorkerClientTest::reportsCrashAfterHandshake()
{
    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "handshake_then_crash");
    WorkerClient client(fixturePath());
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);
    QVERIFY(readySpy.count() >= 1);
    QVERIFY(errorSpy.count() >= 1);
    QVERIFY(errorSpy.first().at(0).toString().contains(QStringLiteral("exited")));
    QVERIFY(!client.isRunning());
}

void WorkerClientTest::reportsMissingWorkerProgram()
{
    WorkerClient client(fixturePath() + QStringLiteral("-missing"));
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(errorSpy.count() >= 1, 3000);
    QCOMPARE(readySpy.count(), 0);
    QVERIFY(errorSpy.first().at(0).toString().contains(QStringLiteral("Failed to start")));
    QVERIFY(!client.isRunning());
}

void WorkerClientTest::rejectsIncompatibleProtocolVersion()
{
    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "bad_version");
    WorkerClient client(fixturePath());
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);
    QCOMPARE(readySpy.count(), 0);
    QVERIFY(errorSpy.count() >= 1);
    QVERIFY(errorSpy.first()
                .at(0)
                .toString()
                .contains(QStringLiteral("protocol version"), Qt::CaseInsensitive));
    QVERIFY(!client.isRunning());
}

void WorkerClientTest::rejectsMalformedWorkerOutput()
{
    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "malformed");
    WorkerClient client(fixturePath());
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);
    QCOMPARE(readySpy.count(), 0);
    QVERIFY(errorSpy.count() >= 1);
    QVERIFY(errorSpy.first()
                .at(0)
                .toString()
                .contains(QStringLiteral("protocol error"), Qt::CaseInsensitive));
    QVERIFY(!client.isRunning());
}

void WorkerClientTest::reportsWorkerErrorResponse()
{
    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "error");
    WorkerClient client(fixturePath());
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);
    QCOMPARE(readySpy.count(), 0);
    QVERIFY(errorSpy.count() >= 1);
    QVERIFY(errorSpy.first().at(0).toString().contains(QStringLiteral("handshake_rejected")));
    QVERIFY(!client.isRunning());
}

void WorkerClientTest::timesOutUnresponsiveWorker()
{
    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "silent");
    WorkerClient client(fixturePath());
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(errorSpy.count() >= 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 2000);
    QCOMPARE(readySpy.count(), 0);
    QVERIFY(errorSpy.first().at(0).toString().contains(QStringLiteral("handshake")));
    QVERIFY(!client.isRunning());
}

void WorkerClientTest::opensClosesAndReopensDocuments()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QString firstPath = directory.filePath(QStringLiteral("first document.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        firstPath,
        offlinepdf::test::makePdfWithPages(
            QList<QSizeF>{QSizeF(200.0, 100.0), QSizeF(300.0, 150.0)})));

    const QString secondPath = directory.filePath(QStringLiteral("second.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        secondPath,
        offlinepdf::test::makePdfWithPages(QList<QSizeF>{QSizeF(612.0, 792.0)})));

    WorkerClient client;
    QCOMPARE(client.openDocument(firstPath), quint64(0));
    QCOMPARE(client.closeDocument(), quint64(0));

    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy openedSpy(&client, &WorkerClient::documentOpened);
    QSignalSpy closedSpy(&client, &WorkerClient::documentClosed);
    QSignalSpy documentErrorSpy(&client, &WorkerClient::documentError);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1, 3000);
    QVERIFY(client.isReady());
    QCOMPARE(errorSpy.count(), 0);

    const quint64 emptyCloseRequestId = client.closeDocument();
    QVERIFY(emptyCloseRequestId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(documentErrorSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = documentErrorSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), emptyCloseRequestId);
        QCOMPARE(args.at(1).toString(), QStringLiteral("no_document_open"));
        QVERIFY(!args.at(2).toString().isEmpty());
    }
    QVERIFY(client.isReady());

    const quint64 firstOpenRequestId = client.openDocument(firstPath);
    QVERIFY(firstOpenRequestId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(openedSpy.count(), 1, 3000);
    {
        const QList<QVariant> args = openedSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), firstOpenRequestId);
        const auto metadata =
            qvariant_cast<offlinepdf::protocol::DocumentMetadata>(args.at(1));
        QCOMPARE(metadata.pageCount, 2);
        QCOMPARE(metadata.pages.size(), 2);
        QVERIFY(qAbs(metadata.pages.at(0).width - 200.0) < 0.01);
        QVERIFY(qAbs(metadata.pages.at(0).height - 100.0) < 0.01);
        QVERIFY(qAbs(metadata.pages.at(1).width - 300.0) < 0.01);
        QVERIFY(qAbs(metadata.pages.at(1).height - 150.0) < 0.01);
    }

    const quint64 firstCloseRequestId = client.closeDocument();
    QVERIFY(firstCloseRequestId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(closedSpy.count(), 1, 2000);
    QCOMPARE(closedSpy.takeFirst().at(0).toULongLong(), firstCloseRequestId);
    QVERIFY(client.isReady());

    const quint64 secondOpenRequestId = client.openDocument(secondPath);
    QVERIFY(secondOpenRequestId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(openedSpy.count(), 1, 3000);
    {
        const QList<QVariant> args = openedSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), secondOpenRequestId);
        const auto metadata =
            qvariant_cast<offlinepdf::protocol::DocumentMetadata>(args.at(1));
        QCOMPARE(metadata.pageCount, 1);
        QCOMPARE(metadata.pages.size(), 1);
        QVERIFY(qAbs(metadata.pages.at(0).width - 612.0) < 0.01);
        QVERIFY(qAbs(metadata.pages.at(0).height - 792.0) < 0.01);
    }

    const quint64 secondCloseRequestId = client.closeDocument();
    QVERIFY(secondCloseRequestId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(closedSpy.count(), 1, 2000);
    QCOMPARE(closedSpy.takeFirst().at(0).toULongLong(), secondCloseRequestId);

    QVERIFY(client.shutdown());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);
    QCOMPARE(errorSpy.count(), 0);
    QCOMPARE(documentErrorSpy.count(), 0);
}

void WorkerClientTest::reportsDocumentOpenErrorsAndStaysReady()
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

    WorkerClient client;
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy openedSpy(&client, &WorkerClient::documentOpened);
    QSignalSpy documentErrorSpy(&client, &WorkerClient::documentError);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1, 3000);

    struct ErrorCase {
        QString path;
        QString code;
    };
    const QList<ErrorCase> cases = {
        {missingPath, QStringLiteral("file_not_found")},
        {directory.path(), QStringLiteral("file_unreadable")},
        {malformedPath, QStringLiteral("invalid_file")},
        {passwordPath, QStringLiteral("password_required")},
        {securityPath, QStringLiteral("unsupported_security")},
    };

    for (const ErrorCase &errorCase : cases) {
        const quint64 requestId = client.openDocument(errorCase.path);
        QVERIFY(requestId != 0);
        QTRY_COMPARE_WITH_TIMEOUT(documentErrorSpy.count(), 1, 3000);
        const QList<QVariant> args = documentErrorSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), requestId);
        QCOMPARE(args.at(1).toString(), errorCase.code);
        QVERIFY(!args.at(2).toString().isEmpty());
        QVERIFY(client.isReady());
        QCOMPARE(errorSpy.count(), 0);
        QCOMPARE(stoppedSpy.count(), 0);
    }

    const quint64 validRequestId = client.openDocument(validPath);
    QVERIFY(validRequestId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(openedSpy.count(), 1, 3000);
    QCOMPARE(openedSpy.takeFirst().at(0).toULongLong(), validRequestId);
    QVERIFY(client.isReady());

    QVERIFY(client.shutdown());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);
    QCOMPARE(errorSpy.count(), 0);
}

void WorkerClientTest::rendersPagesAndReportsRenderErrors()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QSizeF firstSize(200.0, 100.0);
    const QSizeF secondSize(100.0, 300.0);
    const QString path = directory.filePath(QStringLiteral("colored pages.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        path,
        offlinepdf::test::makePdfWithPageContents(
            QList<QSizeF>{firstSize, secondSize},
            QList<QByteArray>{offlinepdf::test::solidPageContent(firstSize, 255, 0, 0),
                              offlinepdf::test::solidPageContent(secondSize, 0, 0, 255)})));

    WorkerClient client;
    QCOMPARE(client.renderPage(0, 100, 100), quint64(0));

    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy openedSpy(&client, &WorkerClient::documentOpened);
    QSignalSpy closedSpy(&client, &WorkerClient::documentClosed);
    QSignalSpy renderedSpy(&client, &WorkerClient::pageRendered);
    QSignalSpy renderErrorSpy(&client, &WorkerClient::renderError);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1, 3000);

    const quint64 noDocumentId = client.renderPage(0, 100, 100);
    QVERIFY(noDocumentId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(renderErrorSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = renderErrorSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), noDocumentId);
        QCOMPARE(args.at(1).toString(), QStringLiteral("no_document_open"));
    }
    QVERIFY(client.isReady());

    const quint64 openId = client.openDocument(path);
    QVERIFY(openId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(openedSpy.count(), 1, 3000);
    openedSpy.takeFirst();

    const quint64 firstRenderId = client.renderPage(0, 200, 100);
    QVERIFY(firstRenderId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(renderedSpy.count(), 1, 5000);
    {
        const QList<QVariant> args = renderedSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), firstRenderId);
        const auto image =
            qvariant_cast<offlinepdf::protocol::RenderedImage>(args.at(1));
        QCOMPARE(image.pageIndex, 0);
        QCOMPARE(image.width, 200);
        QCOMPARE(image.height, 100);
        QCOMPARE(image.stride, 200 * 4);
        QCOMPARE(image.format, offlinepdf::protocol::PixelFormat::Bgra8888);
        QCOMPARE(image.pixels.size(), 200 * 100 * 4);
        const qsizetype offset = 50 * image.stride + 100 * 4;
        QCOMPARE(static_cast<quint8>(image.pixels.at(offset)), quint8(0));
        QCOMPARE(static_cast<quint8>(image.pixels.at(offset + 1)), quint8(0));
        QCOMPARE(static_cast<quint8>(image.pixels.at(offset + 2)), quint8(255));
        QCOMPARE(static_cast<quint8>(image.pixels.at(offset + 3)), quint8(255));
    }

    const quint64 secondRenderId = client.renderPage(1, 100, 300);
    QVERIFY(secondRenderId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(renderedSpy.count(), 1, 5000);
    {
        const QList<QVariant> args = renderedSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), secondRenderId);
        const auto image =
            qvariant_cast<offlinepdf::protocol::RenderedImage>(args.at(1));
        QCOMPARE(image.pageIndex, 1);
        QCOMPARE(image.width, 100);
        QCOMPARE(image.height, 300);
        const qsizetype offset = 150 * image.stride + 50 * 4;
        QCOMPARE(static_cast<quint8>(image.pixels.at(offset)), quint8(255));
        QCOMPARE(static_cast<quint8>(image.pixels.at(offset + 1)), quint8(0));
        QCOMPARE(static_cast<quint8>(image.pixels.at(offset + 2)), quint8(0));
        QCOMPARE(static_cast<quint8>(image.pixels.at(offset + 3)), quint8(255));
    }

    const quint64 invalidPageId = client.renderPage(2, 100, 100);
    QVERIFY(invalidPageId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(renderErrorSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = renderErrorSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), invalidPageId);
        QCOMPARE(args.at(1).toString(), QStringLiteral("invalid_page"));
        QVERIFY(!args.at(2).toString().isEmpty());
    }

    const quint64 resourceId = client.renderPage(
        0, offlinepdf::protocol::kMaxRenderDimension + 1, 100);
    QVERIFY(resourceId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(renderErrorSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = renderErrorSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), resourceId);
        QCOMPARE(args.at(1).toString(), QStringLiteral("resource_limit"));
    }

    QVERIFY(client.isReady());
    const quint64 closeId = client.closeDocument();
    QVERIFY(closeId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(closedSpy.count(), 1, 2000);
    closedSpy.takeFirst();

    QVERIFY(client.shutdown());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);
    QCOMPARE(errorSpy.count(), 0);
}

void WorkerClientTest::closesWhileRenderIsPending()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("pending render.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        path, offlinepdf::test::makePdf(QSizeF(300.0, 300.0))));

    WorkerClient client;
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy openedSpy(&client, &WorkerClient::documentOpened);
    QSignalSpy closedSpy(&client, &WorkerClient::documentClosed);
    QSignalSpy renderedSpy(&client, &WorkerClient::pageRendered);
    QSignalSpy renderErrorSpy(&client, &WorkerClient::renderError);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1, 3000);

    QVERIFY(client.openDocument(path) != 0);
    QTRY_COMPARE_WITH_TIMEOUT(openedSpy.count(), 1, 3000);
    openedSpy.takeFirst();

    const quint64 renderId = client.renderPage(0, 256, 256);
    const quint64 closeId = client.closeDocument();
    QVERIFY(renderId != 0);
    QVERIFY(closeId != 0);

    QTRY_COMPARE_WITH_TIMEOUT(renderedSpy.count(), 1, 5000);
    QCOMPARE(renderedSpy.takeFirst().at(0).toULongLong(), renderId);
    QTRY_COMPARE_WITH_TIMEOUT(closedSpy.count(), 1, 2000);
    QCOMPARE(closedSpy.takeFirst().at(0).toULongLong(), closeId);
    QCOMPARE(renderErrorSpy.count(), 0);
    QCOMPARE(errorSpy.count(), 0);
    QVERIFY(client.isReady());

    const quint64 afterCloseId = client.renderPage(0, 100, 100);
    QVERIFY(afterCloseId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(renderErrorSpy.count(), 1, 2000);
    QCOMPARE(renderErrorSpy.takeFirst().at(1).toString(),
             QStringLiteral("no_document_open"));

    QVERIFY(client.shutdown());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);
    QCOMPARE(errorSpy.count(), 0);
}

void WorkerClientTest::rendersTilesAndReportsTileErrors()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QSizeF pageSize(200.0, 100.0);
    const QByteArray content = QByteArrayLiteral(
        "1 0 0 rg 0 50 100 50 re f\n"
        "0 1 0 rg 100 50 100 50 re f\n"
        "0 0 1 rg 0 0 100 50 re f\n"
        "1 1 0 rg 100 0 100 50 re f\n");
    const QString path = directory.filePath(QStringLiteral("quadrants.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        path, offlinepdf::test::makePdfWithPageContents(QList<QSizeF>{pageSize},
                                                        QList<QByteArray>{content})));

    WorkerClient client;
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy openedSpy(&client, &WorkerClient::documentOpened);
    QSignalSpy closedSpy(&client, &WorkerClient::documentClosed);
    QSignalSpy tileSpy(&client, &WorkerClient::tileRendered);
    QSignalSpy tileErrorSpy(&client, &WorkerClient::tileError);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1, 3000);
    QVERIFY(client.openDocument(path) != 0);
    QTRY_COMPARE_WITH_TIMEOUT(openedSpy.count(), 1, 3000);
    openedSpy.takeFirst();

    const offlinepdf::protocol::RenderTileRequest request{0, 200, 100, 100, 0, 100, 50};
    const quint64 tileId = client.renderTile(request);
    QVERIFY(tileId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(tileSpy.count(), 1, 5000);
    {
        const QList<QVariant> args = tileSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), tileId);
        const auto tile = qvariant_cast<offlinepdf::protocol::RenderedTile>(args.at(1));
        QCOMPARE(tile.pageIndex, 0);
        QCOMPARE(tile.pageWidth, 200);
        QCOMPARE(tile.pageHeight, 100);
        QCOMPARE(tile.x, 100);
        QCOMPARE(tile.y, 0);
        QCOMPARE(tile.width, 100);
        QCOMPARE(tile.height, 50);
        const qsizetype offset = 25 * tile.stride + 50 * 4;
        QCOMPARE(static_cast<quint8>(tile.pixels.at(offset)), quint8(0));
        QCOMPARE(static_cast<quint8>(tile.pixels.at(offset + 1)), quint8(255));
        QCOMPARE(static_cast<quint8>(tile.pixels.at(offset + 2)), quint8(0));
    }

    const quint64 invalidId = client.renderTile(
        offlinepdf::protocol::RenderTileRequest{5, 200, 100, 0, 0, 100, 100});
    QVERIFY(invalidId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(tileErrorSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = tileErrorSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), invalidId);
        QCOMPARE(args.at(1).toString(), QStringLiteral("invalid_page"));
    }

    const quint64 resourceId = client.renderTile(
        offlinepdf::protocol::RenderTileRequest{0, 5000, 100, 0, 0,
                                                offlinepdf::protocol::kMaxRenderDimension + 1,
                                                100});
    QVERIFY(resourceId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(tileErrorSpy.count(), 1, 2000);
    QCOMPARE(tileErrorSpy.takeFirst().at(1).toString(), QStringLiteral("resource_limit"));
    QVERIFY(client.isReady());

    QVERIFY(client.closeDocument() != 0);
    QTRY_COMPARE_WITH_TIMEOUT(closedSpy.count(), 1, 2000);
    closedSpy.takeFirst();

    QVERIFY(client.shutdown());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);
    QCOMPARE(errorSpy.count(), 0);
}

void WorkerClientTest::timesOutUnresponsiveRenderAndStopsWorker()
{
    qputenv("OFFLINE_PDF_TEST_WORKER_MODE", "render_hang");
    WorkerClient client(fixturePath(), 300);

    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy openedSpy(&client, &WorkerClient::documentOpened);
    QSignalSpy tileSpy(&client, &WorkerClient::tileRendered);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1, 3000);
    QVERIFY(client.openDocument(QStringLiteral("/tmp/unused.pdf")) != 0);
    QTRY_COMPARE_WITH_TIMEOUT(openedSpy.count(), 1, 2000);
    openedSpy.takeFirst();

    const quint64 tileId = client.renderTile(
        offlinepdf::protocol::RenderTileRequest{0, 100, 100, 0, 0, 100, 100});
    QVERIFY(tileId != 0);
    QTRY_VERIFY_WITH_TIMEOUT(errorSpy.count() >= 1, 2000);
    QVERIFY(errorSpy.first().at(0).toString().contains(QStringLiteral("in time")));
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 2000);
    QCOMPARE(tileSpy.count(), 0);
    QVERIFY(!client.isRunning());
    QVERIFY(!client.isReady());

    QVERIFY(client.start());
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 2, 3000);
    QVERIFY(client.isReady());
    QVERIFY(client.shutdown());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 2, 3000);
}

void WorkerClientTest::closesWhileTileIsPending()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("pending tile.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        path, offlinepdf::test::makePdf(QSizeF(300.0, 300.0))));

    WorkerClient client;
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy openedSpy(&client, &WorkerClient::documentOpened);
    QSignalSpy closedSpy(&client, &WorkerClient::documentClosed);
    QSignalSpy tileSpy(&client, &WorkerClient::tileRendered);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1, 3000);
    QVERIFY(client.openDocument(path) != 0);
    QTRY_COMPARE_WITH_TIMEOUT(openedSpy.count(), 1, 3000);
    openedSpy.takeFirst();

    const quint64 tileId = client.renderTile(
        offlinepdf::protocol::RenderTileRequest{0, 300, 300, 0, 0, 256, 256});
    const quint64 closeId = client.closeDocument();
    QVERIFY(tileId != 0);
    QVERIFY(closeId != 0);

    QTRY_COMPARE_WITH_TIMEOUT(tileSpy.count(), 1, 5000);
    QCOMPARE(tileSpy.takeFirst().at(0).toULongLong(), tileId);
    QTRY_COMPARE_WITH_TIMEOUT(closedSpy.count(), 1, 2000);
    QCOMPARE(closedSpy.takeFirst().at(0).toULongLong(), closeId);
    QCOMPARE(errorSpy.count(), 0);
    QVERIFY(client.isReady());

    QVERIFY(client.shutdown());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);
    QCOMPARE(errorSpy.count(), 0);
}

void WorkerClientTest::createsListsAndSavesAnnotations()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QSizeF pageSize(220.0, 140.0);
    const QString sourcePath = directory.filePath(QStringLiteral("client annotations.pdf"));
    const QByteArray originalPdf =
        offlinepdf::test::makePdfWithPageContents(
            QList<QSizeF>{pageSize},
            QList<QByteArray>{offlinepdf::test::solidPageContent(pageSize, 255, 255, 255)});
    QVERIFY(offlinepdf::test::writePdfFixture(sourcePath, originalPdf));
    const QString savedPath = directory.filePath(QStringLiteral("client saved.pdf"));

    offlinepdf::protocol::Annotation highlight;
    highlight.pageIndex = 0;
    highlight.type = offlinepdf::protocol::AnnotationType::Highlight;
    highlight.rect = offlinepdf::protocol::AnnotationRect{10.0, 20.0, 80.0, 45.0};
    highlight.color = offlinepdf::protocol::AnnotationColor{255, 235, 59, 128};
    highlight.borderWidth = 1.0;

    offlinepdf::protocol::Annotation ink;
    ink.pageIndex = 0;
    ink.type = offlinepdf::protocol::AnnotationType::Ink;
    ink.rect = offlinepdf::protocol::AnnotationRect{20.0, 60.0, 100.0, 100.0};
    ink.color = offlinepdf::protocol::AnnotationColor{30, 64, 175, 255};
    ink.borderWidth = 2.0;
    ink.strokes = {{offlinepdf::protocol::AnnotationPoint{25.0, 65.0},
                    offlinepdf::protocol::AnnotationPoint{95.0, 95.0}}};

    offlinepdf::protocol::Annotation text;
    text.pageIndex = 0;
    text.type = offlinepdf::protocol::AnnotationType::Text;
    text.rect = offlinepdf::protocol::AnnotationRect{150.0, 90.0, 170.0, 110.0};
    text.color = offlinepdf::protocol::AnnotationColor{255, 220, 0, 255};
    text.borderWidth = 1.0;
    text.text = QStringLiteral("Client text note");

    WorkerClient client;
    QCOMPARE(client.createAnnotation(highlight), quint64(0));
    QCOMPARE(client.listAnnotations(), quint64(0));
    offlinepdf::protocol::SaveDocumentRequest saveRequest;
    saveRequest.destination = savedPath;
    QCOMPARE(client.saveDocument(saveRequest), quint64(0));

    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy openedSpy(&client, &WorkerClient::documentOpened);
    QSignalSpy closedSpy(&client, &WorkerClient::documentClosed);
    QSignalSpy createdSpy(&client, &WorkerClient::annotationCreated);
    QSignalSpy listedSpy(&client, &WorkerClient::annotationsListed);
    QSignalSpy savedSpy(&client, &WorkerClient::documentSaved);
    QSignalSpy annotationErrorSpy(&client, &WorkerClient::annotationError);
    QSignalSpy saveErrorSpy(&client, &WorkerClient::saveError);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1, 3000);
    const quint64 openId = client.openDocument(sourcePath);
    QVERIFY(openId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(openedSpy.count(), 1, 3000);
    openedSpy.takeFirst();

    const quint64 highlightId = client.createAnnotation(highlight);
    QVERIFY(highlightId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(createdSpy.count(), 1, 3000);
    {
        const QList<QVariant> args = createdSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), highlightId);
        const auto created =
            qvariant_cast<offlinepdf::protocol::Annotation>(args.at(1));
        QCOMPARE(created.type, offlinepdf::protocol::AnnotationType::Highlight);
        QVERIFY(qAbs(created.rect.right - 80.0) < 1.0e-3);
        QCOMPARE(created.color.alpha, quint8(128));
    }

    // Queue multiple new request types before responses are processed to make
    // sure each pending set is tracked and routed independently.
    const quint64 inkId = client.createAnnotation(ink);
    const quint64 textId = client.createAnnotation(text);
    const quint64 listId = client.listAnnotations();
    saveRequest.expectedDestination =
        offlinepdf::protocol::DestinationSnapshot{false, 0, 0};
    const quint64 saveId = client.saveDocument(saveRequest);
    QVERIFY(inkId != 0);
    QVERIFY(textId != 0);
    QVERIFY(listId != 0);
    QVERIFY(saveId != 0);
    QVERIFY(inkId != textId);
    QVERIFY(textId != listId);
    QVERIFY(listId != saveId);

    QTRY_COMPARE_WITH_TIMEOUT(createdSpy.count(), 2, 5000);
    QMap<quint64, offlinepdf::protocol::Annotation> createdById;
    for (int index = 0; index < 2; ++index) {
        const QList<QVariant> args = createdSpy.takeFirst();
        createdById.insert(args.at(0).toULongLong(),
                           qvariant_cast<offlinepdf::protocol::Annotation>(args.at(1)));
    }
    QVERIFY(createdById.contains(inkId));
    QVERIFY(createdById.contains(textId));
    const auto createdInk = createdById.value(inkId);
    QCOMPARE(createdInk.type, offlinepdf::protocol::AnnotationType::Ink);
    QCOMPARE(createdInk.strokes.size(), qsizetype(1));
    QCOMPARE(createdInk.strokes.at(0).size(), qsizetype(2));
    const auto createdText = createdById.value(textId);
    QCOMPARE(createdText.type, offlinepdf::protocol::AnnotationType::Text);
    QCOMPARE(createdText.text, QStringLiteral("Client text note"));

    QTRY_COMPARE_WITH_TIMEOUT(listedSpy.count(), 1, 3000);
    {
        const QList<QVariant> args = listedSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), listId);
        const auto annotations = qvariant_cast<QList<offlinepdf::protocol::Annotation>>(
            args.at(1));
        QCOMPARE(annotations.size(), 3);
        QCOMPARE(annotations.at(0).type, offlinepdf::protocol::AnnotationType::Highlight);
        QCOMPARE(annotations.at(1).type, offlinepdf::protocol::AnnotationType::Ink);
        QCOMPARE(annotations.at(2).type, offlinepdf::protocol::AnnotationType::Text);
        QCOMPARE(annotations.at(2).text, QStringLiteral("Client text note"));
    }

    QTRY_COMPARE_WITH_TIMEOUT(savedSpy.count(), 1, 3000);
    {
        const QList<QVariant> args = savedSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), saveId);
        QCOMPARE(args.at(1).toString(),
                 QDir::cleanPath(QFileInfo(savedPath).absoluteFilePath()));
    }
    QVERIFY(QFileInfo(savedPath).isFile());
    QVERIFY(QFileInfo(savedPath).size() > 0);
    QFile sourceFile(sourcePath);
    QVERIFY(sourceFile.open(QIODevice::ReadOnly));
    QCOMPARE(sourceFile.readAll(), originalPdf);
    QCOMPARE(annotationErrorSpy.count(), 0);
    QCOMPARE(saveErrorSpy.count(), 0);
    QCOMPARE(errorSpy.count(), 0);

    const quint64 closeId = client.closeDocument();
    QVERIFY(closeId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(closedSpy.count(), 1, 2000);
    closedSpy.takeFirst();
    QVERIFY(client.shutdown());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);
    QCOMPARE(errorSpy.count(), 0);
}

void WorkerClientTest::reportsAnnotationAndSaveErrors()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString sourcePath = directory.filePath(QStringLiteral("error source.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        sourcePath, offlinepdf::test::makePdf(QSizeF(120.0, 80.0))));
    const QString existingPath = directory.filePath(QStringLiteral("existing.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(existingPath, QByteArrayLiteral("existing")));

    offlinepdf::protocol::Annotation annotation;
    annotation.pageIndex = 0;
    annotation.type = offlinepdf::protocol::AnnotationType::Underline;
    annotation.rect = offlinepdf::protocol::AnnotationRect{10.0, 10.0, 60.0, 30.0};
    annotation.color = offlinepdf::protocol::AnnotationColor{220, 38, 38, 255};

    WorkerClient client;
    QSignalSpy readySpy(&client, &WorkerClient::ready);
    QSignalSpy openedSpy(&client, &WorkerClient::documentOpened);
    QSignalSpy closedSpy(&client, &WorkerClient::documentClosed);
    QSignalSpy createdSpy(&client, &WorkerClient::annotationCreated);
    QSignalSpy listedSpy(&client, &WorkerClient::annotationsListed);
    QSignalSpy savedSpy(&client, &WorkerClient::documentSaved);
    QSignalSpy annotationErrorSpy(&client, &WorkerClient::annotationError);
    QSignalSpy saveErrorSpy(&client, &WorkerClient::saveError);
    QSignalSpy errorSpy(&client, &WorkerClient::errorOccurred);
    QSignalSpy stoppedSpy(&client, &WorkerClient::stopped);

    QVERIFY(client.start());
    QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() >= 1, 3000);

    const quint64 noDocCreateId = client.createAnnotation(annotation);
    QVERIFY(noDocCreateId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(annotationErrorSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = annotationErrorSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), noDocCreateId);
        QCOMPARE(args.at(1).toString(), QStringLiteral("no_document_open"));
        QVERIFY(!args.at(2).toString().isEmpty());
    }

    const quint64 noDocListId = client.listAnnotations();
    QVERIFY(noDocListId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(annotationErrorSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = annotationErrorSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), noDocListId);
        QCOMPARE(args.at(1).toString(), QStringLiteral("no_document_open"));
    }

    offlinepdf::protocol::SaveDocumentRequest saveRequest;
    saveRequest.destination = directory.filePath(QStringLiteral("new.pdf"));
    const quint64 noDocSaveId = client.saveDocument(saveRequest);
    QVERIFY(noDocSaveId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(saveErrorSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = saveErrorSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), noDocSaveId);
        QCOMPARE(args.at(1).toString(), QStringLiteral("no_document_open"));
    }
    QVERIFY(client.isReady());

    const quint64 openedId = client.openDocument(sourcePath);
    QVERIFY(openedId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(openedSpy.count(), 1, 3000);
    openedSpy.takeFirst();

    offlinepdf::protocol::Annotation invalidPage = annotation;
    invalidPage.pageIndex = 4;
    const quint64 invalidPageId = client.createAnnotation(invalidPage);
    QVERIFY(invalidPageId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(annotationErrorSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = annotationErrorSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), invalidPageId);
        QCOMPARE(args.at(1).toString(), QStringLiteral("invalid_page"));
    }

    saveRequest.destination = sourcePath;
    saveRequest.overwrite = true;
    const quint64 sameSourceId = client.saveDocument(saveRequest);
    QVERIFY(sameSourceId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(saveErrorSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = saveErrorSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), sameSourceId);
        QCOMPARE(args.at(1).toString(), QStringLiteral("same_as_source"));
    }

    saveRequest.destination = existingPath;
    saveRequest.overwrite = false;
    const quint64 existsId = client.saveDocument(saveRequest);
    QVERIFY(existsId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(saveErrorSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = saveErrorSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), existsId);
        QCOMPARE(args.at(1).toString(), QStringLiteral("destination_exists"));
    }

    const quint64 emptyDestinationId =
        client.saveDocument(offlinepdf::protocol::SaveDocumentRequest{});
    QVERIFY(emptyDestinationId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(saveErrorSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = saveErrorSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), emptyDestinationId);
        QCOMPARE(args.at(1).toString(), QStringLiteral("invalid_payload"));
    }

    QVERIFY(client.isReady());
    QCOMPARE(createdSpy.count(), 0);
    QCOMPARE(savedSpy.count(), 0);

    const quint64 validCreateId = client.createAnnotation(annotation);
    QVERIFY(validCreateId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(createdSpy.count(), 1, 2000);
    QCOMPARE(createdSpy.takeFirst().at(0).toULongLong(), validCreateId);

    const quint64 listId = client.listAnnotations();
    QVERIFY(listId != 0);
    QTRY_COMPARE_WITH_TIMEOUT(listedSpy.count(), 1, 2000);
    {
        const QList<QVariant> args = listedSpy.takeFirst();
        QCOMPARE(args.at(0).toULongLong(), listId);
        const auto annotations = qvariant_cast<QList<offlinepdf::protocol::Annotation>>(
            args.at(1));
        QCOMPARE(annotations.size(), 1);
        QCOMPARE(annotations.first().type, offlinepdf::protocol::AnnotationType::Underline);
    }

    QVERIFY(client.closeDocument() != 0);
    QTRY_COMPARE_WITH_TIMEOUT(closedSpy.count(), 1, 2000);
    closedSpy.takeFirst();
    QVERIFY(client.shutdown());
    QTRY_VERIFY_WITH_TIMEOUT(stoppedSpy.count() >= 1, 3000);
    QCOMPARE(errorSpy.count(), 0);
}

QTEST_GUILESS_MAIN(WorkerClientTest)

#include "WorkerClientTest.moc"
