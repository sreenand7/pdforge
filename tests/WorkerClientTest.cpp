#include "pdf/WorkerClient.h"

#include <QCoreApplication>
#include <QDir>
#include <QSignalSpy>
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

QTEST_GUILESS_MAIN(WorkerClientTest)

#include "WorkerClientTest.moc"
