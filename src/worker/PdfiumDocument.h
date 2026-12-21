#pragma once

#include "pdf/Protocol.h"

#include <QList>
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
    bool createAnnotation(const offlinepdf::protocol::Annotation &annotation,
                          QByteArray *payload, QString *errorCode, QString *errorMessage);
    bool listAnnotations(QByteArray *payload, QString *errorCode, QString *errorMessage);
    bool saveDocument(const offlinepdf::protocol::SaveDocumentRequest &request,
                      QString *savedPath, QString *errorCode, QString *errorMessage);
    bool renderPage(int pageIndex, int maxWidth, int maxHeight, QByteArray *payload,
                    QString *errorCode, QString *errorMessage);
    bool renderTile(int pageIndex, int pageWidth, int pageHeight, int x, int y, int width,
                    int height, QByteArray *payload, QString *errorCode, QString *errorMessage);
    void close();
    bool isOpen() const;

private:
    bool sourceUnchanged() const;
    bool generateAppearanceStreams(QString *errorCode, QString *errorMessage);
    bool validateSavedDocument(
        const QString &path, const QList<int> &expectedAnnotationCounts,
        const QList<std::array<int, 4>> &expectedSupportedCounts, QString *errorCode,
        QString *errorMessage);
    bool checkDestination(const QString &destination, bool overwrite,
                          const std::optional<offlinepdf::protocol::DestinationSnapshot>
                              &expectedDestination,
                          quint32 *existingMode, QString *errorCode, QString *errorMessage) const;

    FPDF_DOCUMENT document_ = nullptr;
    int pageCount_ = 0;
    QString sourcePath_;
    qint64 sourceSize_ = 0;
    qint64 sourceLastModifiedMs_ = 0;
    qint64 sourceLastModifiedNs_ = 0;
    quint64 sourceDevice_ = 0;
    quint64 sourceInode_ = 0;
    QList<offlinepdf::protocol::PageSize> pageSizes_;
};

} // namespace offlinepdf::worker
