#include "worker/PdfiumDocument.h"

#include <QByteArrayView>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QVector>

#include <fpdf_annot.h>
#include <fpdf_save.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <optional>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace offlinepdf::worker {
namespace {

constexpr qsizetype kMaxListedAnnotationPoints = 65536;

void setError(QString *errorCode, QString *errorMessage, const QString &code,
              const QString &message)
{
    if (errorCode != nullptr) {
        *errorCode = code;
    }
    if (errorMessage != nullptr) {
        *errorMessage = message;
    }
}

bool fail(QString *errorCode, QString *errorMessage, const QString &code,
          const QString &message)
{
    setError(errorCode, errorMessage, code, message);
    return false;
}

enum class PathLookup {
    Found,
    Missing,
    Error,
};

PathLookup lookupPath(const QString &path, bool followSymlinks, struct stat *status,
                      int *errorNumber = nullptr)
{
    const QByteArray encoded = QFile::encodeName(path);
    const int result = followSymlinks ? ::stat(encoded.constData(), status)
                                      : ::lstat(encoded.constData(), status);
    if (result == 0) {
        return PathLookup::Found;
    }
    const int error = errno;
    if (error == ENOENT || error == ENOTDIR) {
        return PathLookup::Missing;
    }
    if (errorNumber != nullptr) {
        *errorNumber = error;
    }
    return PathLookup::Error;
}

qint64 modifiedMs(const struct stat &status)
{
    return static_cast<qint64>(status.st_mtim.tv_sec) * 1000
        + static_cast<qint64>(status.st_mtim.tv_nsec) / 1000000;
}

qint64 modifiedNs(const struct stat &status)
{
    return static_cast<qint64>(status.st_mtim.tv_sec) * 1000000000LL
        + static_cast<qint64>(status.st_mtim.tv_nsec);
}

QString errnoCode(int error)
{
    if (error == EACCES || error == EPERM || error == EROFS) {
        return QStringLiteral("permission_denied");
    }
    return QStringLiteral("save_failed");
}

QString errnoMessage(int error, const QString &fallback)
{
    const QString detail = QString::fromLocal8Bit(std::strerror(error));
    return detail.isEmpty() ? fallback : QStringLiteral("%1 (%2)").arg(fallback, detail);
}

bool matchesExpectedDestination(const QString &destination,
                                const protocol::DestinationSnapshot &expected,
                                QString *errorCode, QString *errorMessage)
{
    struct stat status {};
    const PathLookup lookup = lookupPath(destination, false, &status);
    if (lookup == PathLookup::Error) {
        const int error = errno;
        return fail(errorCode, errorMessage, errnoCode(error),
                    errnoMessage(error, QStringLiteral("The destination could not be checked.")));
    }
    if (lookup == PathLookup::Missing) {
        if (expected.exists) {
            return fail(errorCode, errorMessage, QStringLiteral("destination_changed"),
                        QStringLiteral("The destination file disappeared after it was selected."));
        }
        return true;
    }

    if (!expected.exists) {
        return fail(errorCode, errorMessage, QStringLiteral("destination_changed"),
                    QStringLiteral("A file appeared at the destination after it was selected."));
    }
    if (static_cast<qint64>(status.st_size) != expected.size
        || modifiedMs(status) != expected.lastModifiedMs) {
        return fail(errorCode, errorMessage, QStringLiteral("destination_changed"),
                    QStringLiteral("The destination file changed after it was selected."));
    }
    return true;
}

std::u16string toWideString(const QString &text)
{
    std::u16string result(static_cast<size_t>(text.size()), u'\0');
    for (qsizetype index = 0; index < text.size(); ++index) {
        result[static_cast<size_t>(index)] = text.at(index).unicode();
    }
    result.push_back(u'\0');
    return result;
}

FPDF_WIDESTRING wideString(const std::u16string &text)
{
    return reinterpret_cast<const FPDF_WCHAR *>(text.c_str());
}

bool setAnnotString(FPDF_ANNOTATION annotation, const char *key, const QString &value)
{
    const std::u16string wide = toWideString(value);
    return FPDFAnnot_SetStringValue(annotation, key, wideString(wide)) != 0;
}

bool readAnnotString(FPDF_ANNOTATION annotation, const char *key, QString *value)
{
    if (value == nullptr) {
        return false;
    }
    const unsigned long byteLength =
        FPDFAnnot_GetStringValue(annotation, key, nullptr, 0);
    if (byteLength < 2 || (byteLength % 2) != 0 || byteLength > 4UL * 1024UL * 1024UL) {
        return false;
    }
    QVector<FPDF_WCHAR> buffer(static_cast<qsizetype>(byteLength / 2));
    const unsigned long copied =
        FPDFAnnot_GetStringValue(annotation, key, buffer.data(), byteLength);
    if (copied != byteLength) {
        return false;
    }
    qsizetype length = buffer.size();
    while (length > 0 && buffer.at(length - 1) == 0) {
        --length;
    }
    *value = QString::fromUtf16(reinterpret_cast<const char16_t *>(buffer.constData()),
                                length);
    return true;
}

QString formatColor(const protocol::AnnotationColor &color)
{
    return QStringLiteral("%1,%2,%3,%4")
        .arg(static_cast<int>(color.red))
        .arg(static_cast<int>(color.green))
        .arg(static_cast<int>(color.blue))
        .arg(static_cast<int>(color.alpha));
}

bool parseColor(const QString &text, protocol::AnnotationColor *color)
{
    const QStringList parts = text.split(QLatin1Char(','));
    if (parts.size() != 4) {
        return false;
    }
    std::array<int, 4> channels{};
    for (int index = 0; index < 4; ++index) {
        bool ok = false;
        const int value = parts.at(index).trimmed().toInt(&ok);
        if (!ok || value < 0 || value > 255) {
            return false;
        }
        channels[static_cast<size_t>(index)] = value;
    }
    if (color != nullptr) {
        color->red = static_cast<quint8>(channels[0]);
        color->green = static_cast<quint8>(channels[1]);
        color->blue = static_cast<quint8>(channels[2]);
        color->alpha = static_cast<quint8>(channels[3]);
    }
    return true;
}

QString formatNumber(double value)
{
    return QString::number(value, 'g', 15);
}

QString formatRect(const protocol::AnnotationRect &rect)
{
    return QStringLiteral("%1,%2,%3,%4")
        .arg(formatNumber(rect.left), formatNumber(rect.bottom),
             formatNumber(rect.right), formatNumber(rect.top));
}

bool parseRect(const QString &text, protocol::AnnotationRect *rect)
{
    const QStringList parts = text.split(QLatin1Char(','));
    if (parts.size() != 4) {
        return false;
    }
    std::array<double, 4> values{};
    for (int index = 0; index < 4; ++index) {
        bool ok = false;
        const double value = parts.at(index).trimmed().toDouble(&ok);
        if (!ok || !std::isfinite(value)
            || std::abs(value) > protocol::kMaxAnnotationCoordinate) {
            return false;
        }
        values[static_cast<size_t>(index)] = value;
    }
    if (rect != nullptr) {
        rect->left = values[0];
        rect->bottom = values[1];
        rect->right = values[2];
        rect->top = values[3];
    }
    return true;
}

bool rectIsRepresentable(const protocol::AnnotationRect &rect)
{
    const std::array<double, 4> coordinates = {rect.left, rect.bottom, rect.right, rect.top};
    for (const double coordinate : coordinates) {
        if (!std::isfinite(coordinate)
            || std::abs(coordinate) > protocol::kMaxAnnotationCoordinate) {
            return false;
        }
    }
    return rect.right > rect.left && rect.top > rect.bottom;
}

bool parseBorderWidth(const QString &text)
{
    bool ok = false;
    const double value = text.trimmed().toDouble(&ok);
    return ok && std::isfinite(value) && value > 0.0
        && value <= protocol::kMaxAnnotationBorderWidth;
}

double normalizedBorderWidth(double borderWidth)
{
    if (!std::isfinite(borderWidth) || borderWidth <= 0.0) {
        return 1.0;
    }
    return std::min(borderWidth, protocol::kMaxAnnotationBorderWidth);
}

protocol::AnnotationColor defaultColor(protocol::AnnotationType type)
{
    protocol::AnnotationColor color;
    if (type == protocol::AnnotationType::Highlight) {
        color.red = 255;
        color.green = 255;
        color.blue = 0;
        color.alpha = 255;
    } else {
        color.red = 0;
        color.green = 0;
        color.blue = 0;
        color.alpha = 255;
    }
    return color;
}

protocol::AnnotationColor readAnnotationColor(FPDF_ANNOTATION annotation,
                                              protocol::AnnotationType type)
{
    QString metadata;
    protocol::AnnotationColor color;
    if (readAnnotString(annotation, "PDForgeColor", &metadata)
        && parseColor(metadata, &color)) {
        return color;
    }

