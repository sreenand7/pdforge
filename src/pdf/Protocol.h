#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <optional>

namespace offlinepdf::protocol {

inline constexpr quint16 kVersion = 1;
inline constexpr quint32 kMaxFramePayload = 64U * 1024U * 1024U;
inline constexpr qsizetype kMaxJsonPayload = 1024 * 1024;
inline constexpr qsizetype kHeaderSize = 20;

enum class MessageType : quint16 {
    Handshake = 1,
    HandshakeAck = 2,
    Ping = 3,
    Pong = 4,
    Shutdown = 5,
    ShutdownAck = 6,
    Error = 7,
};

struct Frame {
    quint16 version = kVersion;
    MessageType type = MessageType::Error;
    quint64 requestId = 0;
    QByteArray payload;
};

std::optional<QByteArray> encodeFrame(const Frame &frame);

class FrameReader
{
public:
    enum class Result {
        FrameReady,
        NeedMoreData,
        Invalid,
    };

    bool append(const QByteArray &data, QString *error = nullptr);
    Result read(Frame &frame, QString *error = nullptr);
    void clear();

private:
    QByteArray buffer_;
};

QByteArray encodeJsonObject(const QJsonObject &object);
bool decodeJsonObject(const QByteArray &payload, QJsonObject &object, QString *error = nullptr);

QByteArray errorPayload(const QString &code, const QString &message);
bool parseErrorPayload(const QByteArray &payload, QString &code, QString &message);

} // namespace offlinepdf::protocol
