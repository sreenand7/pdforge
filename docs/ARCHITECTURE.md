# Architecture

## Process boundary

The application has two processes:

- `pdforge` contains the Qt Widgets interface, view state, and app-owned data. It never loads PDFs.
- `pdforge-worker` parses documents, extracts information, renders pages, and later performs edits and saves. It uses PDFium through its public C API.

PDFium headers and types are confined to `src/worker`. The interface communicates through a versioned message protocol with request identifiers, bounded payloads, and explicit error results. The worker runs as an untrusted-input component: crashes, hangs, and malformed responses must not take down the UI process.

One worker process serves at most one open document at a time. `OpenDocument` loads a local file and returns `DocumentMetadata` containing only the page count and page dimensions; a second open request is rejected until the current document closes. `RenderPage` renders a page of the open document and returns `RenderedPage`. `CloseDocument` releases the PDFium document handle and returns `DocumentClosed`, after which the same worker can open another document. `Shutdown` releases any open document and exits. A failed worker is reported and discarded; a new worker is started for the next operation. Process isolation contains parser crashes, but it is not a complete operating-system sandbox. Any future sandboxing is added around the worker, not by moving PDF parsing back into the UI process.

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

First-page display is implemented as a single bounded `RenderPage` request after `DocumentMetadata` arrives:

- The request payload is JSON: `{"pageIndex": 0, "maxWidth": W, "maxHeight": H}`. `pageIndex` is zero-based.
- The worker loads the page with PDFium, scales it to fit within `maxWidth` and `maxHeight` while preserving its aspect ratio, fills a white background, and renders into an alpha BGRA bitmap with `FPDFBitmap_Create` and `FPDF_RenderPageBitmap`.
- The response payload is binary: a 24-byte header followed by pixels. The header starts with `IMG1`, identifies pixel format `1` (BGRA8888, bytes B, G, R, A, independent alpha) with reserved bytes, and stores big-endian `pageIndex`, `width`, `height`, and `stride`. Rows are top-to-bottom and each pixel is four bytes. The frame header, request identifier, version, and 64 MiB frame limit are unchanged.
- Render limits are 4096 pixels per dimension, 8,388,608 total pixels, and 33,554,432 pixel bytes (32 MiB). The 24-byte image header keeps the largest response under 32 MiB plus 24 bytes, within the existing 64 MiB frame cap; frame limits were not raised. The worker validates requested dimensions and pixel counts before allocating a bitmap, and the protocol validates image headers, strides, and buffer sizes before transmitting or decoding pixels.
- Render errors use typed protocol errors: `no_document_open`, `invalid_page`, `invalid_payload`, `resource_limit`, and `render_failed`.
- The UI wraps the decoded byte buffer in a QImage without copying the pixels and applies the display scale to preserve high-DPI sizing. The worker writes the frame header and image payload separately to avoid assembling a second copy for transmission.
- Closing or replacing a document clears the displayed page and discards pending render results by request identifier. A render response that arrives during shutdown is ignored.

Tile rendering, prefetching, request coalescing, and a bounded cache are not implemented yet:

- Visible content will be requested first, followed by nearby prefetch regions.
- The view will divide large pages into tiles. Tile size and total cached pixels will have hard limits.
- Repeated requests will be coalesced. Requests will carry document and view generations, and results from an older generation will be discarded.
- The UI will own a byte-bounded cache of decoded images. It will not keep a disk cache of rendered pages.
- Rotation and scale will be part of the cache key. Closing a document will release its cache.
- A native render call may not be interruptible. A worker that exceeds its deadline can be terminated and restarted without blocking the UI.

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
