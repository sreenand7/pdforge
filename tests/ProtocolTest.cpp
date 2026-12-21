#include "pdf/Protocol.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>
#include <QtTest>

using offlinepdf::protocol::Frame;
using offlinepdf::protocol::FrameReader;
using offlinepdf::protocol::MessageType;

class ProtocolTest final : public QObject
{
    Q_OBJECT

private slots:
    void roundTripsFrameInPartialReads();
    void rejectsInvalidMagic();
    void rejectsOversizedDeclaredFrame();
    void roundTripsJsonObject();
    void rejectsOversizedJsonPayload();
    void roundTripsErrorPayload();
    void roundTripsOpenDocumentPayload();
    void rejectsInvalidOpenDocumentPayloads();
    void roundTripsDocumentMetadataPayload();
    void rejectsInvalidDocumentMetadataPayloads();
    void roundTripsRenderPagePayload();
    void rejectsInvalidRenderPagePayloads();
    void roundTripsRenderedPagePayload();
    void rejectsInvalidRenderedPagePayloads();
    void roundTripsRenderTilePayload();
    void rejectsInvalidRenderTilePayloads();
    void roundTripsRenderedTilePayload();
    void rejectsInvalidRenderedTilePayloads();
    void roundTripsAnnotationPayloads();
    void rejectsInvalidAnnotationPayloads();
    void roundTripsAnnotationListPayload();
    void rejectsInvalidAnnotationListPayloads();
    void roundTripsSaveDocumentPayload();
    void rejectsInvalidSaveDocumentPayloads();
    void roundTripsDocumentSavedPayload();
    void rejectsInvalidDocumentSavedPayloads();
};

void ProtocolTest::roundTripsFrameInPartialReads()
{
    const Frame original{offlinepdf::protocol::kVersion, MessageType::Ping, 42, QByteArray("payload")};
    const std::optional<QByteArray> encoded = offlinepdf::protocol::encodeFrame(original);
    QVERIFY(encoded.has_value());

    FrameReader reader;
    Frame decoded;
    QString error;
    const qsizetype split = offlinepdf::protocol::kHeaderSize - 2;

    QVERIFY(reader.append(encoded->left(split), &error));
    QCOMPARE(reader.read(decoded, &error), FrameReader::Result::NeedMoreData);

    QVERIFY(reader.append(encoded->mid(split), &error));
    QCOMPARE(reader.read(decoded, &error), FrameReader::Result::FrameReady);
    QCOMPARE(decoded.version, original.version);
    QCOMPARE(decoded.type, original.type);
    QCOMPARE(decoded.requestId, original.requestId);
    QCOMPARE(decoded.payload, original.payload);
    QCOMPARE(reader.read(decoded, &error), FrameReader::Result::NeedMoreData);
}

void ProtocolTest::rejectsInvalidMagic()
{
    FrameReader reader;
    QString error;
    QVERIFY(reader.append(QByteArray("NOPE"), &error));

    Frame frame;
    QCOMPARE(reader.read(frame, &error), FrameReader::Result::Invalid);
    QVERIFY(!error.isEmpty());
}

void ProtocolTest::rejectsOversizedDeclaredFrame()
{
    QByteArray header(offlinepdf::protocol::kHeaderSize, '\0');
    header.replace(0, 4, "OPDF");
    const quint32 length = offlinepdf::protocol::kMaxFramePayload + 1;
    qToBigEndian(static_cast<quint16>(1), header.data() + 4);
    qToBigEndian(static_cast<quint16>(MessageType::Ping), header.data() + 6);
    qToBigEndian(static_cast<quint64>(1), header.data() + 8);
    qToBigEndian(length, header.data() + 16);

    FrameReader reader;
    QString error;
    QVERIFY(reader.append(header, &error));

    Frame frame;
    QCOMPARE(reader.read(frame, &error), FrameReader::Result::Invalid);
    QVERIFY(error.contains(QStringLiteral("maximum")));
}

void ProtocolTest::roundTripsJsonObject()
{
    const QJsonObject original{
        {QStringLiteral("protocolVersion"), 1},
        {QStringLiteral("name"), QStringLiteral("pdforge")},
    };
    const QByteArray encoded = offlinepdf::protocol::encodeJsonObject(original);

    QJsonObject decoded;
    QString error;
    QVERIFY(offlinepdf::protocol::decodeJsonObject(encoded, decoded, &error));
    QCOMPARE(decoded, original);
}

void ProtocolTest::rejectsOversizedJsonPayload()
{
    QJsonObject decoded;
    QString error;
    QByteArray payload(offlinepdf::protocol::kMaxJsonPayload + 1, ' ');
    QVERIFY(!offlinepdf::protocol::decodeJsonObject(payload, decoded, &error));
    QVERIFY(error.contains(QStringLiteral("maximum")));
}

