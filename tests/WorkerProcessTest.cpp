#include "PdfFixtures.h"
#include "pdf/Protocol.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QJsonObject>
#include <QProcess>
#include <QSizeF>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <array>

using offlinepdf::protocol::Frame;
using offlinepdf::protocol::FrameReader;
using offlinepdf::protocol::MessageType;

namespace {

QString workerPath()
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("pdforge-worker"));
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

bool performHandshake(QProcess &process, FrameReader &reader)
{
    Frame response;
    return sendFrame(process, handshakeRequest(1))
        && readFrame(process, reader, response)
        && response.type == MessageType::HandshakeAck
        && response.requestId == quint64(1);
}

bool expectError(QProcess &process, FrameReader &reader, quint64 requestId,
                 const Frame &request, const QString &expectedCode)
{
    Frame response;
    if (!sendFrame(process, request) || !readFrame(process, reader, response)) {
        return false;
    }
    if (response.type != MessageType::Error || response.requestId != requestId) {
        return false;
    }

    QString code;
    QString message;
    return offlinepdf::protocol::parseErrorPayload(response.payload, code, message)
        && code == expectedCode && !message.isEmpty();
}

Frame openDocumentRequest(quint64 requestId, const QString &path)
{
    return Frame{offlinepdf::protocol::kVersion, MessageType::OpenDocument, requestId,
                 offlinepdf::protocol::openDocumentPayload(path)};
}

Frame renderPageRequest(quint64 requestId, int pageIndex, int maxWidth, int maxHeight)
{
    return Frame{
        offlinepdf::protocol::kVersion,
        MessageType::RenderPage,
        requestId,
        offlinepdf::protocol::renderPagePayload(
            offlinepdf::protocol::RenderPageRequest{pageIndex, maxWidth, maxHeight}),
    };
}

Frame renderTileRequest(quint64 requestId,
                        const offlinepdf::protocol::RenderTileRequest &request)
{
    return Frame{
        offlinepdf::protocol::kVersion,
        MessageType::RenderTile,
        requestId,
        offlinepdf::protocol::renderTilePayload(request),
    };
}

