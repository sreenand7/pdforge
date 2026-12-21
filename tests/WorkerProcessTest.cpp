#include "PdfFixtures.h"
#include "pdf/Protocol.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QProcess>
#include <QSizeF>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <array>
#include <cmath>
#include <sys/stat.h>
#include <unistd.h>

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

Frame createAnnotationRequest(quint64 requestId,
                              const offlinepdf::protocol::Annotation &annotation)
{
    return Frame{
        offlinepdf::protocol::kVersion,
        MessageType::CreateAnnotation,
        requestId,
        offlinepdf::protocol::createAnnotationPayload(annotation),
    };
}

Frame listAnnotationsRequest(quint64 requestId)
{
    return Frame{
        offlinepdf::protocol::kVersion,
        MessageType::ListAnnotations,
        requestId,
        {},
    };
}

Frame saveDocumentRequest(quint64 requestId,
                          const offlinepdf::protocol::SaveDocumentRequest &request)
{
    return Frame{
        offlinepdf::protocol::kVersion,
        MessageType::SaveDocument,
        requestId,
        offlinepdf::protocol::saveDocumentPayload(request),
    };
}

bool expectFrame(QProcess &process, FrameReader &reader, const Frame &request,
                 MessageType expectedType, Frame &response)
{
    return sendFrame(process, request)
        && readFrame(process, reader, response)
        && response.type == expectedType
        && response.requestId == request.requestId;
}

bool requestAnnotationList(QProcess &process, FrameReader &reader, quint64 requestId,
                           QList<offlinepdf::protocol::Annotation> &annotations)
{
    Frame response;
    if (!expectFrame(process, reader, listAnnotationsRequest(requestId),
                     MessageType::AnnotationList, response)) {
        return false;
    }
    QString error;
    return offlinepdf::protocol::parseAnnotationListPayload(response.payload, annotations,
                                                            &error);
}

bool requestSave(QProcess &process, FrameReader &reader, quint64 requestId,
                 const offlinepdf::protocol::SaveDocumentRequest &request, QString &path)
{
    Frame response;
    if (!expectFrame(process, reader, saveDocumentRequest(requestId, request),
                     MessageType::DocumentSaved, response)) {
        return false;
    }
    QString error;
    return offlinepdf::protocol::parseDocumentSavedPayload(response.payload, path, &error);
}

bool requestRenderedPage(QProcess &process, FrameReader &reader, quint64 requestId,
                         int pageIndex, int width, int height,
                         offlinepdf::protocol::RenderedImage &image)
{
    Frame response;
    if (!expectFrame(process, reader, renderPageRequest(requestId, pageIndex, width, height),
                     MessageType::RenderedPage, response)) {
        return false;
    }
    QString error;
    return offlinepdf::protocol::parseRenderedPagePayload(std::move(response.payload), image,
                                                          &error);
}

