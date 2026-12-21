# PDForge

PDForge is a PDF viewer and editor for Linux desktops. Core reading and editing features are designed to work without a network connection.

The initial desktop target is Fedora KDE Plasma, with portability to other Linux desktops as a goal.

**Status:** Phase 1 is complete and Phase 4 is in progress. Opening ordinary unencrypted PDFs, page navigation, zoom and fit controls, tiled rendering through the isolated PDFium worker, bounded in-memory caching, worker request timeouts, and basic PDF annotations are implemented and tested. Highlight, Underline, Freehand Ink, and Text note annotations can be persisted inside the PDF with safe Save As while preserving the original file. Phase 2 reading features are not yet complete. Features are listed as available only after code and tests exist.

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

Debug build and test:

```sh
./scripts/build-pdfium.sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug --output-on-failure
```

Release build and test:

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release --output-on-failure
```

If the staged library is elsewhere, set `OFFLINE_PDF_PDFIUM_ROOT` when configuring, or override `OFFLINE_PDF_PDFIUM_LIBRARY` and `OFFLINE_PDF_PDFIUM_INCLUDE_DIR`.

## Running

Start the viewer from the build tree:

```sh
./build/debug/bin/pdforge
# or
./build/release/bin/pdforge
```

PDForge starts `pdforge-worker` from the same directory as the application executable to parse documents and render pages. The UI process does not link PDFium or a network module. Run the worker's built-in PDFium self-test with:

```sh
./build/debug/bin/pdforge-worker --self-test
./build/release/bin/pdforge-worker --self-test
```

Keyboard shortcuts include Ctrl+O to open, Ctrl+Shift+S for Save As, Ctrl+W to close, PgUp/PgDn for previous/next page, Ctrl+G to go to a page, Ctrl++/Ctrl+= and Ctrl+- for zoom, Ctrl+2 for 100% zoom, Ctrl+1 for fit width, and Ctrl+0 for fit page.

## Annotations and saving

The Annotate menu contains Highlight, Underline, Freehand Drawing, and Text Note tools. Highlight and Underline mark a dragged page area, Freehand Drawing records a mouse path, and Text Note opens a multi-line dialog after a page click. Annotations are stored in the worker's PDF document; draw or add annotations, then use File > Save As to write a new or explicitly overwritten PDF. Save As never silently overwrites the open source PDF, preserves the source if saving fails, and keeps the current document open after errors. The saved file includes PDF appearance streams so annotations appear when reopened without PDForge.

Current limitations: Highlight and Underline use page areas because text selection is not yet implemented; strikethrough, shapes, text boxes, selecting/moving/deleting annotations, undo/redo, and an annotation sidebar are not yet implemented. PDFium's generated Underline appearance uses a fixed 1 pt line width, and sticky-note Text uses its standard 20×20 symbol.

## Testing and verification

The test suite uses Qt's offscreen platform and does not require a display. It covers protocol validation, real PDFium worker rendering and errors, worker timeouts and restartability, tile caching and scheduling, annotation creation/listing/save/reopen persistence, save-failure safety, and main-window interaction. The `pdfium-smoke` test runs the worker self-test against a generated PDF.

Phase 1 and the current annotation slice were verified with networking disabled using a Linux network namespace:

```sh
unshare -Urn -- ctest --preset debug --output-on-failure
unshare -Urn -- ctest --preset release --output-on-failure
unshare -Urn -- env QT_QPA_PLATFORM=offscreen timeout 3s ./build/release/bin/pdforge
```

The final command is expected to exit with status 124 after the timeout while the application is running normally. On systems without user namespaces, use another network-disabled environment or disable networking manually. The tests open, render, navigate, zoom, annotate, and save PDFs through the real worker without network access.

Worker isolation is checked by confirming that PDFium source references (`FPDF*`) occur only under `src/worker`, that `libpdforge-ui.a` has no undefined PDFium symbols, and that `pdforge` does not link `Qt6Network` or a PDFium shared library. The full test suites pass in this configuration under both Debug and Release builds.

Regenerate and verify the license notices after changing the PDFium pin or build configuration:

```sh
./scripts/generate-third-party-notices.py
./scripts/generate-third-party-notices.py --check
```

## License

Apache License 2.0. See `LICENSE` and `THIRD_PARTY_NOTICES.md`.
