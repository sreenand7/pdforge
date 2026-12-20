#include "pdf/Protocol.h"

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
        {QStringLiteral("name"), QStringLiteral("offline-pdf")},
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

QTEST_GUILESS_MAIN(ProtocolTest)

#include "ProtocolTest.moc"