void verifyPixel(const offlinepdf::protocol::RenderedImage &image, int x, int y,
                 int red, int green, int blue)
{
    const qsizetype offset = static_cast<qsizetype>(y) * image.stride + x * 4;
    QCOMPARE(static_cast<quint8>(image.pixels.at(offset)), static_cast<quint8>(blue));
    QCOMPARE(static_cast<quint8>(image.pixels.at(offset + 1)), static_cast<quint8>(green));
    QCOMPARE(static_cast<quint8>(image.pixels.at(offset + 2)), static_cast<quint8>(red));
    QCOMPARE(static_cast<quint8>(image.pixels.at(offset + 3)), static_cast<quint8>(0xFF));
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
    void opensReportsMetadataClosesAndReopensDocument();
    void rejectsSecondOpenUntilCurrentDocumentCloses();
    void reportsDistinctDocumentOpenErrors();
    void rejectsInvalidOpenDocumentPayload();
    void rendersPagesAndValidatesPixelData();
    void rendersTilesAndValidatesPixelData();
    void rejectsInvalidRenderRequestsAndResourceLimits();
    void rejectsInvalidTileRequestsAndResourceLimits();
    void closesWhileRenderingPending();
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

void WorkerProcessTest::opensReportsMetadataClosesAndReopensDocument()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QString firstPath = directory.filePath(QStringLiteral("two page document.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        firstPath,
        offlinepdf::test::makePdfWithPages(
            QList<QSizeF>{QSizeF(200.0, 100.0), QSizeF(300.0, 150.0)})));

    const QString secondPath = directory.filePath(QStringLiteral("second.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        secondPath,
        offlinepdf::test::makePdfWithPages(QList<QSizeF>{QSizeF(612.0, 792.0)})));

    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));

    Frame response;
    QVERIFY(sendFrame(process, openDocumentRequest(10, firstPath)));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::DocumentMetadata);
    QCOMPARE(response.requestId, quint64(10));

    offlinepdf::protocol::DocumentMetadata metadata;
    QString error;
    QVERIFY(offlinepdf::protocol::parseDocumentMetadataPayload(
        response.payload, metadata, &error));
    QCOMPARE(metadata.pageCount, 2);
    QCOMPARE(metadata.pages.size(), 2);
    QVERIFY(qAbs(metadata.pages.at(0).width - 200.0) < 0.01);
    QVERIFY(qAbs(metadata.pages.at(0).height - 100.0) < 0.01);
    QVERIFY(qAbs(metadata.pages.at(1).width - 300.0) < 0.01);
    QVERIFY(qAbs(metadata.pages.at(1).height - 150.0) < 0.01);

    QVERIFY(sendFrame(process, Frame{
        offlinepdf::protocol::kVersion, MessageType::CloseDocument, 11, {}}));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::DocumentClosed);
    QCOMPARE(response.requestId, quint64(11));
    QCOMPARE(process.state(), QProcess::Running);

    QVERIFY(sendFrame(process, openDocumentRequest(12, secondPath)));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::DocumentMetadata);
    QCOMPARE(response.requestId, quint64(12));

    offlinepdf::protocol::DocumentMetadata reopenedMetadata;
    QVERIFY(offlinepdf::protocol::parseDocumentMetadataPayload(
        response.payload, reopenedMetadata, &error));
    QCOMPARE(reopenedMetadata.pageCount, 1);
    QCOMPARE(reopenedMetadata.pages.size(), 1);
    QVERIFY(qAbs(reopenedMetadata.pages.at(0).width - 612.0) < 0.01);
    QVERIFY(qAbs(reopenedMetadata.pages.at(0).height - 792.0) < 0.01);

    QVERIFY(sendFrame(process, Frame{
        offlinepdf::protocol::kVersion, MessageType::Shutdown, 13, {}}));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::ShutdownAck);
    QCOMPARE(response.requestId, quint64(13));
    QVERIFY(process.waitForFinished(3000));
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    QCOMPARE(process.exitCode(), 0);
}

void WorkerProcessTest::rejectsSecondOpenUntilCurrentDocumentCloses()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("document.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        path, offlinepdf::test::makePdfWithPages(QList<QSizeF>{QSizeF(100.0, 100.0)})));

    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));

    Frame response;
    QVERIFY(sendFrame(process, openDocumentRequest(20, path)));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::DocumentMetadata);

    QVERIFY(expectError(
        process, reader, 21, openDocumentRequest(21, path),
        QStringLiteral("document_already_open")));
    QCOMPARE(process.state(), QProcess::Running);

    QVERIFY(sendFrame(process, Frame{
        offlinepdf::protocol::kVersion, MessageType::CloseDocument, 22, {}}));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::DocumentClosed);
    QCOMPARE(response.requestId, quint64(22));

    QVERIFY(expectError(
        process, reader, 23,
        Frame{offlinepdf::protocol::kVersion, MessageType::CloseDocument, 23, {}},
        QStringLiteral("no_document_open")));
    QCOMPARE(process.state(), QProcess::Running);

    process.kill();
    QVERIFY(process.waitForFinished(3000));
}

void WorkerProcessTest::reportsDistinctDocumentOpenErrors()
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

    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));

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

    quint64 requestId = 30;
    for (const ErrorCase &errorCase : cases) {
        QVERIFY2(expectError(process, reader, requestId,
                             openDocumentRequest(requestId, errorCase.path), errorCase.code),
                 qPrintable(errorCase.code));
        QCOMPARE(process.state(), QProcess::Running);
        ++requestId;
    }

    Frame response;
    QVERIFY(sendFrame(process, openDocumentRequest(requestId, validPath)));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::DocumentMetadata);
    QCOMPARE(response.requestId, requestId);

    offlinepdf::protocol::DocumentMetadata metadata;
    QString error;
    QVERIFY(offlinepdf::protocol::parseDocumentMetadataPayload(
        response.payload, metadata, &error));
    QCOMPARE(metadata.pageCount, 1);

    process.kill();
    QVERIFY(process.waitForFinished(3000));
}