    unsigned int red = 0;
    unsigned int green = 0;
    unsigned int blue = 0;
    unsigned int alpha = 255;
    if (FPDFAnnot_GetColor(annotation, FPDFANNOT_COLORTYPE_Color, &red, &green, &blue,
                           &alpha)) {
        color.red = static_cast<quint8>(std::clamp(red, 0U, 255U));
        color.green = static_cast<quint8>(std::clamp(green, 0U, 255U));
        color.blue = static_cast<quint8>(std::clamp(blue, 0U, 255U));
        color.alpha = static_cast<quint8>(std::clamp(alpha, 0U, 255U));
        return color;
    }

    // PDFium refuses to read /C once an appearance stream exists. Fall back to
    // standard defaults and the opacity entry so annotations created by other
    // applications remain usable.
    color = defaultColor(type);
    float opacity = 1.0f;
    if (FPDFAnnot_GetNumberValue(annotation, "CA", &opacity)
        && std::isfinite(opacity)) {
        color.alpha = static_cast<quint8>(std::clamp(
            static_cast<int>(std::lround(opacity * 255.0f)), 0, 255));
    }
    return color;
}

double readAnnotationBorderWidth(FPDF_ANNOTATION annotation)
{
    QString metadata;
    if (readAnnotString(annotation, "PDForgeBorder", &metadata)) {
        bool ok = false;
        const double value = metadata.trimmed().toDouble(&ok);
        if (ok && std::isfinite(value) && value > 0.0
            && value <= protocol::kMaxAnnotationBorderWidth) {
            return value;
        }
    }

    float horizontalRadius = 0.0f;
    float verticalRadius = 0.0f;
    float borderWidth = 1.0f;
    if (FPDFAnnot_GetBorder(annotation, &horizontalRadius, &verticalRadius, &borderWidth)) {
        return normalizedBorderWidth(borderWidth);
    }
    return 1.0;
}

bool readMarkupRect(FPDF_ANNOTATION annotation, protocol::AnnotationRect *rect)
{
    QString metadata;
    protocol::AnnotationRect parsed;
    if (readAnnotString(annotation, "PDForgeRect", &metadata)
        && parseRect(metadata, &parsed) && rectIsRepresentable(parsed)) {
        *rect = parsed;
        return true;
    }

    const size_t quadCount = FPDFAnnot_CountAttachmentPoints(annotation);
    if (quadCount > 10000) {
        return false;
    }
    if (quadCount > 0) {
        bool initialized = false;
        protocol::AnnotationRect bounds;
        for (size_t index = 0; index < quadCount; ++index) {
            FS_QUADPOINTSF quad{};
            if (!FPDFAnnot_GetAttachmentPoints(annotation, index, &quad)) {
                return false;
            }
            const std::array<double, 4> xs = {quad.x1, quad.x2, quad.x3, quad.x4};
            const std::array<double, 4> ys = {quad.y1, quad.y2, quad.y3, quad.y4};
            for (int i = 0; i < 4; ++i) {
                if (!std::isfinite(xs[static_cast<size_t>(i)])
                    || !std::isfinite(ys[static_cast<size_t>(i)])) {
                    return false;
                }
                if (!initialized) {
                    bounds = {xs[static_cast<size_t>(i)], ys[static_cast<size_t>(i)],
                              xs[static_cast<size_t>(i)], ys[static_cast<size_t>(i)]};
                    initialized = true;
                } else {
                    bounds.left = std::min(bounds.left, xs[static_cast<size_t>(i)]);
                    bounds.right = std::max(bounds.right, xs[static_cast<size_t>(i)]);
                    bounds.bottom = std::min(bounds.bottom, ys[static_cast<size_t>(i)]);
                    bounds.top = std::max(bounds.top, ys[static_cast<size_t>(i)]);
                }
            }
        }
        if (initialized && rectIsRepresentable(bounds)) {
            *rect = bounds;
            return true;
        }
    }

    FS_RECTF pdfRect{};
    if (!FPDFAnnot_GetRect(annotation, &pdfRect)) {
        return false;
    }
    parsed.left = std::min(pdfRect.left, pdfRect.right);
    parsed.right = std::max(pdfRect.left, pdfRect.right);
    parsed.bottom = std::min(pdfRect.bottom, pdfRect.top);
    parsed.top = std::max(pdfRect.bottom, pdfRect.top);
    if (!rectIsRepresentable(parsed)) {
        return false;
    }
    *rect = parsed;
    return true;
}

bool readPlainRect(FPDF_ANNOTATION annotation, protocol::AnnotationRect *rect)
{
    QString metadata;
    protocol::AnnotationRect parsed;
    if (readAnnotString(annotation, "PDForgeRect", &metadata)
        && parseRect(metadata, &parsed) && rectIsRepresentable(parsed)) {
        *rect = parsed;
        return true;
    }

    FS_RECTF pdfRect{};
    if (!FPDFAnnot_GetRect(annotation, &pdfRect)) {
        return false;
    }
    parsed.left = std::min(pdfRect.left, pdfRect.right);
    parsed.right = std::max(pdfRect.left, pdfRect.right);
    parsed.bottom = std::min(pdfRect.bottom, pdfRect.top);
    parsed.top = std::max(pdfRect.bottom, pdfRect.top);
    if (!rectIsRepresentable(parsed)) {
        return false;
    }
    *rect = parsed;
    return true;
}

bool readInkStrokes(FPDF_ANNOTATION annotation, protocol::AnnotationRect *rect,
                    QList<QList<protocol::AnnotationPoint>> *strokes,
                    qsizetype *totalPoints)
{
    if (!readPlainRect(annotation, rect)) {
        return false;
    }
    const unsigned long strokeCount = FPDFAnnot_GetInkListCount(annotation);
    if (strokeCount == 0 || strokeCount > static_cast<unsigned long>(protocol::kMaxAnnotationStrokes)) {
        return false;
    }

    QList<QList<protocol::AnnotationPoint>> parsedStrokes;
    parsedStrokes.reserve(static_cast<qsizetype>(strokeCount));
    for (unsigned long strokeIndex = 0; strokeIndex < strokeCount; ++strokeIndex) {
        const unsigned long pointCount =
            FPDFAnnot_GetInkListPath(annotation, strokeIndex, nullptr, 0);
        if (pointCount < 2
            || pointCount
                > static_cast<unsigned long>(protocol::kMaxAnnotationPointsPerStroke)) {
            return false;
        }
        QVector<FS_POINTF> points(static_cast<qsizetype>(pointCount));
        if (FPDFAnnot_GetInkListPath(annotation, strokeIndex, points.data(), pointCount)
            != pointCount) {
            return false;
        }
        QList<protocol::AnnotationPoint> stroke;
        stroke.reserve(static_cast<qsizetype>(pointCount));
        for (const FS_POINTF &point : points) {
            if (!std::isfinite(point.x) || !std::isfinite(point.y)
                || std::abs(point.x) > protocol::kMaxAnnotationCoordinate
                || std::abs(point.y) > protocol::kMaxAnnotationCoordinate) {
                return false;
            }
            stroke.append(protocol::AnnotationPoint{point.x, point.y});
            *totalPoints += 1;
            if (*totalPoints > kMaxListedAnnotationPoints) {
                return false;
            }
            rect->left = std::min(rect->left, static_cast<double>(point.x));
            rect->right = std::max(rect->right, static_cast<double>(point.x));
            rect->bottom = std::min(rect->bottom, static_cast<double>(point.y));
            rect->top = std::max(rect->top, static_cast<double>(point.y));
        }
        parsedStrokes.append(std::move(stroke));
    }
    if (!rectIsRepresentable(*rect)) {
        return false;
    }
    *strokes = std::move(parsedStrokes);
    return true;
}

void backfillAnnotationMetadata(FPDF_ANNOTATION annotation)
{
    protocol::AnnotationType type = protocol::AnnotationType::Highlight;
    switch (FPDFAnnot_GetSubtype(annotation)) {
    case FPDF_ANNOT_HIGHLIGHT:
        type = protocol::AnnotationType::Highlight;
        break;
    case FPDF_ANNOT_UNDERLINE:
        type = protocol::AnnotationType::Underline;
        break;
    case FPDF_ANNOT_INK:
        type = protocol::AnnotationType::Ink;
        break;
    case FPDF_ANNOT_TEXT:
        type = protocol::AnnotationType::Text;
        break;
    default:
        return;
    }

    QString metadata;
    protocol::AnnotationColor color;
    if (!(readAnnotString(annotation, "PDForgeColor", &metadata)
          && parseColor(metadata, &color))) {
        unsigned int red = 0;
        unsigned int green = 0;
        unsigned int blue = 0;
        unsigned int alpha = 255;
        if (FPDFAnnot_GetColor(annotation, FPDFANNOT_COLORTYPE_Color, &red, &green, &blue,
                               &alpha)) {
            protocol::AnnotationColor read;
            read.red = static_cast<quint8>(std::clamp(red, 0U, 255U));
            read.green = static_cast<quint8>(std::clamp(green, 0U, 255U));
            read.blue = static_cast<quint8>(std::clamp(blue, 0U, 255U));
            read.alpha = static_cast<quint8>(std::clamp(alpha, 0U, 255U));
            setAnnotString(annotation, "PDForgeColor", formatColor(read));
        }
    }

    if (!(readAnnotString(annotation, "PDForgeBorder", &metadata)
          && parseBorderWidth(metadata))) {
        float horizontalRadius = 0.0f;
        float verticalRadius = 0.0f;
        float borderWidth = 0.0f;
        if (FPDFAnnot_GetBorder(annotation, &horizontalRadius, &verticalRadius, &borderWidth)
            && std::isfinite(borderWidth) && borderWidth > 0.0f
            && borderWidth <= protocol::kMaxAnnotationBorderWidth) {
            setAnnotString(annotation, "PDForgeBorder", formatNumber(borderWidth));
        }
    }

    protocol::AnnotationRect rect;
    if (!(readAnnotString(annotation, "PDForgeRect", &metadata) && parseRect(metadata, &rect)
          && rectIsRepresentable(rect))) {
        bool valid = false;
        if (type == protocol::AnnotationType::Ink) {
            QList<QList<protocol::AnnotationPoint>> strokes;
            qsizetype totalPoints = 0;
            valid = readInkStrokes(annotation, &rect, &strokes, &totalPoints);
        } else if (type == protocol::AnnotationType::Text) {
            valid = readPlainRect(annotation, &rect);
        } else {
            valid = readMarkupRect(annotation, &rect);
        }
        if (valid) {
            setAnnotString(annotation, "PDForgeRect", formatRect(rect));
        }
    }
}

struct FpdfFileWriter {
    FPDF_FILEWRITE base;
    int descriptor;
    bool failed;
    int errorNumber;
};

int writeBlock(FPDF_FILEWRITE *self, const void *data, unsigned long size)
{
    auto *writer = reinterpret_cast<FpdfFileWriter *>(self);
    if (writer == nullptr || writer->descriptor < 0 || data == nullptr) {
        return 0;
    }

    const char *bytes = static_cast<const char *>(data);
    size_t remaining = static_cast<size_t>(size);
    while (remaining > 0) {
        const ssize_t written = ::write(writer->descriptor, bytes, remaining);
        if (written > 0) {
            bytes += written;
            remaining -= static_cast<size_t>(written);
        } else if (written < 0 && errno == EINTR) {
            continue;
        } else {
            writer->failed = true;
            writer->errorNumber = written < 0 ? errno : EIO;
            return 0;
        }
    }
    return 1;
}

} // namespace

