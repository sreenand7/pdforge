#include "pdf/Protocol.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonObject>
#include <QList>
#include <QString>

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <optional>
#include <poll.h>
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

void appendEvent(const QString &line)
{
    const QString path = qEnvironmentVariable("OFFLINE_PDF_TEST_TILE_LOG");
    if (path.isEmpty()) {
        return;
    }
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        file.write(line.toUtf8());
    }
}

QByteArray makeFixtureTilePixels(int pageIndex, int x, int y, int width, int height, int stride)
{
    const quint8 red = static_cast<quint8>(40 + (std::max(0, pageIndex) % 5) * 40);
    const quint8 green = static_cast<quint8>((std::max(0, x) / 512) * 40);
    const quint8 blue = static_cast<quint8>((std::max(0, y) / 512) * 40);
    QByteArray pixels(stride * height, Qt::Uninitialized);
    for (int row = 0; row < height; ++row) {
        char *line = pixels.data() + static_cast<qsizetype>(row) * stride;
        for (int column = 0; column < width; ++column) {
            char *pixel = line + column * 4;
            pixel[0] = static_cast<char>(blue);
            pixel[1] = static_cast<char>(green);
            pixel[2] = static_cast<char>(red);
            pixel[3] = static_cast<char>(0xFF);
        }
    }
    return pixels;
}

