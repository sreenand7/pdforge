# Development Roadmap

Milestones are completed only when their code and tests pass. Checkboxes record implementation status.

## Phase 0: Research and decisions

- [x] Compare PDF engines against viewer and editor requirements.
- [x] Review licensing and select an Apache-2.0-compatible direction.
- [x] Select standalone PDFium through its public C API.
- [x] Define the worker-process boundary, bounded rendering, and safe-save constraints.
- [x] Record deferred dependencies and technical risks.

Research and decisions are recorded in `docs/research/PHASE_0_RESEARCH.md` and `docs/DECISIONS.md`.

## Phase 1: First working viewer

- [x] CMake, Ninja, C++20, and Qt 6 Widgets project.
- [x] Main window, menus, toolbar, status area, and empty state.
- [x] Worker executable and versioned protocol.
- [x] Worker handshake, shutdown, crash detection, and restart.
- [x] Pinned PDFium build and smoke test.
- [x] Open and close a PDF through a file dialog, display page metadata, and report common errors.
- [x] Display the first page through the worker.
- [x] Previous/next page navigation and page jump.
- [x] Zoom controls and fit modes.
- [x] Bounded cache, request coalescing, stale-result discard, and tiles where needed.
- [x] Render limits and worker timeout tests.
- [x] Build/test instructions and offline verification.

**Exit criteria:** the application opens and displays ordinary unencrypted PDFs, navigation and zoom work, malformed input produces clear errors, and PDF parsing stays outside the UI process.

Phase 1 is complete. Build, test, run, and network-disabled verification instructions are documented in `README.md`; PDFium remains confined to `src/worker`.

## Phase 2: Core reader

- [ ] Multiple document tabs.
- [ ] Continuous scrolling and lazy visible-page rendering.
- [ ] Text selection and copy.
- [ ] Search with highlighted results.
- [ ] Outline, links, and thumbnails.
- [ ] Password entry for supported encryption schemes.
- [ ] Rotation and additional view controls.
- [ ] Large-document and memory profiling.

**Exit criteria:** reliable daily reading on the test corpus; large documents do not freeze the UI.

## Phase 3: Reading experience

- [ ] Recent files.
- [ ] Per-document reading position.
- [ ] Session restoration.
- [ ] Light, dark, and system theme for application chrome.
- [ ] Fullscreen reading.
- [ ] View history and document properties.
- [ ] Accessibility review with keyboard and screen-reader checks.

**Exit criteria:** state persists safely and interface behavior is consistent across themes and input methods.

## Phase 4: Annotations

- [ ] Highlight, underline, and strikethrough.
  - [x] Highlight and underline drag-area annotations saved in PDF.
  - [ ] Strikethrough and glyph-level text selection for underline/highlight.
- [ ] Notes and comments.
  - [x] Sticky-note text annotations entered through a dialog.
  - [ ] Comment threads and sidebar.
- [ ] Freehand drawing, shapes, and text boxes.
  - [x] Freehand Ink drawing using mouse input.
  - [ ] Shapes and text boxes.
- [ ] Select, move, resize, and delete annotations.
- [ ] Annotation properties and sidebar.
- [ ] Undo and redo.
- [x] Save As, reopen, source preservation, and destination/source conflict detection.
- [ ] Independent validation of saved output (current validation reopens with PDFium and checks page count, dimensions, and annotation retention).

Phase 4 is in progress: Highlight, Underline, Freehand Ink, and Text notes can be created, persisted inside saved PDFs, listed from worker state, and reopened. The remaining Phase 4 items stay unchecked.

**Exit criteria:** annotations survive close and reopen and remain aligned across zoom, rotation, and display scaling.

## Phase 5: Page operations and utilities

- [ ] qpdf integration for operations PDFium does not cover.
- [ ] Rotate, insert, delete, duplicate, and reorder pages.
- [ ] Extract, merge, and split documents.
- [ ] Export images and create PDFs from images.
- [ ] Print, metadata editing, and compression.
- [ ] Encryption handling and permission checks.

**Exit criteria:** operations preserve the source and have tests for failure and malformed-input cases.

## Phase 6: Advanced features

Each feature requires a separate design and test plan.

- [ ] OCR with local language data.
- [ ] AcroForm filling.
- [ ] Signature verification and signing with explicit trust policy.
- [ ] Permanent redaction with full rewrite and output verification.
- [ ] Existing-text editing feasibility.
- [ ] PDF/A and layers evaluation.

XFA, lossless arbitrary text editing, complete PDF/A conformance, and guaranteed signature validity are not promised.

## Phase 7: Packaging and stabilization

- [ ] Performance and memory limits validated.
- [ ] Crash recovery for unsaved app state.
- [ ] Security review and worker sandboxing where practical.
- [ ] Network-isolation test.
- [ ] Compatibility corpus.
- [ ] Fedora RPM.
- [ ] Flatpak and AppImage.
- [ ] License notices and release documentation.

**Release gate:** core tests pass, source documents are protected, offline operation is verified, and all distributed binaries include accurate license notices.
