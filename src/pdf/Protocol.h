#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QJsonObject>
#include <QList>
#include <QMetaType>
#include <QString>

#include <optional>

namespace offlinepdf::protocol {

inline constexpr quint16 kVersion = 1;
inline constexpr quint32 kMaxFramePayload = 64U * 1024U * 1024U;
inline constexpr qsizetype kMaxJsonPayload = 1024 * 1024;
inline constexpr qsizetype kHeaderSize = 20;
inline constexpr int kMaxDocumentPages = 50000;
inline constexpr int kMaxRenderDimension = 4096;
inline constexpr int kMaxRenderPixels = 8 * 1024 * 1024;
inline constexpr qsizetype kMaxRenderPixelBytes =
    static_cast<qsizetype>(kMaxRenderPixels) * 4;
inline constexpr qsizetype kRenderedPageHeaderSize = 24;
inline constexpr int kMaxTileCanvasDimension = 16384;
inline constexpr qint64 kMaxTileCanvasPixels = 64LL * 1024LL * 1024LL;
inline constexpr qsizetype kRenderedTileHeaderSize = 40;

enum class MessageType : quint16 {
    Handshake = 1,
    HandshakeAck = 2,
    Ping = 3,
    Pong = 4,
    Shutdown = 5,
    ShutdownAck = 6,
    Error = 7,
    OpenDocument = 8,
    DocumentMetadata = 9,
    CloseDocument = 10,
    DocumentClosed = 11,
    RenderPage = 12,
    RenderedPage = 13,
    RenderTile = 14,
    RenderedTile = 15,
};

enum class PixelFormat : quint8 {
    Bgra8888 = 1,
};

struct PageSize {
    double width = 0.0;
    double height = 0.0;
};

struct DocumentMetadata {
    int pageCount = 0;
    QList<PageSize> pages;
};

struct RenderPageRequest {
    int pageIndex = 0;
    int maxWidth = 0;
    int maxHeight = 0;
};

struct RenderedImage {
    int pageIndex = 0;
    int width = 0;
    int height = 0;
    int stride = 0;
    PixelFormat format = PixelFormat::Bgra8888;
    QByteArray pixels;
};

struct RenderTileRequest {
    int pageIndex = 0;
    int pageWidth = 0;
    int pageHeight = 0;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

struct RenderedTile {
    int pageIndex = 0;
    int pageWidth = 0;
    int pageHeight = 0;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int stride = 0;
    PixelFormat format = PixelFormat::Bgra8888;
    QByteArray pixels;
};

struct Frame {
    quint16 version = kVersion;
    MessageType type = MessageType::Error;
    quint64 requestId = 0;
    QByteArray payload;
};

std::optional<QByteArray> encodeFrame(const Frame &frame);
std::optional<QByteArray> encodeFrameHeader(const Frame &frame);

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

QByteArray openDocumentPayload(const QString &path);
bool parseOpenDocumentPayload(const QByteArray &payload, QString &path, QString *error = nullptr);
QByteArray documentMetadataPayload(const DocumentMetadata &metadata);
bool parseDocumentMetadataPayload(const QByteArray &payload, DocumentMetadata &metadata,
                                  QString *error = nullptr);

QByteArray renderPagePayload(const RenderPageRequest &request);
bool parseRenderPagePayload(const QByteArray &payload, RenderPageRequest &request,
                            QString *error = nullptr);
std::optional<QByteArray> renderedPagePayload(const RenderedImage &image);
std::optional<QByteArray> renderedPagePayload(int pageIndex, int width, int height, int stride,
                                              PixelFormat format, QByteArrayView pixels);
bool parseRenderedPagePayload(QByteArray payload, RenderedImage &image,
                              QString *error = nullptr);

QByteArray renderTilePayload(const RenderTileRequest &request);
bool parseRenderTilePayload(const QByteArray &payload, RenderTileRequest &request,
                            QString *error = nullptr);
std::optional<QByteArray> renderedTilePayload(const RenderedTile &tile);
std::optional<QByteArray> renderedTilePayload(int pageIndex, int pageWidth, int pageHeight,
                                              int x, int y, int width, int height, int stride,
                                              PixelFormat format, QByteArrayView pixels);
bool parseRenderedTilePayload(QByteArray payload, RenderedTile &tile,
                              QString *error = nullptr);

} // namespace offlinepdf::protocol

Q_DECLARE_METATYPE(offlinepdf::protocol::DocumentMetadata)
Q_DECLARE_METATYPE(offlinepdf::protocol::RenderedImage)
Q_DECLARE_METATYPE(offlinepdf::protocol::RenderedTile)
