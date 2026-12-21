#include "pdf/Protocol.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QtEndian>

#include <array>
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

namespace {

bool readJsonNumber(const QJsonObject &object, const QString &key, double &value, QString *error,
                    const QString &context)
{
    const QJsonValue jsonValue = object.value(key);
    if (!jsonValue.isDouble()) {
        setError(error, QStringLiteral("%1 requires numeric %2").arg(context, key));
        return false;
    }

    const double rawValue = jsonValue.toDouble();
    if (!std::isfinite(rawValue)) {
        setError(error, QStringLiteral("%1 has a non-finite %2").arg(context, key));
        return false;
    }
    value = rawValue;
    return true;
}

bool readBoundedNumber(const QJsonObject &object, const QString &key, double &value,
                       double minimum, double maximum, QString *error, const QString &context)
{
    if (!readJsonNumber(object, key, value, error, context)) {
        return false;
    }
    if (value < minimum || value > maximum) {
        setError(error, QStringLiteral("%1 has an out-of-range %2").arg(context, key));
        return false;
    }
    return true;
}

bool readJsonInteger64(const QJsonObject &object, const QString &key, qint64 &value,
                       QString *error, const QString &context)
{
    const QJsonValue jsonValue = object.value(key);
    if (!jsonValue.isDouble()) {
        setError(error, QStringLiteral("%1 requires numeric %2").arg(context, key));
        return false;
    }

    const double rawValue = jsonValue.toDouble();
    if (!std::isfinite(rawValue) || std::floor(rawValue) != rawValue
        || rawValue < -static_cast<double>(kMaxJsonInteger)
        || rawValue > static_cast<double>(kMaxJsonInteger)) {
        setError(error, QStringLiteral("%1 has an invalid %2").arg(context, key));
        return false;
    }
    value = static_cast<qint64>(rawValue);
    return true;
}

bool readCoordinatedNumber(const QJsonObject &object, const QString &key, double &value,
                           QString *error, const QString &context)
{
    return readBoundedNumber(object, key, value, -kMaxAnnotationCoordinate,
                             kMaxAnnotationCoordinate, error, context);
}

bool parseAnnotationRect(const QJsonValue &value, AnnotationRect &rect, QString *error)
{
    if (!value.isObject()) {
        setError(error, QStringLiteral("Annotation rect must be an object"));
        return false;
    }
    const QJsonObject object = value.toObject();
    const QString context = QStringLiteral("Annotation rect");
    AnnotationRect parsed;
    if (!readCoordinatedNumber(object, QStringLiteral("left"), parsed.left, error, context)
        || !readCoordinatedNumber(object, QStringLiteral("bottom"), parsed.bottom, error, context)
        || !readCoordinatedNumber(object, QStringLiteral("right"), parsed.right, error, context)
        || !readCoordinatedNumber(object, QStringLiteral("top"), parsed.top, error, context)) {
        return false;
    }
    if (parsed.left > parsed.right || parsed.bottom > parsed.top) {
        setError(error, QStringLiteral("Annotation rect is inverted"));
        return false;
    }
    rect = parsed;
    return true;
}

bool parseAnnotationColor(const QJsonValue &value, AnnotationColor &color, QString *error)
{
    if (!value.isObject()) {
        setError(error, QStringLiteral("Annotation color must be an object"));
        return false;
    }
    const QJsonObject object = value.toObject();
    const QString context = QStringLiteral("Annotation color");
    AnnotationColor parsed;
    const std::array<std::pair<const char *, quint8 *>, 4> channels = {{
        {"red", &parsed.red},
        {"green", &parsed.green},
        {"blue", &parsed.blue},
        {"alpha", &parsed.alpha},
    }};
    for (const auto &[key, destination] : channels) {
        double channel = 0.0;
        if (!readBoundedNumber(object, QString::fromLatin1(key), channel, 0.0, 255.0, error,
                               context)) {
            return false;
        }
        if (std::floor(channel) != channel) {
            setError(error, QStringLiteral("Annotation color channels must be integers"));
            return false;
        }
        *destination = static_cast<quint8>(channel);
    }
    color = parsed;
    return true;
}

bool parseAnnotationPoint(const QJsonValue &value, AnnotationPoint &point, QString *error)
{
    if (!value.isObject()) {
        setError(error, QStringLiteral("Annotation point must be an object"));
        return false;
    }
    const QJsonObject object = value.toObject();
    const QString context = QStringLiteral("Annotation point");
    AnnotationPoint parsed;
    if (!readCoordinatedNumber(object, QStringLiteral("x"), parsed.x, error, context)
        || !readCoordinatedNumber(object, QStringLiteral("y"), parsed.y, error, context)) {
        return false;
    }
    point = parsed;
    return true;
}

bool validateAnnotation(const Annotation &annotation, QString *error)
{
    if (annotation.pageIndex < 0) {
        setError(error, QStringLiteral("Annotation page index must not be negative"));
        return false;
    }
    switch (annotation.type) {
    case AnnotationType::Highlight:
    case AnnotationType::Underline:
    case AnnotationType::Ink:
    case AnnotationType::Text:
        break;
    default:
        setError(error, QStringLiteral("Annotation type is invalid"));
        return false;
    }

    const AnnotationRect &rect = annotation.rect;
    const std::array<double, 4> coordinates = {rect.left, rect.bottom, rect.right, rect.top};
    for (const double coordinate : coordinates) {
        if (!std::isfinite(coordinate) || std::abs(coordinate) > kMaxAnnotationCoordinate) {
            setError(error, QStringLiteral("Annotation rectangle is out of range"));
            return false;
        }
    }
    if (rect.left > rect.right || rect.bottom > rect.top) {
        setError(error, QStringLiteral("Annotation rectangle is inverted"));
        return false;
    }
    if (!(rect.right > rect.left) || !(rect.top > rect.bottom)) {
        setError(error, QStringLiteral("Annotation rectangle must have positive area"));
        return false;
    }
    if (!std::isfinite(annotation.borderWidth) || annotation.borderWidth <= 0.0
        || annotation.borderWidth > kMaxAnnotationBorderWidth) {
        setError(error, QStringLiteral("Annotation border width is out of range"));
        return false;
    }
    if (annotation.text.size() > kMaxAnnotationTextLength) {
        setError(error, QStringLiteral("Annotation text exceeds the maximum length"));
        return false;
    }
    if (annotation.text.contains(QChar('\0'))) {
        setError(error, QStringLiteral("Annotation text contains a null character"));
        return false;
    }
    if (annotation.strokes.size() > kMaxAnnotationStrokes) {
        setError(error, QStringLiteral("Annotation has too many strokes"));
        return false;
    }

    qsizetype totalPoints = 0;
    for (const QList<AnnotationPoint> &stroke : annotation.strokes) {
        if (stroke.isEmpty() || stroke.size() > kMaxAnnotationPointsPerStroke) {
            setError(error, QStringLiteral("Annotation stroke has an invalid point count"));
            return false;
        }
        totalPoints += stroke.size();
        if (totalPoints > kMaxAnnotationTotalPoints) {
            setError(error, QStringLiteral("Annotation has too many points"));
            return false;
        }
        for (const AnnotationPoint &point : stroke) {
            if (!std::isfinite(point.x) || !std::isfinite(point.y)
                || std::abs(point.x) > kMaxAnnotationCoordinate
                || std::abs(point.y) > kMaxAnnotationCoordinate) {
                setError(error, QStringLiteral("Annotation point is out of range"));
                return false;
            }
        }
    }

    if (annotation.type == AnnotationType::Ink) {
        if (annotation.strokes.isEmpty()) {
            setError(error, QStringLiteral("Ink annotation requires at least one stroke"));
            return false;
        }
        constexpr double tolerance = 1.0e-4;
        for (const QList<AnnotationPoint> &stroke : annotation.strokes) {
            if (stroke.size() < 2) {
                setError(error, QStringLiteral("Ink strokes require at least two points"));
                return false;
            }
            for (const AnnotationPoint &point : stroke) {
                if (point.x < rect.left - tolerance || point.x > rect.right + tolerance
                    || point.y < rect.bottom - tolerance || point.y > rect.top + tolerance) {
                    setError(error,
                             QStringLiteral("Ink points must lie within the annotation rectangle"));
                    return false;
                }
            }
        }
    } else if (!annotation.strokes.isEmpty()) {
        setError(error, QStringLiteral("Only ink annotations may contain strokes"));
        return false;
    }

    if (annotation.type == AnnotationType::Text && annotation.text.trimmed().isEmpty()) {
        setError(error, QStringLiteral("Text annotations require non-empty text"));
        return false;
    }
    if (annotation.type != AnnotationType::Text && !annotation.text.isEmpty()) {
        setError(error, QStringLiteral("Only text annotations may contain text"));
        return false;
    }
    return true;
}

QJsonObject annotationToJson(const Annotation &annotation)
{
    QJsonArray strokes;
    for (const QList<AnnotationPoint> &stroke : annotation.strokes) {
        QJsonArray points;
        for (const AnnotationPoint &point : stroke) {
            points.append(QJsonObject{
                {QStringLiteral("x"), point.x},
                {QStringLiteral("y"), point.y},
            });
        }
        strokes.append(points);
    }

    return QJsonObject{
        {QStringLiteral("pageIndex"), annotation.pageIndex},
        {QStringLiteral("type"), static_cast<int>(annotation.type)},
        {QStringLiteral("rect"),
         QJsonObject{
             {QStringLiteral("left"), annotation.rect.left},
             {QStringLiteral("bottom"), annotation.rect.bottom},
             {QStringLiteral("right"), annotation.rect.right},
             {QStringLiteral("top"), annotation.rect.top},
         }},
        {QStringLiteral("color"),
         QJsonObject{
             {QStringLiteral("red"), static_cast<int>(annotation.color.red)},
             {QStringLiteral("green"), static_cast<int>(annotation.color.green)},
             {QStringLiteral("blue"), static_cast<int>(annotation.color.blue)},
             {QStringLiteral("alpha"), static_cast<int>(annotation.color.alpha)},
         }},
        {QStringLiteral("borderWidth"), annotation.borderWidth},
        {QStringLiteral("strokes"), strokes},
        {QStringLiteral("text"), annotation.text},
    };
}

bool parseAnnotationObject(const QJsonObject &object, Annotation &annotation, QString *error)
{
    const QString context = QStringLiteral("Annotation");
    Annotation parsed;
    if (!readJsonInteger(object, QStringLiteral("pageIndex"), parsed.pageIndex, error, context)) {
        return false;
    }

    double typeValue = 0.0;
    if (!readBoundedNumber(object, QStringLiteral("type"), typeValue, 1.0, 4.0, error,
                           context)) {
        return false;
    }
    if (std::floor(typeValue) != typeValue) {
        setError(error, QStringLiteral("Annotation type must be an integer"));
        return false;
    }
    parsed.type = static_cast<AnnotationType>(static_cast<int>(typeValue));

    if (!parseAnnotationRect(object.value(QStringLiteral("rect")), parsed.rect, error)) {
        return false;
    }
    if (!parseAnnotationColor(object.value(QStringLiteral("color")), parsed.color, error)) {
        return false;
    }
    if (!readBoundedNumber(object, QStringLiteral("borderWidth"), parsed.borderWidth, 1.0e-6,
                           kMaxAnnotationBorderWidth, error, context)) {
        return false;
    }

    const QJsonValue strokesValue = object.value(QStringLiteral("strokes"));
    if (!strokesValue.isUndefined()) {
        if (!strokesValue.isArray()) {
            setError(error, QStringLiteral("Annotation strokes must be an array"));
            return false;
        }
        const QJsonArray strokesArray = strokesValue.toArray();
        if (strokesArray.size() > kMaxAnnotationStrokes) {
            setError(error, QStringLiteral("Annotation has too many strokes"));
            return false;
        }
        qsizetype totalPoints = 0;
        parsed.strokes.reserve(strokesArray.size());
        for (const QJsonValue &strokeValue : strokesArray) {
            if (!strokeValue.isArray()) {
                setError(error, QStringLiteral("Annotation stroke must be an array"));
                return false;
            }
            const QJsonArray pointsArray = strokeValue.toArray();
            if (pointsArray.size() > kMaxAnnotationPointsPerStroke) {
                setError(error, QStringLiteral("Annotation stroke has too many points"));
                return false;
            }
            totalPoints += pointsArray.size();
            if (totalPoints > kMaxAnnotationTotalPoints) {
                setError(error, QStringLiteral("Annotation has too many points"));
                return false;
            }
            QList<AnnotationPoint> points;
            points.reserve(pointsArray.size());
            for (const QJsonValue &pointValue : pointsArray) {
                AnnotationPoint point;
                if (!parseAnnotationPoint(pointValue, point, error)) {
                    return false;
                }
                points.append(point);
            }
            parsed.strokes.append(std::move(points));
        }
    }

    const QJsonValue textValue = object.value(QStringLiteral("text"));
    if (!textValue.isUndefined()) {
        if (!textValue.isString()) {
            setError(error, QStringLiteral("Annotation text must be a string"));
            return false;
        }
        parsed.text = textValue.toString();
    }

    if (!validateAnnotation(parsed, error)) {
        return false;
    }
    annotation = std::move(parsed);
    return true;
}

} // namespace

