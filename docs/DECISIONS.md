# Architecture Decision Records

Accepted decisions apply until superseded. Proposed decisions require approval before implementation depends on them.

## ADR-001: C++20

**Status:** Accepted

Use C++20 for the application. The project needs native performance, explicit resource ownership, and direct use of Qt and PDF libraries. Memory and build complexity are managed through small modules and RAII.

## ADR-002: Qt 6 Widgets

**Status:** Accepted

Use Qt 6 Widgets for the desktop interface. It provides mature menus, dialogs, accessibility, and Wayland/X11 support without a second UI language. QML is not introduced without a concrete requirement.

## ADR-003: CMake and Ninja

**Status:** Accepted

Use CMake with target-based configuration and Ninja for development builds. Tests run through CTest.

## ADR-004: Apache-2.0 application license

**Status:** Accepted

License the application under Apache-2.0. It provides an explicit patent grant and clear contribution terms while remaining compatible with the selected permissive dependencies. Qt is used under LGPLv3 through dynamic linking with the required notices and relinking rights. Third-party notices are generated from the actual dependency versions.

## ADR-005: Direct PDFium integration

**Status:** Accepted

Use standalone PDFium through its public C API. PDFium supports rendering, text operations, annotations, forms, page editing, and saving. Qt PDF exposes viewing but not the writing operations required by the editor. MuPDF's open-source license is AGPL-3.0-or-later and is not used.

PDFium is pinned to one revision, built statically with V8 and XFA disabled, and wrapped by a small adapter in the worker. It has no stable ABI, so upgrades are explicit changes with tests and a notice review. The application has no engine factory or second backend.

## ADR-006: qpdf for future structural operations

**Status:** Proposed; deferred

Use qpdf for structural transformations and encryption where PDFium is limited. It is not a renderer or annotation editor. It is added with the first operation that needs it and is not a Phase 1 dependency. PDFium owns normal editing and output; qpdf work must validate its output and avoid parser round trips.

## ADR-007: Separate PDF worker process

**Status:** Accepted

Parsing and rendering run in a worker executable, never in the UI process. The worker owns PDFium documents and returns page data and images over a versioned protocol. A worker crash or hang is recovered by reporting the failure and starting a new worker. Process isolation is not treated as a complete sandbox; further OS restrictions can be added around the worker later.

## ADR-008: Bounded asynchronous rendering

**Status:** Accepted

Render asynchronously with request identifiers and document/view generations. Prioritize visible content, coalesce duplicate work, discard stale results, and cache decoded images within a byte limit. Use tiles for large render targets. Requests have hard pixel and message limits, and workers that exceed time limits are terminated.

Implementation uses a fixed 512-pixel tile grid, one in-flight tile request per view, a bounded adjacent prefetch queue, and a 64 MiB byte-bounded LRU decoded-image cache. The worker client applies a 15-second operational request timeout and kills the worker on expiry; protocol message types remain additive and backward-compatible within version 1.

## ADR-009: Offline-first runtime

**Status:** Accepted

Core functionality requires no network. The application includes no telemetry, cloud processing, automatic synchronization, runtime asset downloads, or update checks. Build-time dependency fetching must be explicit and reproducible and must not create a runtime dependency.

## ADR-010: Deferred storage, OCR, and cryptography

**Status:** Accepted

Do not add SQLite, Tesseract, Leptonica, or OpenSSL until the related feature is implemented. App state uses versioned local files until a database is justified. OCR is a later bounded job using local language data. Signature trust and key handling are deferred with signature features. Document content belongs in the PDF, not an application database.

## ADR-011: Milestone-based delivery

**Status:** Accepted

Implement one coherent feature group at a time. Each task updates documentation, builds, and runs relevant tests before the next begins. A feature is marked complete only when its behavior is covered by passing tests.

## ADR-012: PDFium annotations and safe Save As

**Status:** Accepted

Store annotations in the PDF through PDFium's public annotation C API inside the worker: `Highlight`, `Underline`, `Ink`, and sticky-note `Text` subtypes, using additive version-1 protocol messages 16–21. All geometry uses PDF points and bounded JSON payloads; PDFium handles stay in the worker. Appearance streams are generated before `FPDF_SaveAsCopy` by rendering each annotated page with the `FPDF_ANNOT` flag. Because PDFium mutates annotation rectangles for Text and its color getter refuses annotations that have appearance streams, requested color, border width, and rectangle are preserved in custom annotation dictionary keys (`PDForgeColor`, `PDForgeBorder`, `PDForgeRect`) while unsupported annotation subtypes are preserved by the full-document save.

Save As writes to a `mkstemp` file in the destination directory, fsyncs and closes it, reopens it with PDFium to validate page count, page dimensions, and annotation retention, rechecks source/destination state, then atomically renames and fsyncs the directory. It rejects saving onto the open source, symlinks, hard links, foreign-owned or changed destinations, and unexpected existing files without overwrite intent; failures keep the document open and clean up temporary files. Current PDFium limitations are accepted for this slice: generated Underline appearances use 1 pt lines, sticky-note Text uses PDFium's 20×20 symbol, and validation is not an independent parser. Highlight/Underline operate on dragged areas until text selection exists; redaction remains out of scope.