int runTileServer(const Frame &handshakeRequest)
{
    if (!writeFrame(Frame{
            offlinepdf::protocol::kVersion,
            MessageType::HandshakeAck,
            handshakeRequest.requestId,
            offlinepdf::protocol::encodeJsonObject(QJsonObject{
                {QStringLiteral("protocolVersion"),
                 static_cast<int>(offlinepdf::protocol::kVersion)},
                {QStringLiteral("workerVersion"), QStringLiteral("fixture")},
            }),
        })) {
        return 1;
    }

    struct ScheduledResponse {
        qint64 dueMs = 0;
        Frame frame;
    };

    const int delayMs = std::max(0, qEnvironmentVariableIntValue("OFFLINE_PDF_TEST_TILE_DELAY_MS"));
    const int firstDelayMs = qEnvironmentVariableIsSet("OFFLINE_PDF_TEST_TILE_FIRST_DELAY_MS")
        ? std::max(0, qEnvironmentVariableIntValue("OFFLINE_PDF_TEST_TILE_FIRST_DELAY_MS"))
        : delayMs;
    QElapsedTimer clock;
    clock.start();
    QList<ScheduledResponse> scheduled;
    FrameReader reader;
    bool firstTileRequest = true;

    const auto schedule = [&](Frame frame, int delay = 0) {
        scheduled.append(ScheduledResponse{clock.elapsed() + delay, std::move(frame)});
    };

    for (;;) {
        qint64 timeoutMs = -1;
        if (!scheduled.isEmpty()) {
            qint64 earliest = scheduled.first().dueMs;
            for (const ScheduledResponse &entry : scheduled) {
                earliest = std::min(earliest, entry.dueMs);
            }
            timeoutMs = std::max<qint64>(0, earliest - clock.elapsed());
        }

        pollfd descriptor{};
        descriptor.fd = STDIN_FILENO;
        descriptor.events = POLLIN;
        const int pollTimeout = timeoutMs < 0
            ? -1
            : static_cast<int>(std::min<qint64>(timeoutMs, 200));
        const int pollResult = ::poll(&descriptor, 1, pollTimeout);
        if (pollResult < 0) {
            if (errno == EINTR) {
                continue;
            }
            return 1;
        }

        if (pollResult > 0 && (descriptor.revents & (POLLIN | POLLHUP)) != 0) {
            std::array<char, 4096> buffer{};
            const ssize_t count = ::read(STDIN_FILENO, buffer.data(), buffer.size());
            if (count <= 0) {
                if (count < 0 && errno == EINTR) {
                    continue;
                }
                return 1;
            }

            QString error;
            if (!reader.append(QByteArray(buffer.data(), static_cast<qsizetype>(count)),
                               &error)) {
                return 1;
            }

            for (;;) {
                Frame incoming;
                QString readError;
                const FrameReader::Result result = reader.read(incoming, &readError);
                if (result == FrameReader::Result::NeedMoreData) {
                    break;
                }
                if (result == FrameReader::Result::Invalid) {
                    return 1;
                }

                switch (incoming.type) {
                case MessageType::Ping:
                    schedule(Frame{offlinepdf::protocol::kVersion, MessageType::Pong,
                                   incoming.requestId, {}});
                    break;
                case MessageType::OpenDocument: {
                    offlinepdf::protocol::DocumentMetadata metadata;
                    metadata.pageCount = 3;
                    metadata.pages = {
                        offlinepdf::protocol::PageSize{400.0, 300.0},
                        offlinepdf::protocol::PageSize{200.0, 400.0},
                        offlinepdf::protocol::PageSize{300.0, 300.0},
                    };
                    schedule(Frame{offlinepdf::protocol::kVersion,
                                   MessageType::DocumentMetadata, incoming.requestId,
                                   offlinepdf::protocol::documentMetadataPayload(metadata)});
                    break;
                }
                case MessageType::CloseDocument:
                    schedule(Frame{offlinepdf::protocol::kVersion,
                                   MessageType::DocumentClosed, incoming.requestId, {}});
                    break;
                case MessageType::RenderTile: {
                    offlinepdf::protocol::RenderTileRequest request;
                    QString parseError;
                    if (!offlinepdf::protocol::parseRenderTilePayload(
                            incoming.payload, request, &parseError)) {
                        schedule(Frame{
                            offlinepdf::protocol::kVersion,
                            MessageType::Error,
                            incoming.requestId,
                            offlinepdf::protocol::errorPayload(QStringLiteral("invalid_payload"),
                                                               parseError),
                        });
                        break;
                    }

                    appendEvent(QStringLiteral("tile %1 %2 %3 %4 %5 %6 %7 %8\n")
                                    .arg(request.pageIndex)
                                    .arg(request.pageWidth)
                                    .arg(request.pageHeight)
                                    .arg(request.x)
                                    .arg(request.y)
                                    .arg(request.width)
                                    .arg(request.height)
                                    .arg(incoming.requestId));

                    offlinepdf::protocol::RenderedTile tile;
                    tile.pageIndex = request.pageIndex;
                    tile.pageWidth = request.pageWidth;
                    tile.pageHeight = request.pageHeight;
                    tile.x = request.x;
                    tile.y = request.y;
                    tile.width = request.width;
                    tile.height = request.height;
                    tile.stride = request.width * 4;
                    tile.format = offlinepdf::protocol::PixelFormat::Bgra8888;
                    tile.pixels = makeFixtureTilePixels(request.pageIndex, request.x,
                                                        request.y, request.width,
                                                        request.height, tile.stride);
                    const std::optional<QByteArray> payload =
                        offlinepdf::protocol::renderedTilePayload(tile);
                    if (!payload.has_value()) {
                        schedule(Frame{
                            offlinepdf::protocol::kVersion,
                            MessageType::Error,
                            incoming.requestId,
                            offlinepdf::protocol::errorPayload(QStringLiteral("render_failed"),
                                                               QStringLiteral("Fixture encode failure")),
                        });
                        break;
                    }
                    const int responseDelayMs = firstTileRequest ? firstDelayMs : delayMs;
                    firstTileRequest = false;
                    schedule(Frame{offlinepdf::protocol::kVersion,
                                   MessageType::RenderedTile, incoming.requestId, *payload},
                             responseDelayMs);
                    break;
                }
                case MessageType::RenderPage:
                    schedule(Frame{
                        offlinepdf::protocol::kVersion,
                        MessageType::Error,
                        incoming.requestId,
                        offlinepdf::protocol::errorPayload(QStringLiteral("render_failed"),
                                                           QStringLiteral("Fixture render failure")),
                    });
                    break;
                case MessageType::Shutdown:
                    writeFrame(Frame{offlinepdf::protocol::kVersion,
                                     MessageType::ShutdownAck, incoming.requestId, {}});
                    return 0;
                default:
                    return 1;
                }
            }
        }

        for (;;) {
            int dueIndex = -1;
            const qint64 now = clock.elapsed();
            for (int index = 0; index < scheduled.size(); ++index) {
                if (scheduled.at(index).dueMs <= now) {
                    if (dueIndex < 0
                        || scheduled.at(index).dueMs < scheduled.at(dueIndex).dueMs) {
                        dueIndex = index;
                    }
                }
            }
            if (dueIndex < 0) {
                break;
            }
            const ScheduledResponse response = scheduled.takeAt(dueIndex);
            if (!writeFrame(response.frame)) {
                return 1;
            }
            if (response.frame.type == MessageType::RenderedTile) {
                appendEvent(QStringLiteral("sent %1\n").arg(response.frame.requestId));
            }
        }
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

    if (mode == QStringLiteral("tile_render")) {
        return runTileServer(*request);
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

    if (mode == QStringLiteral("render_error") || mode == QStringLiteral("render_hang")) {
        const bool hang = mode == QStringLiteral("render_hang");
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
            } else if (incoming->type == MessageType::RenderPage
                       || incoming->type == MessageType::RenderTile) {
                if (hang) {
                    sleepUntilKilled();
                }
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
