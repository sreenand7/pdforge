# Instructions for Coding Agents

This file is the project-wide source of truth for coding agents working in this repository.

## Project summary

Offline PDF is an offline-first PDF viewer and editor for Linux, initially targeting Fedora KDE Plasma. It is an open-source project licensed under Apache-2.0. The user directs product decisions and reviews work; coding agents implement approved tasks.

## Read before making changes

1. Read `README.md`.
2. Read `docs/PROJECT.md`, `docs/REQUIREMENTS.md`, and `docs/ARCHITECTURE.md`.
3. Read the relevant specialist document in `docs/` before changing its area.
4. Read `docs/DECISIONS.md` for architecture decisions.
5. Inspect existing code and tests before changing them.
6. Read `docs/research/PHASE_0_RESEARCH.md` for selected libraries and known gaps.

Do not assume a planned feature exists. `docs/DEVELOPMENT_ROADMAP.md` records progress.

## Non-negotiable principles

- Core functions must work locally with networking disabled.
- Never add telemetry, analytics, cloud APIs, online document processing, or automatic synchronization.
- Never silently overwrite a source PDF. Destructive operations need explicit intent and safe-save behavior.
- Preserve PDF content and unsupported objects where practical. Warn when an operation may discard content.
- Keep UI code separate from PDF engine code. PDFium belongs only in the worker process.
- Use standalone PDFium's public C API. Do not switch engines without approval.
- Do not add an engine factory or a second abstract layer for a possible future engine.
- Run parsing, rendering, OCR, compression, and batch work outside the UI thread and, for PDF parsing, outside the UI process.
- Use bounded caches, resource limits, and lazy or tiled rendering. Do not render whole documents eagerly.
- Add automated tests with each feature and run the relevant build and tests.
- Do not claim support for a PDF feature until it has been tested against representative files.
- Check official documentation and installed headers for the exact library version. Do not invent APIs.

## Working method

For each task:

1. State the scope and acceptance criteria.
2. Inspect relevant files and current Git status.
3. Implement the smallest coherent change.
4. Add or update tests.
5. Configure, build, and run relevant tests.
6. Fix failures before continuing.
7. Review the diff for unrelated changes, unsafe file operations, and new dependencies.
8. Update documentation and roadmap status when behavior or decisions change.

Do not start the next milestone until the current milestone's acceptance criteria are met or the user reprioritizes it.

## Code and build conventions

- Primary language: C++20.
- UI: Qt 6 Widgets.
- Build: CMake with Ninja; tests through CTest and Qt Test.
- Keep modules small with explicit ownership and responsibilities.
- Use RAII and Qt parent-child ownership appropriately.
- Prefer Qt types at UI and platform boundaries. Keep conversions explicit.
- Avoid global mutable state and manager classes that own unrelated behavior.
- Use signals and slots for UI events, not as a substitute for domain interfaces.
- Keep dependencies minimal and justify each addition.
- Do not commit build directories, downloaded dependencies, binaries, local settings, private PDFs, or user data.

## PDF safety

- Treat PDFs as untrusted input.
- Handle malformed, encrypted, huge, and unsupported files gracefully.
- Do not execute embedded files, JavaScript, launch actions, or external links automatically. PDFium is built without V8 and XFA.
- External links require an intentional user action and open through the desktop.
- Never treat a visual cover as redaction. A future redaction feature must remove underlying content and verify the output.
- Use temporary files safely and clean them up.
- Save through a temporary file in the destination filesystem, validate it, and replace the destination atomically only after explicit confirmation.
- Preserve the original when saving to a new file or when an operation fails.

## Offline verification

- No runtime network requests are allowed for core behavior.
- Do not add update checkers or remote asset/font downloads.
- OCR language data and other resources must be local, with setup guidance when missing.
- Include a manual or automated check that supported operations work with networking disabled.
- Development tools may access the internet; the shipped application must not depend on it.

## Licensing

Apache-2.0 is the application license. Before adding, upgrading, bundling, or distributing a dependency:

- identify its exact version and license;
- check transitive and bundled components;
- record required notices and attribution;
- explain copyleft obligations, such as dynamic Qt under LGPLv3;
- update `docs/TECH_STACK.md` and `docs/DECISIONS.md` when the dependency or obligation changes.

Do not add AGPL components such as MuPDF's open-source build. Do not invent attributions. Generate third-party notices from the actual pinned sources.

## Current constraints

- Phase 1 dependencies are Qt 6 Widgets and Test, CMake, Ninja, and a pinned PDFium build.
- qpdf is added with the first structural operation that needs it.
- SQLite, Tesseract, Leptonica, and OpenSSL are deferred.
- PDFium build tools are not installed without user approval.
- Do not create Git commits unless explicitly asked.

## Scope discipline

The initial goal is a dependable reader, then annotations and page operations. Advanced features such as existing-text editing, XFA, PDF/A validation, digital signing, and secure redaction must not block the first working viewer. Do not build plugin infrastructure without a concrete requirement.