PdfiumDocument::~PdfiumDocument()
{
    close();
}

bool PdfiumDocument::open(const QString &path,
                          offlinepdf::protocol::DocumentMetadata *metadata,
                          QString *errorCode, QString *errorMessage)
{
    if (document_ != nullptr) {
        return fail(errorCode, errorMessage, QStringLiteral("document_already_open"),
                    QStringLiteral("Close the current document before opening another."));
    }
    if (path.isEmpty()) {
        return fail(errorCode, errorMessage, QStringLiteral("invalid_payload"),
                    QStringLiteral("The document path is empty."));
    }
    if (path.contains(QChar('\0'))) {
        return fail(errorCode, errorMessage, QStringLiteral("invalid_payload"),
                    QStringLiteral("The document path is invalid."));
    }

    const QFileInfo info(path);
    if (!info.exists()) {
        return fail(errorCode, errorMessage, QStringLiteral("file_not_found"),
                    QStringLiteral("The selected file does not exist."));
    }
    if (!info.isFile() || !info.isReadable()) {
        return fail(errorCode, errorMessage, QStringLiteral("file_unreadable"),
                    QStringLiteral("The selected file could not be opened."));
    }

    struct stat sourceStatus {};
    const PathLookup sourceLookup = lookupPath(path, true, &sourceStatus);
    if (sourceLookup == PathLookup::Error) {
        const int error = errno;
        return fail(errorCode, errorMessage, QStringLiteral("file_unreadable"),
                    errnoMessage(error, QStringLiteral("The selected file could not be opened.")));
    }
    if (sourceLookup == PathLookup::Missing) {
        return fail(errorCode, errorMessage, QStringLiteral("file_not_found"),
                    QStringLiteral("The selected file does not exist."));
    }
    if (!S_ISREG(sourceStatus.st_mode)) {
        return fail(errorCode, errorMessage, QStringLiteral("file_unreadable"),
                    QStringLiteral("The selected file could not be opened."));
    }

    const QByteArray utf8Path = path.toUtf8();
    FPDF_DOCUMENT loaded = FPDF_LoadDocument(utf8Path.constData(), nullptr);
    if (loaded == nullptr) {
        const unsigned long error = FPDF_GetLastError();
        switch (error) {
        case FPDF_ERR_FILE:
            if (!QFileInfo::exists(path)) {
                return fail(errorCode, errorMessage, QStringLiteral("file_not_found"),
                            QStringLiteral("The selected file does not exist."));
            }
            return fail(errorCode, errorMessage, QStringLiteral("file_unreadable"),
                        QStringLiteral("The selected file could not be opened."));
        case FPDF_ERR_FORMAT:
            return fail(errorCode, errorMessage, QStringLiteral("invalid_file"),
                        QStringLiteral("The file is not a valid PDF document or is damaged."));
        case FPDF_ERR_PASSWORD:
            return fail(errorCode, errorMessage, QStringLiteral("password_required"),
                        QStringLiteral("This PDF requires a password to open."));
        case FPDF_ERR_SECURITY:
            return fail(errorCode, errorMessage, QStringLiteral("unsupported_security"),
                        QStringLiteral("This PDF uses an unsupported security scheme."));
        case FPDF_ERR_PAGE:
            return fail(errorCode, errorMessage, QStringLiteral("corrupted_document"),
                        QStringLiteral("The PDF document contains invalid page data."));
        default:
            return fail(errorCode, errorMessage, QStringLiteral("invalid_file"),
                        QStringLiteral("The document could not be opened (error %1).")
                            .arg(error));
        }
    }

    auto closeLoaded = qScopeGuard([loaded]() { FPDF_CloseDocument(loaded); });

    const int pageCount = FPDF_GetPageCount(loaded);
    if (pageCount < 0) {
        return fail(errorCode, errorMessage, QStringLiteral("corrupted_document"),
                    QStringLiteral("The PDF document does not contain a valid page tree."));
    }
    if (pageCount > offlinepdf::protocol::kMaxDocumentPages) {
        return fail(errorCode, errorMessage, QStringLiteral("resource_limit"),
                    QStringLiteral("The PDF document contains too many pages."));
    }

    offlinepdf::protocol::DocumentMetadata result;
    result.pageCount = pageCount;
    result.pages.reserve(pageCount);
    for (int index = 0; index < pageCount; ++index) {
        FPDF_PAGE page = FPDF_LoadPage(loaded, index);
        if (page == nullptr) {
            return fail(errorCode, errorMessage, QStringLiteral("corrupted_document"),
                        QStringLiteral("The PDF document contains an invalid page (%1).")
                            .arg(index + 1));
        }
        const auto closePage = qScopeGuard([page]() { FPDF_ClosePage(page); });

        const double width = FPDF_GetPageWidthF(page);
        const double height = FPDF_GetPageHeightF(page);

        if (!std::isfinite(width) || !std::isfinite(height) || width <= 0.0 || height <= 0.0) {
            return fail(errorCode, errorMessage, QStringLiteral("corrupted_document"),
                        QStringLiteral("The PDF document contains a page with invalid dimensions."));
        }

        result.pages.append(offlinepdf::protocol::PageSize{width, height});
    }

    if (metadata != nullptr) {
        *metadata = std::move(result);
    }
    closeLoaded.dismiss();
    document_ = loaded;
    pageCount_ = pageCount;
    pageSizes_ = metadata != nullptr ? metadata->pages
                                     : QList<offlinepdf::protocol::PageSize>{};
    sourcePath_ = path;
    sourceSize_ = static_cast<qint64>(sourceStatus.st_size);
    sourceLastModifiedMs_ = modifiedMs(sourceStatus);
    sourceLastModifiedNs_ = modifiedNs(sourceStatus);
    sourceDevice_ = static_cast<quint64>(sourceStatus.st_dev);
    sourceInode_ = static_cast<quint64>(sourceStatus.st_ino);
    return true;
}

