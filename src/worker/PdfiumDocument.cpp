#include "worker/PdfiumDocument.h"

#include <QByteArrayView>
#include <QFileInfo>
#include <QScopeGuard>

#include <algorithm>
#include <cmath>
#include <utility>

namespace offlinepdf::worker {
namespace {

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
    FPDF_RenderPageBitmap(bitmap, page, 0, 0, pixelWidth, pixelHeight, 0, 0);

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
    FPDF_RenderPageBitmap(bitmap, page, -x, -y, pageWidth, pageHeight, 0, 0);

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
}

bool PdfiumDocument::isOpen() const
{
    return document_ != nullptr;
}

} // namespace offlinepdf::worker
