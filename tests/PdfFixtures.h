#pragma once

#include <QByteArray>
#include <QFile>
#include <QList>
#include <QSizeF>
#include <QString>

namespace offlinepdf::test {

inline QByteArray makePdfWithPagesAndContents(const QList<QSizeF> &pageSizes,
                                              const QByteArray &encryptDictionary,
                                              const QList<QByteArray> &pageContents,
                                              const QList<QList<QByteArray>> &pageAnnotations = {})
{
    QList<QByteArray> objects;
    objects.append("<< /Type /Catalog /Pages 2 0 R >>");

    QByteArray kids;
    for (qsizetype index = 0; index < pageSizes.size(); ++index) {
        if (!kids.isEmpty()) {
            kids.append(' ');
        }
        kids.append(QByteArray::number(index + 3));
        kids.append(" 0 R");
    }
    objects.append("<< /Type /Pages /Kids [" + kids + "] /Count "
                   + QByteArray::number(pageSizes.size()) + " >>");

    int nextObjectId = static_cast<int>(pageSizes.size()) + 3;
    QList<QByteArray> extraObjects;
    for (qsizetype index = 0; index < pageSizes.size(); ++index) {
        const QSizeF &pageSize = pageSizes.at(index);
        QByteArray pageObject = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 "
            + QByteArray::number(pageSize.width(), 'f', 2) + " "
            + QByteArray::number(pageSize.height(), 'f', 2) + "]";
        if (index < pageContents.size() && !pageContents.at(index).isEmpty()) {
            const int contentId = nextObjectId++;
            pageObject += " /Contents " + QByteArray::number(contentId) + " 0 R";
            QByteArray streamData = pageContents.at(index);
            if (!streamData.endsWith('\n')) {
                streamData.append('\n');
            }
            extraObjects.append("<< /Length " + QByteArray::number(streamData.size())
                                + " >>\nstream\n" + streamData + "endstream");
        }
        if (index < pageAnnotations.size() && !pageAnnotations.at(index).isEmpty()) {
            QByteArray annots;
            for (const QByteArray &annotation : pageAnnotations.at(index)) {
                if (!annots.isEmpty()) {
                    annots.append(' ');
                }
                const int annotationId = nextObjectId++;
                annots.append(QByteArray::number(annotationId));
                annots.append(" 0 R");
                extraObjects.append(annotation);
            }
            pageObject += " /Annots [" + annots + "]";
        }
        pageObject += " >>";
        objects.append(pageObject);
    }
    objects.append(extraObjects);

    QByteArray trailerExtra;
    if (!encryptDictionary.isEmpty()) {
        const int encryptObjectId = objects.size() + 1;
        objects.append(encryptDictionary);
        trailerExtra = " /Encrypt " + QByteArray::number(encryptObjectId) + " 0 R";
    }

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
        pdf.append(QByteArray::number(offset).rightJustified(10, '0'));
        pdf.append(" 00000 n \n");
    }

    pdf.append("trailer\n<< /Size ");
    pdf.append(QByteArray::number(objects.size() + 1));
    pdf.append(" /Root 1 0 R");
    pdf.append(trailerExtra);
    pdf.append(" >>\nstartxref\n");
    pdf.append(QByteArray::number(xrefOffset));
    pdf.append("\n%%EOF\n");
    return pdf;
}

inline QByteArray makePdfWithPages(const QList<QSizeF> &pageSizes,
                                   const QByteArray &encryptDictionary = {})
{
    return makePdfWithPagesAndContents(pageSizes, encryptDictionary, {});
}

inline QByteArray makePdfWithPageContents(const QList<QSizeF> &pageSizes,
                                          const QList<QByteArray> &pageContents)
{
    return makePdfWithPagesAndContents(pageSizes, {}, pageContents);
}

inline QByteArray makePdfWithPageAnnotations(
    const QList<QSizeF> &pageSizes, const QList<QByteArray> &pageContents,
    const QList<QList<QByteArray>> &pageAnnotations)
{
    return makePdfWithPagesAndContents(pageSizes, {}, pageContents, pageAnnotations);
}

inline QByteArray solidPageContent(const QSizeF &pageSize, int red, int green, int blue)
{
    return QByteArray::number(red / 255.0, 'f', 4) + " "
        + QByteArray::number(green / 255.0, 'f', 4) + " "
        + QByteArray::number(blue / 255.0, 'f', 4) + " rg 0 0 "
        + QByteArray::number(pageSize.width(), 'f', 2) + " "
        + QByteArray::number(pageSize.height(), 'f', 2) + " re f\n";
}

inline QByteArray makePdf(const QSizeF &pageSize = QSizeF(200.0, 100.0))
{
    return makePdfWithPages(QList<QSizeF>{pageSize});
}

inline QByteArray makeMalformedPdf()
{
    return QByteArrayLiteral("%PDF-1.4\nThis file is truncated and has no valid page tree.\n");
}

inline QByteArray makePasswordProtectedPdf()
{
    const QByteArray emptyHash(64, '0');
    return makePdfWithPages(
        QList<QSizeF>{QSizeF(100.0, 100.0)},
        "<< /Filter /Standard /V 1 /R 2 /O <" + emptyHash + "> /U <" + emptyHash
            + "> /P -4 >>");
}

inline QByteArray makeUnsupportedSecurityPdf()
{
    const QByteArray emptyHash(64, '0');
    return makePdfWithPages(
        QList<QSizeF>{QSizeF(100.0, 100.0)},
        "<< /Filter /Unsupported /V 1 /R 2 /O <" + emptyHash + "> /U <" + emptyHash
            + "> /P -4 >>");
}

inline bool writePdfFixture(const QString &path, const QByteArray &data)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(data) == data.size();
}

} // namespace offlinepdf::test
