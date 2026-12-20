# Project Definition

## Vision

A dependable PDF viewer and editor for Linux that works locally, respects desktop conventions, and protects users' documents. It should feel at home on KDE Plasma while remaining usable on other Linux desktops.

## Intended users

The application is for people who need to read, annotate, organize, and export PDF documents on a Linux computer without sending documents to online services.

The main workflow is reading and navigating a document, followed by annotations and page operations. Advanced editing features are added only when their safety and compatibility can be tested.

## Product principles

1. Offline by design: core functionality must not depend on internet access.
2. Document safety: protect original documents and avoid silent data loss.
3. Responsive operation: render pages lazily, bound memory use, and keep expensive work out of the UI process.
4. Minimal but capable: show common tools clearly and place less common tools in contextual controls.
5. Linux integration: support Wayland and X11, file associations, printing, themes, and standard packaging.
6. Incremental delivery: ship a reliable reader before attempting advanced editing.

## Goals

- Open and read common PDF documents reliably.
- Support navigation, search, bookmarks, and text selection.
- Support common annotations and page operations.
- Save safely and preserve document content where the selected libraries allow it.
- Work without a network connection.
- Provide clear errors and recovery behavior.

## Non-goals for the first release

- Cloud synchronization or collaboration.
- Browser or mobile applications.
- Reflowing arbitrary PDFs like a word processor.
- Full support for XFA or vendor-specific extensions.
- A plugin system or third-party scripting.
- A general-purpose digital-signature validation policy.

## Target platform

- Initial development and test platform: Fedora KDE Plasma.
- Window systems: Wayland and X11.
- Distribution order: local development build, Fedora RPM, then Flatpak and AppImage after stabilization.

## Success criteria

The first usable release should open ordinary and large PDFs without freezing the UI, provide reliable navigation and text features, use bounded memory, preserve source files unless the user explicitly overwrites them, and run with networking disabled. It must pass the core test suite and the manual compatibility checklist.
