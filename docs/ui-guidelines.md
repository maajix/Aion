# UI guidelines

Every rule here came from a defect that shipped and was found later, in dark or light mode, at a
small window width, or under the keyboard. When a UI bug gets fixed, add its rule to this file in
the same pull request — one line for what broke, the rule, and why. The point is not a style guide;
it is a list of the ways this interface specifically fails.

## Colour and theming

- **No unconditional hex on a visible surface.** `Main.qml` exposes `window.dark` plus `ink`,
  `muted`, `edge`, `panel`, `accent` and `faint`. A screen that needs more resolves its own
  per-theme tokens next to the rest (`review.barIdle`, `editor.railFill`, `card.hairline`) rather
  than writing a constant at the point of use. Dark-only hexes survived in the weekly review chart,
  the goal editor's colour rail, error text and the undo toast because they were written as literals.
- **Contrast is measured in both themes.** `#c8c8cd` value labels looked fine in dark mode and were
  unreadable on a white card. Judge every change against light mode before calling it done.
- **Destructive colour comes from one place**: `window.danger`, with solid fill and
  `dangerButtonInk` for buttons, no border. Per-dialog reds drift apart otherwise.

## Dialogs (Basic style)

- **A Basic `Dialog` places its header and footer outside its own `padding`.** The footer sits at
  `x = 0`, full width, flush with the bottom edge — dialog padding does not inset it. Give
  `footer: DialogButtonBox { leftPadding; rightPadding; bottomPadding }` a real inset, and do the
  same for custom footers. This was invisible in screenshots until someone noticed the buttons
  touching the panel corner.
- **One focus ring per dialog**, on the control that keyboard use actually lands on.
- **Destructive confirmations explain themselves** in a muted line under the title ("Time logged to
  deleted occurrences is removed too.") rather than relying on the button label alone.

## Layout

- **`Layout` has no `padding`, `leftPadding` or `bottomInset`.** Those assignments fail at load.
  Use item-level `padding` / `leftPadding` and `Layout.leftMargin` / `rightMargin` / `topMargin` /
  `bottomMargin` on the children instead.
- **`RowLayout` and `ColumnLayout` have no assignable `orientation`.** To reflow a layout at narrow
  widths, use a `GridLayout` with `columns: stacked ? 1 : 2`. Pick the breakpoint from the measured
  minimum width of the sibling column, not a per-dialog guess.
- **Alignment to a column means that column's edge.** A row of weekday chips has to start at the
  field column's `x` and span it, not at the container's content margin — anchoring to the wrong
  reference looks close enough in one size and visibly ragged in another.

## Panels and rails

- **A tinted panel either hugs its content or bleeds to an edge.** The goal editor's colour rail did
  neither: it stretched to the height of the notes column, so two hundred pixels of empty fill sat
  under ten swatches. Size a panel to what it holds (`implicitHeight` from its own content), or let
  it run flush to the dialog edges — floating in between reads as unfinished.
- **Never square off corners with overlapping rectangles.** Two same-colour rectangles placed over a
  rounded `Rectangle` to keep one corner round leave a rounded corner floating against another
  radius, which looks like a rendering bug. Round all corners, or clip the panel to the container's
  own radius.

## Overflow and elision

- **Never ship an ellipsis that hides meaning.** A goal chip that could only fit "Publis…" now
  collapses to its colour dot and puts the full title in a tooltip. If the text can't be read, it
  has to be reachable another way; accessible names keep the dropped text too.
- **Tooltips over a scrolling area are parented to `Overlay.overlay`.** An attached tooltip is
  clipped by the week board's flickable, and `ToolTip.background` / `.contentItem` cannot be
  assigned on an attached property — use a standalone `ToolTip { parent: Overlay.overlay }` with a
  `mapToItem` origin.

## Popups, menus and pickers

- **One card style for all of them**: rounded themed background, 1px themed border, fade plus slight
  scale in (180ms), fade out (100ms). The goal picker defines it; the rich-notes link popup and the
  task card's goal menu were unstyled Basic boxes and read as unfinished next to the rest.

## Icons

- **Sibling glyphs share their rendering logic.** `LineIcon` filled `play` but stroked `pause`, so
  the focus timer's pause button drew two hollow rectangles. If one glyph in a pair is solid, the
  other is solid.

## Cards and rows

- **Metadata that costs a line goes to the trailing edge of the row it belongs to.** A task card's
  scheduled time used to be drawn under the title, so recurring cards came out taller than their
  neighbours and the week board's edges did not line up. It now sits top-right, baseline-aligned with
  the title, and the title reserves room for it — capped at a fraction of the card width so long
  titles wrap instead of colliding with it.
- **Reserve space for hover-only controls.** The task card's overflow menu bleeds in from the card's
  padding; anything anchored to the trailing edge has to leave it that room or it is covered on hover.

## Verifying a UI change

- Screenshot every screen touched at **560×530, 1150×780 and 1600×1000**, in **en and de**, in
  **dark and light**. Half of the defects above are invisible in exactly one cell of that matrix.
- Attach before and after images to the pull request (`gh --attach`); do not commit PNGs.
- `tests/` must pass. `desktopFlows` has a hover-timing flake under load — reproduce it on a clean
  `main` build in the same session before attributing it to your diff.

## Working rules

- One concern per pull request. Commit subjects start with an uppercase prefix (`FIX:`, `UPT:`,
  `CHORE:`).
- Pull request body is Problem / Change / Verified, under 400 words, no AI attribution.
