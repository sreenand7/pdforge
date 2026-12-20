# Phase 0: Engine and Dependency Research

Date: 2026-12-21

This report records the research and the decisions approved for Phase 1. It distinguishes documented behavior from items that still need implementation tests.

## Scope

The application needs a PDF engine that can grow from a viewer into an editor while remaining usable offline and distributable under Apache-2.0. The evaluation covered Qt PDF, standalone PDFium, and MuPDF. Rendering benchmarks were not used to choose the engine.

## PDF engine comparison

| Capability | Qt PDF | PDFium C API | MuPDF |
|---|---|---|---|
| Rendering, text selection, search | Yes | Yes | Yes |
| Annotation creation and editing | No public API | Yes | Yes |
| Form filling | No public API | Yes | Yes |
| Page manipulation | No writing API | Partial | Broad |
| Structural operations and encryption | No | Limited; use qpdf | Broad |
| Permanent redaction | No | No public apply API | Yes |
| Digital signatures | No | Inspect signature fields only | Basic signing and verification |
| API | Qt C++ classes | C API, no stable ABI | C API and generated C++ API |
| Fedora packaging | Qt module | Not packaged upstream | Packaged |
| License | LGPLv3/GPLv2/commercial plus third-party notices | BSD-3-Clause plus third-party notices | AGPL-3.0-or-later or commercial |

Qt PDF documentation lists document loading, rendering, search, selection, links, bookmarks, and navigation classes, but no annotation, form, or page-writing API. Its bundled PDFium snapshot is not exposed for direct editing. Adopting Qt PDF would therefore add an engine replacement to the editor path.

PDFium's public headers provide annotation and form APIs, page objects, page import/delete, and save functions. The public API has a redaction annotation type but no operation that applies redaction to page contents. Signature APIs expose signature data but not general signing or trust validation. PDFium does not provide a stable ABI, so the revision must be pinned.

MuPDF covers most needed operations, including redaction, but its open-source license is AGPL-3.0-or-later. The project selected Apache-2.0 and does not use the AGPL build. A commercial MuPDF license was not pursued.

## Decision

Use standalone PDFium through its public C API in the worker process. Keep the engine behind a small worker-local adapter, not an engine factory.

Work that remains outside PDFium:

- qpdf for structural transformations and encryption when those features are implemented.
- Custom content-stream and image rewriting for permanent redaction, including independent output verification.
- Custom text-layout and font handling for existing-text editing, if that feature passes a later feasibility review.
- Tesseract and Leptonica for OCR.
- Certificate and trust handling for signatures after PDFium's raw signature data is insufficient.

Rendering quality and speed still require measurements on the application's fixtures. The engine choice does not rely on performance claims.

## Supporting libraries

| Area | Choice | Timing | License |
|---|---|---|---|
| Structural PDF operations | qpdf | First structural or encryption feature | Apache-2.0 |
| OCR | Tesseract and Leptonica | Phase 6 | Apache-2.0; BSD-2-Clause |
| Basic images | Qt `QImage` | Available with Qt | Qt license |
| Tests | Qt Test and CTest | Phase 1 | Qt license / BSD-style |
| Persistence | SQLite candidate | Only when local files are insufficient | Public domain |
| Signatures | OpenSSL and certificate handling | Deferred | Apache-2.0 |

OpenCV and a second test framework are not justified. SQLite is deferred because preferences, recent files, and reading positions do not yet require a database.

## Licensing

Apache-2.0 was selected over MIT for its explicit patent grant and contribution terms. It is compatible with the selected permissive dependencies. Qt is linked dynamically under LGPLv3 with notices and relinking rights; static Qt linking is not planned. The exact PDFium third-party inventory depends on the pinned source and build arguments and must be generated from them before distribution.

PDFium is BSD-3-Clause and includes components under permissive licenses such as Apache-2.0, MIT, BSD, IJG, and FreeType's FTL. V8 and XFA are disabled, which avoids unnecessary components. No third-party attribution is added until the pinned source is audited.