QByteArray readFileBytes(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

QStringList saveTempFiles(const QString &directory)
{
    return QDir(directory).entryList(
        QStringList{QStringLiteral(".pdforge-save-*")},
        QDir::Files | QDir::Hidden | QDir::System);
}

offlinepdf::protocol::AnnotationRect annotationRect(double left, double bottom, double right,
                                                    double top)
{
    return offlinepdf::protocol::AnnotationRect{left, bottom, right, top};
}

offlinepdf::protocol::AnnotationColor annotationColor(quint8 red, quint8 green, quint8 blue,
                                                      quint8 alpha)
{
    return offlinepdf::protocol::AnnotationColor{red, green, blue, alpha};
}

#define VERIFY_NEAR(actual, expected, tolerance) \
    QVERIFY2(std::abs((actual) - (expected)) <= (tolerance), \
             qPrintable(QStringLiteral("%1 vs %2").arg(actual).arg(expected)))

void verifyAnnotationsMatch(const offlinepdf::protocol::Annotation &actual,
                            const offlinepdf::protocol::Annotation &expected)
{
    QCOMPARE(actual.pageIndex, expected.pageIndex);
    QCOMPARE(actual.type, expected.type);
    VERIFY_NEAR(actual.rect.left, expected.rect.left, 1.0e-3);
    VERIFY_NEAR(actual.rect.bottom, expected.rect.bottom, 1.0e-3);
    VERIFY_NEAR(actual.rect.right, expected.rect.right, 1.0e-3);
    VERIFY_NEAR(actual.rect.top, expected.rect.top, 1.0e-3);
    QCOMPARE(actual.color.red, expected.color.red);
    QCOMPARE(actual.color.green, expected.color.green);
    QCOMPARE(actual.color.blue, expected.color.blue);
    QCOMPARE(actual.color.alpha, expected.color.alpha);
    VERIFY_NEAR(actual.borderWidth, expected.borderWidth, 1.0e-4);
    QCOMPARE(actual.text, expected.text);
    QCOMPARE(actual.strokes.size(), expected.strokes.size());
    for (qsizetype strokeIndex = 0; strokeIndex < expected.strokes.size(); ++strokeIndex) {
        const auto &actualStroke = actual.strokes.at(strokeIndex);
        const auto &expectedStroke = expected.strokes.at(strokeIndex);
        QCOMPARE(actualStroke.size(), expectedStroke.size());
        for (qsizetype pointIndex = 0; pointIndex < expectedStroke.size(); ++pointIndex) {
            VERIFY_NEAR(actualStroke.at(pointIndex).x, expectedStroke.at(pointIndex).x, 1.0e-3);
            VERIFY_NEAR(actualStroke.at(pointIndex).y, expectedStroke.at(pointIndex).y, 1.0e-3);
        }
    }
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
    void createsListsAndPersistsAnnotationsAcrossSaveAndReopen();
    void listsExternalAnnotationsAndPreservesUnsupportedOnSave();
    void rejectsInvalidAnnotationAndSaveRequests();
    void saveFailuresPreserveSourceDocumentAndCleanUp();
    void enforcesAnnotationLimits();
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

void WorkerProcessTest::createsListsAndPersistsAnnotationsAcrossSaveAndReopen()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QSizeF page0Size(200.0, 100.0);
    const QSizeF page1Size(300.0, 200.0);
    const QString sourcePath = directory.filePath(QStringLiteral("source annotations.pdf"));
    const QByteArray originalPdf = offlinepdf::test::makePdfWithPageContents(
        QList<QSizeF>{page0Size, page1Size},
        QList<QByteArray>{offlinepdf::test::solidPageContent(page0Size, 255, 255, 255),
                          offlinepdf::test::solidPageContent(page1Size, 255, 255, 255)});
    QVERIFY(offlinepdf::test::writePdfFixture(sourcePath, originalPdf));

    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));
    Frame response;

    QVERIFY(expectFrame(process, reader, openDocumentRequest(200, sourcePath),
                        MessageType::DocumentMetadata, response));
    QList<offlinepdf::protocol::Annotation> listed;
    QVERIFY(requestAnnotationList(process, reader, 201, listed));
    QVERIFY(listed.isEmpty());

    QList<offlinepdf::protocol::Annotation> expected;

    offlinepdf::protocol::Annotation highlight;
    highlight.pageIndex = 0;
    highlight.type = offlinepdf::protocol::AnnotationType::Highlight;
    highlight.rect = annotationRect(10.0, 20.0, 90.0, 50.0);
    highlight.color = annotationColor(255, 235, 59, 128);
    highlight.borderWidth = 1.0;
    expected.append(highlight);

    offlinepdf::protocol::Annotation underline;
    underline.pageIndex = 0;
    underline.type = offlinepdf::protocol::AnnotationType::Underline;
    underline.rect = annotationRect(10.0, 60.0, 120.0, 80.0);
    underline.color = annotationColor(220, 38, 38, 255);
    underline.borderWidth = 1.0;
    expected.append(underline);

    offlinepdf::protocol::Annotation ink;
    ink.pageIndex = 1;
    ink.type = offlinepdf::protocol::AnnotationType::Ink;
    ink.rect = annotationRect(29.0, 29.0, 131.0, 91.0);
    ink.color = annotationColor(30, 64, 175, 255);
    ink.borderWidth = 2.0;
    ink.strokes = {
        {offlinepdf::protocol::AnnotationPoint{30.0, 40.0},
         offlinepdf::protocol::AnnotationPoint{80.0, 70.0},
         offlinepdf::protocol::AnnotationPoint{130.0, 30.0}},
        {offlinepdf::protocol::AnnotationPoint{40.0, 50.0},
         offlinepdf::protocol::AnnotationPoint{60.0, 90.0}},
    };
    expected.append(ink);

    offlinepdf::protocol::Annotation text;
    text.pageIndex = 1;
    text.type = offlinepdf::protocol::AnnotationType::Text;
    text.rect = annotationRect(150.0, 120.0, 170.0, 140.0);
    text.color = annotationColor(255, 220, 0, 255);
    text.borderWidth = 1.0;
    text.text = QStringLiteral("Review\nthis section \u2713");
    expected.append(text);

    quint64 requestId = 202;
    for (const offlinepdf::protocol::Annotation &annotation : expected) {
        QVERIFY(expectFrame(process, reader, createAnnotationRequest(requestId, annotation),
                            MessageType::AnnotationCreated, response));
        offlinepdf::protocol::Annotation created;
        QString error;
        QVERIFY(offlinepdf::protocol::parseAnnotationPayload(response.payload, created, &error));
        verifyAnnotationsMatch(created, annotation);
        ++requestId;
    }

    QVERIFY(requestAnnotationList(process, reader, requestId++, listed));
    QCOMPARE(listed.size(), expected.size());
    for (qsizetype index = 0; index < expected.size(); ++index) {
        verifyAnnotationsMatch(listed.at(index), expected.at(index));
    }

    offlinepdf::protocol::RenderedImage rendered;
    QVERIFY(requestRenderedPage(process, reader, requestId++, 0, 200, 100, rendered));
    const auto pixel = [&rendered](int x, int y) {
        const qsizetype offset = static_cast<qsizetype>(y) * rendered.stride + x * 4;
        return std::array<int, 4>{
            static_cast<quint8>(rendered.pixels.at(offset + 2)),
            static_cast<quint8>(rendered.pixels.at(offset + 1)),
            static_cast<quint8>(rendered.pixels.at(offset)),
            static_cast<quint8>(rendered.pixels.at(offset + 3)),
        };
    };
    const auto background = pixel(150, 65);
    QCOMPARE(background[0], 255);
    QCOMPARE(background[1], 255);
    QCOMPARE(background[2], 255);
    QCOMPARE(background[3], 255);
    const auto highlighted = pixel(50, 65);
    QVERIFY2(highlighted[0] > 220 && highlighted[1] > 220 && highlighted[2] < 200,
             qPrintable(QStringLiteral("pixel %1,%2,%3,%4")
                            .arg(highlighted[0])
                            .arg(highlighted[1])
                            .arg(highlighted[2])
                            .arg(highlighted[3])));

    const QString savedPath = directory.filePath(QStringLiteral("saved annotations.pdf"));
    offlinepdf::protocol::SaveDocumentRequest saveRequest;
    saveRequest.destination = savedPath;
    saveRequest.expectedDestination =
        offlinepdf::protocol::DestinationSnapshot{false, 0, 0};
    QString reportedPath;
    QVERIFY(requestSave(process, reader, requestId++, saveRequest, reportedPath));
    QCOMPARE(reportedPath, QDir::cleanPath(QFileInfo(savedPath).absoluteFilePath()));
    QVERIFY(QFileInfo(savedPath).isFile());
    QVERIFY(QFileInfo(savedPath).size() > 0);
    QCOMPARE(readFileBytes(sourcePath), originalPdf);
    QVERIFY(saveTempFiles(directory.path()).isEmpty());

    QVERIFY(expectFrame(process, reader,
                        Frame{offlinepdf::protocol::kVersion, MessageType::CloseDocument,
                              requestId++, {}},
                        MessageType::DocumentClosed, response));
    QVERIFY(expectFrame(process, reader, openDocumentRequest(requestId++, sourcePath),
                        MessageType::DocumentMetadata, response));
    QVERIFY(requestAnnotationList(process, reader, requestId++, listed));
    QVERIFY(listed.isEmpty());
    QVERIFY(expectFrame(process, reader,
                        Frame{offlinepdf::protocol::kVersion, MessageType::CloseDocument,
                              requestId++, {}},
                        MessageType::DocumentClosed, response));

    QVERIFY(expectFrame(process, reader, openDocumentRequest(requestId++, savedPath),
                        MessageType::DocumentMetadata, response));
    QVERIFY(requestAnnotationList(process, reader, requestId++, listed));
    QCOMPARE(listed.size(), expected.size());
    for (qsizetype index = 0; index < expected.size(); ++index) {
        verifyAnnotationsMatch(listed.at(index), expected.at(index));
    }

    QVERIFY(requestRenderedPage(process, reader, requestId++, 0, 200, 100, rendered));
    const auto reopenedHighlight = pixel(50, 65);
    QVERIFY2(reopenedHighlight[0] > 220 && reopenedHighlight[1] > 220
                 && reopenedHighlight[2] < 200,
             qPrintable(QStringLiteral("pixel %1,%2,%3,%4")
                            .arg(reopenedHighlight[0])
                            .arg(reopenedHighlight[1])
                            .arg(reopenedHighlight[2])
                            .arg(reopenedHighlight[3])));

    const QString secondSavedPath = directory.filePath(QStringLiteral("saved again.pdf"));
    saveRequest.destination = secondSavedPath;
    saveRequest.expectedDestination =
        offlinepdf::protocol::DestinationSnapshot{false, 0, 0};
    QVERIFY(requestSave(process, reader, requestId++, saveRequest, reportedPath));
    QCOMPARE(readFileBytes(sourcePath), originalPdf);
    QVERIFY(saveTempFiles(directory.path()).isEmpty());

    QVERIFY(expectFrame(process, reader,
                        Frame{offlinepdf::protocol::kVersion, MessageType::CloseDocument,
                              requestId++, {}},
                        MessageType::DocumentClosed, response));
    QVERIFY(expectFrame(process, reader, openDocumentRequest(requestId++, secondSavedPath),
                        MessageType::DocumentMetadata, response));
    QVERIFY(requestAnnotationList(process, reader, requestId++, listed));
    QCOMPARE(listed.size(), expected.size());
    for (qsizetype index = 0; index < expected.size(); ++index) {
        verifyAnnotationsMatch(listed.at(index), expected.at(index));
    }

    QVERIFY(sendFrame(process, Frame{offlinepdf::protocol::kVersion, MessageType::Shutdown,
                                     requestId++, {}}));
    QVERIFY(readFrame(process, reader, response));
    QCOMPARE(response.type, MessageType::ShutdownAck);
    QVERIFY(process.waitForFinished(3000));
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    QCOMPARE(process.exitCode(), 0);
}