void ProtocolTest::roundTripsErrorPayload()
{
    const QByteArray payload = offlinepdf::protocol::errorPayload(
        QStringLiteral("invalid_file"), QStringLiteral("Not a PDF document"));

    QString code;
    QString message;
    QVERIFY(offlinepdf::protocol::parseErrorPayload(payload, code, message));
    QCOMPARE(code, QStringLiteral("invalid_file"));
    QCOMPARE(message, QStringLiteral("Not a PDF document"));
}

QByteArray rawJson(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

void ProtocolTest::roundTripsOpenDocumentPayload()
{
    const QString originalPath = QStringLiteral("/tmp/example document.pdf");
    const QByteArray payload = offlinepdf::protocol::openDocumentPayload(originalPath);

    QString decodedPath;
    QString error;
    QVERIFY(offlinepdf::protocol::parseOpenDocumentPayload(payload, decodedPath, &error));
    QCOMPARE(decodedPath, originalPath);
}

void ProtocolTest::rejectsInvalidOpenDocumentPayloads()
{
    QString decodedPath;
    QString error;

    QVERIFY(!offlinepdf::protocol::parseOpenDocumentPayload(
        offlinepdf::protocol::encodeJsonObject(QJsonObject{}), decodedPath, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseOpenDocumentPayload(
        offlinepdf::protocol::openDocumentPayload(QString()), decodedPath, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseOpenDocumentPayload(
        rawJson(QJsonObject{{QStringLiteral("path"), 42}}), decodedPath, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    const QString pathWithNull = QStringLiteral("/tmp/example.pdf") + QChar('\0')
        + QStringLiteral("ignored");
    QVERIFY(!offlinepdf::protocol::parseOpenDocumentPayload(
        offlinepdf::protocol::openDocumentPayload(pathWithNull), decodedPath, &error));
    QVERIFY(!error.isEmpty());
}

void ProtocolTest::roundTripsDocumentMetadataPayload()
{
    offlinepdf::protocol::DocumentMetadata original;
    original.pageCount = 2;
    original.pages = {
        offlinepdf::protocol::PageSize{200.0, 100.0},
        offlinepdf::protocol::PageSize{300.0, 150.0},
    };

    const QByteArray payload = offlinepdf::protocol::documentMetadataPayload(original);
    offlinepdf::protocol::DocumentMetadata decoded;
    QString error;
    QVERIFY(offlinepdf::protocol::parseDocumentMetadataPayload(payload, decoded, &error));
    QCOMPARE(decoded.pageCount, 2);
    QCOMPARE(decoded.pages.size(), 2);
    QCOMPARE(decoded.pages.at(0).width, 200.0);
    QCOMPARE(decoded.pages.at(0).height, 100.0);
    QCOMPARE(decoded.pages.at(1).width, 300.0);
    QCOMPARE(decoded.pages.at(1).height, 150.0);
}

void ProtocolTest::rejectsInvalidDocumentMetadataPayloads()
{
    offlinepdf::protocol::DocumentMetadata decoded;
    QString error;

    const QByteArray countMismatch = rawJson(QJsonObject{
        {QStringLiteral("pageCount"), 1},
        {QStringLiteral("pages"), QJsonArray{}},
    });
    QVERIFY(!offlinepdf::protocol::parseDocumentMetadataPayload(countMismatch, decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    const QByteArray negativeSize = rawJson(QJsonObject{
        {QStringLiteral("pageCount"), 1},
        {QStringLiteral("pages"),
         QJsonArray{QJsonObject{
             {QStringLiteral("width"), -1.0},
             {QStringLiteral("height"), 100.0},
         }}},
    });
    QVERIFY(!offlinepdf::protocol::parseDocumentMetadataPayload(negativeSize, decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    const QByteArray missingPages = rawJson(QJsonObject{
        {QStringLiteral("pageCount"), 0},
    });
    QVERIFY(!offlinepdf::protocol::parseDocumentMetadataPayload(missingPages, decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    const QByteArray tooManyPages = rawJson(QJsonObject{
        {QStringLiteral("pageCount"), offlinepdf::protocol::kMaxDocumentPages + 1},
        {QStringLiteral("pages"), QJsonArray{}},
    });
    QVERIFY(!offlinepdf::protocol::parseDocumentMetadataPayload(tooManyPages, decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    const QByteArray nonObjectPage = rawJson(QJsonObject{
        {QStringLiteral("pageCount"), 1},
        {QStringLiteral("pages"), QJsonArray{42}},
    });
    QVERIFY(!offlinepdf::protocol::parseDocumentMetadataPayload(nonObjectPage, decoded, &error));
    QVERIFY(!error.isEmpty());
}

void ProtocolTest::roundTripsRenderPagePayload()
{
    const offlinepdf::protocol::RenderPageRequest original{2, 1024, 768};
    const QByteArray payload = offlinepdf::protocol::renderPagePayload(original);

    offlinepdf::protocol::RenderPageRequest decoded;
    QString error;
    QVERIFY(offlinepdf::protocol::parseRenderPagePayload(payload, decoded, &error));
    QCOMPARE(decoded.pageIndex, 2);
    QCOMPARE(decoded.maxWidth, 1024);
    QCOMPARE(decoded.maxHeight, 768);
}

void ProtocolTest::rejectsInvalidRenderPagePayloads()
{
    offlinepdf::protocol::RenderPageRequest decoded;
    QString error;

    QVERIFY(!offlinepdf::protocol::parseRenderPagePayload(
        offlinepdf::protocol::encodeJsonObject(QJsonObject{}), decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderPagePayload(
        rawJson(QJsonObject{
            {QStringLiteral("pageIndex"), 0},
            {QStringLiteral("maxWidth"), 0},
            {QStringLiteral("maxHeight"), 100},
        }),
        decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderPagePayload(
        rawJson(QJsonObject{
            {QStringLiteral("pageIndex"), 0},
            {QStringLiteral("maxWidth"), 100.5},
            {QStringLiteral("maxHeight"), 100},
        }),
        decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderPagePayload(
        rawJson(QJsonObject{
            {QStringLiteral("pageIndex"), QStringLiteral("0")},
            {QStringLiteral("maxWidth"), 100},
            {QStringLiteral("maxHeight"), 100},
        }),
        decoded, &error));
    QVERIFY(!error.isEmpty());
}

void ProtocolTest::roundTripsRenderedPagePayload()
{
    QByteArray pixels;
    pixels.append(char(0x00));
    pixels.append(char(0x00));
    pixels.append(char(0xFF));
    pixels.append(char(0xFF));
    pixels.append(char(0xFF));
    pixels.append(char(0x00));
    pixels.append(char(0x00));
    pixels.append(char(0xFF));

    const std::optional<QByteArray> encoded = offlinepdf::protocol::renderedPagePayload(
        0, 2, 1, 8, offlinepdf::protocol::PixelFormat::Bgra8888, QByteArrayView(pixels));
    QVERIFY(encoded.has_value());
    const QByteArray payload = *encoded;
    QVERIFY(payload.size() == offlinepdf::protocol::kRenderedPageHeaderSize + pixels.size());

    offlinepdf::protocol::RenderedImage decoded;
    QString error;
    QByteArray payloadCopy = payload;
    QVERIFY(offlinepdf::protocol::parseRenderedPagePayload(std::move(payloadCopy), decoded,
                                                           &error));
    QCOMPARE(decoded.pageIndex, 0);
    QCOMPARE(decoded.width, 2);
    QCOMPARE(decoded.height, 1);
    QCOMPARE(decoded.stride, 8);
    QCOMPARE(decoded.format, offlinepdf::protocol::PixelFormat::Bgra8888);
    QCOMPARE(decoded.pixels, pixels);
}

void ProtocolTest::rejectsInvalidRenderedPagePayloads()
{
    const auto rawHeader = [](quint8 format, int pageIndex, int width, int height, int stride) {
        QByteArray payload(offlinepdf::protocol::kRenderedPageHeaderSize, '\0');
        payload.replace(0, 4, "IMG1");
        payload[4] = static_cast<char>(format);
        qToBigEndian(static_cast<quint32>(pageIndex), payload.data() + 8);
        qToBigEndian(static_cast<quint32>(width), payload.data() + 12);
        qToBigEndian(static_cast<quint32>(height), payload.data() + 16);
        qToBigEndian(static_cast<quint32>(stride), payload.data() + 20);
        return payload;
    };

    offlinepdf::protocol::RenderedImage decoded;
    QString error;
    QVERIFY(!offlinepdf::protocol::parseRenderedPagePayload(QByteArray("short"), decoded,
                                                            &error));
    QVERIFY(!error.isEmpty());

    QByteArray badMagic = rawHeader(1, 0, 1, 1, 4);
    badMagic.replace(0, 4, "NOPE");
    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedPagePayload(std::move(badMagic), decoded,
                                                            &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedPagePayload(rawHeader(2, 0, 1, 1, 4), decoded,
                                                            &error));
    QVERIFY(!error.isEmpty());

    QByteArray nonZeroReserved = rawHeader(1, 0, 1, 1, 4);
    nonZeroReserved[5] = 1;
    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedPagePayload(std::move(nonZeroReserved), decoded,
                                                            &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedPagePayload(rawHeader(1, 0, 0, 1, 4), decoded,
                                                            &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedPagePayload(
        rawHeader(1, 0, offlinepdf::protocol::kMaxRenderDimension + 1, 1,
                  (offlinepdf::protocol::kMaxRenderDimension + 1) * 4),
        decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedPagePayload(
        rawHeader(1, 0, 4096, 4096, 4096 * 4), decoded, &error));
    QVERIFY(error.contains(QStringLiteral("pixel limit")));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedPagePayload(rawHeader(1, 0, 2, 1, 4), decoded,
                                                            &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedPagePayload(rawHeader(1, 0, 2, 1, 8), decoded,
                                                            &error));
    QVERIFY(error.contains(QStringLiteral("buffer size")));

    QVERIFY(!offlinepdf::protocol::renderedPagePayload(
              0, 1, 1, 4, offlinepdf::protocol::PixelFormat::Bgra8888,
              QByteArrayView(QByteArray(3, '\0')))
               .has_value());
    QVERIFY(!offlinepdf::protocol::renderedPagePayload(
              0, 0, 1, 0, offlinepdf::protocol::PixelFormat::Bgra8888,
              QByteArrayView())
               .has_value());
}

QByteArray rawTileHeader(quint8 format, int pageIndex, int pageWidth, int pageHeight, int x,
                         int y, int width, int height, int stride)
{
    QByteArray payload(offlinepdf::protocol::kRenderedTileHeaderSize, '\0');
    payload.replace(0, 4, "TIL1");
    payload[4] = static_cast<char>(format);
    qToBigEndian(static_cast<quint32>(pageIndex), payload.data() + 8);
    qToBigEndian(static_cast<quint32>(x), payload.data() + 12);
    qToBigEndian(static_cast<quint32>(y), payload.data() + 16);
    qToBigEndian(static_cast<quint32>(width), payload.data() + 20);
    qToBigEndian(static_cast<quint32>(height), payload.data() + 24);
    qToBigEndian(static_cast<quint32>(stride), payload.data() + 28);
    qToBigEndian(static_cast<quint32>(pageWidth), payload.data() + 32);
    qToBigEndian(static_cast<quint32>(pageHeight), payload.data() + 36);
    return payload;
}

void ProtocolTest::roundTripsRenderTilePayload()
{
    const offlinepdf::protocol::RenderTileRequest original{3, 2048, 1536, 512, 1024, 512, 512};
    const QByteArray payload = offlinepdf::protocol::renderTilePayload(original);

    offlinepdf::protocol::RenderTileRequest decoded;
    QString error;
    QVERIFY(offlinepdf::protocol::parseRenderTilePayload(payload, decoded, &error));
    QCOMPARE(decoded.pageIndex, 3);
    QCOMPARE(decoded.pageWidth, 2048);
    QCOMPARE(decoded.pageHeight, 1536);
    QCOMPARE(decoded.x, 512);
    QCOMPARE(decoded.y, 1024);
    QCOMPARE(decoded.width, 512);
    QCOMPARE(decoded.height, 512);
}

void ProtocolTest::rejectsInvalidRenderTilePayloads()
{
    offlinepdf::protocol::RenderTileRequest decoded;
    QString error;

    QVERIFY(!offlinepdf::protocol::parseRenderTilePayload(
        offlinepdf::protocol::encodeJsonObject(QJsonObject{}), decoded, &error));
    QVERIFY(!error.isEmpty());

    const auto rawTile = [](int pageIndex, int pageWidth, int pageHeight, int x, int y,
                            int width, int height) {
        return rawJson(QJsonObject{
            {QStringLiteral("pageIndex"), pageIndex},
            {QStringLiteral("pageWidth"), pageWidth},
            {QStringLiteral("pageHeight"), pageHeight},
            {QStringLiteral("x"), x},
            {QStringLiteral("y"), y},
            {QStringLiteral("width"), width},
            {QStringLiteral("height"), height},
        });
    };

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderTilePayload(
        rawTile(0, 0, 100, 0, 0, 10, 10), decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderTilePayload(
        rawTile(0, 100, 100, -1, 0, 10, 10), decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderTilePayload(
        rawTile(0, 100, 100, 95, 0, 10, 10), decoded, &error));
    QVERIFY(error.contains(QStringLiteral("bounds")));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderTilePayload(
        rawTile(0, 100, 100, 0, 0, 0, 10), decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderTilePayload(
        rawJson(QJsonObject{
            {QStringLiteral("pageIndex"), 0},
            {QStringLiteral("pageWidth"), 100},
            {QStringLiteral("pageHeight"), 100},
            {QStringLiteral("x"), 0},
            {QStringLiteral("y"), 0},
            {QStringLiteral("width"), 10.5},
            {QStringLiteral("height"), 10},
        }),
        decoded, &error));
    QVERIFY(!error.isEmpty());
}

void ProtocolTest::roundTripsRenderedTilePayload()
{
    QByteArray pixels(2 * 2 * 4, '\0');
    pixels[0] = char(0xFF);
    pixels[7] = char(0x20);

    const std::optional<QByteArray> encoded = offlinepdf::protocol::renderedTilePayload(
        0, 100, 200, 10, 20, 2, 2, 8, offlinepdf::protocol::PixelFormat::Bgra8888,
        QByteArrayView(pixels));
    QVERIFY(encoded.has_value());
    QVERIFY(encoded->size() == offlinepdf::protocol::kRenderedTileHeaderSize + pixels.size());

    offlinepdf::protocol::RenderedTile decoded;
    QString error;
    QByteArray payloadCopy = *encoded;
    QVERIFY(offlinepdf::protocol::parseRenderedTilePayload(std::move(payloadCopy), decoded,
                                                           &error));
    QCOMPARE(decoded.pageIndex, 0);
    QCOMPARE(decoded.pageWidth, 100);
    QCOMPARE(decoded.pageHeight, 200);
    QCOMPARE(decoded.x, 10);
    QCOMPARE(decoded.y, 20);
    QCOMPARE(decoded.width, 2);
    QCOMPARE(decoded.height, 2);
    QCOMPARE(decoded.stride, 8);
    QCOMPARE(decoded.pixels, pixels);
}

void ProtocolTest::rejectsInvalidRenderedTilePayloads()
{
    offlinepdf::protocol::RenderedTile decoded;
    QString error;

    QVERIFY(!offlinepdf::protocol::parseRenderedTilePayload(QByteArray("short"), decoded,
                                                            &error));
    QVERIFY(!error.isEmpty());

    QByteArray badMagic = rawTileHeader(1, 0, 100, 100, 0, 0, 1, 1, 4);
    badMagic.replace(0, 4, "NOPE");
    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedTilePayload(std::move(badMagic), decoded,
                                                            &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedTilePayload(
        rawTileHeader(2, 0, 100, 100, 0, 0, 1, 1, 4), decoded, &error));
    QVERIFY(!error.isEmpty());

    QByteArray nonZeroReserved = rawTileHeader(1, 0, 100, 100, 0, 0, 1, 1, 4);
    nonZeroReserved[7] = 1;
    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedTilePayload(std::move(nonZeroReserved), decoded,
                                                            &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedTilePayload(
        rawTileHeader(1, 0, 100, 100, 99, 0, 2, 1, 8), decoded, &error));
    QVERIFY(error.contains(QStringLiteral("bounds")));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedTilePayload(
        rawTileHeader(1, 0, offlinepdf::protocol::kMaxTileCanvasDimension + 1, 100, 0, 0, 1, 1,
                      4),
        decoded, &error));
    QVERIFY(error.contains(QStringLiteral("out of range")));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedTilePayload(
        rawTileHeader(1, 0, 16384, 16384, 0, 0, 1, 1, 4), decoded, &error));
    QVERIFY(error.contains(QStringLiteral("canvas pixel limit")));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseRenderedTilePayload(
        rawTileHeader(1, 0, 100, 100, 0, 0, 1, 1, 4), decoded, &error));
    QVERIFY(error.contains(QStringLiteral("buffer size")));

    offlinepdf::protocol::RenderedTile emptyTile;
    emptyTile.pageWidth = 1;
    emptyTile.pageHeight = 1;
    emptyTile.width = 1;
    emptyTile.height = 1;
    emptyTile.stride = 4;
    emptyTile.pixels = QByteArray(3, '\0');
    QVERIFY(!offlinepdf::protocol::renderedTilePayload(emptyTile).has_value());
}

void ProtocolTest::roundTripsAnnotationPayloads()
{
    offlinepdf::protocol::Annotation highlight;
    highlight.pageIndex = 2;
    highlight.type = offlinepdf::protocol::AnnotationType::Highlight;
    highlight.rect = offlinepdf::protocol::AnnotationRect{10.5, 20.25, 110.5, 40.25};
    highlight.color = offlinepdf::protocol::AnnotationColor{255, 235, 59, 128};
    highlight.borderWidth = 1.5;

    QByteArray payload = offlinepdf::protocol::annotationPayload(highlight);
    offlinepdf::protocol::Annotation decoded;
    QString error;
    QVERIFY(offlinepdf::protocol::parseAnnotationPayload(payload, decoded, &error));
    QCOMPARE(decoded.pageIndex, 2);
    QCOMPARE(decoded.type, offlinepdf::protocol::AnnotationType::Highlight);
    QCOMPARE(decoded.rect.left, 10.5);
    QCOMPARE(decoded.rect.bottom, 20.25);
    QCOMPARE(decoded.rect.right, 110.5);
    QCOMPARE(decoded.rect.top, 40.25);
    QCOMPARE(decoded.color.red, quint8(255));
    QCOMPARE(decoded.color.green, quint8(235));
    QCOMPARE(decoded.color.blue, quint8(59));
    QCOMPARE(decoded.color.alpha, quint8(128));
    QCOMPARE(decoded.borderWidth, 1.5);
    QVERIFY(decoded.strokes.isEmpty());
    QVERIFY(decoded.text.isEmpty());

    offlinepdf::protocol::Annotation ink;
    ink.pageIndex = 0;
    ink.type = offlinepdf::protocol::AnnotationType::Ink;
    ink.rect = offlinepdf::protocol::AnnotationRect{5.0, 5.0, 50.0, 50.0};
    ink.color = offlinepdf::protocol::AnnotationColor{30, 64, 175, 255};
    ink.borderWidth = 2.0;
    ink.strokes = {
        QList<offlinepdf::protocol::AnnotationPoint>{
            offlinepdf::protocol::AnnotationPoint{10.0, 10.0},
            offlinepdf::protocol::AnnotationPoint{20.0, 30.0},
        },
        QList<offlinepdf::protocol::AnnotationPoint>{
            offlinepdf::protocol::AnnotationPoint{5.0, 48.0},
            offlinepdf::protocol::AnnotationPoint{50.0, 5.0},
        },
    };

    payload = offlinepdf::protocol::annotationPayload(ink);
    QVERIFY(offlinepdf::protocol::parseCreateAnnotationPayload(payload, decoded, &error));
    QCOMPARE(decoded.type, offlinepdf::protocol::AnnotationType::Ink);
    QCOMPARE(decoded.strokes.size(), 2);
    QCOMPARE(decoded.strokes.at(0).size(), 2);
    QCOMPARE(decoded.strokes.at(0).at(1).x, 20.0);
    QCOMPARE(decoded.strokes.at(0).at(1).y, 30.0);
    QCOMPARE(decoded.strokes.at(1).at(1).x, 50.0);
    QCOMPARE(decoded.color.red, quint8(30));

    offlinepdf::protocol::Annotation text;
    text.pageIndex = 1;
    text.type = offlinepdf::protocol::AnnotationType::Text;
    text.rect = offlinepdf::protocol::AnnotationRect{100.0, 200.0, 120.0, 220.0};
    text.color = offlinepdf::protocol::AnnotationColor{255, 220, 0, 255};
    text.borderWidth = 1.0;
    text.text = QStringLiteral("Line one\nLine two \u00e9");

    payload = offlinepdf::protocol::annotationPayload(text);
    QVERIFY(offlinepdf::protocol::parseAnnotationPayload(payload, decoded, &error));
    QCOMPARE(decoded.type, offlinepdf::protocol::AnnotationType::Text);
    QCOMPARE(decoded.text, text.text);
    QCOMPARE(decoded.rect.right, 120.0);
    QVERIFY(decoded.strokes.isEmpty());
}

void ProtocolTest::rejectsInvalidAnnotationPayloads()
{
    offlinepdf::protocol::Annotation decoded;
    QString error;

    const auto baseObject = []() {
        return QJsonObject{
            {QStringLiteral("pageIndex"), 0},
            {QStringLiteral("type"), 3},
            {QStringLiteral("rect"),
             QJsonObject{
                 {QStringLiteral("left"), 0},
                 {QStringLiteral("bottom"), 0},
                 {QStringLiteral("right"), 10},
                 {QStringLiteral("top"), 10},
             }},
            {QStringLiteral("color"),
             QJsonObject{
                 {QStringLiteral("red"), 0},
                 {QStringLiteral("green"), 0},
                 {QStringLiteral("blue"), 0},
                 {QStringLiteral("alpha"), 255},
             }},
            {QStringLiteral("borderWidth"), 2.0},
            {QStringLiteral("strokes"),
             QJsonArray{QJsonArray{
                 QJsonObject{{QStringLiteral("x"), 1}, {QStringLiteral("y"), 1}},
                 QJsonObject{{QStringLiteral("x"), 9}, {QStringLiteral("y"), 9}},
             }}},
        };
    };

    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(
        offlinepdf::protocol::encodeJsonObject(QJsonObject{}), decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QJsonObject object = baseObject();
    object.insert(QStringLiteral("type"), 5);
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("type"), 1.5);
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("pageIndex"), -1);
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("rect"),
                  QJsonObject{{QStringLiteral("left"), 10},
                              {QStringLiteral("bottom"), 0},
                              {QStringLiteral("right"), 0},
                              {QStringLiteral("top"), 10}});
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("rect"),
                  QJsonObject{{QStringLiteral("left"), 0},
                              {QStringLiteral("bottom"), 0},
                              {QStringLiteral("right"), 0},
                              {QStringLiteral("top"), 10}});
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("color"),
                  QJsonObject{{QStringLiteral("red"), 256},
                              {QStringLiteral("green"), 0},
                              {QStringLiteral("blue"), 0},
                              {QStringLiteral("alpha"), 255}});
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("color"),
                  QJsonObject{{QStringLiteral("red"), 12.5},
                              {QStringLiteral("green"), 0},
                              {QStringLiteral("blue"), 0},
                              {QStringLiteral("alpha"), 255}});
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("borderWidth"), 0.0);
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("borderWidth"),
                  offlinepdf::protocol::kMaxAnnotationBorderWidth + 1.0);
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("strokes"), QJsonArray{});
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("strokes"),
                  QJsonArray{QJsonArray{QJsonObject{{QStringLiteral("x"), 1},
                                                    {QStringLiteral("y"), 1}}}});
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("strokes"),
                  QJsonArray{QJsonArray{
                      QJsonObject{{QStringLiteral("x"), 1}, {QStringLiteral("y"), 1}},
                      QJsonObject{{QStringLiteral("x"), 11}, {QStringLiteral("y"), 9}},
                  }});
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("type"), 1);
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("type"), 1);
    object.remove(QStringLiteral("strokes"));
    object.insert(QStringLiteral("text"), QStringLiteral("not allowed"));
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("type"), 4);
    object.remove(QStringLiteral("strokes"));
    object.insert(QStringLiteral("text"), QStringLiteral("   "));
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("type"), 4);
    object.remove(QStringLiteral("strokes"));
    object.insert(QStringLiteral("name"), QStringLiteral("x"));
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("type"), 4);
    object.remove(QStringLiteral("strokes"));
    object.insert(QStringLiteral("text"), QString(offlinepdf::protocol::kMaxAnnotationTextLength + 1,
                                                 QLatin1Char('a')));
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    QJsonArray emptyStrokes;
    for (int index = 0; index <= offlinepdf::protocol::kMaxAnnotationStrokes; ++index) {
        emptyStrokes.append(QJsonArray{});
    }
    object.insert(QStringLiteral("strokes"), emptyStrokes);
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));

    error.clear();
    object = baseObject();
    object.insert(QStringLiteral("strokes"), QStringLiteral("not an array"));
    QVERIFY(!offlinepdf::protocol::parseAnnotationPayload(rawJson(object), decoded, &error));
}