## Fedora availability

Read-only package metadata on the Fedora 45 development system showed:

- MuPDF 1.28.2 with C, C++, and development packages.
- qpdf 12.4.2 and qpdf development packages.
- Tesseract 5.5.5, development packages, and language packs.
- Leptonica 1.87.0 development packages.
- SQLite 3.54.1 development packages.
- `qt6-qtpdf-devel`, available for multiple Qt builds.

No standalone upstream PDFium package is available. It must be fetched at a pinned revision and built as a static library. The `deepin-pdfium` package is not upstream PDFium. The PDFium build uses GN and Clang, while the application uses CMake and the installed Qt toolchain. CMake and the application link the resulting static library; they do not integrate the Chromium build system.

qpdf, Tesseract, Leptonica, and SQLite are not Phase 1 dependencies. RPM packaging can use system qpdf and OCR packages later. Flatpak and AppImage must bundle PDFium and include its notices and source information as required.

## Architecture findings

The original architecture separated UI and engine concepts but assumed worker threads were sufficient isolation. PDF parsers process untrusted input in memory-unsafe code, and native rendering can hang. A separate worker process gives a recoverable boundary for crashes, timeouts, and hard cancellation.

Required changes, now recorded in `docs/ARCHITECTURE.md`:

- The UI process never loads PDFium or holds engine objects.
- One worker handles one document at a time. A crashed or timed-out worker is discarded.
- Requests have identifiers and generations. The UI coalesces requests and drops stale results.
- Large pages use bounded tiles. The decoded-image cache has a byte limit and no disk page cache.
- Message sizes, page geometry, pixel counts, and render time are checked.
- A render timeout terminates the worker because PDFium calls cannot safely be interrupted at arbitrary points.
- Worker separation is not a complete sandbox. Additional OS restrictions are a later hardening step.

Phase 1 does not need qpdf, OCR, a database, cryptographic libraries, or an engine abstraction layer.

## Phase 1 dependencies

Available on the development system: CMake, Ninja, GCC/G++, Qt 6 Widgets and Test development files, Python 3, and pkg-config.

PDFium requires its pinned source and a build toolchain using Clang and GN. Some build tools or development libraries may need installation. The PDFium build must first be reduced to explicit GN arguments so the exact Fedora package set is known; no packages are installed without approval.

## Technical risks

- **PDFium build and packaging:** no Fedora package exists. Reproducibility and notice generation depend on a controlled source snapshot and build configuration.
- **API stability:** PDFium has no stable ABI. Wrapping it in the worker limits the impact of version changes.
- **Resource exhaustion:** malformed files, huge pages, and long renders can consume memory or CPU. Limits and worker termination are required from the start.
- **Editing gaps:** PDFium does not supply high-level redaction, signing, or text editing. Those remain separate designs.
- **Performance:** tile size, IPC transport, and cache policy need measurements. No latency targets are set before a baseline exists.
- **Persistence and safety:** later save operations need destination checks, output validation, full rewrites for redaction, and metadata handling. They are not solved by choosing an engine.

## Sources

- Qt PDF module and licensing: <https://doc.qt.io/qt-6/qtpdf-index.html>, <https://doc.qt.io/qt-6/qtpdf-licensing.html>
- Qt PDF C++ classes: <https://doc.qt.io/qt-6/qtpdf-module.html>
- PDFium source and public API: <https://pdfium.googlesource.com/pdfium/+/refs/heads/main/public/>
- PDFium license: <https://pdfium.googlesource.com/pdfium/+/refs/heads/main/LICENSE>
- PDFium build instructions: <https://pdfium.googlesource.com/pdfium/+/refs/heads/main/README.md>
- MuPDF license: <https://mupdf.readthedocs.io/en/latest/license.html>
- qpdf license: <https://qpdf.readthedocs.io/en/stable/license.html>
- Tesseract license: <https://github.com/tesseract-ocr/tesseract/blob/main/LICENSE>
