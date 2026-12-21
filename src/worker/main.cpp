#include "pdf/Protocol.h"
#include "worker/PdfiumDocument.h"
#include "worker/PdfiumLibrary.h"
#include "worker/PdfiumSelfTest.h"

#include <QCoreApplication>
#include <QJsonObject>
#include <QJsonValue>
#include <QSocketNotifier>
#include <QString>
#include <QStringList>

#include <array>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace {

using offlinepdf::protocol::Frame;
using offlinepdf::protocol::FrameReader;
using offlinepdf::protocol::MessageType;

void writeDiagnostic(const QString &message)
{
    const QByteArray line = message.toLocal8Bit() + '\n';
    const char *data = line.constData();
    qsizetype remaining = line.size();
    while (remaining > 0) {
        const ssize_t written = ::write(STDERR_FILENO, data, static_cast<size_t>(remaining));
        if (written > 0) {
            data += written;
            remaining -= written;
        } else if (written < 0 && errno == EINTR) {
            continue;
        } else {
            return;
        }
    }
}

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

bool sendFrame(const Frame &frame)
{
    const std::optional<QByteArray> header = offlinepdf::protocol::encodeFrameHeader(frame);
    if (!header.has_value()) {
        return false;
    }
    if (!writeAll(STDOUT_FILENO, header->constData(), header->size())) {
        return false;
    }
    return frame.payload.isEmpty()
        || writeAll(STDOUT_FILENO, frame.payload.constData(), frame.payload.size());
}

bool sendError(quint64 requestId, const QString &code, const QString &message)
{
    return sendFrame(Frame{
        offlinepdf::protocol::kVersion,
        MessageType::Error,
        requestId,
        offlinepdf::protocol::errorPayload(code, message),
    });
}

} // namespace

