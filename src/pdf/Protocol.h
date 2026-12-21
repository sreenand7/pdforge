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
inline constexpr int kMaxAnnotationsPerPage = 1024;
inline constexpr int kMaxAnnotationStrokes = 64;
inline constexpr int kMaxAnnotationPointsPerStroke = 4096;
inline constexpr int kMaxAnnotationTotalPoints = 16384;
inline constexpr int kMaxAnnotationTextLength = 4096;
inline constexpr double kMaxAnnotationCoordinate = 1.0e7;
inline constexpr double kMaxAnnotationBorderWidth = 72.0;
inline constexpr int kMaxAnnotationListCount = 4096;
inline constexpr qint64 kMaxJsonInteger = 9007199254740991LL; // 2^53 - 1
inline constexpr int kMaxSavePathLength = 4096;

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
    CreateAnnotation = 16,
    AnnotationCreated = 17,
    ListAnnotations = 18,
    AnnotationList = 19,
    SaveDocument = 20,
    DocumentSaved = 21,
};

enum class PixelFormat : quint8 {
    Bgra8888 = 1,
};

enum class AnnotationType : quint8 {
    Highlight = 1,
    Underline = 2,
    Ink = 3,
    Text = 4,
};

struct AnnotationPoint {
    double x = 0.0;
    double y = 0.0;
};

struct AnnotationRect {
    double left = 0.0;
    double bottom = 0.0;
    double right = 0.0;
    double top = 0.0;
};

struct AnnotationColor {
    quint8 red = 0;
    quint8 green = 0;
    quint8 blue = 0;
    quint8 alpha = 255;
};

struct Annotation {
    int pageIndex = 0;
    AnnotationType type = AnnotationType::Highlight;
    AnnotationRect rect;
    AnnotationColor color;
    double borderWidth = 1.0;
    QList<QList<AnnotationPoint>> strokes;
    QString text;
};

struct DestinationSnapshot {
    bool exists = false;
    qint64 size = 0;
    qint64 lastModifiedMs = 0;
};

struct SaveDocumentRequest {
    QString destination;
    bool overwrite = false;
    std::optional<DestinationSnapshot> expectedDestination;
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

QByteArray createAnnotationPayload(const Annotation &annotation);
bool parseCreateAnnotationPayload(const QByteArray &payload, Annotation &annotation,
                                  QString *error = nullptr);
QByteArray annotationPayload(const Annotation &annotation);
bool parseAnnotationPayload(const QByteArray &payload, Annotation &annotation,
                            QString *error = nullptr);
QByteArray annotationListPayload(const QList<Annotation> &annotations);
bool parseAnnotationListPayload(const QByteArray &payload, QList<Annotation> &annotations,
                                QString *error = nullptr);

QByteArray saveDocumentPayload(const SaveDocumentRequest &request);
bool parseSaveDocumentPayload(const QByteArray &payload, SaveDocumentRequest &request,
                              QString *error = nullptr);
QByteArray documentSavedPayload(const QString &path);
bool parseDocumentSavedPayload(const QByteArray &payload, QString &path,
                               QString *error = nullptr);

} // namespace offlinepdf::protocol

Q_DECLARE_METATYPE(offlinepdf::protocol::DocumentMetadata)
Q_DECLARE_METATYPE(offlinepdf::protocol::RenderedImage)
Q_DECLARE_METATYPE(offlinepdf::protocol::RenderedTile)
Q_DECLARE_METATYPE(offlinepdf::protocol::Annotation)
Q_DECLARE_METATYPE(QList<offlinepdf::protocol::Annotation>)
