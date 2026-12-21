# Testing Strategy

Tests use Qt Test and run through CTest. Each implementation task adds tests for the behavior it introduces.

## Layers

### Unit tests

Cover logic that does not need a real PDF:

- protocol encoding, bounds checks, request identifiers, malformed messages, and render request/response payload validation;
- worker lifecycle and error mapping;
- page geometry, zoom, fit calculations, and tile selection;
- coordinate conversion, including rotation and fractional display scaling;
- cache limits and eviction;
- request generation and stale-result rejection;
- settings serialization and recent-file handling when added.

### Worker integration tests

Use the real worker executable and generated fixtures:

- handshake, version mismatch, orderly shutdown, crashes, and timeouts;
- PDFium library initialization, loading a generated in-memory PDF, page count, page dimensions, and a rendered bitmap pixel check through `pdforge-worker --self-test` (CTest target `pdfium-smoke`);
- opening documents, page counts, page sizes, close/reopen lifecycle, duplicate-open rejection, and distinct typed errors for missing/unreadable files, malformed PDFs, password-protected documents, and unsupported security;
- rendering pages, pixel dimensions and BGRA pixel values, pages with different dimensions, aspect-ratio scaling, invalid page indices, rendering without an open document, invalid render payloads, dimension/pixel resource limits, and closing while a render is pending;
- rendering tiles with quadrant fixtures, tile pixel cropping, partial edge tiles, invalid tile geometry, missing documents, tile/canvas resource limits, and closing while a tile request is pending;
- creating Highlight, Underline, Ink, and Text annotations, listing them, rendering annotated pages, saving as a new PDF, and closing and reopening both the untouched source and the saved output to verify persistence and geometry;
- listing annotations already present in external PDFs, preserving unsupported annotation subtypes across Save As, rejecting invalid annotation and save payloads, enforcing per-page/list limits, and verifying error cases;
- save failure handling with same-as-source, existing destination, symlink, hard link, destination ownership and snapshot changes, missing destination directories, write permission denial, and source modification during save; each failure keeps the open document usable, preserves the source, and leaves no temporary save files;
- worker request timeout termination, error reporting, `stopped` delivery, and worker restartability using a deliberately hung fake worker;
- tile cache byte accounting, LRU eviction, replacement, removal, and byte-limit changes;
- tile scheduling with a controllable fake worker: visible-before-prefetch priority, in-flight request coalescing, and stale page/zoom response discard;
- stale render results after close or replacement in the client and UI;
- oversized messages and malformed worker output;
- save and reopen behavior for every supported edit.

PDFium runs only in the worker. Tests inspect its results through the protocol and rendered output. Building and running tests requires the pinned PDFium library staged by `scripts/build-pdfium.sh`; the test suite does not require network access at test time.

### Build and notice checks

Before release, run `./scripts/generate-third-party-notices.py --check` after building PDFium to verify `THIRD_PARTY_NOTICES.md` matches the pinned checkout, GN arguments, and compiled archive object inventory.

### Offline and isolation checks

Run both builds' test suites inside a network-isolated namespace, for example `unshare -Urn -- ctest --preset release --output-on-failure`, and verify application startup in the same environment. The UI and worker tests exercise opening, rendering, navigation, and zoom through the real worker without network access.

Confirm worker isolation statically and from the build products: PDFium references must occur only under `src/worker`, the UI library must have no undefined PDFium symbols, and `pdforge` must not link a PDFium library or `Qt6Network`. Record the results with the final test run.

### UI tests

Run widget tests offscreen through Qt Test. Cover the empty state, document action states, opening through the file-open dialog path where practical, metadata display, automatic tiled page display with preserved aspect ratio and pixel content after replacement without stale output, close/reopen behavior, loading state, distinct open and render error presentation, previous/next page controls, page number input and keyboard shortcuts, page/zoom status updates, zoom in/out/reset, fit-width/fit-page modes, action enablement at zoom and page limits, and annotation/Save As workflows. Annotation UI tests cover tool selection, drag-area and ink coordinate mapping across zoom, scroll, and page changes, text-note request geometry and clamping, ignored tiny/outside gestures, tile invalidation and rerender after annotation creation, dirty title state, text-note dialog accept/cancel, Save As success, and save errors preserving the loaded document and original file. Render-error and scheduler tests use the fixture worker with controlled failure, delayed-response, and request-logging modes.

### Manual checks

Run on Fedora KDE under Wayland and X11. Check fractional scaling, multiple monitors, file-manager opening, printing, and desktop theme behavior as those features are added.

## Fixtures

Generate small PDFs in tests where possible: blank pages with known dimensions, solid-color regions, distinct pages, and malformed structures. These are easy to license and produce stable expectations.

Maintain a legally redistributable corpus for broader integration work, covering multi-column text, embedded fonts, image-heavy and scanned pages, large page counts, rotations, annotations, outlines, links, AcroForms, encryption, damage, unusual color spaces, and attachments. Do not commit private documents.

Rendered-image assertions use simple known inputs. Font rasterization and library version differences make broad pixel-exact comparisons brittle.

## Security and failure tests

- Run malformed and truncated files in the worker and verify the UI remains usable.
- Kill the worker during a request and verify clear recovery.
- Simulate a hung worker and verify timeout termination.
- Request extreme page dimensions or render sizes and verify rejection before allocation.
- Fuzz protocol decoding and worker adapters with bounded inputs.
- With network access disabled, verify that startup and supported document operations make no outbound connections.

Redaction tests must reopen the output with an independent extraction path, check rendered regions, and inspect object retention. The test must fail if removed text remains recoverable.

## Performance measurements

Record a baseline on the development machine before setting budgets: startup, open time, first-page time, page-change latency, zoom response, peak memory, cache behavior, and worker restart time. Test large page counts and high-resolution images separately. Do not publish performance claims without measurements.

## Release gates

- No known data-loss defects.
- Core worker, save/reopen, and UI tests pass.
- Expensive work does not block the UI.
- Documented resource limits hold on large and malformed documents.
- Offline and outbound-connection checks pass.
- Distributed binaries include accurate license and third-party notices.