QByteArray createAnnotationPayload(const Annotation &annotation)
{
    return annotationPayload(annotation);
}

bool parseCreateAnnotationPayload(const QByteArray &payload, Annotation &annotation,
                                  QString *error)
{
    return parseAnnotationPayload(payload, annotation, error);
}

QByteArray annotationPayload(const Annotation &annotation)
{
    return encodeJsonObject(annotationToJson(annotation));
}

bool parseAnnotationPayload(const QByteArray &payload, Annotation &annotation, QString *error)
{
    QJsonObject object;
    if (!decodeJsonObject(payload, object, error)) {
        return false;
    }
    return parseAnnotationObject(object, annotation, error);
}

QByteArray annotationListPayload(const QList<Annotation> &annotations)
{
    QJsonArray array;
    for (const Annotation &annotation : annotations) {
        array.append(annotationToJson(annotation));
    }
    return encodeJsonObject(QJsonObject{
        {QStringLiteral("annotations"), array},
    });
}

bool parseAnnotationListPayload(const QByteArray &payload, QList<Annotation> &annotations,
                                QString *error)
{
    QJsonObject object;
    if (!decodeJsonObject(payload, object, error)) {
        return false;
    }
    const QJsonValue annotationsValue = object.value(QStringLiteral("annotations"));
    if (!annotationsValue.isArray()) {
        setError(error, QStringLiteral("Annotation list requires an annotations array"));
        return false;
    }
    const QJsonArray array = annotationsValue.toArray();
    if (array.size() > kMaxAnnotationListCount) {
        setError(error, QStringLiteral("Annotation list has too many entries"));
        return false;
    }
    QList<Annotation> parsed;
    parsed.reserve(array.size());
    for (const QJsonValue &entry : array) {
        if (!entry.isObject()) {
            setError(error, QStringLiteral("Annotation list entries must be objects"));
            return false;
        }
        Annotation annotation;
        if (!parseAnnotationObject(entry.toObject(), annotation, error)) {
            return false;
        }
        parsed.append(std::move(annotation));
    }
    annotations = std::move(parsed);
    return true;
}

