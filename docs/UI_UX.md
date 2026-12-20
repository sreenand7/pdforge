# Interface Guidelines

## Direction

Use a modern, minimal interface with familiar Linux desktop behavior. The application should feel natural on KDE Plasma without depending on KDE-only APIs for core functions.

## Main window

- A compact menu and toolbar for file, navigation, zoom, and later editing actions.
- A central document area that receives most of the window.
- Collapsible sidebars for thumbnails, outline, annotation list, and properties when those features exist.
- A status area for the current page, page count, zoom, and task progress where useful.

The first milestone has an empty state, menu bar, basic toolbar, status area, and one document view. Sidebars and annotation controls are added with their features.

## Interaction

- Expose common actions such as open, search, page navigation, zoom, and print clearly.
- Show editing tools only when annotation or editing mode is active.
- Use standard shortcuts, tooltips, and native file dialogs.
- Support drag and drop when file opening is complete.
- Confirm destructive operations and explain loss of content or signatures.
- Preserve page and zoom when switching tabs once tabs exist.
- Keep loading and errors visible but unobtrusive. Do not block the window while a page renders.

## Visual design

- Restrained colors, clear hierarchy, and consistent spacing and typography.
- Follow the system light or dark preference for application chrome. Page rendering keeps document colors by default.
- Avoid effects that reduce readability or performance.
- Maintain contrast and visible keyboard focus. Do not use color alone to convey state.
- Use standard Qt icons or project-local assets available offline.

## Accessibility

- Every core reading and navigation action is available from the keyboard.
- Controls have accessible names and a sensible focus order.
- UI text and controls scale with the desktop settings.
- High-contrast and reduced-motion settings remain usable.
- Avoid mouse-only workflows for reading, navigation, and the first editing actions.

Accessibility checks are part of each UI task, not a separate final phase.

## Validation

Test the empty state and one-document view at common laptop resolutions and fractional scaling under Wayland. Check keyboard navigation and focus before adding sidebars and complex editing tools.
