#include "pdf/Protocol.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <array>
#include <cerrno>
#include <csignal>
#include <optional>
#include <unistd.h>

namespace {

using offlinepdf::protocol::Frame;
using offlinepdf::protocol::FrameReader;
using offlinepdf::protocol::MessageType;

bool writeAll(int descriptor, const char *data, qsizetype size)
{
    while (size > 0) {
        const ssize_t written = ::write(descriptor, data, static_cast<size_t>(size));
        if (written > 0) {
            data += written;
            size -= written;
        } else if (written < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

bool writeFrame(const Frame &frame)
{
    const std::optional<QByteArray> encoded = offlinepdf::protocol::encodeFrame(frame);
    return encoded.has_value()
        && writeAll(STDOUT_FILENO, encoded->constData(), encoded->size());
}

std::optional<Frame> readFrame(FrameReader &reader)
{
    std::array<char, 4096> buffer{};

    for (;;) {
        Frame frame;
        QString error;
        const FrameReader::Result result = reader.read(frame, &error);
        if (result == FrameReader::Result::FrameReady) {
            return frame;
        }
        if (result == FrameReader::Result::Invalid) {
            return std::nullopt;
        }

        const ssize_t count = ::read(STDIN_FILENO, buffer.data(), buffer.size());
        if (count > 0) {
            if (!reader.append(
                    QByteArray(buffer.data(), static_cast<qsizetype>(count)), &error)) {
                return std::nullopt;
            }
        } else if (count == 0) {
            return std::nullopt;
        } else if (errno != EINTR) {
            return std::nullopt;
        }
    }
}

std::optional<Frame> readFrame()
{
    FrameReader reader;
    return readFrame(reader);
}

void sleepUntilKilled()
{
    for (;;) {
        ::pause();
    }
}

} // namespace

int main()
{
    std::signal(SIGPIPE, SIG_IGN);

    const QString mode = qEnvironmentVariable("OFFLINE_PDF_TEST_WORKER_MODE");

    if (mode == QStringLiteral("silent")) {
        sleepUntilKilled();
    }

    if (mode == QStringLiteral("malformed")) {
        const char garbage[] = "not-a-valid-frame";
        writeAll(STDOUT_FILENO, garbage, sizeof(garbage) - 1);
        sleepUntilKilled();
    }

    const std::optional<Frame> request = readFrame();
    if (!request.has_value() || request->type != MessageType::Handshake) {
        return 1;
    }

    if (mode == QStringLiteral("handshake_then_crash")) {
        writeFrame(Frame{
            offlinepdf::protocol::kVersion,
            MessageType::HandshakeAck,
            request->requestId,
            offlinepdf::protocol::encodeJsonObject(QJsonObject{
                {QStringLiteral("protocolVersion"),
                 static_cast<int>(offlinepdf::protocol::kVersion)},
                {QStringLiteral("workerVersion"), QStringLiteral("fixture")},
            }),
        });
        return 1;
    }

    if (mode == QStringLiteral("bad_version")) {
        writeFrame(Frame{
            99,
            MessageType::HandshakeAck,
            request->requestId,
            offlinepdf::protocol::encodeJsonObject(QJsonObject{
                {QStringLiteral("protocolVersion"), 99},
                {QStringLiteral("workerVersion"), QStringLiteral("fixture")},
            }),
        });
        sleepUntilKilled();
    }

    if (mode == QStringLiteral("error")) {
        writeFrame(Frame{
            offlinepdf::protocol::kVersion,
            MessageType::Error,
            request->requestId,
            offlinepdf::protocol::errorPayload(
                QStringLiteral("handshake_rejected"), QStringLiteral("Fixture rejected handshake")),
        });
        sleepUntilKilled();
    }

    if (mode == QStringLiteral("render_error")) {
        writeFrame(Frame{
            offlinepdf::protocol::kVersion,
            MessageType::HandshakeAck,
            request->requestId,
            offlinepdf::protocol::encodeJsonObject(QJsonObject{
                {QStringLiteral("protocolVersion"),
                 static_cast<int>(offlinepdf::protocol::kVersion)},
                {QStringLiteral("workerVersion"), QStringLiteral("fixture")},
            }),
        });

        FrameReader reader;
        for (;;) {
            const std::optional<Frame> incoming = readFrame(reader);
            if (!incoming.has_value()) {
                return 1;
            }

            if (incoming->type == MessageType::OpenDocument) {
                offlinepdf::protocol::DocumentMetadata metadata;
                metadata.pageCount = 1;
                metadata.pages = {offlinepdf::protocol::PageSize{100.0, 100.0}};
                writeFrame(Frame{
                    offlinepdf::protocol::kVersion,
                    MessageType::DocumentMetadata,
                    incoming->requestId,
                    offlinepdf::protocol::documentMetadataPayload(metadata),
                });
            } else if (incoming->type == MessageType::RenderPage) {
                writeFrame(Frame{
                    offlinepdf::protocol::kVersion,
                    MessageType::Error,
                    incoming->requestId,
                    offlinepdf::protocol::errorPayload(QStringLiteral("render_failed"),
                                                       QStringLiteral("Fixture render failure")),
                });
            } else if (incoming->type == MessageType::CloseDocument) {
                writeFrame(Frame{
                    offlinepdf::protocol::kVersion,
                    MessageType::DocumentClosed,
                    incoming->requestId,
                    {},
                });
            } else if (incoming->type == MessageType::Shutdown) {
                writeFrame(Frame{
                    offlinepdf::protocol::kVersion,
                    MessageType::ShutdownAck,
                    incoming->requestId,
                    {},
                });
                return 0;
            } else {
                return 1;
            }
        }
    }

    return 1;
}