bool PdfiumDocument::createAnnotation(const offlinepdf::protocol::Annotation &annotation,
                                      QByteArray *payload, QString *errorCode,
                                      QString *errorMessage)
{
    if (document_ == nullptr) {
        return fail(errorCode, errorMessage, QStringLiteral("no_document_open"),
                    QStringLiteral("No document is open."));
    }
    if (annotation.pageIndex < 0 || annotation.pageIndex >= pageCount_) {
        return fail(errorCode, errorMessage, QStringLiteral("invalid_page"),
                    QStringLiteral("Page index %1 is out of range for this document.")
                        .arg(annotation.pageIndex));
    }

    FPDF_PAGE page = FPDF_LoadPage(document_, annotation.pageIndex);
    if (page == nullptr) {
        return fail(errorCode, errorMessage, QStringLiteral("annotation_failed"),
                    QStringLiteral("Page %1 could not be loaded for annotation.")
                        .arg(annotation.pageIndex + 1));
    }
    const auto closePage = qScopeGuard([page]() { FPDF_ClosePage(page); });

    const int annotationCount = FPDFPage_GetAnnotCount(page);
    if (annotationCount < 0) {
        return fail(errorCode, errorMessage, QStringLiteral("annotation_failed"),
                    QStringLiteral("The page annotations could not be read."));
    }
    if (annotationCount >= offlinepdf::protocol::kMaxAnnotationsPerPage) {
        return fail(errorCode, errorMessage, QStringLiteral("resource_limit"),
                    QStringLiteral("The page already has the maximum of %1 annotations.")
                        .arg(offlinepdf::protocol::kMaxAnnotationsPerPage));
    }

    FPDF_ANNOTATION_SUBTYPE subtype = FPDF_ANNOT_HIGHLIGHT;
    switch (annotation.type) {
    case offlinepdf::protocol::AnnotationType::Highlight:
        subtype = FPDF_ANNOT_HIGHLIGHT;
        break;
    case offlinepdf::protocol::AnnotationType::Underline:
        subtype = FPDF_ANNOT_UNDERLINE;
        break;
    case offlinepdf::protocol::AnnotationType::Ink:
        subtype = FPDF_ANNOT_INK;
        break;
    case offlinepdf::protocol::AnnotationType::Text:
        subtype = FPDF_ANNOT_TEXT;
        break;
    default:
        return fail(errorCode, errorMessage, QStringLiteral("invalid_payload"),
                    QStringLiteral("The annotation type is invalid."));
    }

    FPDF_ANNOTATION created = FPDFPage_CreateAnnot(page, subtype);
    if (created == nullptr) {
        return fail(errorCode, errorMessage, QStringLiteral("annotation_failed"),
                    QStringLiteral("PDFium could not create the annotation."));
    }
    const auto closeAnnotation = qScopeGuard([created]() { FPDFPage_CloseAnnot(created); });

    const FS_RECTF pdfRect{
        static_cast<float>(annotation.rect.left),
        static_cast<float>(annotation.rect.top),
        static_cast<float>(annotation.rect.right),
        static_cast<float>(annotation.rect.bottom),
    };
    if (!FPDFAnnot_SetRect(created, &pdfRect)) {
        return fail(errorCode, errorMessage, QStringLiteral("annotation_failed"),
                    QStringLiteral("PDFium could not position the annotation."));
    }

    if (!FPDFAnnot_SetColor(created, FPDFANNOT_COLORTYPE_Color, annotation.color.red,
                            annotation.color.green, annotation.color.blue,
                            annotation.color.alpha)) {
        return fail(errorCode, errorMessage, QStringLiteral("annotation_failed"),
                    QStringLiteral("PDFium could not set the annotation color."));
    }

    if (!FPDFAnnot_SetBorder(created, 0.0f, 0.0f,
                             static_cast<float>(annotation.borderWidth))) {
        return fail(errorCode, errorMessage, QStringLiteral("annotation_failed"),
                    QStringLiteral("PDFium could not set the annotation border."));
    }

    switch (annotation.type) {
    case offlinepdf::protocol::AnnotationType::Highlight:
    case offlinepdf::protocol::AnnotationType::Underline: {
        const FS_QUADPOINTSF quadPoints{
            static_cast<float>(annotation.rect.left),
            static_cast<float>(annotation.rect.top),
            static_cast<float>(annotation.rect.right),
            static_cast<float>(annotation.rect.top),
            static_cast<float>(annotation.rect.left),
            static_cast<float>(annotation.rect.bottom),
            static_cast<float>(annotation.rect.right),
            static_cast<float>(annotation.rect.bottom),
        };
        if (!FPDFAnnot_AppendAttachmentPoints(created, &quadPoints)) {
            return fail(errorCode, errorMessage, QStringLiteral("annotation_failed"),
                        QStringLiteral("PDFium could not set the annotation geometry."));
        }
        break;
    }
    case offlinepdf::protocol::AnnotationType::Ink: {
        for (const QList<offlinepdf::protocol::AnnotationPoint> &stroke : annotation.strokes) {
            if (stroke.isEmpty()
                || stroke.size()
                    > offlinepdf::protocol::kMaxAnnotationPointsPerStroke) {
                return fail(errorCode, errorMessage, QStringLiteral("invalid_payload"),
                            QStringLiteral("The ink stroke has an invalid point count."));
            }
            std::vector<FS_POINTF> points(static_cast<size_t>(stroke.size()));
            for (qsizetype index = 0; index < stroke.size(); ++index) {
                points[static_cast<size_t>(index)] = FS_POINTF{
                    static_cast<float>(stroke.at(index).x),
                    static_cast<float>(stroke.at(index).y),
                };
            }
            if (FPDFAnnot_AddInkStroke(created, points.data(), points.size()) < 0) {
                return fail(errorCode, errorMessage, QStringLiteral("annotation_failed"),
                            QStringLiteral("PDFium could not add the ink stroke."));
            }
        }
        break;
    }
    case offlinepdf::protocol::AnnotationType::Text:
        if (annotation.text.trimmed().isEmpty()) {
            return fail(errorCode, errorMessage, QStringLiteral("invalid_payload"),
                        QStringLiteral("Text annotations require non-empty text."));
        }
        if (!setAnnotString(created, "Contents", annotation.text)) {
            return fail(errorCode, errorMessage, QStringLiteral("annotation_failed"),
                        QStringLiteral("PDFium could not store the annotation text."));
        }
        break;
    default:
        break;
    }

    if (!setAnnotString(created, "PDForgeColor", formatColor(annotation.color))
        || !setAnnotString(created, "PDForgeBorder", formatNumber(annotation.borderWidth))
        || !setAnnotString(created, "PDForgeRect", formatRect(annotation.rect))) {
        return fail(errorCode, errorMessage, QStringLiteral("annotation_failed"),
                    QStringLiteral("PDFium could not store annotation metadata."));
    }

    if (payload != nullptr) {
        *payload = offlinepdf::protocol::annotationPayload(annotation);
    }
    return true;
}

