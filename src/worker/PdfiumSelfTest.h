#pragma once

#include <QString>

namespace offlinepdf::worker {

// Runs a non-GUI check against the initialized PDFium library using a generated
// in-memory PDF. Returns true on success, or false with a diagnostic in *error.
bool runPdfiumSelfTest(QString *error);

} // namespace offlinepdf::worker