void WorkerProcessTest::rejectsInvalidOpenDocumentPayload()
{
    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));

    QVERIFY(expectError(
        process, reader, 40,
        Frame{offlinepdf::protocol::kVersion, MessageType::OpenDocument, 40, "{}"},
        QStringLiteral("invalid_payload")));
    QVERIFY(expectError(
        process, reader, 41,
        Frame{offlinepdf::protocol::kVersion, MessageType::OpenDocument, 41,
              offlinepdf::protocol::openDocumentPayload(QString())},
        QStringLiteral("invalid_payload")));
    QCOMPARE(process.state(), QProcess::Running);

    process.kill();
    QVERIFY(process.waitForFinished(3000));
}

void WorkerProcessTest::rendersPagesAndValidatesPixelData()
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

    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));

    Frame response;
    QVERIFY(sendFrame(process, openDocumentRequest(50, path)));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::DocumentMetadata);

    QVERIFY(sendFrame(process, renderPageRequest(51, 0, 200, 100)));
    QVERIFY(readFrame(process, reader, response, 5000));
    QCOMPARE(response.type, MessageType::RenderedPage);
    QCOMPARE(response.requestId, quint64(51));

    offlinepdf::protocol::RenderedImage firstImage;
    QString error;
    QVERIFY(offlinepdf::protocol::parseRenderedPagePayload(
        response.payload, firstImage, &error));
    QCOMPARE(firstImage.pageIndex, 0);
    QCOMPARE(firstImage.width, 200);
    QCOMPARE(firstImage.height, 100);
    QCOMPARE(firstImage.stride, 200 * 4);
    QCOMPARE(firstImage.format, offlinepdf::protocol::PixelFormat::Bgra8888);
    QCOMPARE(firstImage.pixels.size(), 200 * 100 * 4);
    verifyPixel(firstImage, 100, 50, 255, 0, 0);

    QVERIFY(sendFrame(process, renderPageRequest(52, 0, 100, 100)));
    QVERIFY(readFrame(process, reader, response, 5000));
    QCOMPARE(response.type, MessageType::RenderedPage);

    offlinepdf::protocol::RenderedImage scaledFirstImage;
    QVERIFY(offlinepdf::protocol::parseRenderedPagePayload(
        response.payload, scaledFirstImage, &error));
    QCOMPARE(scaledFirstImage.width, 100);
    QCOMPARE(scaledFirstImage.height, 50);
    verifyPixel(scaledFirstImage, 50, 25, 255, 0, 0);

    QVERIFY(sendFrame(process, renderPageRequest(53, 1, 100, 300)));
    QVERIFY(readFrame(process, reader, response, 5000));
    QCOMPARE(response.type, MessageType::RenderedPage);

    offlinepdf::protocol::RenderedImage secondImage;
    QVERIFY(offlinepdf::protocol::parseRenderedPagePayload(
        response.payload, secondImage, &error));
    QCOMPARE(secondImage.pageIndex, 1);
    QCOMPARE(secondImage.width, 100);
    QCOMPARE(secondImage.height, 300);
    verifyPixel(secondImage, 50, 150, 0, 0, 255);

    QVERIFY(sendFrame(process, Frame{
        offlinepdf::protocol::kVersion, MessageType::Shutdown, 54, {}}));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::ShutdownAck);
    QVERIFY(process.waitForFinished(3000));
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    QCOMPARE(process.exitCode(), 0);
}

