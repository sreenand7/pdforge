# Offline, Privacy, and Document Safety

## Offline contract

The installed application performs core reading, searching, annotation, page operations, export, and OCR locally. Runtime features must not require internet access. Build-time dependency fetching is allowed when documented and must not become a runtime dependency.

## Prohibited runtime behavior

- Telemetry, analytics, and remote crash reporting.
- Cloud document processing, synchronization, or upload.
- Remote font, theme, or asset downloads.
- Runtime calls to external services.
- Automatic update checks.
- Network access initiated by opening or rendering a PDF.

## Local resources

OCR language data, fonts, and icons must be installed or supplied locally. Missing optional local resources produce a clear message. The application does not fetch them at runtime.

## PDF threat model

Every opened PDF is untrusted. A document may contain malformed structures, huge images, embedded files, scripts, launch actions, external links, forms, or other resource-heavy content.

- PDF parsing and rendering run in a separate worker process. The UI process does not load PDF libraries.
- PDFium is built with V8 and XFA disabled. The application does not invoke PDF JavaScript, launch actions, or attachments.
- Embedded attachments are never opened automatically.
- Remote content is not fetched.
- External links require an explicit user action when link handling is implemented.
- Message sizes, page counts, geometry, rendered pixels, cache memory, and operation time are bounded.
- A worker that crashes or exceeds its time limit is discarded and restarted.
- Temporary files use restrictive permissions and unpredictable names through operating-system file APIs.

The worker is a crash and resource-isolation boundary, not a complete sandbox. It still runs with the user's permissions until additional OS restrictions are designed and tested.

## Source-file protection

- Opening a file never modifies it.
- New edits are saved to a new file unless the user explicitly chooses overwrite.
- Overwrite uses a temporary file in the destination directory, validation, and atomic replacement.
- The destination is checked for external changes before replacement.
- Failures leave the original untouched and clean up temporary output.
- Saving warns when an operation may discard unsupported content.

## Redaction

Drawing over content is not redaction. A future redaction feature must rewrite or remove the underlying text, images, and relevant objects. It must use a full rewrite with unused objects removed, never an incremental save. Validation reopens the output, extracts text, checks affected regions, and inspects the file for retained data. The UI explains that copies, backups, and prior versions outside the output cannot be erased.

## Offline verification

Test with networking disabled and monitor outbound connection attempts during startup, opening, rendering, navigation, and later operations such as saving, export, OCR, and printing. Qt libraries may include networking components, so linking alone is not evidence of behavior. Any unexplained outbound connection is a defect.