void ProtocolTest::roundTripsAnnotationListPayload()
{
    offlinepdf::protocol::Annotation first;
    first.pageIndex = 0;
    first.type = offlinepdf::protocol::AnnotationType::Underline;
    first.rect = offlinepdf::protocol::AnnotationRect{1.0, 2.0, 30.0, 4.0};
    first.color = offlinepdf::protocol::AnnotationColor{220, 38, 38, 255};
    first.borderWidth = 1.0;

    offlinepdf::protocol::Annotation second;
    second.pageIndex = 1;
    second.type = offlinepdf::protocol::AnnotationType::Text;
    second.rect = offlinepdf::protocol::AnnotationRect{10.0, 10.0, 30.0, 30.0};
    second.color = offlinepdf::protocol::AnnotationColor{255, 220, 0, 255};
    second.borderWidth = 1.0;
    second.text = QStringLiteral("A note");

    const QByteArray payload =
        offlinepdf::protocol::annotationListPayload(QList<offlinepdf::protocol::Annotation>{
            first,
            second,
        });
    QList<offlinepdf::protocol::Annotation> decoded;
    QString error;
    QVERIFY(offlinepdf::protocol::parseAnnotationListPayload(payload, decoded, &error));
    QCOMPARE(decoded.size(), 2);
    QCOMPARE(decoded.at(0).type, offlinepdf::protocol::AnnotationType::Underline);
    QCOMPARE(decoded.at(0).color.green, quint8(38));
    QCOMPARE(decoded.at(1).pageIndex, 1);
    QCOMPARE(decoded.at(1).text, QStringLiteral("A note"));

    QVERIFY(offlinepdf::protocol::parseAnnotationListPayload(
        offlinepdf::protocol::annotationListPayload({}), decoded, &error));
    QVERIFY(decoded.isEmpty());
}

