# PDForge

PDForge is a PDF viewer and editor for Linux desktops. Core reading and editing features are designed to work without a network connection.

The initial desktop target is Fedora KDE Plasma, with portability to other Linux desktops as a goal.

**Status:** Phase 1 is in progress. Opening ordinary unencrypted PDFs, displaying the first page through the isolated PDFium worker, and closing documents with clear error reporting are implemented; page navigation and zoom are next. Features are listed as available only after code and tests exist.

## Technology

| Area | Choice |
|---|---|
| Language | C++20 |
| User interface | Qt 6 Widgets |
| Build | CMake and Ninja |
| PDF engine | PDFium, public C API in a worker process |
| Structural PDF operations | qpdf, introduced when needed |
| Local persistence | Deferred until app state requires it |
| OCR | Tesseract and Leptonica, deferred |
| Tests | Qt Test and CTest |
| License | Apache-2.0 |

See `docs/TECH_STACK.md` for the reasoning and deferred dependencies.

## Documentation

- `docs/PROJECT.md`: scope, goals, and target platform.
- `docs/REQUIREMENTS.md`: product requirements and priorities.
- `docs/ARCHITECTURE.md`: process boundaries, rendering, and document safety.
- `docs/TECH_STACK.md`: selected libraries and deferred dependencies.
- `docs/UI_UX.md`: interface and accessibility principles.
- `docs/DEVELOPMENT_ROADMAP.md`: milestones and acceptance criteria.
- `docs/OFFLINE_PRIVACY.md`: offline behavior and threat model.
- `docs/TESTING.md`: test strategy.
- `docs/CODING_GUIDELINES.md`: implementation conventions.
- `docs/DECISIONS.md`: architecture decision records.
- `docs/research/PHASE_0_RESEARCH.md`: engine and dependency research.
- `THIRD_PARTY_NOTICES.md`: generated notices for PDFium and compiled dependencies.

## Building

Requirements: CMake 3.25 or newer, Ninja, a C++20 compiler, Qt 6 with the Widgets and Test modules, Git, and Python 3.

The pinned PDFium static library and public headers are built separately from the application and staged under the ignored `build/pdfium/` directory. The first dependency build requires network access to fetch the pinned PDFium source tree and its bundled toolchain; neither the application build nor runtime downloads anything.

```sh
./scripts/build-pdfium.sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
./build/debug/bin/pdforge
```

PDForge starts `pdforge-worker` from the same directory as the application executable to parse documents and render pages. If the staged library is elsewhere, set `OFFLINE_PDF_PDFIUM_ROOT` when configuring, or override `OFFLINE_PDF_PDFIUM_LIBRARY` and `OFFLINE_PDF_PDFIUM_INCLUDE_DIR`. For Release builds, use the `release` preset. The test suite uses Qt's offscreen platform and does not require a display; the `pdfium-smoke` test runs the worker's non-GUI self-test against a generated PDF.

Regenerate the license notices after changing the PDFium pin or build configuration:

```sh
./scripts/generate-third-party-notices.py
./scripts/generate-third-party-notices.py --check
```

## License

Apache License 2.0. See `LICENSE` and `THIRD_PARTY_NOTICES.md`.
