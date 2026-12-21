#include "pdf/Protocol.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QtEndian>

#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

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

std::optional<QByteArray> encodeFrameHeader(const Frame &frame)
{
    if (frame.payload.size() < 0
        || static_cast<quint64>(frame.payload.size()) > kMaxFramePayload) {
        return std::nullopt;
    }

    QByteArray header(kHeaderSize, Qt::Uninitialized);
    std::memcpy(header.data(), kMagic, sizeof(kMagic));
    writeU16(header.data() + 4, frame.version);
    writeU16(header.data() + 6, static_cast<quint16>(frame.type));
    writeU64(header.data() + 8, frame.requestId);
    writeU32(header.data() + 16, static_cast<quint32>(frame.payload.size()));
    return header;
}

std::optional<QByteArray> encodeFrame(const Frame &frame)
{
    const std::optional<QByteArray> header = encodeFrameHeader(frame);
    if (!header.has_value()) {
        return std::nullopt;
    }

    QByteArray encoded(kHeaderSize + frame.payload.size(), Qt::Uninitialized);
    std::memcpy(encoded.data(), header->constData(), kHeaderSize);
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

QByteArray openDocumentPayload(const QString &path)
{
    return encodeJsonObject(QJsonObject{
        {QStringLiteral("path"), path},
    });
}

bool parseOpenDocumentPayload(const QByteArray &payload, QString &path, QString *error)
{
    QJsonObject object;
    if (!decodeJsonObject(payload, object, error)) {
        return false;
    }

    const QJsonValue pathValue = object.value(QStringLiteral("path"));
    if (!pathValue.isString()) {
        setError(error, QStringLiteral("OpenDocument payload requires a string path"));
        return false;
    }

    const QString decodedPath = pathValue.toString();
    if (decodedPath.isEmpty()) {
        setError(error, QStringLiteral("Document path is empty"));
        return false;
    }
    if (decodedPath.contains(QChar('\0'))) {
        setError(error, QStringLiteral("Document path contains a null character"));
        return false;
    }

    path = decodedPath;
    return true;
}

QByteArray documentMetadataPayload(const DocumentMetadata &metadata)
{
    QJsonArray pages;
    for (const PageSize &page : metadata.pages) {
        pages.append(QJsonObject{
            {QStringLiteral("width"), page.width},
            {QStringLiteral("height"), page.height},
        });
    }

    return encodeJsonObject(QJsonObject{
        {QStringLiteral("pageCount"), metadata.pageCount},
        {QStringLiteral("pages"), pages},
    });
}

bool parseDocumentMetadataPayload(const QByteArray &payload, DocumentMetadata &metadata,
                                  QString *error)
{
    QJsonObject object;
    if (!decodeJsonObject(payload, object, error)) {
        return false;
    }

    const QJsonValue pageCountValue = object.value(QStringLiteral("pageCount"));
    if (!pageCountValue.isDouble()) {
        setError(error, QStringLiteral("Document metadata requires a pageCount"));
        return false;
    }

    const double rawPageCount = pageCountValue.toDouble();
    if (!std::isfinite(rawPageCount) || rawPageCount < 0.0
        || rawPageCount > static_cast<double>(std::numeric_limits<int>::max())
        || std::floor(rawPageCount) != rawPageCount) {
        setError(error, QStringLiteral("Document metadata has an invalid pageCount"));
        return false;
    }
    if (rawPageCount > static_cast<double>(kMaxDocumentPages)) {
        setError(error, QStringLiteral("Document metadata exceeds the page count limit"));
        return false;
    }

    const QJsonValue pagesValue = object.value(QStringLiteral("pages"));
    if (!pagesValue.isArray()) {
        setError(error, QStringLiteral("Document metadata requires a pages array"));
        return false;
    }

    const QJsonArray pagesArray = pagesValue.toArray();
    if (pagesArray.size() != static_cast<qsizetype>(rawPageCount)) {
        setError(error, QStringLiteral("Document metadata page count does not match pages"));
        return false;
    }

    DocumentMetadata parsed;
    parsed.pageCount = static_cast<int>(rawPageCount);
    parsed.pages.reserve(pagesArray.size());
    for (const QJsonValue &pageValue : pagesArray) {
        if (!pageValue.isObject()) {
            setError(error, QStringLiteral("Document page metadata must be an object"));
            return false;
        }

        const QJsonObject pageObject = pageValue.toObject();
        const QJsonValue widthValue = pageObject.value(QStringLiteral("width"));
        const QJsonValue heightValue = pageObject.value(QStringLiteral("height"));
        if (!widthValue.isDouble() || !heightValue.isDouble()) {
            setError(error, QStringLiteral("Document page metadata requires numeric dimensions"));
            return false;
        }

        const double width = widthValue.toDouble();
        const double height = heightValue.toDouble();
        if (!std::isfinite(width) || !std::isfinite(height) || width <= 0.0 || height <= 0.0) {
            setError(error, QStringLiteral("Document page dimensions must be positive"));
            return false;
        }

        parsed.pages.append(PageSize{width, height});
    }

    metadata = parsed;
    return true;
}

namespace {

bool readJsonInteger(const QJsonObject &object, const QString &key, int &value, QString *error,
                     const QString &context = QStringLiteral("Render request"))
{
    const QJsonValue jsonValue = object.value(key);
    if (!jsonValue.isDouble()) {
        setError(error, QStringLiteral("%1 requires numeric %2").arg(context, key));
        return false;
    }

    const double rawValue = jsonValue.toDouble();
    if (!std::isfinite(rawValue)
        || rawValue < static_cast<double>(std::numeric_limits<int>::min())
        || rawValue > static_cast<double>(std::numeric_limits<int>::max())
        || std::floor(rawValue) != rawValue) {
        setError(error, QStringLiteral("%1 has an invalid %2").arg(context, key));
        return false;
    }

    value = static_cast<int>(rawValue);
    return true;
}

bool validateTilePlacement(int pageWidth, int pageHeight, int x, int y, int width, int height,
                           QString *error)
{
    if (pageWidth <= 0 || pageHeight <= 0) {
        setError(error, QStringLiteral("Tile page dimensions must be positive"));
        return false;
    }
    if (x < 0 || y < 0) {
        setError(error, QStringLiteral("Tile coordinates must not be negative"));
        return false;
    }
    if (width <= 0 || height <= 0) {
        setError(error, QStringLiteral("Tile dimensions must be positive"));
        return false;
    }
    if (x > pageWidth - width || y > pageHeight - height) {
        setError(error, QStringLiteral("Tile lies outside the page bounds"));
        return false;
    }
    return true;
}

bool validateRenderedTileGeometry(int pageIndex, int pageWidth, int pageHeight, int x, int y,
                                  int width, int height, QString *error)
{
    if (pageIndex < 0) {
        setError(error, QStringLiteral("Rendered tile has an invalid page index"));
        return false;
    }
    if (!validateTilePlacement(pageWidth, pageHeight, x, y, width, height, error)) {
        return false;
    }
    if (pageWidth > kMaxTileCanvasDimension || pageHeight > kMaxTileCanvasDimension) {
        setError(error, QStringLiteral("Rendered tile page dimensions are out of range"));
        return false;
    }
    if (static_cast<qint64>(pageWidth) * pageHeight > kMaxTileCanvasPixels) {
        setError(error, QStringLiteral("Rendered tile page exceeds the canvas pixel limit"));
        return false;
    }
    if (width > kMaxRenderDimension || height > kMaxRenderDimension) {
        setError(error, QStringLiteral("Rendered tile dimensions are out of range"));
        return false;
    }
    if (static_cast<qint64>(width) * height > kMaxRenderPixels) {
        setError(error, QStringLiteral("Rendered tile exceeds the pixel limit"));
        return false;
    }
    return true;
}

bool validateRenderedPage(int pageIndex, int width, int height, int stride, PixelFormat format,
                          qsizetype pixelBytes, QString *error)
{
    if (pageIndex < 0) {
        setError(error, QStringLiteral("Rendered page has an invalid page index"));
        return false;
    }
    if (width <= 0 || height <= 0
        || width > kMaxRenderDimension || height > kMaxRenderDimension) {
        setError(error, QStringLiteral("Rendered page dimensions are out of range"));
        return false;
    }
    if (static_cast<qint64>(width) * height > kMaxRenderPixels) {
        setError(error, QStringLiteral("Rendered page exceeds the pixel limit"));
        return false;
    }
    if (format != PixelFormat::Bgra8888) {
        setError(error, QStringLiteral("Rendered page uses an unsupported pixel format"));
        return false;
    }
    if (stride <= 0 || static_cast<qint64>(stride) < static_cast<qint64>(width) * 4) {
        setError(error, QStringLiteral("Rendered page stride is invalid"));
        return false;
    }

    const qint64 expectedBytes = static_cast<qint64>(stride) * height;
    if (expectedBytes > kMaxRenderPixelBytes
        || expectedBytes > static_cast<qint64>(kMaxFramePayload - kRenderedPageHeaderSize)
        || pixelBytes != expectedBytes) {
        setError(error, QStringLiteral("Rendered page buffer size is invalid"));
        return false;
    }
    return true;
}

bool validateRenderedTile(int pageIndex, int pageWidth, int pageHeight, int x, int y, int width,
                          int height, int stride, PixelFormat format, qsizetype pixelBytes,
                          QString *error)
{
    if (!validateRenderedTileGeometry(pageIndex, pageWidth, pageHeight, x, y, width, height,
                                      error)) {
        return false;
    }
    if (format != PixelFormat::Bgra8888) {
        setError(error, QStringLiteral("Rendered tile uses an unsupported pixel format"));
        return false;
    }
    if (stride <= 0 || static_cast<qint64>(stride) < static_cast<qint64>(width) * 4) {
        setError(error, QStringLiteral("Rendered tile stride is invalid"));
        return false;
    }

    const qint64 expectedBytes = static_cast<qint64>(stride) * height;
    if (expectedBytes > kMaxRenderPixelBytes
        || expectedBytes > static_cast<qint64>(kMaxFramePayload - kRenderedTileHeaderSize)
        || pixelBytes != expectedBytes) {
        setError(error, QStringLiteral("Rendered tile buffer size is invalid"));
        return false;
    }
    return true;
}

} // namespace

QByteArray renderPagePayload(const RenderPageRequest &request)
{
    return encodeJsonObject(QJsonObject{
        {QStringLiteral("pageIndex"), request.pageIndex},
        {QStringLiteral("maxWidth"), request.maxWidth},
        {QStringLiteral("maxHeight"), request.maxHeight},
    });
}

bool parseRenderPagePayload(const QByteArray &payload, RenderPageRequest &request,
                            QString *error)
{
    QJsonObject object;
    if (!decodeJsonObject(payload, object, error)) {
        return false;
    }

    RenderPageRequest parsed;
    if (!readJsonInteger(object, QStringLiteral("pageIndex"), parsed.pageIndex, error)
        || !readJsonInteger(object, QStringLiteral("maxWidth"), parsed.maxWidth, error)
        || !readJsonInteger(object, QStringLiteral("maxHeight"), parsed.maxHeight, error)) {
        return false;
    }
    if (parsed.maxWidth <= 0 || parsed.maxHeight <= 0) {
        setError(error, QStringLiteral("Render request dimensions must be positive"));
        return false;
    }

    request = parsed;
    return true;
}

std::optional<QByteArray> renderedPagePayload(const RenderedImage &image)
{
    return renderedPagePayload(image.pageIndex, image.width, image.height, image.stride,
                               image.format, QByteArrayView(image.pixels));
}

std::optional<QByteArray> renderedPagePayload(int pageIndex, int width, int height, int stride,
                                              PixelFormat format, QByteArrayView pixels)
{
    if (!validateRenderedPage(pageIndex, width, height, stride, format, pixels.size(), nullptr)) {
        return std::nullopt;
    }

    QByteArray payload(kRenderedPageHeaderSize + pixels.size(), Qt::Uninitialized);
    std::memcpy(payload.data(), "IMG1", 4);
    payload[4] = static_cast<char>(format);
    payload[5] = 0;
    payload[6] = 0;
    payload[7] = 0;
    writeU32(payload.data() + 8, static_cast<quint32>(pageIndex));
    writeU32(payload.data() + 12, static_cast<quint32>(width));
    writeU32(payload.data() + 16, static_cast<quint32>(height));
    writeU32(payload.data() + 20, static_cast<quint32>(stride));
    std::memcpy(payload.data() + kRenderedPageHeaderSize, pixels.data(),
                static_cast<size_t>(pixels.size()));
    return payload;
}

bool parseRenderedPagePayload(QByteArray payload, RenderedImage &image, QString *error)
{
    if (payload.size() < kRenderedPageHeaderSize) {
        setError(error, QStringLiteral("Rendered page payload is too short"));
        return false;
    }
    if (std::memcmp(payload.constData(), "IMG1", 4) != 0) {
        setError(error, QStringLiteral("Rendered page payload has an invalid header"));
        return false;
    }
    if (payload.at(5) != 0 || payload.at(6) != 0 || payload.at(7) != 0) {
        setError(error, QStringLiteral("Rendered page payload has invalid reserved bytes"));
        return false;
    }

    const auto rawFormat = static_cast<quint8>(payload.at(4));
    const quint32 rawPageIndex = readU32(payload.constData() + 8);
    const quint32 rawWidth = readU32(payload.constData() + 12);
    const quint32 rawHeight = readU32(payload.constData() + 16);
    const quint32 rawStride = readU32(payload.constData() + 20);
    if (rawFormat != static_cast<quint8>(PixelFormat::Bgra8888)) {
        setError(error, QStringLiteral("Rendered page uses an unsupported pixel format"));
        return false;
    }
    if (rawPageIndex > static_cast<quint32>(std::numeric_limits<int>::max())
        || rawWidth > static_cast<quint32>(std::numeric_limits<int>::max())
        || rawHeight > static_cast<quint32>(std::numeric_limits<int>::max())
        || rawStride > static_cast<quint32>(std::numeric_limits<int>::max())) {
        setError(error, QStringLiteral("Rendered page header is out of range"));
        return false;
    }

    RenderedImage parsed;
    parsed.pageIndex = static_cast<int>(rawPageIndex);
    parsed.width = static_cast<int>(rawWidth);
    parsed.height = static_cast<int>(rawHeight);
    parsed.stride = static_cast<int>(rawStride);
    parsed.format = PixelFormat::Bgra8888;
    if (!validateRenderedPage(parsed.pageIndex, parsed.width, parsed.height, parsed.stride,
                              parsed.format, payload.size() - kRenderedPageHeaderSize, error)) {
        return false;
    }

    payload.remove(0, kRenderedPageHeaderSize);
    parsed.pixels = std::move(payload);
    image = std::move(parsed);
    return true;
}

QByteArray renderTilePayload(const RenderTileRequest &request)
{
    return encodeJsonObject(QJsonObject{
        {QStringLiteral("pageIndex"), request.pageIndex},
        {QStringLiteral("pageWidth"), request.pageWidth},
        {QStringLiteral("pageHeight"), request.pageHeight},
        {QStringLiteral("x"), request.x},
        {QStringLiteral("y"), request.y},
        {QStringLiteral("width"), request.width},
        {QStringLiteral("height"), request.height},
    });
}

bool parseRenderTilePayload(const QByteArray &payload, RenderTileRequest &request,
                            QString *error)
{
    QJsonObject object;
    if (!decodeJsonObject(payload, object, error)) {
        return false;
    }

    const QString context = QStringLiteral("Tile request");
    RenderTileRequest parsed;
    if (!readJsonInteger(object, QStringLiteral("pageIndex"), parsed.pageIndex, error, context)
        || !readJsonInteger(object, QStringLiteral("pageWidth"), parsed.pageWidth, error,
                            context)
        || !readJsonInteger(object, QStringLiteral("pageHeight"), parsed.pageHeight, error,
                            context)
        || !readJsonInteger(object, QStringLiteral("x"), parsed.x, error, context)
        || !readJsonInteger(object, QStringLiteral("y"), parsed.y, error, context)
        || !readJsonInteger(object, QStringLiteral("width"), parsed.width, error, context)
        || !readJsonInteger(object, QStringLiteral("height"), parsed.height, error, context)) {
        return false;
    }
    if (!validateTilePlacement(parsed.pageWidth, parsed.pageHeight, parsed.x, parsed.y,
                               parsed.width, parsed.height, error)) {
        return false;
    }

    request = parsed;
    return true;
}

std::optional<QByteArray> renderedTilePayload(const RenderedTile &tile)
{
    return renderedTilePayload(tile.pageIndex, tile.pageWidth, tile.pageHeight, tile.x, tile.y,
                               tile.width, tile.height, tile.stride, tile.format,
                               QByteArrayView(tile.pixels));
}

std::optional<QByteArray> renderedTilePayload(int pageIndex, int pageWidth, int pageHeight,
                                              int x, int y, int width, int height, int stride,
                                              PixelFormat format, QByteArrayView pixels)
{
    if (!validateRenderedTile(pageIndex, pageWidth, pageHeight, x, y, width, height, stride,
                              format, pixels.size(), nullptr)) {
        return std::nullopt;
    }

    QByteArray payload(kRenderedTileHeaderSize + pixels.size(), Qt::Uninitialized);
    std::memcpy(payload.data(), "TIL1", 4);
    payload[4] = static_cast<char>(format);
    payload[5] = 0;
    payload[6] = 0;
    payload[7] = 0;
    writeU32(payload.data() + 8, static_cast<quint32>(pageIndex));
    writeU32(payload.data() + 12, static_cast<quint32>(x));
    writeU32(payload.data() + 16, static_cast<quint32>(y));
    writeU32(payload.data() + 20, static_cast<quint32>(width));
    writeU32(payload.data() + 24, static_cast<quint32>(height));
    writeU32(payload.data() + 28, static_cast<quint32>(stride));
    writeU32(payload.data() + 32, static_cast<quint32>(pageWidth));
    writeU32(payload.data() + 36, static_cast<quint32>(pageHeight));
    std::memcpy(payload.data() + kRenderedTileHeaderSize, pixels.data(),
                static_cast<size_t>(pixels.size()));
    return payload;
}

bool parseRenderedTilePayload(QByteArray payload, RenderedTile &tile, QString *error)
{
    if (payload.size() < kRenderedTileHeaderSize) {
        setError(error, QStringLiteral("Rendered tile payload is too short"));
        return false;
    }
    if (std::memcmp(payload.constData(), "TIL1", 4) != 0) {
        setError(error, QStringLiteral("Rendered tile payload has an invalid header"));
        return false;
    }
    if (payload.at(5) != 0 || payload.at(6) != 0 || payload.at(7) != 0) {
        setError(error, QStringLiteral("Rendered tile payload has invalid reserved bytes"));
        return false;
    }

    const auto rawFormat = static_cast<quint8>(payload.at(4));
    const quint32 rawPageIndex = readU32(payload.constData() + 8);
    const quint32 rawX = readU32(payload.constData() + 12);
    const quint32 rawY = readU32(payload.constData() + 16);
    const quint32 rawWidth = readU32(payload.constData() + 20);
    const quint32 rawHeight = readU32(payload.constData() + 24);
    const quint32 rawStride = readU32(payload.constData() + 28);
    const quint32 rawPageWidth = readU32(payload.constData() + 32);
    const quint32 rawPageHeight = readU32(payload.constData() + 36);
    if (rawFormat != static_cast<quint8>(PixelFormat::Bgra8888)) {
        setError(error, QStringLiteral("Rendered tile uses an unsupported pixel format"));
        return false;
    }
    if (rawPageIndex > static_cast<quint32>(std::numeric_limits<int>::max())
        || rawX > static_cast<quint32>(std::numeric_limits<int>::max())
        || rawY > static_cast<quint32>(std::numeric_limits<int>::max())
        || rawWidth > static_cast<quint32>(std::numeric_limits<int>::max())
        || rawHeight > static_cast<quint32>(std::numeric_limits<int>::max())
        || rawStride > static_cast<quint32>(std::numeric_limits<int>::max())
        || rawPageWidth > static_cast<quint32>(std::numeric_limits<int>::max())
        || rawPageHeight > static_cast<quint32>(std::numeric_limits<int>::max())) {
        setError(error, QStringLiteral("Rendered tile header is out of range"));
        return false;
    }

    RenderedTile parsed;
    parsed.pageIndex = static_cast<int>(rawPageIndex);
    parsed.pageWidth = static_cast<int>(rawPageWidth);
    parsed.pageHeight = static_cast<int>(rawPageHeight);
    parsed.x = static_cast<int>(rawX);
    parsed.y = static_cast<int>(rawY);
    parsed.width = static_cast<int>(rawWidth);
    parsed.height = static_cast<int>(rawHeight);
    parsed.stride = static_cast<int>(rawStride);
    parsed.format = PixelFormat::Bgra8888;
    if (!validateRenderedTile(parsed.pageIndex, parsed.pageWidth, parsed.pageHeight, parsed.x,
                              parsed.y, parsed.width, parsed.height, parsed.stride,
                              parsed.format,
                              payload.size() - kRenderedTileHeaderSize, error)) {
        return false;
    }

    payload.remove(0, kRenderedTileHeaderSize);
    parsed.pixels = std::move(payload);
    tile = std::move(parsed);
    return true;
}

} // namespace offlinepdf::protocol
