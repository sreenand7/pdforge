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

QTEST_GUILESS_MAIN(ProtocolTest)

#include "ProtocolTest.moc"