int main(int argc, char *argv[])
{
    std::signal(SIGPIPE, SIG_IGN);

    QCoreApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("PDForge Worker"));
    QCoreApplication::setApplicationVersion(QStringLiteral(OFFLINE_PDF_VERSION));

    const QStringList arguments = application.arguments();
    if (arguments.size() > 1) {
        if (arguments.size() == 2 && arguments.at(1) == QStringLiteral("--self-test")) {
            offlinepdf::worker::PdfiumLibrary pdfium;
            QString error;
            if (!offlinepdf::worker::runPdfiumSelfTest(&error)) {
                writeDiagnostic(QStringLiteral("PDFium self-test failed: %1").arg(error));
                return 1;
            }
            return 0;
        }
        writeDiagnostic(QStringLiteral("Usage: pdforge-worker [--self-test]"));
        return 2;
    }

    offlinepdf::worker::PdfiumLibrary pdfium;
    offlinepdf::worker::PdfiumDocument document;

    const int flags = fcntl(STDIN_FILENO, F_GETFL);
    if (flags == -1 || fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK) == -1) {
        writeDiagnostic(QStringLiteral("Failed to configure worker input"));
        return 1;
    }

    FrameReader reader;
    bool handshakeComplete = false;
    QSocketNotifier inputNotifier(STDIN_FILENO, QSocketNotifier::Read);
    bool quitRequested = false;

    const auto handleFrame = [&](const Frame &frame) {
        if (frame.version != offlinepdf::protocol::kVersion) {
            sendError(frame.requestId, QStringLiteral("protocol_version"),
                      QStringLiteral("Unsupported protocol version"));
            quitRequested = true;
            application.exit(0);
            return;
        }

        switch (frame.type) {
        case MessageType::Handshake: {
            if (handshakeComplete) {
                sendError(frame.requestId, QStringLiteral("already_handshaken"),
                          QStringLiteral("Handshake has already completed"));
                return;
            }

            QJsonObject payload;
            QString error;
            if (!offlinepdf::protocol::decodeJsonObject(frame.payload, payload, &error)) {
                sendError(frame.requestId, QStringLiteral("invalid_payload"), error);
                return;
            }

            const QJsonValue protocolVersion = payload.value(QStringLiteral("protocolVersion"));
            if (!protocolVersion.isDouble()
                || protocolVersion.toInt() != static_cast<int>(offlinepdf::protocol::kVersion)
                || !payload.value(QStringLiteral("clientVersion")).isString()) {
                sendError(frame.requestId, QStringLiteral("protocol_version"),
                          QStringLiteral("Invalid handshake payload"));
                return;
            }

            const QByteArray ackPayload = offlinepdf::protocol::encodeJsonObject(QJsonObject{
                {QStringLiteral("protocolVersion"),
                 static_cast<int>(offlinepdf::protocol::kVersion)},
                {QStringLiteral("workerVersion"), QStringLiteral(OFFLINE_PDF_VERSION)},
            });
            handshakeComplete = true;
            sendFrame(Frame{
                offlinepdf::protocol::kVersion,
                MessageType::HandshakeAck,
                frame.requestId,
                ackPayload,
            });
            return;
        }
        case MessageType::Ping:
            if (!handshakeComplete) {
                sendError(frame.requestId, QStringLiteral("handshake_required"),
                          QStringLiteral("Handshake is required before other requests"));
                return;
            }
            sendFrame(Frame{
                offlinepdf::protocol::kVersion,
                MessageType::Pong,
                frame.requestId,
                offlinepdf::protocol::encodeJsonObject(QJsonObject{}),
            });
            return;
        case MessageType::OpenDocument: {
            if (!handshakeComplete) {
                sendError(frame.requestId, QStringLiteral("handshake_required"),
                          QStringLiteral("Handshake is required before other requests"));
                return;
            }
            if (document.isOpen()) {
                sendError(frame.requestId, QStringLiteral("document_already_open"),
                          QStringLiteral("Close the current document before opening another."));
                return;
            }

            QString path;
            QString parseError;
            if (!offlinepdf::protocol::parseOpenDocumentPayload(frame.payload, path,
                                                                &parseError)) {
                sendError(frame.requestId, QStringLiteral("invalid_payload"), parseError);
                return;
            }

            offlinepdf::protocol::DocumentMetadata metadata;
            QString errorCode;
            QString errorMessage;
            if (!document.open(path, &metadata, &errorCode, &errorMessage)) {
                sendError(frame.requestId, errorCode, errorMessage);
                return;
            }

            const QByteArray metadataPayload =
                offlinepdf::protocol::documentMetadataPayload(metadata);
            if (metadataPayload.size() > offlinepdf::protocol::kMaxJsonPayload) {
                document.close();
                sendError(frame.requestId, QStringLiteral("resource_limit"),
                          QStringLiteral("The document contains too many pages for its metadata."));
                return;
            }

            sendFrame(Frame{
                offlinepdf::protocol::kVersion,
                MessageType::DocumentMetadata,
                frame.requestId,
                metadataPayload,
            });
            return;
        }
        case MessageType::CloseDocument:
            if (!handshakeComplete) {
                sendError(frame.requestId, QStringLiteral("handshake_required"),
                          QStringLiteral("Handshake is required before other requests"));
                return;
            }
            if (!document.isOpen()) {
                sendError(frame.requestId, QStringLiteral("no_document_open"),
                          QStringLiteral("No document is open."));
                return;
            }
            document.close();
            sendFrame(Frame{
                offlinepdf::protocol::kVersion,
                MessageType::DocumentClosed,
                frame.requestId,
                {},
            });
            return;
        case MessageType::RenderPage: {
            if (!handshakeComplete) {
                sendError(frame.requestId, QStringLiteral("handshake_required"),
                          QStringLiteral("Handshake is required before other requests"));
                return;
            }
            if (!document.isOpen()) {
                sendError(frame.requestId, QStringLiteral("no_document_open"),
                          QStringLiteral("No document is open."));
                return;
            }

            offlinepdf::protocol::RenderPageRequest request;
            QString parseError;
            if (!offlinepdf::protocol::parseRenderPagePayload(frame.payload, request,
                                                              &parseError)) {
                sendError(frame.requestId, QStringLiteral("invalid_payload"), parseError);
                return;
            }

            QByteArray imagePayload;
            QString errorCode;
            QString errorMessage;
            if (!document.renderPage(request.pageIndex, request.maxWidth, request.maxHeight,
                                     &imagePayload, &errorCode, &errorMessage)) {
                sendError(frame.requestId, errorCode, errorMessage);
                return;
            }

            sendFrame(Frame{
                offlinepdf::protocol::kVersion,
                MessageType::RenderedPage,
                frame.requestId,
                imagePayload,
            });
            return;
        }
        case MessageType::RenderTile: {
            if (!handshakeComplete) {
                sendError(frame.requestId, QStringLiteral("handshake_required"),
                          QStringLiteral("Handshake is required before other requests"));
                return;
            }
            if (!document.isOpen()) {
                sendError(frame.requestId, QStringLiteral("no_document_open"),
                          QStringLiteral("No document is open."));
                return;
            }

            offlinepdf::protocol::RenderTileRequest request;
            QString parseError;
            if (!offlinepdf::protocol::parseRenderTilePayload(frame.payload, request,
                                                              &parseError)) {
                sendError(frame.requestId, QStringLiteral("invalid_payload"), parseError);
                return;
            }

            QByteArray tilePayload;
            QString errorCode;
            QString errorMessage;
            if (!document.renderTile(request.pageIndex, request.pageWidth, request.pageHeight,
                                     request.x, request.y, request.width, request.height,
                                     &tilePayload, &errorCode, &errorMessage)) {
                sendError(frame.requestId, errorCode, errorMessage);
                return;
            }

            sendFrame(Frame{
                offlinepdf::protocol::kVersion,
                MessageType::RenderedTile,
                frame.requestId,
                tilePayload,
            });
            return;
        }
        case MessageType::CreateAnnotation: {
            if (!handshakeComplete) {
                sendError(frame.requestId, QStringLiteral("handshake_required"),
                          QStringLiteral("Handshake is required before other requests"));
                return;
            }
            if (!document.isOpen()) {
                sendError(frame.requestId, QStringLiteral("no_document_open"),
                          QStringLiteral("No document is open."));
                return;
            }

            offlinepdf::protocol::Annotation annotation;
            QString parseError;
            if (!offlinepdf::protocol::parseCreateAnnotationPayload(frame.payload, annotation,
                                                                   &parseError)) {
                sendError(frame.requestId, QStringLiteral("invalid_payload"), parseError);
                return;
            }

            QByteArray annotationPayload;
            QString errorCode;
            QString errorMessage;
            if (!document.createAnnotation(annotation, &annotationPayload, &errorCode,
                                           &errorMessage)) {
                sendError(frame.requestId, errorCode, errorMessage);
                return;
            }

            sendFrame(Frame{
                offlinepdf::protocol::kVersion,
                MessageType::AnnotationCreated,
                frame.requestId,
                annotationPayload,
            });
            return;
        }
        case MessageType::ListAnnotations: {
            if (!handshakeComplete) {
                sendError(frame.requestId, QStringLiteral("handshake_required"),
                          QStringLiteral("Handshake is required before other requests"));
                return;
            }
            if (!document.isOpen()) {
                sendError(frame.requestId, QStringLiteral("no_document_open"),
                          QStringLiteral("No document is open."));
                return;
            }

            QByteArray listPayload;
            QString errorCode;
            QString errorMessage;
            if (!document.listAnnotations(&listPayload, &errorCode, &errorMessage)) {
                sendError(frame.requestId, errorCode, errorMessage);
                return;
            }

            sendFrame(Frame{
                offlinepdf::protocol::kVersion,
                MessageType::AnnotationList,
                frame.requestId,
                listPayload,
            });
            return;
        }
        case MessageType::SaveDocument: {
            if (!handshakeComplete) {
                sendError(frame.requestId, QStringLiteral("handshake_required"),
                          QStringLiteral("Handshake is required before other requests"));
                return;
            }
            if (!document.isOpen()) {
                sendError(frame.requestId, QStringLiteral("no_document_open"),
                          QStringLiteral("No document is open."));
                return;
            }

            offlinepdf::protocol::SaveDocumentRequest request;
            QString parseError;
            if (!offlinepdf::protocol::parseSaveDocumentPayload(frame.payload, request,
                                                                &parseError)) {
                sendError(frame.requestId, QStringLiteral("invalid_payload"), parseError);
                return;
            }

            QString savedPath;
            QString errorCode;
            QString errorMessage;
            if (!document.saveDocument(request, &savedPath, &errorCode, &errorMessage)) {
                sendError(frame.requestId, errorCode, errorMessage);
                return;
            }

            sendFrame(Frame{
                offlinepdf::protocol::kVersion,
                MessageType::DocumentSaved,
                frame.requestId,
                offlinepdf::protocol::documentSavedPayload(savedPath),
            });
            return;
        }
        case MessageType::Shutdown:
            if (!handshakeComplete) {
                sendError(frame.requestId, QStringLiteral("handshake_required"),
                          QStringLiteral("Handshake is required before other requests"));
                return;
            }
            document.close();
            sendFrame(Frame{
                offlinepdf::protocol::kVersion,
                MessageType::ShutdownAck,
                frame.requestId,
                {},
            });
            quitRequested = true;
            application.quit();
            return;
        default:
            if (!handshakeComplete) {
                sendError(frame.requestId, QStringLiteral("handshake_required"),
                          QStringLiteral("Handshake is required before other requests"));
                return;
            }
            sendError(frame.requestId, QStringLiteral("unexpected_message"),
                      QStringLiteral("Message type is not valid for the worker"));
            return;
        }
    };

    QObject::connect(&inputNotifier, &QSocketNotifier::activated, &application, [&]() {
        std::array<char, 64 * 1024> buffer{};

        while (!quitRequested) {
            const ssize_t count = ::read(STDIN_FILENO, buffer.data(), buffer.size());
            if (count > 0) {
                QString error;
                if (!reader.append(
                        QByteArray(buffer.data(), static_cast<qsizetype>(count)), &error)) {
                    writeDiagnostic(QStringLiteral("Worker protocol error: %1").arg(error));
                    application.exit(1);
                    return;
                }

                for (;;) {
                    Frame frame;
                    const FrameReader::Result result = reader.read(frame, &error);
                    if (result == FrameReader::Result::NeedMoreData) {
                        break;
                    }
                    if (result == FrameReader::Result::Invalid) {
                        writeDiagnostic(QStringLiteral("Worker protocol error: %1").arg(error));
                        application.exit(1);
                        return;
                    }

                    handleFrame(frame);
                    if (quitRequested) {
                        return;
                    }
                }
            } else if (count == 0) {
                application.quit();
                return;
            } else if (errno == EINTR) {
                continue;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            } else {
                writeDiagnostic(QStringLiteral("Worker input error: %1")
                                    .arg(QString::fromLocal8Bit(std::strerror(errno))));
                application.exit(1);
                return;
            }
        }
    });

    return application.exec();
}