void ProtocolTest::rejectsInvalidAnnotationListPayloads()
{
    QList<offlinepdf::protocol::Annotation> decoded;
    QString error;

    QVERIFY(!offlinepdf::protocol::parseAnnotationListPayload(
        offlinepdf::protocol::encodeJsonObject(QJsonObject{}), decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseAnnotationListPayload(
        rawJson(QJsonObject{{QStringLiteral("annotations"), 42}}), decoded, &error));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseAnnotationListPayload(
        rawJson(QJsonObject{{QStringLiteral("annotations"), QJsonArray{42}}}), decoded, &error));

    error.clear();
    QJsonArray tooMany;
    for (int index = 0; index <= offlinepdf::protocol::kMaxAnnotationListCount; ++index) {
        tooMany.append(QJsonObject{});
    }
    QVERIFY(!offlinepdf::protocol::parseAnnotationListPayload(
        rawJson(QJsonObject{{QStringLiteral("annotations"), tooMany}}), decoded, &error));
    QVERIFY(error.contains(QStringLiteral("too many")));
}

void ProtocolTest::roundTripsSaveDocumentPayload()
{
    offlinepdf::protocol::SaveDocumentRequest original;
    original.destination = QStringLiteral("/tmp/saved document.pdf");
    original.overwrite = true;
    original.expectedDestination =
        offlinepdf::protocol::DestinationSnapshot{true, 1234, 1700000000123LL};

    const QByteArray payload = offlinepdf::protocol::saveDocumentPayload(original);
    offlinepdf::protocol::SaveDocumentRequest decoded;
    QString error;
    QVERIFY(offlinepdf::protocol::parseSaveDocumentPayload(payload, decoded, &error));
    QCOMPARE(decoded.destination, original.destination);
    QCOMPARE(decoded.overwrite, true);
    QVERIFY(decoded.expectedDestination.has_value());
    QCOMPARE(decoded.expectedDestination->exists, true);
    QCOMPARE(decoded.expectedDestination->size, 1234);
    QCOMPARE(decoded.expectedDestination->lastModifiedMs, 1700000000123LL);

    offlinepdf::protocol::SaveDocumentRequest minimal;
    minimal.destination = QStringLiteral("/tmp/new.pdf");
    const QByteArray minimalPayload = offlinepdf::protocol::saveDocumentPayload(minimal);
    QVERIFY(offlinepdf::protocol::parseSaveDocumentPayload(minimalPayload, decoded, &error));
    QCOMPARE(decoded.destination, minimal.destination);
    QCOMPARE(decoded.overwrite, false);
    QVERIFY(!decoded.expectedDestination.has_value());

    const QByteArray raw = rawJson(QJsonObject{
        {QStringLiteral("destination"), QStringLiteral("/tmp/new.pdf")},
        {QStringLiteral("expectedDestination"), QJsonValue::Null},
    });
    QVERIFY(offlinepdf::protocol::parseSaveDocumentPayload(raw, decoded, &error));
    QVERIFY(!decoded.expectedDestination.has_value());
}

