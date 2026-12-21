# Product Requirements

Status labels: **MVP** = required for first useful reader; **Later** = planned after MVP; **Advanced** = only after feasibility review.

## 1. PDF viewer

| Requirement | Priority |
|---|---|
| Open/close PDF documents | MVP |
| Multiple document tabs | MVP |
| Single-page and continuous scrolling modes | MVP |
| Zoom in/out, fit page, fit width, custom zoom | MVP |
| Next/previous page and jump to page | MVP |
| Page thumbnails | MVP |
| Table of contents / document outline | MVP |
| Search text and highlight results | MVP |
| Select and copy text | MVP |
| Remember per-document reading position | MVP |
| Fullscreen and distraction-free reading | Later |
| Two-page/book view | Later |
| Bookmarks managed by the app | Later |
| Rotate view/pages | Later |
| Dark mode and system theme integration | MVP |
| Internal and external link navigation | MVP |
| Previous/next view history | Later |
| Page labels and advanced selection | Later |

## 2. Annotation and editing

| Requirement | Priority |
|---|---|
| Highlight, underline, strikethrough | MVP after viewer |
| Sticky notes and comments | Later |
| Freehand drawing | Later |
| Text boxes, shapes, arrows, images | Later |
| Add signatures (visual signature image) | Later |
| Move, resize, recolor, and delete annotations | Later |
| Annotation list/sidebar and filters | Later |
| Annotation author/time metadata | Later |
| Undo/redo | Later |
| Save annotations and save as new PDF | MVP after annotation support |
| Flatten annotations | Advanced; warn that operation is destructive |
| Edit existing PDF text and font properties | Advanced; feasibility review required |

Current annotation slice implemented: drag-area Highlight and Underline, freehand Ink drawing, and sticky-note Text annotations, stored in the PDF and saved through safe Save As with source preservation and destination conflict checks. Strikethrough, glyph-level text selection, shapes and text boxes, move/resize/delete, properties/sidebar, comments, author/time metadata, and undo/redo remain later work.

## 3. Page management

| Requirement | Priority |
|---|---|
| Rotate individual pages | Later |
| Delete, insert blank, duplicate pages | Later |
| Insert pages from another PDF | Later |
| Rearrange pages with drag and drop | Later |
| Extract selected pages | Later |
| Merge and split PDFs | Later |
| Batch page operations | Advanced |

## 4. PDF utilities

| Requirement | Priority |
|---|---|
| Print through desktop print system | Later |
| Export pages to PNG/JPEG | Later |
| Convert images to PDF | Later |
| Compress/optimize PDFs | Later; preserve a safe original |
| Password-protected PDF opening | MVP |
| Fill standard AcroForms | Later |
| Edit document metadata | Later |
| OCR scanned documents | Advanced |
| Verify digital signatures | Advanced |
| Create digital signatures | Advanced |
| PDF comparison | Advanced |
| Permanent redaction | Advanced; security-critical |
| PDF/A validation/conversion | Advanced |
| Layers and embedded attachments | Advanced |

## 5. User experience

| Requirement | Priority |
|---|---|
| Recent files | MVP |
| Drag-and-drop opening | MVP |
| Keyboard shortcuts | MVP |
| Customizable shortcuts and toolbar | Later |
| Session restoration | Later |
| Per-document reading position | MVP |
| Autosave/recovery of app state and annotations | Later |
| File properties/document information | Later |
| Reading progress | Later |
| Split-screen comparison | Advanced |
| Configurable settings and themes | MVP |
| Accessible keyboard navigation | MVP |

## 6. Advanced capabilities

- Offline OCR with locally installed language data.
- Local text-to-speech using an offline engine, if feasible.
- Advanced form support; XFA support is not promised.
- PDF/A support with clearly stated validation limitations.
- Optional-content groups/layers.
- Embedded attachments with safe, explicit extraction.
- Advanced font handling and fallback behavior.
- Digital signing and certificate management.
- PDF permissions and encryption handling.
- Batch processing.
- Document comparison.
- Plugin support only after a concrete use case and security model exist.

## 7. Linux integration

- Native Linux desktop application.
- Wayland and X11 support.
- `.desktop` launcher and application icon.
- Open PDFs from file manager and other applications.
- Drag-and-drop from file manager.
- Desktop notifications only for meaningful local task completion.
- System light/dark preference integration where available.
- Printing through the desktop print stack.
- Fedora RPM first; Flatpak and AppImage later.

## 8. Performance and reliability

- Fast page rendering.
- Large-document support.
- Lazy rendering and bounded page cache.
- Background rendering and cancellable long operations.
- Smooth scrolling.
- Crash recovery and safe-save behavior.
- Robust malformed-file and password error handling.
- Unit, integration, and PDF compatibility tests.
- No UI-thread blocking for expensive operations.

## 9. Explicit safety requirements

- Never execute PDF JavaScript, launch actions, or embedded attachments automatically.
- Do not fetch remote resources while opening a document.
- Ask before opening external links.
- Redaction must remove underlying content, not merely cover it visually.
- Explain when a feature cannot preserve unsupported objects.
- Never silently overwrite a source file.
- Detect changes to a destination file made outside the application before overwriting it.
- Remove underlying content during redaction and validate the rewritten file.
