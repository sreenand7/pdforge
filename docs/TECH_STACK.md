# Technology Stack

## Selected stack

| Area | Choice | Status |
|---|---|---|
| Language | C++20 | Selected |
| UI | Qt 6 Widgets | Selected |
| Build | CMake with Ninja | Selected |
| PDF engine | PDFium, public C API | Selected |
| Structural PDF operations | qpdf | Planned; not a Phase 1 dependency |
| Local persistence | SQLite candidate | Deferred until needed |
| OCR | Tesseract with Leptonica | Deferred |
| Digital signatures | OpenSSL and certificate handling | Deferred |
| Tests | Qt Test and CTest | Selected |
| Packaging | Fedora RPM first | Planned |
| License | Apache-2.0 | Selected |

Development currently targets Fedora 45 with Qt 6.12. Build requirements are recorded in the README as they are established.

## PDFium

PDFium is used directly through its public C API in a separate worker process. The UI process must not include PDFium headers or hold PDFium objects.

The application uses one pinned PDFium revision, `e9fc01804a0c5224ea780ad782abb8cfede628ef`, built as a static library with V8 and XFA disabled. PDFium does not provide a stable ABI, so updates require a deliberate revision bump, license review, and test run. The build is independent of the system Qt installation and does not use Qt PDF.

`scripts/build-pdfium.sh` fetches the pinned PDFium and `depot_tools` revisions recorded in `scripts/pdfium-pin.sh`, builds `libpdfium.a` with the bundled Chromium toolchain and the validated host-compatible GN configuration, and stages the library and public headers under `build/pdfium/`. Only `offline-pdf-worker` links the imported `offline-pdf-pdfium` target. Source fetching is a development-time step; the built application does not download dependencies at runtime.

The worker statically links PDFium, Abseil, Anti-Grain Geometry, FreeType, HarfBuzz, ICU (with stub data), Little CMS, libjpeg-turbo, OpenJPEG, zlib, and header-only fast_float. License texts and required notices are generated from the pinned checkout and the compiled object inventory by `scripts/generate-third-party-notices.py` into `THIRD_PARTY_NOTICES.md`. Qt remains a dynamically linked LGPLv3 dependency and needs its own notices in distribution packaging.

PDFium covers rendering, text extraction, search, annotations, form filling, page objects, importing and deleting pages, and saving. Some operations need another library or custom work:

- qpdf handles structural transformations and encryption where PDFium is limited.
- Permanent redaction needs content-stream and image rewriting with independent verification. PDFium does not expose a public apply-redaction operation.
- PDFium reports signature data but does not provide general signing or trust validation.
- Editing existing text requires custom content-stream and font handling.
- OCR uses Tesseract and Leptonica.
- Page scheduling, caching, coordinate conversion, and save coordination belong to the application.

Qt PDF was evaluated and not selected. It has a useful viewer API but does not expose annotation creation, form editing, page modification, or saving. MuPDF was not selected because its open-source license is AGPL-3.0-or-later; a commercial license would be required for this project's chosen distribution model.

## Supporting libraries

### qpdf

qpdf is an Apache-2.0 C++ library for structural PDF changes, inspection, linearization, and encryption. Add it when the first structural or save operation needs it. Keep it out of the Phase 1 viewer.

When both libraries operate on a document, PDFium owns rendering and editing. qpdf can validate output or perform a defined structural transformation. Do not pass a document back and forth between independent parsers without checking the result.

### OCR

Tesseract (Apache-2.0) and Leptonica (BSD-2-Clause) are the intended OCR components. OCR runs in a separate bounded job and uses locally installed or bundled language data. It must not download data at runtime. These libraries are not needed for Phase 1.

### Images and persistence

Qt's `QImage` handles raster buffers, thumbnails, and format conversion. Leptonica can prepare images for OCR later. OpenCV is not needed.

SQLite remains a candidate for app-owned state if versioned settings files become insufficient. Do not add it while preferences, recent files, and reading positions can be stored safely without a database. Document content and annotations belong in the PDF, not in SQLite.

### Testing

Qt Test is used for unit and UI tests, with CTest as the test runner. Sanitizers and worker-process failure tests cover boundaries that unit tests cannot. A second test framework is unnecessary.

## Dependency rules

- Prefer Apache-2.0-compatible dependencies and record their licenses and notices.
- Pin source dependencies and make build-time fetches explicit and reproducible.
- Do not add runtime downloads, update checks, or network-dependent services.
- Avoid a dependency until a concrete requirement justifies its size and maintenance cost.
- Keep engine-specific headers inside the worker code.