void WorkerProcessTest::rendersTilesAndValidatesPixelData()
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

    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));

    Frame response;
    QVERIFY(sendFrame(process, openDocumentRequest(90, path)));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::DocumentMetadata);

    QVERIFY(sendFrame(process, renderTileRequest(
                                  91, offlinepdf::protocol::RenderTileRequest{0, 200, 100, 100, 0, 100, 50})));
    QVERIFY(readFrame(process, reader, response, 5000));
    QCOMPARE(response.type, MessageType::RenderedTile);
    QCOMPARE(response.requestId, quint64(91));

    offlinepdf::protocol::RenderedTile tile;
    QString error;
    QVERIFY(offlinepdf::protocol::parseRenderedTilePayload(response.payload, tile, &error));
    QCOMPARE(tile.pageIndex, 0);
    QCOMPARE(tile.pageWidth, 200);
    QCOMPARE(tile.pageHeight, 100);
    QCOMPARE(tile.x, 100);
    QCOMPARE(tile.y, 0);
    QCOMPARE(tile.width, 100);
    QCOMPARE(tile.height, 50);
    QCOMPARE(tile.stride, 100 * 4);
    QCOMPARE(tile.pixels.size(), 100 * 50 * 4);
    const auto readTilePixel = [&tile](int x, int y) {
        const qsizetype offset = static_cast<qsizetype>(y) * tile.stride + x * 4;
        return std::array<int, 3>{
            static_cast<quint8>(tile.pixels.at(offset + 2)),
            static_cast<quint8>(tile.pixels.at(offset + 1)),
            static_cast<quint8>(tile.pixels.at(offset)),
        };
    };
    QCOMPARE(readTilePixel(50, 25)[0], 0);
    QCOMPARE(readTilePixel(50, 25)[1], 255);
    QCOMPARE(readTilePixel(50, 25)[2], 0);

    QVERIFY(sendFrame(process, renderTileRequest(
                                  92, offlinepdf::protocol::RenderTileRequest{0, 200, 100, 50, 0, 100, 100})));
    QVERIFY(readFrame(process, reader, response, 5000));
    QCOMPARE(response.type, MessageType::RenderedTile);
    QVERIFY(offlinepdf::protocol::parseRenderedTilePayload(response.payload, tile, &error));
    QCOMPARE(tile.width, 100);
    QCOMPARE(tile.height, 100);
    const auto readPixelAgain = [&tile](int x, int y) {
        const qsizetype offset = static_cast<qsizetype>(y) * tile.stride + x * 4;
        return std::array<int, 3>{
            static_cast<quint8>(tile.pixels.at(offset + 2)),
            static_cast<quint8>(tile.pixels.at(offset + 1)),
            static_cast<quint8>(tile.pixels.at(offset)),
        };
    };
    QCOMPARE(readPixelAgain(25, 25)[0], 255);
    QCOMPARE(readPixelAgain(25, 25)[1], 0);
    QCOMPARE(readPixelAgain(25, 25)[2], 0);
    QCOMPARE(readPixelAgain(75, 25)[0], 0);
    QCOMPARE(readPixelAgain(75, 25)[1], 255);
    QCOMPARE(readPixelAgain(75, 25)[2], 0);
    QCOMPARE(readPixelAgain(25, 75)[0], 0);
    QCOMPARE(readPixelAgain(25, 75)[1], 0);
    QCOMPARE(readPixelAgain(25, 75)[2], 255);
    QCOMPARE(readPixelAgain(75, 75)[0], 255);
    QCOMPARE(readPixelAgain(75, 75)[1], 255);
    QCOMPARE(readPixelAgain(75, 75)[2], 0);

    QVERIFY(sendFrame(process, Frame{
        offlinepdf::protocol::kVersion, MessageType::Shutdown, 93, {}}));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::ShutdownAck);
    QVERIFY(process.waitForFinished(3000));
}

