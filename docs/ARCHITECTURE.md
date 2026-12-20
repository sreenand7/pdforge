# Architecture

## Process boundary

The application has two processes:

- `offline-pdf` contains the Qt Widgets interface, view state, and app-owned data. It never loads PDFs.
- `offline-pdf-worker` parses documents, extracts information, renders pages, and later performs edits and saves. It uses PDFium through its public C API.

PDFium headers and types are confined to `src/worker`. The interface communicates through a versioned message protocol with request identifiers, bounded payloads, and explicit error results. The worker runs as an untrusted-input component: crashes, hangs, and malformed responses must not take down the UI process.

One worker process serves a document at a time. Closing or replacing a document shuts down its worker. A failed worker is reported and discarded; a new worker is started for the next document. Process isolation contains parser crashes, but it is not a complete operating-system sandbox. Any future sandboxing is added around the worker, not by moving PDF parsing back into the UI process.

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

- Visible content is requested first, followed by nearby prefetch regions.
- The view divides large pages into tiles. Tile size and total cached pixels have hard limits.
- Repeated requests are coalesced. A request carries document and view generations, and results from an older generation are discarded.
- The UI owns a byte-bounded cache of decoded images. It does not keep a disk cache of rendered pages.
- Rotation and scale are part of the cache key. Closing a document releases its cache.
- The worker checks requested dimensions and pixel counts before allocating. Oversized requests return an error.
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

Worker operations return typed errors: invalid file, password required, incorrect password, unsupported security, unsupported feature, corrupted document, resource limit exceeded, cancelled, worker unavailable, and internal error. The UI shows a concise message and keeps diagnostic details in local logs.

Messages, strings, page counts, geometry, image dimensions, cache size, and render time have limits. PDF JavaScript, XFA, launch actions, embedded-file execution, and remote resource loading are disabled. External links require an explicit user action when link support is added.

## Deferred components

qpdf is added for structural operations and encryption when those features are implemented. SQLite is added only if app-owned metadata outgrows versioned settings files. OCR uses Tesseract and Leptonica in a separate bounded job. OpenSSL and signature handling are deferred with digital-signature features.