bool PdfiumDocument::listAnnotations(QByteArray *payload, QString *errorCode,
                                     QString *errorMessage)
{
    if (document_ == nullptr) {
        return fail(errorCode, errorMessage, QStringLiteral("no_document_open"),
                    QStringLiteral("No document is open."));
    }

    QList<offlinepdf::protocol::Annotation> annotations;
    qsizetype totalPoints = 0;
    for (int pageIndex = 0; pageIndex < pageCount_; ++pageIndex) {
        FPDF_PAGE page = FPDF_LoadPage(document_, pageIndex);
        if (page == nullptr) {
            return fail(errorCode, errorMessage, QStringLiteral("annotation_failed"),
                        QStringLiteral("Page %1 could not be loaded for listing annotations.")
                            .arg(pageIndex + 1));
        }
        const auto closePage = qScopeGuard([page]() { FPDF_ClosePage(page); });

        const int annotationCount = FPDFPage_GetAnnotCount(page);
        if (annotationCount < 0) {
            return fail(errorCode, errorMessage, QStringLiteral("annotation_failed"),
                        QStringLiteral("The annotations on page %1 could not be read.")
                            .arg(pageIndex + 1));
        }
        for (int index = 0; index < annotationCount; ++index) {
            FPDF_ANNOTATION annotation = FPDFPage_GetAnnot(page, index);
            if (annotation == nullptr) {
                continue;
            }
            const auto closeAnnotation =
                qScopeGuard([annotation]() { FPDFPage_CloseAnnot(annotation); });

            offlinepdf::protocol::Annotation parsed;
            parsed.pageIndex = pageIndex;

            switch (FPDFAnnot_GetSubtype(annotation)) {
            case FPDF_ANNOT_HIGHLIGHT:
                parsed.type = offlinepdf::protocol::AnnotationType::Highlight;
                break;
            case FPDF_ANNOT_UNDERLINE:
                parsed.type = offlinepdf::protocol::AnnotationType::Underline;
                break;
            case FPDF_ANNOT_INK:
                parsed.type = offlinepdf::protocol::AnnotationType::Ink;
                break;
            case FPDF_ANNOT_TEXT:
                parsed.type = offlinepdf::protocol::AnnotationType::Text;
                break;
            default:
                continue;
            }

            bool valid = true;
            switch (parsed.type) {
            case offlinepdf::protocol::AnnotationType::Highlight:
            case offlinepdf::protocol::AnnotationType::Underline:
                valid = readMarkupRect(annotation, &parsed.rect);
                break;
            case offlinepdf::protocol::AnnotationType::Ink:
                valid = readInkStrokes(annotation, &parsed.rect, &parsed.strokes,
                                       &totalPoints);
                break;
            case offlinepdf::protocol::AnnotationType::Text: {
                valid = readPlainRect(annotation, &parsed.rect);
                QString contents;
                if (valid) {
                    valid = readAnnotString(annotation, "Contents", &contents);
                }
                if (valid) {
                    valid = !contents.trimmed().isEmpty()
                        && contents.size()
                            <= offlinepdf::protocol::kMaxAnnotationTextLength
                        && !contents.contains(QChar('\0'));
                }
                if (valid) {
                    parsed.text = contents;
                }
                break;
            }
            default:
                valid = false;
                break;
            }
            if (!valid) {
                continue;
            }

            parsed.color = readAnnotationColor(annotation, parsed.type);
            parsed.borderWidth = readAnnotationBorderWidth(annotation);

            if (annotations.size()
                >= offlinepdf::protocol::kMaxAnnotationListCount) {
                return fail(errorCode, errorMessage, QStringLiteral("resource_limit"),
                            QStringLiteral("The document contains too many annotations to list."));
            }
            annotations.append(std::move(parsed));
        }
    }

    const QByteArray encoded = offlinepdf::protocol::annotationListPayload(annotations);
    if (encoded.size() > offlinepdf::protocol::kMaxJsonPayload) {
        return fail(errorCode, errorMessage, QStringLiteral("resource_limit"),
                    QStringLiteral("The annotation list exceeds the payload limit."));
    }
    if (payload != nullptr) {
        *payload = encoded;
    }
    return true;
}

bool PdfiumDocument::sourceUnchanged() const
{
    if (sourcePath_.isEmpty()) {
        return false;
    }
    struct stat status {};
    if (lookupPath(sourcePath_, true, &status) != PathLookup::Found) {
        return false;
    }
    return static_cast<qint64>(status.st_size) == sourceSize_
        && static_cast<quint64>(status.st_dev) == sourceDevice_
        && static_cast<quint64>(status.st_ino) == sourceInode_
        && modifiedMs(status) == sourceLastModifiedMs_
        && modifiedNs(status) == sourceLastModifiedNs_;
}

bool PdfiumDocument::generateAppearanceStreams(QString *errorCode, QString *errorMessage)
{
    for (int pageIndex = 0; pageIndex < pageCount_; ++pageIndex) {
        FPDF_PAGE page = FPDF_LoadPage(document_, pageIndex);
        if (page == nullptr) {
            return fail(errorCode, errorMessage, QStringLiteral("save_failed"),
                        QStringLiteral("Page %1 could not be loaded before saving.")
                            .arg(pageIndex + 1));
        }
        const auto closePage = qScopeGuard([page]() { FPDF_ClosePage(page); });

        const int annotationCount = FPDFPage_GetAnnotCount(page);
        if (annotationCount <= 0) {
            continue;
        }

        // Preserve the exact requested geometry and style before PDFium
        // generates appearance streams or rewrites parts of the annotation
        // dictionaries. Existing annotations are normalized as well.
        for (int index = 0; index < annotationCount; ++index) {
            FPDF_ANNOTATION annotation = FPDFPage_GetAnnot(page, index);
            if (annotation == nullptr) {
                continue;
            }
            backfillAnnotationMetadata(annotation);
            FPDFPage_CloseAnnot(annotation);
        }

        // Rendering with FPDF_ANNOT constructs PDFium's annotation list, which
        // calls GenerateAPIfNeeded() for each annotation and stores /AP /N in
        // the document so it is serialized by FPDF_SaveAsCopy().
        FPDF_BITMAP bitmap = FPDFBitmap_Create(1, 1, 1);
        if (bitmap == nullptr) {
            return fail(errorCode, errorMessage, QStringLiteral("save_failed"),
                        QStringLiteral("Could not allocate a bitmap for appearance generation."));
        }
        const auto destroyBitmap = qScopeGuard([bitmap]() { FPDFBitmap_Destroy(bitmap); });
        FPDF_RenderPageBitmap(bitmap, page, 0, 0, 1, 1, 0, FPDF_ANNOT);
    }
    return true;
}

