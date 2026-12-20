#include "worker/PdfiumSelfTest.h"

#include <QByteArray>
#include <QList>
#include <QScopeGuard>
#include <QString>

#include <fpdfview.h>

#include <cmath>

namespace offlinepdf::worker {
namespace {

constexpr double kExpectedPageSize = 100.0;

QByteArray buildSmokePdf()
{
    const QByteArray content = "0 0 0 rg 0 0 100 100 re f\n";
    const QList<QByteArray> objects = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents 4 0 R >>",
        "<< /Length " + QByteArray::number(content.size()) + " >>\nstream\n" + content
            + "endstream",
    };

    QByteArray pdf("%PDF-1.4\n");
    QList<qsizetype> offsets;
    for (qsizetype index = 0; index < objects.size(); ++index) {
        offsets.append(pdf.size());
        pdf.append(QByteArray::number(index + 1));
        pdf.append(" 0 obj\n");
        pdf.append(objects.at(index));
        pdf.append("\nendobj\n");
    }

    const qsizetype xrefOffset = pdf.size();
    pdf.append("xref\n0 ");
    pdf.append(QByteArray::number(objects.size() + 1));
    pdf.append("\n0000000000 65535 f \n");
    for (const qsizetype offset : offsets) {
        const QByteArray digits = QByteArray::number(offset).rightJustified(10, '0');
        pdf.append(digits);
        pdf.append(" 00000 n \n");
    }

    pdf.append("trailer\n<< /Size ");
    pdf.append(QByteArray::number(objects.size() + 1));
    pdf.append(" /Root 1 0 R >>\nstartxref\n");
    pdf.append(QByteArray::number(xrefOffset));
    pdf.append("\n%%EOF\n");
    return pdf;
}

bool setError(QString *error, const QString &message)
{
    if (error != nullptr) {
        *error = message;
    }
    return false;
}

} // namespace

bool runPdfiumSelfTest(QString *error)
{
    const QByteArray pdf = buildSmokePdf();
    FPDF_DOCUMENT document =
        FPDF_LoadMemDocument64(pdf.constData(), static_cast<size_t>(pdf.size()), nullptr);
    if (document == nullptr) {
        return setError(error,
                        QStringLiteral("PDFium failed to load the smoke-test PDF (error %1)")
                            .arg(static_cast<unsigned long>(FPDF_GetLastError())));
    }
    const auto documentGuard = qScopeGuard([document]() { FPDF_CloseDocument(document); });

    if (FPDF_GetPageCount(document) != 1) {
        return setError(error, QStringLiteral("PDFium reported an unexpected page count"));
    }

    FPDF_PAGE page = FPDF_LoadPage(document, 0);
    if (page == nullptr) {
        return setError(error, QStringLiteral("PDFium failed to load page 0"));
    }
    const auto pageGuard = qScopeGuard([page]() { FPDF_ClosePage(page); });

    const double width = FPDF_GetPageWidthF(page);
    const double height = FPDF_GetPageHeightF(page);
    if (std::abs(width - kExpectedPageSize) > 0.01
        || std::abs(height - kExpectedPageSize) > 0.01) {
        return setError(error,
                        QStringLiteral("PDFium reported page size %1 x %2 instead of %3 x %3")
                            .arg(width, 0, 'f', 2)
                            .arg(height, 0, 'f', 2)
                            .arg(kExpectedPageSize, 0, 'f', 2));
    }

    FPDF_BITMAP bitmap = FPDFBitmap_Create(10, 10, 1);
    if (bitmap == nullptr) {
        return setError(error, QStringLiteral("PDFium failed to create a bitmap"));
    }
    const auto bitmapGuard = qScopeGuard([bitmap]() { FPDFBitmap_Destroy(bitmap); });

    FPDFBitmap_FillRect(bitmap, 0, 0, 10, 10, 0xFFFFFFFF);
    FPDF_RenderPageBitmap(bitmap, page, 0, 0, 10, 10, 0, 0);

    const auto *pixels = static_cast<const unsigned char *>(FPDFBitmap_GetBuffer(bitmap));
    const int stride = FPDFBitmap_GetStride(bitmap);
    if (pixels == nullptr || stride < 40) {
        return setError(error, QStringLiteral("PDFium returned an invalid bitmap buffer"));
    }

    // The generated page is filled black; BGRA pixel order gives opaque black.
    const unsigned char *pixel = pixels;
    if (pixel[0] != 0 || pixel[1] != 0 || pixel[2] != 0 || pixel[3] != 255) {
        return setError(error,
                        QStringLiteral("PDFium rendered an unexpected pixel (%1, %2, %3, %4)")
                            .arg(pixel[0])
                            .arg(pixel[1])
                            .arg(pixel[2])
                            .arg(pixel[3]));
    }

    return true;
}

} // namespace offlinepdf::worker