void WorkerProcessTest::listsExternalAnnotationsAndPreservesUnsupportedOnSave()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QSizeF pageSize(200.0, 100.0);
    const QString sourcePath = directory.filePath(QStringLiteral("external annotations.pdf"));
    const QList<QByteArray> annotations = {
        QByteArrayLiteral(
            "<< /Type /Annot /Subtype /Highlight /Rect [10 20 50 40] "
            "/QuadPoints [10 40 50 40 10 20 50 20] /C [1 0 0] /CA 1 /Border [0 0 1] >>"),
        QByteArrayLiteral(
            "<< /Type /Annot /Subtype /Ink /Rect [60 10 100 40] "
            "/InkList [[60 10 80 30 100 15]] /C [0 0 1] /Border [0 0 2] >>"),
        QByteArrayLiteral(
            "<< /Type /Annot /Subtype /Text /Rect [110 60 130 80] "
            "/Contents (External note) /C [0 1 0] /Border [0 0 1] >>"),
        QByteArrayLiteral(
            "<< /Type /Annot /Subtype /Square /Rect [140 10 160 30] /C [0 1 1] >>"),
    };
    QVERIFY(offlinepdf::test::writePdfFixture(
        sourcePath,
        offlinepdf::test::makePdfWithPageAnnotations(
            QList<QSizeF>{pageSize},
            QList<QByteArray>{offlinepdf::test::solidPageContent(pageSize, 255, 255, 255)},
            QList<QList<QByteArray>>{annotations})));

    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));
    Frame response;
    QVERIFY(expectFrame(process, reader, openDocumentRequest(300, sourcePath),
                        MessageType::DocumentMetadata, response));

    QList<offlinepdf::protocol::Annotation> listed;
    QVERIFY(requestAnnotationList(process, reader, 301, listed));
    QCOMPARE(listed.size(), qsizetype(3));

    QCOMPARE(listed.at(0).pageIndex, 0);
    QCOMPARE(listed.at(0).type, offlinepdf::protocol::AnnotationType::Highlight);
    VERIFY_NEAR(listed.at(0).rect.left, 10.0, 1.0e-3);
    VERIFY_NEAR(listed.at(0).rect.bottom, 20.0, 1.0e-3);
    VERIFY_NEAR(listed.at(0).rect.right, 50.0, 1.0e-3);
    VERIFY_NEAR(listed.at(0).rect.top, 40.0, 1.0e-3);
    QCOMPARE(listed.at(0).color.red, quint8(255));
    QCOMPARE(listed.at(0).color.green, quint8(0));
    QCOMPARE(listed.at(0).color.blue, quint8(0));
    QCOMPARE(listed.at(0).color.alpha, quint8(255));
    VERIFY_NEAR(listed.at(0).borderWidth, 1.0, 1.0e-4);

    QCOMPARE(listed.at(1).type, offlinepdf::protocol::AnnotationType::Ink);
    VERIFY_NEAR(listed.at(1).rect.left, 60.0, 1.0e-3);
    VERIFY_NEAR(listed.at(1).rect.bottom, 10.0, 1.0e-3);
    VERIFY_NEAR(listed.at(1).rect.right, 100.0, 1.0e-3);
    VERIFY_NEAR(listed.at(1).rect.top, 40.0, 1.0e-3);
    QCOMPARE(listed.at(1).color.blue, quint8(255));
    VERIFY_NEAR(listed.at(1).borderWidth, 2.0, 1.0e-4);
    QCOMPARE(listed.at(1).strokes.size(), qsizetype(1));
    QCOMPARE(listed.at(1).strokes.at(0).size(), qsizetype(3));
    VERIFY_NEAR(listed.at(1).strokes.at(0).at(1).x, 80.0, 1.0e-3);
    VERIFY_NEAR(listed.at(1).strokes.at(0).at(1).y, 30.0, 1.0e-3);

    QCOMPARE(listed.at(2).type, offlinepdf::protocol::AnnotationType::Text);
    VERIFY_NEAR(listed.at(2).rect.left, 110.0, 1.0e-3);
    VERIFY_NEAR(listed.at(2).rect.bottom, 60.0, 1.0e-3);
    VERIFY_NEAR(listed.at(2).rect.right, 130.0, 1.0e-3);
    VERIFY_NEAR(listed.at(2).rect.top, 80.0, 1.0e-3);
    QCOMPARE(listed.at(2).text, QStringLiteral("External note"));
    QCOMPARE(listed.at(2).color.green, quint8(255));

    const QString savedPath = directory.filePath(QStringLiteral("external saved.pdf"));
    offlinepdf::protocol::SaveDocumentRequest saveRequest;
    saveRequest.destination = savedPath;
    saveRequest.expectedDestination =
        offlinepdf::protocol::DestinationSnapshot{false, 0, 0};
    QString reportedPath;
    QVERIFY(requestSave(process, reader, 302, saveRequest, reportedPath));
    const QByteArray savedBytes = readFileBytes(savedPath);
    QVERIFY(savedBytes.contains("/Square"));
    QVERIFY(saveTempFiles(directory.path()).isEmpty());

    QVERIFY(expectFrame(process, reader,
                        Frame{offlinepdf::protocol::kVersion, MessageType::CloseDocument, 303, {}},
                        MessageType::DocumentClosed, response));
    QVERIFY(expectFrame(process, reader, openDocumentRequest(304, savedPath),
                        MessageType::DocumentMetadata, response));
    QVERIFY(requestAnnotationList(process, reader, 305, listed));
    QCOMPARE(listed.size(), qsizetype(3));
    QCOMPARE(listed.at(0).type, offlinepdf::protocol::AnnotationType::Highlight);
    QCOMPARE(listed.at(0).color.red, quint8(255));
    QCOMPARE(listed.at(2).type, offlinepdf::protocol::AnnotationType::Text);
    QCOMPARE(listed.at(2).text, QStringLiteral("External note"));
    QVERIFY(savedBytes.contains("/Square"));

    process.kill();
    QVERIFY(process.waitForFinished(3000));
}