bool PdfiumDocument::validateSavedDocument(
    const QString &path, const QList<int> &expectedAnnotationCounts,
    const QList<std::array<int, 4>> &expectedSupportedCounts, QString *errorCode,
    QString *errorMessage)
{
    struct stat status {};
    if (lookupPath(path, true, &status) != PathLookup::Found || !S_ISREG(status.st_mode)
        || status.st_size <= 0) {
        return fail(errorCode, errorMessage, QStringLiteral("validation_failed"),
                    QStringLiteral("The saved PDF file is empty or missing."));
    }

    FPDF_DOCUMENT check = FPDF_LoadDocument(path.toUtf8().constData(), nullptr);
    if (check == nullptr) {
        return fail(errorCode, errorMessage, QStringLiteral("validation_failed"),
                    QStringLiteral("The saved PDF could not be reopened for validation."));
    }
    const auto closeCheck = qScopeGuard([check]() { FPDF_CloseDocument(check); });

    if (FPDF_GetPageCount(check) != pageCount_
        || expectedAnnotationCounts.size() != pageCount_
        || expectedSupportedCounts.size() != pageCount_) {
        return fail(errorCode, errorMessage, QStringLiteral("validation_failed"),
                    QStringLiteral("The saved PDF does not preserve the page count."));
    }
    for (int pageIndex = 0; pageIndex < pageCount_; ++pageIndex) {
        FPDF_PAGE page = FPDF_LoadPage(check, pageIndex);
        if (page == nullptr) {
            return fail(errorCode, errorMessage, QStringLiteral("validation_failed"),
                        QStringLiteral("Page %1 could not be loaded from the saved PDF.")
                            .arg(pageIndex + 1));
        }
        const auto closePage = qScopeGuard([page]() { FPDF_ClosePage(page); });

        const double width = FPDF_GetPageWidthF(page);
        const double height = FPDF_GetPageHeightF(page);
        if (!std::isfinite(width) || !std::isfinite(height) || width <= 0.0 || height <= 0.0
            || std::abs(width - pageSizes_.at(pageIndex).width) > 0.05
            || std::abs(height - pageSizes_.at(pageIndex).height) > 0.05) {
            return fail(errorCode, errorMessage, QStringLiteral("validation_failed"),
                        QStringLiteral("The saved PDF changed the dimensions of page %1.")
                            .arg(pageIndex + 1));
        }
        const int annotationCount = FPDFPage_GetAnnotCount(page);
        if (annotationCount < expectedAnnotationCounts.at(pageIndex)) {
            return fail(errorCode, errorMessage, QStringLiteral("validation_failed"),
                        QStringLiteral("The saved PDF lost annotations on page %1.")
                            .arg(pageIndex + 1));
        }

        std::array<int, 4> supportedCounts{};
        for (int index = 0; index < annotationCount; ++index) {
            FPDF_ANNOTATION annotation = FPDFPage_GetAnnot(page, index);
            if (annotation == nullptr) {
                continue;
            }
            const auto closeAnnotation =
                qScopeGuard([annotation]() { FPDFPage_CloseAnnot(annotation); });
            switch (FPDFAnnot_GetSubtype(annotation)) {
            case FPDF_ANNOT_HIGHLIGHT:
                ++supportedCounts[0];
                break;
            case FPDF_ANNOT_UNDERLINE:
                ++supportedCounts[1];
                break;
            case FPDF_ANNOT_INK:
                ++supportedCounts[2];
                break;
            case FPDF_ANNOT_TEXT:
                ++supportedCounts[3];
                break;
            default:
                break;
            }
        }
        for (size_t typeIndex = 0; typeIndex < supportedCounts.size(); ++typeIndex) {
            const int expectedCount = static_cast<int>(
                expectedSupportedCounts.at(pageIndex).at(static_cast<qsizetype>(typeIndex)));
            if (supportedCounts[typeIndex] < expectedCount) {
                return fail(errorCode, errorMessage, QStringLiteral("validation_failed"),
                            QStringLiteral("The saved PDF lost annotations on page %1.")
                                .arg(pageIndex + 1));
            }
        }
    }
    return true;
}

bool PdfiumDocument::checkDestination(
    const QString &destination, bool overwrite,
    const std::optional<offlinepdf::protocol::DestinationSnapshot> &expectedDestination,
    quint32 *existingMode, QString *errorCode, QString *errorMessage) const
{
    struct stat status {};
    int lookupError = 0;
    const PathLookup lookup = lookupPath(destination, false, &status, &lookupError);
    if (lookup == PathLookup::Error) {
        return fail(errorCode, errorMessage, errnoCode(lookupError),
                    errnoMessage(lookupError,
                                 QStringLiteral("The destination could not be inspected.")));
    }
    if (lookup == PathLookup::Missing) {
        if (existingMode != nullptr) {
            *existingMode = 0;
        }
        if (expectedDestination.has_value()) {
            return matchesExpectedDestination(destination, *expectedDestination, errorCode,
                                              errorMessage);
        }
        return true;
    }

    if (S_ISLNK(status.st_mode)) {
        return fail(errorCode, errorMessage, QStringLiteral("symlink_not_allowed"),
                    QStringLiteral("The destination is a symbolic link and will not be replaced."));
    }
    if (!S_ISREG(status.st_mode)) {
        return fail(errorCode, errorMessage, QStringLiteral("save_failed"),
                    QStringLiteral("The destination is not a regular file."));
    }
    if (static_cast<quint64>(status.st_dev) == sourceDevice_
        && static_cast<quint64>(status.st_ino) == sourceInode_) {
        return fail(errorCode, errorMessage, QStringLiteral("same_as_source"),
                    QStringLiteral("The destination is the PDF that is currently open. "
                                   "Choose a different file to preserve the original."));
    }
    if (status.st_nlink > 1) {
        return fail(errorCode, errorMessage, QStringLiteral("hard_link_not_allowed"),
                    QStringLiteral("The destination has multiple hard links and will not be replaced."));
    }
    if (status.st_uid != ::geteuid()) {
        return fail(errorCode, errorMessage, QStringLiteral("permission_denied"),
                    QStringLiteral("The destination is owned by another user."));
    }
    if (!overwrite) {
        return fail(errorCode, errorMessage, QStringLiteral("destination_exists"),
                    QStringLiteral("The destination file already exists. Confirm overwriting it."));
    }
    if (expectedDestination.has_value()) {
        if (!matchesExpectedDestination(destination, *expectedDestination, errorCode,
                                        errorMessage)) {
            return false;
        }
    }
    if (existingMode != nullptr) {
        *existingMode = static_cast<quint32>(status.st_mode & 0777);
    }
    return true;
}

