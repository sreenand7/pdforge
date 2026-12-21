# Architecture

## Process boundary

The application has two processes:

- `pdforge` contains the Qt Widgets interface, view state, and app-owned data. It never loads PDFs.
- `pdforge-worker` parses documents, extracts information, renders pages, and later performs edits and saves. It uses PDFium through its public C API.

PDFium headers and types are confined to `src/worker`. The interface communicates through a versioned message protocol with request identifiers, bounded payloads, and explicit error results. The worker runs as an untrusted-input component: crashes, hangs, and malformed responses must not take down the UI process.

One worker process serves at most one open document at a time. `OpenDocument` loads a local file and returns `DocumentMetadata` containing only the page count and page dimensions; a second open request is rejected until the current document closes. `RenderPage` renders a page of the open document and returns `RenderedPage`; `RenderTile` renders one bounded region of a page at a full-page pixel target and returns `RenderedTile`. `CloseDocument` releases the PDFium document handle and returns `DocumentClosed`, after which the same worker can open another document. `Shutdown` releases any open document and exits. A failed worker is reported and discarded; a new worker is started for the next operation. The client enforces a 15-second operational request timeout and terminates a worker that stops responding. Process isolation contains parser crashes, but it is not a complete operating-system sandbox. Any future sandboxing is added around the worker, not by moving PDF parsing back into the UI process.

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

Text extraction, search, and annotation work use the same request model when they are implemented. Expensive jobs return progress and can be cancelled between bounded units of work.

## Coordinates and page state

Use zero-based page indices internally and one-based labels for display. Page geometry stays in PDF points until rendering. Convert between page points, rotated page coordinates, device pixels, and widget coordinates through one shared set of functions. Device-pixel ratio is part of the conversion, and tests cover fractional scaling and rotation before annotation tools are added.

Each open document has a revision. Edits increment the revision, invalidate affected page renders, and mark the document dirty. Undo and redo operate on document commands, not on rendered images.

## Saving and document safety

Saving is implemented with the first editing feature. It follows these rules:

- Opening a document never changes it. Save As is the default.
- Write through a file descriptor for a temporary file in the destination directory, created with restrictive permissions.
- Let the worker finish and close the output before validating it.
- Reopen and validate the output with the engine and, where useful, qpdf.
- Check that the destination has not changed since it was opened before replacing it.
- Flush the file and directory, then replace the destination atomically only after explicit overwrite intent.
- Preserve the original if any step fails, and remove temporary files on failure or the next startup.
- Handle permissions, symbolic links, hard links, ownership, and extended attributes explicitly. Do not silently replace a symlink target or break a hard link without explaining the result.
- Redaction forces a full rewrite with unused objects removed. Incremental saving must never be used for content removal. Verify the reopened output by extracting text and rendering the affected pages.

## Errors and limits

Worker operations return typed errors: missing or unreadable file, invalid or corrupted document, password required, unsupported security, unsupported feature, resource limit exceeded, cancelled, worker unavailable, and internal error. Document lifecycle errors such as opening while a document is already open are also typed. The UI shows a concise message and keeps diagnostic details in local logs. PDFium error codes are mapped to protocol errors in the worker; the UI never interprets engine-specific codes.

Messages, strings, page counts, geometry, image dimensions, cache size, and render time have limits. PDF JavaScript, XFA, launch actions, embedded-file execution, and remote resource loading are disabled. External links require an explicit user action when link support is added.

## Deferred components

qpdf is added for structural operations and encryption when those features are implemented. SQLite is added only if app-owned metadata outgrows versioned settings files. OCR uses Tesseract and Leptonica in a separate bounded job. OpenSSL and signature handling are deferred with digital-signature features.
