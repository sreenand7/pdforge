# Architecture

## Process boundary

The application has two processes:

- `pdforge` contains the Qt Widgets interface, view state, and app-owned data. It never loads PDFs.
- `pdforge-worker` parses documents, extracts information, renders pages, and later performs edits and saves. It uses PDFium through its public C API.

PDFium headers and types are confined to `src/worker`. The interface communicates through a versioned message protocol with request identifiers, bounded payloads, and explicit error results. The worker runs as an untrusted-input component: crashes, hangs, and malformed responses must not take down the UI process.

One worker process serves at most one open document at a time. `OpenDocument` loads a local file and returns `DocumentMetadata` containing only the page count and page dimensions; a second open request is rejected until the current document closes. `RenderPage` renders a page of the open document and returns `RenderedPage`; `RenderTile` renders one bounded region of a page at a full-page pixel target and returns `RenderedTile`. `CreateAnnotation` adds a supported annotation to a page and returns `AnnotationCreated`; `ListAnnotations` returns the supported annotations in the open document; `SaveDocument` writes an annotated copy through a checked temporary file and returns `DocumentSaved`. `CloseDocument` releases the PDFium document handle and returns `DocumentClosed`, after which the same worker can open another document. `Shutdown` releases any open document and exits. A failed worker is reported and discarded; a new worker is started for the next operation. The client enforces a 15-second operational request timeout and terminates a worker that stops responding. Process isolation contains parser crashes, but it is not a complete operating-system sandbox. Any future sandboxing is added around the worker, not by moving PDF parsing back into the UI process.

There is no engine factory. The worker directly uses the PDFium adapter. Another engine is introduced only if a concrete requirement cannot be met.

## Code modules

```text
src/
  app/        application entry point and startup
  ui/         Qt widgets and view state
  pdf/        worker protocol and worker client
  worker/     worker executable, process loop, and PDFium adapter
tests/
scripts/
```

Create modules when they have code and tests. Application state and rendering policy stay out of the worker; engine handles and document contents stay out of the UI.

## Rendering

The UI requests page geometry and rendered regions from the worker. Rendering is asynchronous. The UI never waits on the GUI thread for PDF parsing or rasterization.

The UI displays pages asynchronously from tiled worker requests. `RenderPage` remains available for whole-page rendering tests and uses a bounded single-image response:

- The request payload is JSON: `{"pageIndex": 0, "maxWidth": W, "maxHeight": H}`. `pageIndex` is zero-based.
- The worker loads the page with PDFium, scales it to fit within `maxWidth` and `maxHeight` while preserving its aspect ratio, fills a white background, and renders into an alpha BGRA bitmap with `FPDFBitmap_Create` and `FPDF_RenderPageBitmap`.
- The response payload is binary: a 24-byte header followed by pixels. The header starts with `IMG1`, identifies pixel format `1` (BGRA8888, bytes B, G, R, A, independent alpha) with reserved bytes, and stores big-endian `pageIndex`, `width`, `height`, and `stride`. Rows are top-to-bottom and each pixel is four bytes. The frame header, request identifier, version, and 64 MiB frame limit are unchanged.
- Render limits are 4096 pixels per dimension, 8,388,608 total pixels, and 33,554,432 pixel bytes (32 MiB). The 24-byte image header keeps the largest response under 32 MiB plus 24 bytes, within the existing 64 MiB frame cap; frame limits were not raised. The worker validates requested dimensions and pixel counts before allocating a bitmap, and the protocol validates image headers, strides, and buffer sizes before transmitting or decoding pixels.
- Render errors use typed protocol errors: `no_document_open`, `invalid_page`, `invalid_payload`, `resource_limit`, and `render_failed`.
- The UI wraps the decoded byte buffer in a QImage without copying the pixels. Closing or replacing a document clears displayed output and discards pending results by request identifier. A render response that arrives during shutdown is ignored.

Interactive display uses `RenderTile` and `RenderedTile`, protocol message types 14 and 15:

- The request payload is JSON with zero-based `pageIndex`, full-page target dimensions `pageWidth` and `pageHeight`, and tile rectangle `x`, `y`, `width`, and `height`. The full-page dimensions define one coordinate canvas for all tiles of a page view; the tile must lie inside it. Tile canvases are limited to 16,384 pixels per dimension and 67,108,864 total pixels. Individual tiles also obey the whole-page render limits.
- The worker renders the tile into a bitmap exactly `width x height` pixels with a white background by calling `FPDF_RenderPageBitmap` with negative tile offsets over the full-page target size.
- The response payload has a 40-byte header followed by pixels: magic `TIL1`, pixel format byte `1` (BGRA8888), three zero reserved bytes, then big-endian 32-bit `pageIndex`, `x`, `y`, `width`, `height`, `stride`, `pageWidth`, and `pageHeight`.
- `PageView` divides the page pixel area into fixed 512-pixel tiles on a scrollable viewport. It keeps at most one tile request in flight, prioritizes visible tiles center-out, then a bounded set of adjacent prefetch tiles. Repeated view updates cannot queue duplicate requests for an in-flight tile.
- `TileCache` is an in-memory LRU cache bounded to 64 MiB of decoded QImage bytes. Keys include document generation, page index, rotation, full-page pixel dimensions, and tile rectangle. Touching a tile refreshes it; inserting past the limit evicts oldest entries. Closing or replacing a document clears the cache.
- Page, zoom, document, and viewport-generation changes discard in-flight request mappings, so late responses are ignored after validation against the current view. Ambiguous or stale responses never enter the cache.
- If the worker does not answer an operational request within 15 seconds, the client reports an error, terminates the worker, and emits `stopped`; the next open operation starts a fresh worker. A native render call may not be interruptible, so termination is the cancellation mechanism.

Text extraction, search, and later editing work use the same request model. Expensive jobs return progress and can be cancelled between bounded units of work.

## Annotations

The protocol remains version 1 and adds message types 16–21: `CreateAnnotation`, `AnnotationCreated`, `ListAnnotations`, `AnnotationList`, `SaveDocument`, and `DocumentSaved`. Annotation payloads are bounded JSON:

- An annotation has a zero-based `pageIndex`, `type` (`1` Highlight, `2` Underline, `3` Ink, `4` Text), a PDF-point rectangle (`left`, `bottom`, `right`, `top`), an RGBA `color`, a `borderWidth`, optional `strokes` for Ink, and optional `text` for Text.
- Limits are 1024 annotations per page, 64 strokes per ink annotation, 4096 points per stroke, 16384 total points per annotation, 4096 text characters, coordinates within ±10,000,000 points, border width at most 72 points, 4096 listed annotations, and save paths up to 4096 characters. Validation rejects non-finite values, inverted or zero-area rectangles, invalid enums, out-of-range channels, strokes outside their rectangle, and text on non-text annotations.
- `SaveDocument` carries a non-empty destination path, an overwrite flag (default false), and an optional destination snapshot (`exists`, `size`, `lastModifiedMs`). `DocumentSaved` returns the cleaned absolute path.
- Annotation and save errors use typed codes: `no_document_open`, `invalid_page`, `invalid_payload`, `resource_limit`, `annotation_failed`, `destination_exists`, `same_as_source`, `source_changed`, `destination_changed`, `symlink_not_allowed`, `hard_link_not_allowed`, `permission_denied`, `save_failed`, and `validation_failed`.

PDFium annotation access stays in the worker. The worker creates `FPDF_ANNOT_HIGHLIGHT`, `FPDF_ANNOT_UNDERLINE`, `FPDF_ANNOT_INK`, and sticky-note `FPDF_ANNOT_TEXT` annotations, stores text in `/Contents`, and renders with the `FPDF_ANNOT` flag so annotations are included in tiles and full-page renders. Before saving, the worker renders each annotated page into a 1×1 bitmap with `FPDF_ANNOT` to let PDFium generate `/AP /N` appearance streams. Because PDFium's color getter fails once an appearance stream exists, the worker stores the requested color, border width, and rectangle in `PDForgeColor`, `PDForgeBorder`, and `PDForgeRect` annotation string entries; listing falls back to standard PDFium values for annotations created by other applications. Unsupported annotation subtypes are preserved in the saved file but are not listed or edited.