bool PdfiumDocument::saveDocument(const offlinepdf::protocol::SaveDocumentRequest &request,
                                  QString *savedPath, QString *errorCode,
                                  QString *errorMessage)
{
    if (document_ == nullptr) {
        return fail(errorCode, errorMessage, QStringLiteral("no_document_open"),
                    QStringLiteral("No document is open."));
    }
    if (request.destination.isEmpty() || request.destination.contains(QChar('\0'))) {
        return fail(errorCode, errorMessage, QStringLiteral("invalid_payload"),
                    QStringLiteral("The save destination is invalid."));
    }
    if (request.destination.size() > offlinepdf::protocol::kMaxSavePathLength) {
        return fail(errorCode, errorMessage, QStringLiteral("invalid_payload"),
                    QStringLiteral("The save destination is too long."));
    }
    if (!sourceUnchanged()) {
        return fail(errorCode, errorMessage, QStringLiteral("source_changed"),
                    QStringLiteral("The open PDF changed on disk. Reopen it before saving."));
    }

    const QString destination =
        QDir::cleanPath(QFileInfo(request.destination).absoluteFilePath());
    if (destination.isEmpty() || !QDir::isAbsolutePath(destination)) {
        return fail(errorCode, errorMessage, QStringLiteral("invalid_payload"),
                    QStringLiteral("The save destination is not a valid path."));
    }
    const QString parentDirectory = QFileInfo(destination).absolutePath();
    const QFileInfo parentInfo(parentDirectory);
    if (!parentInfo.exists() || !parentInfo.isDir()) {
        return fail(errorCode, errorMessage, QStringLiteral("save_failed"),
                    QStringLiteral("The destination folder does not exist."));
    }

    quint32 existingMode = 0;
    if (!checkDestination(destination, request.overwrite, request.expectedDestination,
                          &existingMode, errorCode, errorMessage)) {
        return false;
    }

    QList<int> expectedAnnotationCounts;
    QList<std::array<int, 4>> expectedSupportedCounts;
    expectedAnnotationCounts.reserve(pageCount_);
    expectedSupportedCounts.reserve(pageCount_);
    for (int pageIndex = 0; pageIndex < pageCount_; ++pageIndex) {
        FPDF_PAGE page = FPDF_LoadPage(document_, pageIndex);
        if (page == nullptr) {
            return fail(errorCode, errorMessage, QStringLiteral("save_failed"),
                        QStringLiteral("Page %1 could not be loaded before saving.")
                            .arg(pageIndex + 1));
        }
        const auto closePage = qScopeGuard([page]() { FPDF_ClosePage(page); });
        const int count = FPDFPage_GetAnnotCount(page);
        if (count < 0) {
            return fail(errorCode, errorMessage, QStringLiteral("save_failed"),
                        QStringLiteral("Annotations could not be read before saving."));
        }
        expectedAnnotationCounts.append(count);

        std::array<int, 4> supportedCounts{};
        for (int index = 0; index < count; ++index) {
            FPDF_ANNOTATION annotation = FPDFPage_GetAnnot(page, index);
            if (annotation == nullptr) {
                continue;
            }
            const auto closeAnnotation =
                qScopeGuard([annotation]() { FPDFPage_CloseAnnot(annotation); });
            switch (FPDFAnnot_GetSubtype(annotation)) {
            case FPDF_ANNOT_HIGHLIGHT:
                ++supportedCounts[0];
                break;
            case FPDF_ANNOT_UNDERLINE:
                ++supportedCounts[1];
                break;
            case FPDF_ANNOT_INK:
                ++supportedCounts[2];
                break;
            case FPDF_ANNOT_TEXT:
                ++supportedCounts[3];
                break;
            default:
                break;
            }
        }
        expectedSupportedCounts.append(supportedCounts);
    }

    if (!generateAppearanceStreams(errorCode, errorMessage)) {
        return false;
    }

    QByteArray templatePath = QFile::encodeName(parentDirectory);
    if (!templatePath.endsWith('/')) {
        templatePath.append('/');
    }
    templatePath.append(".pdforge-save-XXXXXX");
    std::vector<char> templateBuffer(templatePath.begin(), templatePath.end());
    templateBuffer.push_back('\0');

    const int tempFd = ::mkstemp(templateBuffer.data());
    if (tempFd < 0) {
        const int error = errno;
        return fail(errorCode, errorMessage, errnoCode(error),
                    errnoMessage(error, QStringLiteral("Could not create a temporary save file.")));
    }
    const QString tempPath = QFile::decodeName(templateBuffer.data());
    int descriptor = tempFd;
    const int descriptorFlags = ::fcntl(descriptor, F_GETFD);
    if (descriptorFlags >= 0) {
        ::fcntl(descriptor, F_SETFD, descriptorFlags | FD_CLOEXEC);
    }

    bool renamed = false;
    const auto closeDescriptor = qScopeGuard([&]() {
        if (descriptor >= 0) {
            ::close(descriptor);
            descriptor = -1;
        }
    });
    const auto removeTemp = qScopeGuard([&]() {
        if (!renamed) {
            ::unlink(templateBuffer.data());
        }
    });

    FpdfFileWriter writer{};
    writer.base.version = 1;
    writer.base.WriteBlock = &writeBlock;
    writer.descriptor = descriptor;
    writer.failed = false;
    writer.errorNumber = 0;

    if (!FPDF_SaveAsCopy(document_, &writer.base, 0) || writer.failed) {
        const int error = writer.errorNumber != 0 ? writer.errorNumber : EIO;
        return fail(errorCode, errorMessage, errnoCode(error),
                    errnoMessage(error, QStringLiteral("The PDF could not be written.")));
    }

    const mode_t targetMode = existingMode != 0
        ? static_cast<mode_t>(existingMode)
        : static_cast<mode_t>(0600);
    if (::fchmod(descriptor, targetMode) != 0) {
        const int error = errno;
        return fail(errorCode, errorMessage, errnoCode(error),
                    errnoMessage(error, QStringLiteral("Could not set the save file permissions.")));
    }
    if (::fsync(descriptor) != 0) {
        const int error = errno;
        return fail(errorCode, errorMessage, errnoCode(error),
                    errnoMessage(error, QStringLiteral("The saved file could not be flushed to disk.")));
    }
    if (::close(descriptor) != 0) {
        const int error = errno;
        descriptor = -1;
        return fail(errorCode, errorMessage, errnoCode(error),
                    errnoMessage(error, QStringLiteral("The saved file could not be closed cleanly.")));
    }
    descriptor = -1;

    if (!validateSavedDocument(tempPath, expectedAnnotationCounts, expectedSupportedCounts,
                               errorCode, errorMessage)) {
        return false;
    }
    if (!sourceUnchanged()) {
        return fail(errorCode, errorMessage, QStringLiteral("source_changed"),
                    QStringLiteral("The open PDF changed on disk while it was being saved."));
    }

    quint32 finalMode = 0;
    if (!checkDestination(destination, request.overwrite, request.expectedDestination,
                          &finalMode, errorCode, errorMessage)) {
        return false;
    }

    const QByteArray encodedDestination = QFile::encodeName(destination);
    if (::rename(templateBuffer.data(), encodedDestination.constData()) != 0) {
        const int error = errno;
        return fail(errorCode, errorMessage, errnoCode(error),
                    errnoMessage(error, QStringLiteral("The saved PDF could not replace the destination.")));
    }
    renamed = true;

    const int directoryDescriptor =
        ::open(QFile::encodeName(parentDirectory).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (directoryDescriptor < 0) {
        const int error = errno;
        return fail(errorCode, errorMessage, errnoCode(error),
                    errnoMessage(error, QStringLiteral("The destination folder could not be opened for flushing.")));
    }
    const auto closeDirectory = qScopeGuard([directoryDescriptor]() {
        ::close(directoryDescriptor);
    });
    if (::fsync(directoryDescriptor) != 0) {
        const int error = errno;
        return fail(errorCode, errorMessage, errnoCode(error),
                    errnoMessage(error, QStringLiteral("The destination folder could not be flushed.")));
    }

    if (savedPath != nullptr) {
        *savedPath = destination;
    }
    return true;
}

bool PdfiumDocument::renderPage(int pageIndex, int maxWidth, int maxHeight, QByteArray *payload,
                                QString *errorCode, QString *errorMessage)
{
    if (document_ == nullptr) {
        return fail(errorCode, errorMessage, QStringLiteral("no_document_open"),
                    QStringLiteral("No document is open."));
    }
    if (pageIndex < 0 || pageIndex >= pageCount_) {
        return fail(errorCode, errorMessage, QStringLiteral("invalid_page"),
                    QStringLiteral("Page index %1 is out of range for this document.")
                        .arg(pageIndex));
    }
    if (maxWidth <= 0 || maxHeight <= 0) {
        return fail(errorCode, errorMessage, QStringLiteral("invalid_payload"),
                    QStringLiteral("Render dimensions must be positive."));
    }
    if (maxWidth > offlinepdf::protocol::kMaxRenderDimension
        || maxHeight > offlinepdf::protocol::kMaxRenderDimension) {
        return fail(errorCode, errorMessage, QStringLiteral("resource_limit"),
                    QStringLiteral("Requested render dimensions exceed the %1 pixel limit.")
                        .arg(offlinepdf::protocol::kMaxRenderDimension));
    }

    FPDF_PAGE page = FPDF_LoadPage(document_, pageIndex);
    if (page == nullptr) {
        return fail(errorCode, errorMessage, QStringLiteral("render_failed"),
                    QStringLiteral("Page %1 could not be loaded for rendering.")
                        .arg(pageIndex + 1));
    }
    const auto closePage = qScopeGuard([page]() { FPDF_ClosePage(page); });

    const double pageWidth = FPDF_GetPageWidthF(page);
    const double pageHeight = FPDF_GetPageHeightF(page);
    if (!std::isfinite(pageWidth) || !std::isfinite(pageHeight) || pageWidth <= 0.0
        || pageHeight <= 0.0) {
        return fail(errorCode, errorMessage, QStringLiteral("render_failed"),
                    QStringLiteral("Page %1 has invalid dimensions.").arg(pageIndex + 1));
    }

    const double scale = std::min(static_cast<double>(maxWidth) / pageWidth,
                                  static_cast<double>(maxHeight) / pageHeight);
    if (!std::isfinite(scale) || scale <= 0.0) {
        return fail(errorCode, errorMessage, QStringLiteral("render_failed"),
                    QStringLiteral("Page %1 could not be scaled for rendering.")
                        .arg(pageIndex + 1));
    }

    const auto scaledDimension = [](double value, int limit) {
        const double rounded = std::floor(value + 0.5);
        return static_cast<int>(
            std::clamp(rounded, 1.0, static_cast<double>(limit)));
    };
    const int pixelWidth = scaledDimension(pageWidth * scale, maxWidth);
    const int pixelHeight = scaledDimension(pageHeight * scale, maxHeight);
    if (static_cast<qint64>(pixelWidth) * pixelHeight > offlinepdf::protocol::kMaxRenderPixels) {
        return fail(errorCode, errorMessage, QStringLiteral("resource_limit"),
                    QStringLiteral("Requested page exceeds the %1 pixel render limit.")
                        .arg(offlinepdf::protocol::kMaxRenderPixels));
    }

    FPDF_BITMAP bitmap = FPDFBitmap_Create(pixelWidth, pixelHeight, 1);
    if (bitmap == nullptr) {
        return fail(errorCode, errorMessage, QStringLiteral("render_failed"),
                    QStringLiteral("Could not allocate a %1 x %2 page bitmap.")
                        .arg(pixelWidth)
                        .arg(pixelHeight));
    }
    const auto destroyBitmap = qScopeGuard([bitmap]() { FPDFBitmap_Destroy(bitmap); });

    if (!FPDFBitmap_FillRect(bitmap, 0, 0, pixelWidth, pixelHeight, 0xFFFFFFFF)) {
        return fail(errorCode, errorMessage, QStringLiteral("render_failed"),
                    QStringLiteral("Could not initialize the page bitmap."));
    }
    FPDF_RenderPageBitmap(bitmap, page, 0, 0, pixelWidth, pixelHeight, 0, FPDF_ANNOT);

    if (FPDFBitmap_GetFormat(bitmap) != FPDFBitmap_BGRA) {
        return fail(errorCode, errorMessage, QStringLiteral("render_failed"),
                    QStringLiteral("PDFium returned an unsupported bitmap format."));
    }
    const void *buffer = FPDFBitmap_GetBuffer(bitmap);
    const int stride = FPDFBitmap_GetStride(bitmap);
    const qint64 bufferBytes = static_cast<qint64>(stride) * pixelHeight;
    if (buffer == nullptr || stride <= 0
        || static_cast<qint64>(stride) < static_cast<qint64>(pixelWidth) * 4
        || bufferBytes > offlinepdf::protocol::kMaxRenderPixelBytes
        || bufferBytes > static_cast<qint64>(offlinepdf::protocol::kMaxFramePayload
                                             - offlinepdf::protocol::kRenderedPageHeaderSize)) {
        return fail(errorCode, errorMessage, QStringLiteral("resource_limit"),
                    QStringLiteral("The rendered page buffer exceeds the allowed size."));
    }

    std::optional<QByteArray> encoded = offlinepdf::protocol::renderedPagePayload(
        pageIndex, pixelWidth, pixelHeight, stride, offlinepdf::protocol::PixelFormat::Bgra8888,
        QByteArrayView(static_cast<const char *>(buffer), static_cast<qsizetype>(bufferBytes)));
    if (!encoded.has_value()) {
        return fail(errorCode, errorMessage, QStringLiteral("render_failed"),
                    QStringLiteral("The rendered page could not be encoded."));
    }

    if (payload != nullptr) {
        *payload = std::move(*encoded);
    }
    return true;
}

bool PdfiumDocument::renderTile(int pageIndex, int pageWidth, int pageHeight, int x, int y,
                                int width, int height, QByteArray *payload, QString *errorCode,
                                QString *errorMessage)
{
    if (document_ == nullptr) {
        return fail(errorCode, errorMessage, QStringLiteral("no_document_open"),
                    QStringLiteral("No document is open."));
    }
    if (pageIndex < 0 || pageIndex >= pageCount_) {
        return fail(errorCode, errorMessage, QStringLiteral("invalid_page"),
                    QStringLiteral("Page index %1 is out of range for this document.")
                        .arg(pageIndex));
    }
    if (pageWidth <= 0 || pageHeight <= 0 || x < 0 || y < 0 || width <= 0 || height <= 0
        || x > pageWidth - width || y > pageHeight - height) {
        return fail(errorCode, errorMessage, QStringLiteral("invalid_payload"),
                    QStringLiteral("Tile geometry is invalid."));
    }
    if (pageWidth > offlinepdf::protocol::kMaxTileCanvasDimension
        || pageHeight > offlinepdf::protocol::kMaxTileCanvasDimension
        || static_cast<qint64>(pageWidth) * pageHeight
            > offlinepdf::protocol::kMaxTileCanvasPixels) {
        return fail(errorCode, errorMessage, QStringLiteral("resource_limit"),
                    QStringLiteral("Requested tile canvas exceeds the allowed limits."));
    }
    if (width > offlinepdf::protocol::kMaxRenderDimension
        || height > offlinepdf::protocol::kMaxRenderDimension
        || static_cast<qint64>(width) * height > offlinepdf::protocol::kMaxRenderPixels) {
        return fail(errorCode, errorMessage, QStringLiteral("resource_limit"),
                    QStringLiteral("Requested tile exceeds the render limits."));
    }

    FPDF_PAGE page = FPDF_LoadPage(document_, pageIndex);
    if (page == nullptr) {
        return fail(errorCode, errorMessage, QStringLiteral("render_failed"),
                    QStringLiteral("Page %1 could not be loaded for rendering.")
                        .arg(pageIndex + 1));
    }
    const auto closePage = qScopeGuard([page]() { FPDF_ClosePage(page); });

    const double sourceWidth = FPDF_GetPageWidthF(page);
    const double sourceHeight = FPDF_GetPageHeightF(page);
    if (!std::isfinite(sourceWidth) || !std::isfinite(sourceHeight) || sourceWidth <= 0.0
        || sourceHeight <= 0.0) {
        return fail(errorCode, errorMessage, QStringLiteral("render_failed"),
                    QStringLiteral("Page %1 has invalid dimensions.").arg(pageIndex + 1));
    }

    FPDF_BITMAP bitmap = FPDFBitmap_Create(width, height, 1);
    if (bitmap == nullptr) {
        return fail(errorCode, errorMessage, QStringLiteral("render_failed"),
                    QStringLiteral("Could not allocate a %1 x %2 tile bitmap.")
                        .arg(width)
                        .arg(height));
    }
    const auto destroyBitmap = qScopeGuard([bitmap]() { FPDFBitmap_Destroy(bitmap); });

    if (!FPDFBitmap_FillRect(bitmap, 0, 0, width, height, 0xFFFFFFFF)) {
        return fail(errorCode, errorMessage, QStringLiteral("render_failed"),
                    QStringLiteral("Could not initialize the tile bitmap."));
    }
    FPDF_RenderPageBitmap(bitmap, page, -x, -y, pageWidth, pageHeight, 0, FPDF_ANNOT);

    if (FPDFBitmap_GetFormat(bitmap) != FPDFBitmap_BGRA) {
        return fail(errorCode, errorMessage, QStringLiteral("render_failed"),
                    QStringLiteral("PDFium returned an unsupported bitmap format."));
    }
    const void *buffer = FPDFBitmap_GetBuffer(bitmap);
    const int stride = FPDFBitmap_GetStride(bitmap);
    const qint64 bufferBytes = static_cast<qint64>(stride) * height;
    if (buffer == nullptr || stride <= 0
        || static_cast<qint64>(stride) < static_cast<qint64>(width) * 4
        || bufferBytes > offlinepdf::protocol::kMaxRenderPixelBytes
        || bufferBytes > static_cast<qint64>(offlinepdf::protocol::kMaxFramePayload
                                             - offlinepdf::protocol::kRenderedTileHeaderSize)) {
        return fail(errorCode, errorMessage, QStringLiteral("resource_limit"),
                    QStringLiteral("The rendered tile buffer exceeds the allowed size."));
    }

    std::optional<QByteArray> encoded = offlinepdf::protocol::renderedTilePayload(
        pageIndex, pageWidth, pageHeight, x, y, width, height, stride,
        offlinepdf::protocol::PixelFormat::Bgra8888,
        QByteArrayView(static_cast<const char *>(buffer), static_cast<qsizetype>(bufferBytes)));
    if (!encoded.has_value()) {
        return fail(errorCode, errorMessage, QStringLiteral("render_failed"),
                    QStringLiteral("The rendered tile could not be encoded."));
    }

    if (payload != nullptr) {
        *payload = std::move(*encoded);
    }
    return true;
}

void PdfiumDocument::close()
{
    if (document_ != nullptr) {
        FPDF_CloseDocument(document_);
        document_ = nullptr;
    }
    pageCount_ = 0;
    pageSizes_.clear();
    sourcePath_.clear();
    sourceSize_ = 0;
    sourceLastModifiedMs_ = 0;
    sourceLastModifiedNs_ = 0;
    sourceDevice_ = 0;
    sourceInode_ = 0;
}

bool PdfiumDocument::isOpen() const
{
    return document_ != nullptr;
}

} // namespace offlinepdf::worker