void WorkerProcessTest::rejectsInvalidRenderRequestsAndResourceLimits()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QString path = directory.filePath(QStringLiteral("square.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        path, offlinepdf::test::makePdf(QSizeF(100.0, 100.0))));

    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));

    QVERIFY(expectError(process, reader, 60, renderPageRequest(60, 0, 100, 100),
                        QStringLiteral("no_document_open")));

    Frame response;
    QVERIFY(sendFrame(process, openDocumentRequest(61, path)));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::DocumentMetadata);

    QVERIFY(expectError(process, reader, 62, renderPageRequest(62, -1, 100, 100),
                        QStringLiteral("invalid_page")));
    QVERIFY(expectError(process, reader, 63, renderPageRequest(63, 1, 100, 100),
                        QStringLiteral("invalid_page")));
    QVERIFY(expectError(
        process, reader, 64,
        Frame{offlinepdf::protocol::kVersion, MessageType::RenderPage, 64, "{}"},
        QStringLiteral("invalid_payload")));
    QVERIFY(expectError(process, reader, 65, renderPageRequest(65, 0, 0, 100),
                        QStringLiteral("invalid_payload")));
    QVERIFY(expectError(process, reader, 66, renderPageRequest(66, 0, 100, -1),
                        QStringLiteral("invalid_payload")));
    QVERIFY(expectError(
        process, reader, 67,
        renderPageRequest(67, 0, offlinepdf::protocol::kMaxRenderDimension + 1, 100),
        QStringLiteral("resource_limit")));
    QVERIFY(expectError(
        process, reader, 68,
        renderPageRequest(68, 0, 100, offlinepdf::protocol::kMaxRenderDimension + 1),
        QStringLiteral("resource_limit")));
    QVERIFY(expectError(
        process, reader, 69,
        renderPageRequest(69, 0, offlinepdf::protocol::kMaxRenderDimension,
                          offlinepdf::protocol::kMaxRenderDimension),
        QStringLiteral("resource_limit")));
    QCOMPARE(process.state(), QProcess::Running);

    QVERIFY(sendFrame(process, renderPageRequest(70, 0, 100, 100)));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::RenderedPage);
    QCOMPARE(response.requestId, quint64(70));

    offlinepdf::protocol::RenderedImage image;
    QString error;
    QVERIFY(offlinepdf::protocol::parseRenderedPagePayload(response.payload, image, &error));
    QCOMPARE(image.width, 100);
    QCOMPARE(image.height, 100);

    process.kill();
    QVERIFY(process.waitForFinished(3000));
}

