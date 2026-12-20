#pragma once

namespace offlinepdf::worker {

// Owns PDFium library initialization for the lifetime of the worker process.
// Only one instance may be alive at a time.
class PdfiumLibrary final {
public:
    PdfiumLibrary();
    ~PdfiumLibrary();

    PdfiumLibrary(const PdfiumLibrary &) = delete;
    PdfiumLibrary &operator=(const PdfiumLibrary &) = delete;
    PdfiumLibrary(PdfiumLibrary &&) = delete;
    PdfiumLibrary &operator=(PdfiumLibrary &&) = delete;
};

} // namespace offlinepdf::worker
