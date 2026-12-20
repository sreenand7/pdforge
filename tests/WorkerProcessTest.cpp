#include "pdf/Protocol.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QJsonObject>
#include <QProcess>
#include <QtEndian>
#include <QtTest>

using offlinepdf::protocol::Frame;
using offlinepdf::protocol::FrameReader;
using offlinepdf::protocol::MessageType;

namespace {

QString workerPath()
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("offline-pdf-worker"));
}

bool startWorker(QProcess &process)
{
    process.setProgram(workerPath());
    process.setProcessChannelMode(QProcess::SeparateChannels);
    process.start();
    return process.waitForStarted(3000);
}

bool sendFrame(QProcess &process, const Frame &frame)
{
    const std::optional<QByteArray> encoded = offlinepdf::protocol::encodeFrame(frame);
    if (!encoded.has_value() || process.write(*encoded) != encoded->size()) {
        return false;
    }
    return process.waitForBytesWritten(3000);
}

bool readFrame(QProcess &process, FrameReader &reader, Frame &frame, int timeoutMs = 3000)
{
    QDeadlineTimer deadline(timeoutMs);

    for (;;) {
        Frame decoded;
        QString error;
        const FrameReader::Result result = reader.read(decoded, &error);
        if (result == FrameReader::Result::FrameReady) {
            frame = decoded;
            return true;
        }
        if (result == FrameReader::Result::Invalid) {
            return false;
        }

        const QByteArray buffered = process.readAllStandardOutput();
        if (!buffered.isEmpty()) {
            if (!reader.append(buffered, &error)) {
                return false;
            }
            continue;
        }

        const qint64 remaining = deadline.remainingTime();
        if (remaining <= 0 || !process.waitForReadyRead(static_cast<int>(remaining))) {
            const QByteArray tail = process.readAllStandardOutput();
            if (!tail.isEmpty()) {
                if (!reader.append(tail, &error)) {
                    return false;
                }
                continue;
            }
            return false;
        }

        const QByteArray data = process.readAllStandardOutput();
        if (!reader.append(data, &error)) {
            return false;
        }
    }
}

Frame handshakeRequest(quint64 requestId)
{
    const QByteArray payload = offlinepdf::protocol::encodeJsonObject(QJsonObject{
        {QStringLiteral("protocolVersion"), static_cast<int>(offlinepdf::protocol::kVersion)},
        {QStringLiteral("clientVersion"), QStringLiteral("test")},
    });
    return Frame{offlinepdf::protocol::kVersion, MessageType::Handshake, requestId, payload};
}

QByteArray rawFrameHeader(quint16 version, MessageType type, quint64 requestId, quint32 payloadLength)
{
    QByteArray header(offlinepdf::protocol::kHeaderSize, '\0');
    header.replace(0, 4, "OPDF");
    qToBigEndian(version, header.data() + 4);
    qToBigEndian(static_cast<quint16>(type), header.data() + 6);
    qToBigEndian(requestId, header.data() + 8);
    qToBigEndian(payloadLength, header.data() + 16);
    return header;
}

} // namespace

class WorkerProcessTest final : public QObject
{
    Q_OBJECT

private slots:
    void handshakePingAndShutdown();
    void rejectsRequestBeforeHandshake();
    void rejectsUnsupportedProtocolVersion();
    void rejectsMalformedFrame();
    void rejectsOversizedFrame();
    void exitsWhenInputCloses();
};

void WorkerProcessTest::handshakePingAndShutdown()
{
    QProcess process;
    QVERIFY(startWorker(process));

    FrameReader reader;
    Frame response;

    QVERIFY(sendFrame(process, handshakeRequest(1)));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::HandshakeAck);
    QCOMPARE(response.requestId, quint64(1));

    QJsonObject handshake;
    QString error;
    QVERIFY(offlinepdf::protocol::decodeJsonObject(response.payload, handshake, &error));
    QCOMPARE(handshake.value(QStringLiteral("protocolVersion")).toInt(),
             static_cast<int>(offlinepdf::protocol::kVersion));
    QVERIFY(!handshake.value(QStringLiteral("workerVersion")).toString().isEmpty());

    QVERIFY(sendFrame(process, Frame{
        offlinepdf::protocol::kVersion, MessageType::Ping, 42, {}}));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::Pong);
    QCOMPARE(response.requestId, quint64(42));

    QVERIFY(sendFrame(process, Frame{
        offlinepdf::protocol::kVersion, MessageType::Shutdown, 43, {}}));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::ShutdownAck);
    QCOMPARE(response.requestId, quint64(43));

    QVERIFY(process.waitForFinished(3000));
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    QCOMPARE(process.exitCode(), 0);
}

void WorkerProcessTest::rejectsRequestBeforeHandshake()
{
    QProcess process;
    QVERIFY(startWorker(process));

    FrameReader reader;
    Frame response;
    QVERIFY(sendFrame(process, Frame{
        offlinepdf::protocol::kVersion, MessageType::Ping, 7, {}}));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::Error);
    QCOMPARE(response.requestId, quint64(7));

    QString code;
    QString message;
    QVERIFY(offlinepdf::protocol::parseErrorPayload(response.payload, code, message));
    QCOMPARE(code, QStringLiteral("handshake_required"));
    QCOMPARE(process.state(), QProcess::Running);

    process.kill();
    QVERIFY(process.waitForFinished(3000));
}

void WorkerProcessTest::rejectsUnsupportedProtocolVersion()
{
    QProcess process;
    QVERIFY(startWorker(process));

    Frame request = handshakeRequest(9);
    request.version = 99;

    FrameReader reader;
    Frame response;
    QVERIFY(sendFrame(process, request));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::Error);
    QCOMPARE(response.requestId, quint64(9));

    QString code;
    QString message;
    QVERIFY(offlinepdf::protocol::parseErrorPayload(response.payload, code, message));
    QCOMPARE(code, QStringLiteral("protocol_version"));

    QVERIFY(process.waitForFinished(3000));
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    QCOMPARE(process.exitCode(), 0);
}

void WorkerProcessTest::rejectsMalformedFrame()
{
    QProcess process;
    QVERIFY(startWorker(process));

    QCOMPARE(process.write("BAD!"), qint64(4));
    QVERIFY(process.waitForFinished(3000));
    QVERIFY(process.exitCode() != 0);
}

void WorkerProcessTest::rejectsOversizedFrame()
{
    QProcess process;
    QVERIFY(startWorker(process));

    const QByteArray header = rawFrameHeader(
        offlinepdf::protocol::kVersion,
        MessageType::Handshake,
        1,
        offlinepdf::protocol::kMaxFramePayload + 1);
    QCOMPARE(process.write(header), header.size());
    QVERIFY(process.waitForFinished(3000));
    QVERIFY(process.exitCode() != 0);
}

void WorkerProcessTest::exitsWhenInputCloses()
{
    QProcess process;
    QVERIFY(startWorker(process));

    process.closeWriteChannel();
    QVERIFY(process.waitForFinished(3000));
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    QCOMPARE(process.exitCode(), 0);
}

QTEST_GUILESS_MAIN(WorkerProcessTest)

#include "WorkerProcessTest.moc"
