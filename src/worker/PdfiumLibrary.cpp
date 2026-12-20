#include "worker/PdfiumLibrary.h"

#include <fpdfview.h>

namespace offlinepdf::worker {

PdfiumLibrary::PdfiumLibrary()
{
    FPDF_LIBRARY_CONFIG config{};
    config.version = 2;
    FPDF_InitLibraryWithConfig(&config);
}

PdfiumLibrary::~PdfiumLibrary()
{
    FPDF_DestroyLibrary();
}

} // namespace offlinepdf::worker