void WorkerProcessTest::rejectsInvalidAnnotationAndSaveRequests()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString sourcePath = directory.filePath(QStringLiteral("invalid requests.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        sourcePath, offlinepdf::test::makePdf(QSizeF(100.0, 100.0))));

    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));

    QVERIFY(expectError(
        process, reader, 400, listAnnotationsRequest(400),
        QStringLiteral("no_document_open")));
    offlinepdf::protocol::Annotation annotation;
    annotation.pageIndex = 0;
    annotation.type = offlinepdf::protocol::AnnotationType::Highlight;
    annotation.rect = annotationRect(10.0, 10.0, 30.0, 30.0);
    annotation.color = annotationColor(255, 255, 0, 255);
    QVERIFY(expectError(
        process, reader, 401, createAnnotationRequest(401, annotation),
        QStringLiteral("no_document_open")));
    offlinepdf::protocol::SaveDocumentRequest saveRequest;
    saveRequest.destination = directory.filePath(QStringLiteral("unused.pdf"));
    QVERIFY(expectError(
        process, reader, 402, saveDocumentRequest(402, saveRequest),
        QStringLiteral("no_document_open")));

    Frame response;
    QVERIFY(expectFrame(process, reader, openDocumentRequest(403, sourcePath),
                        MessageType::DocumentMetadata, response));

    QVERIFY(expectError(
        process, reader, 404,
        Frame{offlinepdf::protocol::kVersion, MessageType::CreateAnnotation, 404, "{}"},
        QStringLiteral("invalid_payload")));

    annotation.pageIndex = 1;
    QVERIFY(expectError(process, reader, 406, createAnnotationRequest(406, annotation),
                        QStringLiteral("invalid_page")));
    annotation.pageIndex = -1;
    QVERIFY(expectError(process, reader, 407, createAnnotationRequest(407, annotation),
                        QStringLiteral("invalid_payload")));

    annotation.pageIndex = 0;
    annotation.rect = annotationRect(20.0, 10.0, 20.0, 30.0);
    QVERIFY(expectError(process, reader, 408, createAnnotationRequest(408, annotation),
                        QStringLiteral("invalid_payload")));
    annotation.rect = annotationRect(10.0, 10.0, 30.0, 30.0);
    annotation.text = QStringLiteral("not allowed");
    QVERIFY(expectError(process, reader, 409, createAnnotationRequest(409, annotation),
                        QStringLiteral("invalid_payload")));
    annotation.text.clear();

    offlinepdf::protocol::Annotation invalidInk = annotation;
    invalidInk.type = offlinepdf::protocol::AnnotationType::Ink;
    invalidInk.strokes = {{offlinepdf::protocol::AnnotationPoint{10.0, 10.0},
                           offlinepdf::protocol::AnnotationPoint{5.0, 20.0}}};
    QVERIFY(expectError(process, reader, 410, createAnnotationRequest(410, invalidInk),
                        QStringLiteral("invalid_payload")));

    offlinepdf::protocol::Annotation invalidText = annotation;
    invalidText.type = offlinepdf::protocol::AnnotationType::Text;
    invalidText.text = QStringLiteral("   ");
    QVERIFY(expectError(process, reader, 411, createAnnotationRequest(411, invalidText),
                        QStringLiteral("invalid_payload")));

    QVERIFY(expectError(
        process, reader, 412,
        Frame{offlinepdf::protocol::kVersion, MessageType::SaveDocument, 412, "{}"},
        QStringLiteral("invalid_payload")));
    QVERIFY(expectError(
        process, reader, 413,
        Frame{offlinepdf::protocol::kVersion, MessageType::SaveDocument, 413,
              offlinepdf::protocol::encodeJsonObject(QJsonObject{
                  {QStringLiteral("destination"), QStringLiteral("   ")},
                  {QStringLiteral("overwrite"), QStringLiteral("yes")},
              })},
        QStringLiteral("invalid_payload")));

    QList<offlinepdf::protocol::Annotation> listed;
    QVERIFY(requestAnnotationList(process, reader, 414, listed));
    QVERIFY(listed.isEmpty());
    QCOMPARE(process.state(), QProcess::Running);

    process.kill();
    QVERIFY(process.waitForFinished(3000));
}

