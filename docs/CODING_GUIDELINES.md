# Coding Guidelines

## General

- Use C++20 and Qt 6.
- Prefer readable, explicit code over clever abstractions.
- Keep classes and functions focused. Keep public interfaces small.
- Use `const` where it clarifies intent.
- Use RAII for resources and avoid raw owning pointers.
- Avoid global mutable state.
- Handle errors explicitly. Do not ignore return values or silently swallow failures.
- Do not suppress compiler warnings without a documented reason.
- Do not use deprecated APIs when a supported alternative exists.

## Qt

- Use QObject parent ownership for widgets and other QObject-derived objects where appropriate.
- Keep QWidget access on the GUI thread.
- Use queued signals or explicit result delivery from asynchronous work.
- Use Qt translation and resource mechanisms where appropriate.
- Respect high-DPI scaling and use device-pixel sizes when working with images.
- Prefer native file dialogs and desktop services when suitable.

## PDF integration

- PDFium headers, types, and calls belong only in `src/worker`.
- The UI and protocol code must compile without PDFium headers or libraries.
- Wrap PDFium handles so lifetimes are explicit and cleanup runs on every path.
- Follow PDFium's API ownership rules. Do not pass C++ exceptions through C callbacks.
- Check dimensions and allocation sizes before asking PDFium to render.
- Convert PDFium errors into worker protocol errors; do not expose engine-specific types.
- Pin the PDFium revision. Treat upgrades as code changes with tests and notice updates.
- Add regression fixtures for rendering, parsing, and save defects.

## Naming

- Application name and user-facing text: `PDForge`.
- Types and namespaces: `PascalCase` as appropriate; internal project namespace `offlinepdf`.
- Functions and variables: `camelCase`.
- Constants: `kCamelCase`.
- Files match their primary class or responsibility.
- Protocol names should describe actions and data, not PDFium concepts.

## Build and tests

- Use CMake target-specific settings rather than global flags.
- Keep debug and release builds working.
- Add tests for new behavior and bug fixes before marking a task complete.
- Keep build artifacts, downloaded dependencies, and binaries out of version control.
- Document dependency versions and build-time fetches.

## Changes

- Keep changes within the current task.
- Do not reformat unrelated files.
- Explain new dependencies and licenses.
- Update documentation when behavior, architecture, or requirements change.
- Do not describe planned features as implemented.