void WorkerProcessTest::rejectsInvalidTileRequestsAndResourceLimits()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QString path = directory.filePath(QStringLiteral("square.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        path, offlinepdf::test::makePdf(QSizeF(100.0, 100.0))));

    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));

    const auto tile = [](int pageIndex, int pageWidth, int pageHeight, int x, int y, int width,
                         int height) {
        return offlinepdf::protocol::RenderTileRequest{pageIndex, pageWidth, pageHeight, x, y,
                                                       width, height};
    };

    QVERIFY(expectError(process, reader, 100, renderTileRequest(100, tile(0, 100, 100, 0, 0, 10, 10)),
                        QStringLiteral("no_document_open")));

    Frame response;
    QVERIFY(sendFrame(process, openDocumentRequest(101, path)));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::DocumentMetadata);

    QVERIFY(expectError(process, reader, 102,
                        renderTileRequest(102, tile(-1, 100, 100, 0, 0, 10, 10)),
                        QStringLiteral("invalid_page")));
    QVERIFY(expectError(process, reader, 103,
                        renderTileRequest(103, tile(1, 100, 100, 0, 0, 10, 10)),
                        QStringLiteral("invalid_page")));
    QVERIFY(expectError(
        process, reader, 104,
        Frame{offlinepdf::protocol::kVersion, MessageType::RenderTile, 104, "{}"},
        QStringLiteral("invalid_payload")));
    QVERIFY(expectError(process, reader, 105,
                        renderTileRequest(105, tile(0, 100, 100, 0, 0, 0, 10)),
                        QStringLiteral("invalid_payload")));
    QVERIFY(expectError(process, reader, 106,
                        renderTileRequest(106, tile(0, 100, 100, 95, 0, 10, 10)),
                        QStringLiteral("invalid_payload")));
    QVERIFY(expectError(
        process, reader, 107,
        renderTileRequest(107, tile(0, offlinepdf::protocol::kMaxTileCanvasDimension + 1, 100,
                                    0, 0, 10, 10)),
        QStringLiteral("resource_limit")));
    QVERIFY(expectError(
        process, reader, 108,
        renderTileRequest(108, tile(0, 16384, 16384, 0, 0, 10, 10)),
        QStringLiteral("resource_limit")));
    QVERIFY(expectError(
        process, reader, 109,
        renderTileRequest(109, tile(0, 5000, 10, 0, 0,
                                    offlinepdf::protocol::kMaxRenderDimension + 1, 1)),
        QStringLiteral("resource_limit")));
    QVERIFY(expectError(
        process, reader, 110,
        renderTileRequest(110, tile(0, 4096, 4096, 0, 0, 4096, 4096)),
        QStringLiteral("resource_limit")));
    QCOMPARE(process.state(), QProcess::Running);

    QVERIFY(sendFrame(process, renderTileRequest(111, tile(0, 100, 100, 50, 50, 50, 50))));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::RenderedTile);
    QCOMPARE(response.requestId, quint64(111));

    offlinepdf::protocol::RenderedTile rendered;
    QString error;
    QVERIFY(offlinepdf::protocol::parseRenderedTilePayload(response.payload, rendered, &error));
    QCOMPARE(rendered.width, 50);
    QCOMPARE(rendered.height, 50);
    QCOMPARE(rendered.x, 50);
    QCOMPARE(rendered.y, 50);

    process.kill();
    QVERIFY(process.waitForFinished(3000));
}

void WorkerProcessTest::closesWhileRenderingPending()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());

    const QString path = directory.filePath(QStringLiteral("render then close.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        path, offlinepdf::test::makePdf(QSizeF(300.0, 300.0))));

    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));

    Frame response;
    QVERIFY(sendFrame(process, openDocumentRequest(80, path)));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::DocumentMetadata);

    const std::optional<QByteArray> renderFrame =
        offlinepdf::protocol::encodeFrame(renderPageRequest(81, 0, 256, 256));
    const std::optional<QByteArray> closeFrame = offlinepdf::protocol::encodeFrame(
        Frame{offlinepdf::protocol::kVersion, MessageType::CloseDocument, 82, {}});
    QVERIFY(renderFrame.has_value());
    QVERIFY(closeFrame.has_value());
    const QByteArray combined = *renderFrame + *closeFrame;
    QCOMPARE(process.write(combined), combined.size());
    QVERIFY(process.waitForBytesWritten(3000));

    QVERIFY(readFrame(process, reader, response, 5000));
    QCOMPARE(response.type, MessageType::RenderedPage);
    QCOMPARE(response.requestId, quint64(81));
    offlinepdf::protocol::RenderedImage image;
    QString error;
    QVERIFY(offlinepdf::protocol::parseRenderedPagePayload(response.payload, image, &error));
    QCOMPARE(image.width, 256);
    QCOMPARE(image.height, 256);

    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::DocumentClosed);
    QCOMPARE(response.requestId, quint64(82));
    QCOMPARE(process.state(), QProcess::Running);

    QVERIFY(expectError(process, reader, 83, renderPageRequest(83, 0, 100, 100),
                        QStringLiteral("no_document_open")));

    QVERIFY(sendFrame(process, Frame{
        offlinepdf::protocol::kVersion, MessageType::Shutdown, 84, {}}));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::ShutdownAck);
    QVERIFY(process.waitForFinished(3000));
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    QCOMPARE(process.exitCode(), 0);
}

QTEST_GUILESS_MAIN(WorkerProcessTest)

#include "WorkerProcessTest.moc"