QByteArray saveDocumentPayload(const SaveDocumentRequest &request)
{
    QJsonObject object{
        {QStringLiteral("destination"), request.destination},
        {QStringLiteral("overwrite"), request.overwrite},
    };
    if (request.expectedDestination.has_value()) {
        const DestinationSnapshot &snapshot = *request.expectedDestination;
        object.insert(QStringLiteral("expectedDestination"),
                      QJsonObject{
                          {QStringLiteral("exists"), snapshot.exists},
                          {QStringLiteral("size"), static_cast<double>(snapshot.size)},
                          {QStringLiteral("lastModifiedMs"),
                           static_cast<double>(snapshot.lastModifiedMs)},
                      });
    }
    return encodeJsonObject(object);
}

bool parseSaveDocumentPayload(const QByteArray &payload, SaveDocumentRequest &request,
                              QString *error)
{
    QJsonObject object;
    if (!decodeJsonObject(payload, object, error)) {
        return false;
    }

    const QJsonValue destinationValue = object.value(QStringLiteral("destination"));
    if (!destinationValue.isString()) {
        setError(error, QStringLiteral("SaveDocument requires a string destination"));
        return false;
    }
    const QString destination = destinationValue.toString();
    if (destination.isEmpty()) {
        setError(error, QStringLiteral("Save destination is empty"));
        return false;
    }
    if (destination.contains(QChar('\0'))) {
        setError(error, QStringLiteral("Save destination contains a null character"));
        return false;
    }
    if (destination.size() > kMaxSavePathLength) {
        setError(error, QStringLiteral("Save destination exceeds the maximum length"));
        return false;
    }

    SaveDocumentRequest parsed;
    parsed.destination = destination;

    const QJsonValue overwriteValue = object.value(QStringLiteral("overwrite"));
    if (!overwriteValue.isUndefined()) {
        if (!overwriteValue.isBool()) {
            setError(error, QStringLiteral("Save overwrite flag must be a boolean"));
            return false;
        }
        parsed.overwrite = overwriteValue.toBool();
    }

    const QJsonValue expectedValue = object.value(QStringLiteral("expectedDestination"));
    if (!expectedValue.isUndefined() && !expectedValue.isNull()) {
        if (!expectedValue.isObject()) {
            setError(error, QStringLiteral("Save expected destination must be an object"));
            return false;
        }
        const QJsonObject expectedObject = expectedValue.toObject();
        const QString context = QStringLiteral("Expected destination");
        const QJsonValue existsValue = expectedObject.value(QStringLiteral("exists"));
        if (!existsValue.isBool()) {
            setError(error, QStringLiteral("Expected destination requires a boolean exists"));
            return false;
        }
        DestinationSnapshot snapshot;
        snapshot.exists = existsValue.toBool();
        if (!readJsonInteger64(expectedObject, QStringLiteral("size"), snapshot.size, error,
                               context)
            || !readJsonInteger64(expectedObject, QStringLiteral("lastModifiedMs"),
                                  snapshot.lastModifiedMs, error, context)) {
            return false;
        }
        if (snapshot.size < 0) {
            setError(error, QStringLiteral("Expected destination size must not be negative"));
            return false;
        }
        parsed.expectedDestination = snapshot;
    }

    request = std::move(parsed);
    return true;
}

QByteArray documentSavedPayload(const QString &path)
{
    return encodeJsonObject(QJsonObject{
        {QStringLiteral("path"), path},
    });
}

bool parseDocumentSavedPayload(const QByteArray &payload, QString &path, QString *error)
{
    QJsonObject object;
    if (!decodeJsonObject(payload, object, error)) {
        return false;
    }
    const QJsonValue pathValue = object.value(QStringLiteral("path"));
    if (!pathValue.isString() || pathValue.toString().isEmpty()
        || pathValue.toString().contains(QChar('\0'))) {
        setError(error, QStringLiteral("DocumentSaved payload requires a valid path"));
        return false;
    }
    path = pathValue.toString();
    return true;
}

} // namespace offlinepdf::protocol
