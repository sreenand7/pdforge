#pragma once

#include "pdf/Protocol.h"

#include <QString>

#include <fpdfview.h>

namespace offlinepdf::worker {

// Owns one PDFium document handle. Closing the document releases the handle.
class PdfiumDocument final {
public:
    PdfiumDocument() = default;
    ~PdfiumDocument();

    PdfiumDocument(const PdfiumDocument &) = delete;
    PdfiumDocument &operator=(const PdfiumDocument &) = delete;
    PdfiumDocument(PdfiumDocument &&) = delete;
    PdfiumDocument &operator=(PdfiumDocument &&) = delete;

    bool open(const QString &path, offlinepdf::protocol::DocumentMetadata *metadata,
              QString *errorCode, QString *errorMessage);
    bool renderPage(int pageIndex, int maxWidth, int maxHeight, QByteArray *payload,
                    QString *errorCode, QString *errorMessage);
    bool renderTile(int pageIndex, int pageWidth, int pageHeight, int x, int y, int width,
                    int height, QByteArray *payload, QString *errorCode,
                    QString *errorMessage);
    void close();
    bool isOpen() const;

private:
    FPDF_DOCUMENT document_ = nullptr;
    int pageCount_ = 0;
};

} // namespace offlinepdf::worker