void ProtocolTest::rejectsInvalidSaveDocumentPayloads()
{
    offlinepdf::protocol::SaveDocumentRequest decoded;
    QString error;

    QVERIFY(!offlinepdf::protocol::parseSaveDocumentPayload(
        offlinepdf::protocol::encodeJsonObject(QJsonObject{}), decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseSaveDocumentPayload(
        rawJson(QJsonObject{{QStringLiteral("destination"), 42}}), decoded, &error));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseSaveDocumentPayload(
        rawJson(QJsonObject{{QStringLiteral("destination"), QString()}}), decoded, &error));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseSaveDocumentPayload(
        offlinepdf::protocol::saveDocumentPayload(offlinepdf::protocol::SaveDocumentRequest{
            QStringLiteral("/tmp/a.pdf") + QChar('\0') + QStringLiteral("b"),
            false,
            std::nullopt,
        }),
        decoded, &error));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseSaveDocumentPayload(
        rawJson(QJsonObject{
            {QStringLiteral("destination"),
             QString(offlinepdf::protocol::kMaxSavePathLength + 1, QLatin1Char('a'))},
        }),
        decoded, &error));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseSaveDocumentPayload(
        rawJson(QJsonObject{
            {QStringLiteral("destination"), QStringLiteral("/tmp/a.pdf")},
            {QStringLiteral("overwrite"), 1},
        }),
        decoded, &error));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseSaveDocumentPayload(
        rawJson(QJsonObject{
            {QStringLiteral("destination"), QStringLiteral("/tmp/a.pdf")},
            {QStringLiteral("expectedDestination"), 1},
        }),
        decoded, &error));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseSaveDocumentPayload(
        rawJson(QJsonObject{
            {QStringLiteral("destination"), QStringLiteral("/tmp/a.pdf")},
            {QStringLiteral("expectedDestination"),
             QJsonObject{{QStringLiteral("size"), 10},
                         {QStringLiteral("lastModifiedMs"), 20}}},
        }),
        decoded, &error));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseSaveDocumentPayload(
        rawJson(QJsonObject{
            {QStringLiteral("destination"), QStringLiteral("/tmp/a.pdf")},
            {QStringLiteral("expectedDestination"),
             QJsonObject{{QStringLiteral("exists"), true},
                         {QStringLiteral("size"), -1},
                         {QStringLiteral("lastModifiedMs"), 20}}},
        }),
        decoded, &error));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseSaveDocumentPayload(
        rawJson(QJsonObject{
            {QStringLiteral("destination"), QStringLiteral("/tmp/a.pdf")},
            {QStringLiteral("expectedDestination"),
             QJsonObject{{QStringLiteral("exists"), true},
                         {QStringLiteral("size"), 1.5},
                         {QStringLiteral("lastModifiedMs"), 20}}},
        }),
        decoded, &error));
}