void WorkerProcessTest::saveFailuresPreserveSourceDocumentAndCleanUp()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString sourcePath = directory.filePath(QStringLiteral("safe source.pdf"));
    const QByteArray originalSource =
        offlinepdf::test::makePdf(QSizeF(160.0, 120.0));
    QVERIFY(offlinepdf::test::writePdfFixture(sourcePath, originalSource));

    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));
    Frame response;
    QVERIFY(expectFrame(process, reader, openDocumentRequest(500, sourcePath),
                        MessageType::DocumentMetadata, response));

    offlinepdf::protocol::Annotation annotation;
    annotation.pageIndex = 0;
    annotation.type = offlinepdf::protocol::AnnotationType::Highlight;
    annotation.rect = annotationRect(10.0, 10.0, 60.0, 40.0);
    annotation.color = annotationColor(255, 235, 59, 128);
    annotation.borderWidth = 1.0;
    QVERIFY(expectFrame(process, reader, createAnnotationRequest(501, annotation),
                        MessageType::AnnotationCreated, response));

    const auto verifySourceAndDocumentIntact = [&]() -> bool {
        if (readFileBytes(sourcePath) != originalSource
            || !saveTempFiles(directory.path()).isEmpty()) {
            return false;
        }
        QList<offlinepdf::protocol::Annotation> listed;
        if (!requestAnnotationList(process, reader, 599, listed)) {
            return false;
        }
        return listed.size() == 1
            && std::abs(listed.first().rect.left - 10.0) < 1.0e-3;
    };

    const QString existingPath = directory.filePath(QStringLiteral("existing.pdf"));
    const QByteArray existingBytes("existing file contents");
    QVERIFY(offlinepdf::test::writePdfFixture(existingPath, existingBytes));
    offlinepdf::protocol::SaveDocumentRequest saveRequest;
    saveRequest.destination = existingPath;
    saveRequest.overwrite = false;
    QVERIFY(expectError(process, reader, 502, saveDocumentRequest(502, saveRequest),
                        QStringLiteral("destination_exists")));
    QCOMPARE(readFileBytes(existingPath), existingBytes);
    QVERIFY(verifySourceAndDocumentIntact());

    saveRequest.destination = sourcePath;
    saveRequest.overwrite = true;
    QVERIFY(expectError(process, reader, 503, saveDocumentRequest(503, saveRequest),
                        QStringLiteral("same_as_source")));
    QVERIFY(verifySourceAndDocumentIntact());

    const QString symlinkTarget = directory.filePath(QStringLiteral("symlink target.pdf"));
    const QByteArray symlinkTargetBytes("symlink target contents");
    QVERIFY(offlinepdf::test::writePdfFixture(symlinkTarget, symlinkTargetBytes));
    const QString symlinkPath = directory.filePath(QStringLiteral("destination link.pdf"));
    QVERIFY(QFile::link(symlinkTarget, symlinkPath));
    saveRequest.destination = symlinkPath;
    saveRequest.overwrite = true;
    QVERIFY(expectError(process, reader, 504, saveDocumentRequest(504, saveRequest),
                        QStringLiteral("symlink_not_allowed")));
    QVERIFY(QFileInfo(symlinkPath).isSymLink());
    QCOMPARE(readFileBytes(symlinkTarget), symlinkTargetBytes);
    QVERIFY(verifySourceAndDocumentIntact());

    const QString hardLinkTarget = directory.filePath(QStringLiteral("hard target.pdf"));
    const QByteArray hardLinkTargetBytes("hard link contents");
    QVERIFY(offlinepdf::test::writePdfFixture(hardLinkTarget, hardLinkTargetBytes));
    const QString hardLinkPath = directory.filePath(QStringLiteral("hard destination.pdf"));
    QCOMPARE(::link(QFile::encodeName(hardLinkTarget).constData(),
                    QFile::encodeName(hardLinkPath).constData()),
             0);
    saveRequest.destination = hardLinkPath;
    saveRequest.overwrite = true;
    QVERIFY(expectError(process, reader, 505, saveDocumentRequest(505, saveRequest),
                        QStringLiteral("hard_link_not_allowed")));
    QCOMPARE(readFileBytes(hardLinkTarget), hardLinkTargetBytes);
    QCOMPARE(readFileBytes(hardLinkPath), hardLinkTargetBytes);
    QVERIFY(verifySourceAndDocumentIntact());

    const QString changedPath = directory.filePath(QStringLiteral("changed.pdf"));
    const QByteArray changedBytes("destination before change");
    QVERIFY(offlinepdf::test::writePdfFixture(changedPath, changedBytes));
    saveRequest.destination = changedPath;
    saveRequest.overwrite = true;
    saveRequest.expectedDestination =
        offlinepdf::protocol::DestinationSnapshot{true, changedBytes.size() + 1, 12345};
    QVERIFY(expectError(process, reader, 506, saveDocumentRequest(506, saveRequest),
                        QStringLiteral("destination_changed")));
    QCOMPARE(readFileBytes(changedPath), changedBytes);
    QVERIFY(verifySourceAndDocumentIntact());

    const QString vanishedPath = directory.filePath(QStringLiteral("vanished.pdf"));
    saveRequest.destination = vanishedPath;
    saveRequest.overwrite = false;
    saveRequest.expectedDestination =
        offlinepdf::protocol::DestinationSnapshot{true, 12, 34};
    QVERIFY(expectError(process, reader, 507, saveDocumentRequest(507, saveRequest),
                        QStringLiteral("destination_changed")));
    QVERIFY(!QFileInfo::exists(vanishedPath));
    QVERIFY(verifySourceAndDocumentIntact());

    saveRequest.destination =
        directory.filePath(QStringLiteral("missing folder/out.pdf"));
    saveRequest.expectedDestination =
        offlinepdf::protocol::DestinationSnapshot{false, 0, 0};
    QVERIFY(expectError(process, reader, 508, saveDocumentRequest(508, saveRequest),
                        QStringLiteral("save_failed")));
    QVERIFY(verifySourceAndDocumentIntact());

    saveRequest.destination = directory.path();
    QVERIFY(expectError(process, reader, 509, saveDocumentRequest(509, saveRequest),
                        QStringLiteral("save_failed")));
    QVERIFY(verifySourceAndDocumentIntact());

    if (::geteuid() != 0) {
        const QString readOnlyDirectory = directory.filePath(QStringLiteral("readonly"));
        QVERIFY(QDir().mkdir(readOnlyDirectory));
        QCOMPARE(::chmod(QFile::encodeName(readOnlyDirectory).constData(), 0500), 0);
        saveRequest.destination = readOnlyDirectory + QStringLiteral("/out.pdf");
        QVERIFY(expectError(process, reader, 510, saveDocumentRequest(510, saveRequest),
                            QStringLiteral("permission_denied")));
        QCOMPARE(::chmod(QFile::encodeName(readOnlyDirectory).constData(), 0700), 0);
        QVERIFY(verifySourceAndDocumentIntact());
    }

    const QString overwritePath = directory.filePath(QStringLiteral("overwrite.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(overwritePath, QByteArrayLiteral("old contents")));
    QCOMPARE(::chmod(QFile::encodeName(overwritePath).constData(), 0640), 0);
    const QFileInfo overwriteInfo(overwritePath);
    saveRequest.destination = overwritePath;
    saveRequest.overwrite = true;
    saveRequest.expectedDestination = offlinepdf::protocol::DestinationSnapshot{
        true, overwriteInfo.size(), overwriteInfo.lastModified().toMSecsSinceEpoch()};
    QString reportedPath;
    QVERIFY(requestSave(process, reader, 511, saveRequest, reportedPath));
    QCOMPARE(reportedPath, overwritePath);
    QVERIFY(QFileInfo(overwritePath).size() > 11);
    struct stat overwriteStatus {};
    QCOMPARE(::stat(QFile::encodeName(overwritePath).constData(), &overwriteStatus), 0);
    QCOMPARE(static_cast<int>(overwriteStatus.st_mode & 0777), 0640);
    QVERIFY(verifySourceAndDocumentIntact());

    const QString afterModifyPath = directory.filePath(QStringLiteral("after modify.pdf"));
    const QByteArray changedSource =
        offlinepdf::test::makePdfWithPages(QList<QSizeF>{QSizeF(300.0, 300.0)});
    QVERIFY(offlinepdf::test::writePdfFixture(sourcePath, changedSource));
    saveRequest.destination = afterModifyPath;
    saveRequest.overwrite = false;
    saveRequest.expectedDestination =
        offlinepdf::protocol::DestinationSnapshot{false, 0, 0};
    QVERIFY(expectError(process, reader, 512, saveDocumentRequest(512, saveRequest),
                        QStringLiteral("source_changed")));
    QVERIFY(!QFileInfo::exists(afterModifyPath));
    QVERIFY(saveTempFiles(directory.path()).isEmpty());

    QList<offlinepdf::protocol::Annotation> listed;
    QVERIFY(requestAnnotationList(process, reader, 513, listed));
    QCOMPARE(listed.size(), qsizetype(1));
    QVERIFY(expectFrame(process, reader,
                        Frame{offlinepdf::protocol::kVersion, MessageType::CloseDocument, 514, {}},
                        MessageType::DocumentClosed, response));

    process.kill();
    QVERIFY(process.waitForFinished(3000));
}

void WorkerProcessTest::enforcesAnnotationLimits()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QSizeF pageSize(200.0, 100.0);

    QList<QByteArray> fullPage;
    for (int index = 0; index < offlinepdf::protocol::kMaxAnnotationsPerPage; ++index) {
        fullPage.append(QByteArrayLiteral(
            "<< /Type /Annot /Subtype /Square /Rect [1 1 2 2] >>"));
    }
    const QString fullPath = directory.filePath(QStringLiteral("full page.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        fullPath,
        offlinepdf::test::makePdfWithPageAnnotations(
            QList<QSizeF>{pageSize}, QList<QByteArray>{QByteArray()},
            QList<QList<QByteArray>>{fullPage})));

    QProcess process;
    QVERIFY(startWorker(process));
    FrameReader reader;
    QVERIFY(performHandshake(process, reader));
    Frame response;
    QVERIFY(expectFrame(process, reader, openDocumentRequest(600, fullPath),
                        MessageType::DocumentMetadata, response));

    offlinepdf::protocol::Annotation annotation;
    annotation.pageIndex = 0;
    annotation.type = offlinepdf::protocol::AnnotationType::Highlight;
    annotation.rect = annotationRect(10.0, 10.0, 30.0, 30.0);
    annotation.color = annotationColor(255, 255, 0, 255);
    QVERIFY(expectError(process, reader, 601, createAnnotationRequest(601, annotation),
                        QStringLiteral("resource_limit")));

    QList<offlinepdf::protocol::Annotation> listed;
    QVERIFY(requestAnnotationList(process, reader, 602, listed));
    QVERIFY(listed.isEmpty());
    process.kill();
    QVERIFY(process.waitForFinished(3000));

    QList<QByteArray> tooManySupported;
    for (int index = 0; index < offlinepdf::protocol::kMaxAnnotationListCount + 1; ++index) {
        tooManySupported.append(QByteArrayLiteral(
            "<< /Type /Annot /Subtype /Highlight /Rect [1 1 2 2] "
            "/QuadPoints [1 2 2 2 1 1 2 1] /C [1 1 0] >>"));
    }
    const QString listPath = directory.filePath(QStringLiteral("too many annotations.pdf"));
    QVERIFY(offlinepdf::test::writePdfFixture(
        listPath,
        offlinepdf::test::makePdfWithPageAnnotations(
            QList<QSizeF>{pageSize}, QList<QByteArray>{QByteArray()},
            QList<QList<QByteArray>>{tooManySupported})));

    QProcess listProcess;
    QVERIFY(startWorker(listProcess));
    FrameReader listReader;
    QVERIFY(performHandshake(listProcess, listReader));
    QVERIFY(expectFrame(listProcess, listReader, openDocumentRequest(610, listPath),
                        MessageType::DocumentMetadata, response));
    QVERIFY(expectError(listProcess, listReader, 611, listAnnotationsRequest(611),
                        QStringLiteral("resource_limit")));
    listProcess.kill();
    QVERIFY(listProcess.waitForFinished(3000));
}

QTEST_GUILESS_MAIN(WorkerProcessTest)

#include "WorkerProcessTest.moc"