UI annotation interaction maps viewport coordinates through `PageView` to PDF user-space points (origin bottom-left, y inverted) so zoom, scrollbars, and page changes stay aligned. Highlight and Underline use drag rectangles, Ink records a mouse polyline, and Text opens a text-note dialog before requesting creation. Text selection is not implemented yet, so Highlight and Underline currently mark an area rather than selected glyphs. Successful creation marks the document dirty, invalidates the current page's tiles, and refreshes the title. The annotations live in the worker's PDF document until saved.

## Coordinates and page state

Use zero-based page indices internally and one-based labels for display. Page geometry stays in PDF points until rendering. Convert between page points, rotated page coordinates, device pixels, and widget coordinates through one shared set of functions in `PageView`. Device-pixel ratio is part of the conversion. Annotation coordinates are stored in PDF points and converted through the same mapping functions.

The UI tracks unsaved changes and advances the page-view document generation on annotation edits to discard stale tile responses and invalidate the current page render. Undo and redo, when added, operate on document commands rather than rendered images.

## Saving and document safety

Save As is implemented for annotated documents. It follows these rules:

- Opening a document never changes it. Save As always writes to a destination selected by the user; the Save As dialog already confirms existing files, and the worker rechecks the destination snapshot. The open source file is never silently overwritten. Attempting to save onto the open source inode is rejected as `same_as_source`.
- The worker records the source file's device, inode, size, and nanosecond modification time when opening. Saving is refused with `source_changed` if the source changes before or during the save.
- The destination is checked without following symlinks: symbolic links, non-regular files, hard-linked files, files owned by another user, and unexpected existing files (unless overwrite was confirmed) are rejected. When the client supplies a destination snapshot, size and modification time must still match.
- Output is written through a file descriptor for a temporary file in the destination directory, created with `mkstemp` and close-on-exec. Existing permissions are preserved on overwrite; new files use `0600`.
- The worker finishes writing, sets permissions, flushes with `fsync`, and closes the output before validation. It reopens the temporary file with PDFium and validates page count, page dimensions, and total and per-subtype annotation counts before replacing the destination.
- After validation and another source/destination check, the temporary file atomically replaces the destination with `rename`, and the destination directory is flushed with `fsync`. The original is preserved if any earlier step fails, and temporary files are removed on failure. A directory-flush failure after rename is reported even though the replacement already occurred.
- Unsupported annotation subtypes already present in the input are preserved by PDFium's full-document save. Existing annotations of supported subtypes are normalized into the custom metadata keys during appearance generation; invalid or oversized supported annotations are skipped by listing but retained on save.

Current limits: PDFium's generated Underline appearance uses a fixed 1 pt line width, and generated sticky-note Text appearances use PDFium's standard 20×20 note symbol. Highlight/Underline mark dragged areas rather than text selections. Moving, resizing, recoloring, deleting, undo/redo, and annotation sidebars are not implemented. Saved-file validation uses PDFium reopen checks, not an independent extraction path; redaction remains a separate future full-rewrite feature that must never rely on incremental saving or visual coverage.

## Errors and limits

Worker operations return typed errors: missing or unreadable file, invalid or corrupted document, password required, unsupported security, unsupported feature, resource limit exceeded, cancelled, worker unavailable, and internal error. Document lifecycle errors such as opening while a document is already open are also typed. The UI shows a concise message and keeps diagnostic details in local logs. PDFium error codes are mapped to protocol errors in the worker; the UI never interprets engine-specific codes.

Messages, strings, page counts, geometry, image dimensions, cache size, and render time have limits. PDF JavaScript, XFA, launch actions, embedded-file execution, and remote resource loading are disabled. External links require an explicit user action when link support is added.

## Deferred components

qpdf is added for structural operations and encryption when those features are implemented. SQLite is added only if app-owned metadata outgrows versioned settings files. OCR uses Tesseract and Leptonica in a separate bounded job. OpenSSL and signature handling are deferred with digital-signature features.
