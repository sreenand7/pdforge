#include "pdf/Protocol.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QtEndian>

#include <cstring>

namespace offlinepdf::protocol {

namespace {

constexpr char kMagic[4] = {'O', 'P', 'D', 'F'};

quint16 readU16(const char *data)
{
    return qFromBigEndian<quint16>(data);
}

quint32 readU32(const char *data)
{
    return qFromBigEndian<quint32>(data);
}

quint64 readU64(const char *data)
{
    return qFromBigEndian<quint64>(data);
}

void writeU16(char *data, quint16 value)
{
    qToBigEndian(value, data);
}

void writeU32(char *data, quint32 value)
{
    qToBigEndian(value, data);
}

void writeU64(char *data, quint64 value)
{
    qToBigEndian(value, data);
}

void setError(QString *error, const QString &message)
{
    if (error != nullptr) {
        *error = message;
    }
}

} // namespace

std::optional<QByteArray> encodeFrame(const Frame &frame)
{
    if (frame.payload.size() < 0
        || static_cast<quint64>(frame.payload.size()) > kMaxFramePayload) {
        return std::nullopt;
    }

    QByteArray encoded(kHeaderSize + frame.payload.size(), Qt::Uninitialized);
    std::memcpy(encoded.data(), kMagic, sizeof(kMagic));
    writeU16(encoded.data() + 4, frame.version);
    writeU16(encoded.data() + 6, static_cast<quint16>(frame.type));
    writeU64(encoded.data() + 8, frame.requestId);
    writeU32(encoded.data() + 16, static_cast<quint32>(frame.payload.size()));
    std::memcpy(encoded.data() + kHeaderSize, frame.payload.constData(), frame.payload.size());
    return encoded;
}

bool FrameReader::append(const QByteArray &data, QString *error)
{
    const qsizetype limit = kHeaderSize + static_cast<qsizetype>(kMaxFramePayload);
    if (data.size() > limit || buffer_.size() > limit - data.size()) {
        setError(error, QStringLiteral("Incoming frame exceeds the maximum size"));
        return false;
    }

    buffer_.append(data);
    return true;
}

FrameReader::Result FrameReader::read(Frame &frame, QString *error)
{
    if (buffer_.size() < 4) {
        return Result::NeedMoreData;
    }
    if (std::memcmp(buffer_.constData(), kMagic, sizeof(kMagic)) != 0) {
        setError(error, QStringLiteral("Invalid frame header"));
        return Result::Invalid;
    }
    if (buffer_.size() < kHeaderSize) {
        return Result::NeedMoreData;
    }

    const quint32 payloadLength = readU32(buffer_.constData() + 16);
    if (payloadLength > kMaxFramePayload) {
        setError(error, QStringLiteral("Frame payload exceeds the maximum size"));
        return Result::Invalid;
    }

    const qsizetype frameSize = kHeaderSize + static_cast<qsizetype>(payloadLength);
    if (buffer_.size() < frameSize) {
        return Result::NeedMoreData;
    }

    frame.version = readU16(buffer_.constData() + 4);
    frame.type = static_cast<MessageType>(readU16(buffer_.constData() + 6));
    frame.requestId = readU64(buffer_.constData() + 8);
    frame.payload = buffer_.mid(kHeaderSize, static_cast<qsizetype>(payloadLength));
    buffer_.remove(0, frameSize);
    return Result::FrameReady;
}

void FrameReader::clear()
{
    buffer_.clear();
}

QByteArray encodeJsonObject(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool decodeJsonObject(const QByteArray &payload, QJsonObject &object, QString *error)
{
    if (payload.size() > kMaxJsonPayload) {
        setError(error, QStringLiteral("JSON payload exceeds the maximum size"));
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        setError(error, QStringLiteral("Payload is not a JSON object"));
        return false;
    }

    object = document.object();
    return true;
}

QByteArray errorPayload(const QString &code, const QString &message)
{
    return encodeJsonObject(QJsonObject{
        {QStringLiteral("code"), code},
        {QStringLiteral("message"), message},
    });
}

bool parseErrorPayload(const QByteArray &payload, QString &code, QString &message)
{
    QJsonObject object;
    if (!decodeJsonObject(payload, object)) {
        return false;
    }

    const QJsonValue codeValue = object.value(QStringLiteral("code"));
    const QJsonValue messageValue = object.value(QStringLiteral("message"));
    if (!codeValue.isString() || !messageValue.isString()) {
        return false;
    }

    code = codeValue.toString();
    message = messageValue.toString();
    return true;
}

} // namespace offlinepdf::protocol