void ProtocolTest::roundTripsDocumentSavedPayload()
{
    const QString path = QStringLiteral("/tmp/annotated \u00e9.pdf");
    QString decoded;
    QString error;
    QVERIFY(offlinepdf::protocol::parseDocumentSavedPayload(
        offlinepdf::protocol::documentSavedPayload(path), decoded, &error));
    QCOMPARE(decoded, path);
}

void ProtocolTest::rejectsInvalidDocumentSavedPayloads()
{
    QString decoded;
    QString error;

    QVERIFY(!offlinepdf::protocol::parseDocumentSavedPayload(
        offlinepdf::protocol::encodeJsonObject(QJsonObject{}), decoded, &error));
    QVERIFY(!error.isEmpty());

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseDocumentSavedPayload(
        rawJson(QJsonObject{{QStringLiteral("path"), 42}}), decoded, &error));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseDocumentSavedPayload(
        offlinepdf::protocol::documentSavedPayload(QString()), decoded, &error));

    error.clear();
    QVERIFY(!offlinepdf::protocol::parseDocumentSavedPayload(
        offlinepdf::protocol::documentSavedPayload(QStringLiteral("/tmp/a") + QChar('\0')),
        decoded, &error));
}

QTEST_GUILESS_MAIN(ProtocolTest)

#include "ProtocolTest.moc"
