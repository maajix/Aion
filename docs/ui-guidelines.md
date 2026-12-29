# UI guidelines

Every rule here came from a defect that shipped and was found later, in dark or light mode, at a
small window width, or under the keyboard. When a UI bug gets fixed, add its rule to this file in
the same pull request — one line for what broke, the rule, and why. The point is not a style guide;
it is a list of the ways this interface specifically fails.

## Colour and theming

- **All colour comes from the `Theme` singleton** (`src/aion/Theme.qml`, module `aion`; screens write
  `import aion` and read `Theme.textSecondary` etc.). It owns the dark/light decision (`Theme.dark`,
  fed once from Main via `Theme.appearance`) and every named role: the core set — `bg`, `surface`,
  `surfaceRaised`, `surfaceSunken`, `border`, `borderStrong`, `textPrimary`, `textSecondary`,
  `textTertiary`, `accent`, `accentSoft`, `accentInk`, `danger`, `dangerSoft`, `chartIdle` — plus the
  supporting tokens it lists. Screens must not declare local named colour properties or write hexes;
  derive inline where a variant is needed (`Qt.alpha(Theme.border, 0.5)`), and add a role to `Theme`
  when a new named colour appears. The only other colours allowed are per-goal palette values (data)
  and data fallbacks for goal dots. Dark-only hexes survived in the weekly review chart, the goal
  editor's colour rail, error text and the undo toast because they were written as literals before
  this rule existed. Note: QML rejects property names of the form `onXxx` (signal-handler syntax), so
  "on-accent" ink is `accentInk`, not `onAccent`.
- **Contrast is measured in both themes.** `#c8c8cd` value labels looked fine in dark mode and were
  unreadable on a white card. Judge every change against light mode before calling it done.
- **Content drawn on a tinted fill is measured against that fill, and gets its own role choice.**
  The date-chip label (`textSecondary`) hit 4.20:1 on `accentSoft` in dark mode and the × glyph
  (`textTertiary`) 2.16:1 — under AA for text (4.5) and non-text (3.0). The fix was to resolve chip
  labels, icons and glyphs through `Theme.accent` (5.03 dark / 6.74 light), never by retuning the
  global muted roles that a dozen other surfaces depend on; when no existing role clears both
  thresholds against a fill, add a dedicated semantic token to `Theme`.
- **Contrast floors are token obligations, and tests pin them.** The dashed capture outline —
  `Theme.borderInput` at #d8d4d8 on `surface` — measured 1.47:1, under the 3:1 floor for non-text UI
  edges, and placeholder text sat at 3.56:1 (#8d877f through the role; a fixed
  `Qt.alpha(windowText, 0.32)` derivation in `GoalField` was worse still at 2.05:1) against the 4.5:1
  floor for body-size text (issue #37). State-bearing edges need ≥ 3:1 against their background and
  placeholder/hint text ≥ 4.5:1 against the field fill; express both through a `Theme` role, never as
  a per-widget alpha derivation of the text ink — such derivations land under the floors on light
  backgrounds unnoticed. `tests/qmltests/tst_ThemeContrast.qml` computes WCAG ratios from the roles
  and guards the light floors; it pins the dark input tokens too — `borderInput` as shipped,
  `placeholderText` at its decided floor (the PR #53 review lifted it above the ~2.74:1 the old
  alpha derivation rendered, so unifying on the role could not quietly regress dark) — which keeps
  those values a deliberate decision, not drift.
- **Dimming a state marker must not dim it under the 3:1 non-text floor.** An opacity fade is still
  an icon under WCAG 1.4.11 once it carries meaning, and opacity blends toward the surface instead of
  preserving strength: the compact priority dot at `Theme.accent` / `0.45` rendered **2.23:1 on white
  and 2.58:1 on the dark card** — a silent fail in both themes (issue #84 review). Measure the quiet
  state on rendered pixels — core colour at the marker centre against a panel sample, on hover fills
  too. Where the accent cannot reach 3:1 at a quiet opacity and a regression test pins that opacity
  ceiling (`≤ 0.5` for "dimmed"), switch role instead of raising alpha: the compact dot is now
  `Theme.textPrimary` at `0.5` (**3.4:1 light / 5.0:1 dark**, still ≥ 3:1 on both hover fills), while
  full-size markers keep the accent (8.2:1 / 7.9:1).

- **Destructive colour comes from one place**: `Theme.danger`, and call sites never write it — they pick a
  `PlannerButton` tone. `tone: "danger"` (text and icon only, no fill or border at rest, `dangerSoft` on
  hover/press) for every destructive entry point; `tone: "dangerSolid"` (solid `Theme.dangerFill`,
  `Theme.dangerFillInk`) only on the confirm button of an irreversible confirmation dialog (delete task,
  delete recurring series, delete goal, delete time entry). The focus ring stays the single normal accent
  ring in both tones. Completing a goal is never red. Before this, each site restated its own reds and they
  drifted: filled buttons inside settings dialogs, tinted custom backgrounds on editor footers, and the
  goal-delete confirm rendered as an ordinary primary button.
- **`window.ink / muted / edge / panel / accent / faint / danger` are compatibility aliases** left over
  from before the `Theme` singleton. New code reads `Theme`; the aliases go next release, so do not add
  callers to them (same for `window.reduceMotion`, see Motion).
- **Fallback colours go through `Theme` roles too — an inline hex behind `||` is still a hardcoded
  colour.** Agenda blocks for tasks without a goal carried `Qt.alpha(entry.goalColor || "#948f8a", 0.22)`
  and `entry.goalColor || "#5a5a61"` in `AgendaTimeline`: the data fallback smuggled a second, unthemed
  palette no theme could override, while `blockNeutral` covered dark only — so light had to keep its own
  literal (issue #49). When a role serves as a data fallback it must be a role: resolve it per theme
  (`Theme.blockNeutral`, `Theme.blockNeutralBorder`) and let call sites write
  `entry.goalColor || Theme.<role>`. Only the goal palette values themselves are "data"; their fallbacks
  are not. The light fill #e7e6e5 was chosen as exactly what the old 22% alpha composite rendered over
  `surface`, so the fix changed no pixels; `tests/qmltests/tst_AgendaBlockRoles.qml` pins the contract
  (theme-aware fill, ≥3:1 outline in light) and the C++ case `agendaBlockFallbackUsesThemeRoles` renders
  the real agenda and compares the delegate's resolved colours against the roles themselves.

## Dialogs (Basic style)

- **A Basic `Dialog` places its header and footer outside its own `padding`.** The footer sits at
  `x = 0`, full width, flush with the bottom edge — dialog padding does not inset it. Give
  `footer: DialogButtonBox { leftPadding; rightPadding; bottomPadding }` a real inset, and do the
  same for custom footers. This was invisible in screenshots until someone noticed the buttons
  touching the panel corner.
- **One focus ring per dialog**, on the control that keyboard use actually lands on.
- **A choice dialog must gate on the same predicate as the action it leads to.** The focus-mode
  dialog opened from `startTask` before checking the task was still open — a stray keypress on a
  completed task (stale hover in tests, real mis-clicks otherwise) raised a modal box over the whole
  window for an action that could never succeed. Before intervals the call fell straight into
  `Planner::startFocus`, which refuses silently; the dialog has to keep that refusal path
  (`planner.canFocusTask(id)` first), or opening it turns a no-op into a blocker.
- **A Dialog that opens without taking focus cannot be dismissed by Escape** — Qt only routes the
  popup's own Escape handling while focus is inside it, and these dialogs do not move focus on open.
  Pair them with a window-level `Shortcut { sequence: "Escape"; enabled: dialog.visible; … }` (and
  keep `closePolicy` including `CloseOnPressOutside`) so the keyboard route matches the mouse one.
- **A dialog that trims its content to the window decides against explicit window-derived bounds,
  never against its own or parent geometry.** `UpdateNotesDialog` (issue #92) takes `maxHeight` and
  `maxWidth` from Main.qml's window size: measuring its own height or the popup placement instead
  lets placement feed back into what it decided to show. And "always fits" includes the window being
  shrunk while open — re-run the fit on `onMaxHeightChanged` / `onMaxWidthChanged`, which may trim
  further or reveal hidden points again. And "fits" means *visible* clearance, not mathematical
  non-overflow: at 560×530 the first build left ~5 px between the last bullet and the footer box —
  inside the panel, but it reads as clipped in the screenshot. Reserve real breathing room (28 px
  here) and assert the rendered relation in a test (content column bottom ≤ footer top via
  `mapToItem`), not just dialog height ≤ window height.
- **A dialog whose button set varies with content declares its own `footer: DialogButtonBox` and sets
  `height` explicitly.** Buttons declared as plain children of a Basic-style PlannerDialog joined
  neither the stock footer box nor a visible row (the box stayed height 0 and invisible while the
  button existed in the object tree), and implicit content sizing under a custom footer cannot be
  trusted — an "always fits" dialog must set its own height from the same measurements that decided
  the trim. Give the box real insets per the first rule in this section, and put
  **`PlannerButton`s in it, never plain `Button`s**: the Basic style paints no hover feedback on a
  bare Button (a modal-footer screenshot with the pointer resting on "Done" was pixel-identical to
  the un-hovered one), and an unstyled box beside the app's themed buttons reads as unfinished.
- **Destructive confirmations explain themselves** in a muted line under the title ("Time logged to
  deleted occurrences is removed too.") rather than relying on the button label alone.
- **A scrollable dialog's action bar lives outside its `ScrollView`, never as its last scrolled row.**
  TaskEditor's Cancel/Save/Delete (issue #98) were the tail of the scrolled column, so at low window
  heights (560×530) they fell below the viewport edge — invisible and unclickable exactly when the
  window is short. Pin the bar with anchors (`ScrollView.bottom: footer.top`) or as the row after the
  scroll area in a wrapper `ColumnLayout`, so only the fields scroll; this applies to side rails too
  (the modal rail's "Delete task" hung inside its own ScrollView and broke the same way). Assert it
  in a QML test at a low height: button fully visible, and still fully visible after scrolling the
  area to its end (`contentItem().contentY = contentHeight − height`).

## Layout

- **`Layout` has no `padding`, `leftPadding` or `bottomInset`.** Those assignments fail at load.
  Use item-level `padding` / `leftPadding` and `Layout.leftMargin` / `rightMargin` / `topMargin` /
  `bottomMargin` on the children instead.
- **`RowLayout` and `ColumnLayout` have no assignable `orientation`.** To reflow a layout at narrow
  widths, use a `GridLayout` with `columns: stacked ? 1 : 2`. Pick the breakpoint from the measured
  minimum width of the sibling column, not a per-dialog guess.
- **Side panels stack below the primary content when the dialog's content width drops under 720px**,
  from one shared constant — `PlannerDialog.narrowBodyWidth` — measured on dialog width, not window
  width; the main window keeps its own 768 and 1024 page breakpoints. Stacked, the panel is full
  width in the same card style. The constant is `Theme.dialogStackWidth`.
- **Every modal editor with a side rail must apply that breakpoint itself — a fixed-width column in
  an unguarded layout silently runs past the dialog edge.** The task editor's 230px details rail was
  plain beside content at any window width: below ~760px the DATE/REPEAT/GOAL block clipped off the
  right edge. The duty is per-editor, not inherited: `GoalEditor` had `readonly property bool
  stacked: <dialog>.width < Theme.dialogStackWidth; columns: stacked ? 1 : 2`, and every new modal
  body needs the same check or it fails at narrow widths on day one. Keep notes and any divider in
  one grid cell (a hairline as its own column makes `columns` read 3 and breaks the test); give the
  rail `Layout.fillWidth: stacked` with margins matching the content column when stacked. Manual
  check: open a task at a 560px-wide window — details stack under the notes, nothing clipped; at
  ≥720px the layout is unchanged.
- **Qt 6.8's `TextMetrics` measures a single line — there is no `wrapMode`.** Assigning
  `wrapMode:` to it fails at load, and reading `width`/`height` off long text yields the unwrapped
  one-line box, so an "always fits, never scrolls" surface that budgets from it under-counts every
  wrapped bullet. Simulate greedy wrapping instead: measure per-word advances with `TextMetrics`,
  accumulate them against exactly the width the real label will get (content width minus dot and
  gap), multiply line count by a matching `FontMetrics.height` — and keep the layout's spacing in one
  shared property that both the fit calculation and the `ColumnLayout` read, so metrics and rendered
  rows cannot drift apart (issue #92, `UpdateNotesDialog.qml`).
- **Alignment to a column means that column's edge.** A row of weekday chips has to start at the
  field column's `x` and span it, not at the container's content margin — anchoring to the wrong
  reference looks close enough in one size and visibly ragged in another.
- **A count pill on a nav label reserves its own width in that button's padding — measured from the
  edge you actually anchor to.** The Inbox badge is anchored inside the tab button; without reserved
  `rightPadding` while it shows, the label runs under the number as the count changes. Keep the number
  out of the visual label and in the accessible name (`"Inbox, %1 waiting"`), so screen readers get
  one clean phrase. The trap: a control that assigns its own custom `contentItem` keeps declared
  children as children of **the control**, not the content item — so with `rightPadding: 6 + w` and
  `anchors.rightMargin: 5` the pill ended up 1px from the label, not 6. Reserve
  `inset + gap + width` against the anchored edge (`12 + w`, margin 6).
- **A badge that must read as a circle gets equal width and height, and its number is centred
  optically, not by the line box.** The Inbox pill was `max(17, text+9)` wide against height 16 — an
  ellipse — and `anchors.centerIn` left the digit ~1px high because digits have no descender. Use
  `implicitWidth: max(implicitHeight, text + sidePadding)` (longer counts grow into a capsule) and
  `anchors.verticalCenterOffset: 1`. Verify at pixel level (`pill bbox` vs `digit ink bbox`), not by
  eye — the offset is invisible until measured. `navBadgeRoundCentredAndSpaced` locks roundness,
  margins and label gap; the optical nudge itself is a screenshot judgement.
- **A block at the top of a page rides the page's rhythm — its side insets and its vertical spacing —
  not the nav edge.** The Inbox capture field was pinned outside the scroll area: flush against the
  navigation bar (0px above, while every other page opens its first content 45px below the header)
  with a 62px void under it before its own "Inbox" heading. It now sits in the scroll flow under the
  heading — title, then field, then list, inside the same 32/20px insets — like every other page. A
  control floating above the title of the page it belongs to reads as misplaced however it is padded;
  entry fields go below their heading and share the layout's spacing, never a second top rhythm.
- **In externally-driven lists exactly one source paints the highlight.** The quick capture's `#`
  goal picker lit the hovered row (`ItemDelegate.hovered`) *and* the arrow-key row (`active`) at once,
  so a row under a resting pointer kept its fill while the arrows moved the real selection — two
  projects looked selected (owner report). Hover now only *moves* the shared highlight, through a
  button-less `MouseArea` overlay in the delegate; the fill follows `active` alone. Arrow keys set
  `keyboardDriven` until the pointer's own scene position changes hands control back
  (`resumePointerControl`). A scroll under a still cursor is not motion: Qt re-delivers hover events
  for every row that slides underneath — `entered` *and* `positionChanged`, measured 7+19 in one
  wheel gesture, all at the unchanged pointer point — so neither signal alone may take over. Compare
  the mapped scene position (`mapToItem(null, mouseX, mouseY)`) with a half-pixel tolerance: through
  a fractional `contentY` the round-trip jitters by ~0.1 px per event, and an exact comparison reads
  a resting cursor as moving. The command palette keeps its own hover-plus-current model (hover does
  not write back there); if it ever adopts write-back, apply the same rule.
- **A `MouseArea` overlay does not switch off the delegate's own hover painting.** The first fix
  above still failed on the desktop: with hover effects enabled (`QT_QUICK_CONTROLS_HOVER_ENABLED=1`)
  `ItemDelegate.hovered` turns true under a resting pointer and paints its fill regardless of the
  overlay. `PlannerMenuItem.delegateHoverEnabled` (default true) gates that paint source; lists that
  own their highlight set it false. Do not hardcode `hoverEnabled: false` — other consumers keep
  hover fills, and tests must be able to switch the delegate's own hover on.
- **Offscreen CI never fires `ItemDelegate.hovered` by default.** Hover-driven defects are invisible
  to grab-based screenshots and QTest mouse moves on this stack unless the test switches the state
  itself: set `hoverEnabled` to true on the delegate instance (`setProperty`, public — deterministic,
  no environment luck), then move the pointer; that is how `captureSuggestionSingleHighlight` stays
  red without the fix. CI additionally runs the whole regression suite with
  `QT_QUICK_CONTROLS_HOVER_ENABLED=1` so desktop hover cannot hide a regression.
- **In focused menus, hover moves the cursor — it never paints beside it.** A focused menu popup
  painted its current row (`isCurrentItem && view.activeFocus`) while `ItemDelegate` lit the hovered
  one: pointer on one row, arrows on another, two selected (issue #55 class B — appMenu, TimeEditor's
  goal menu; fixed centrally in `PlannerMenuItem`). A menu has one cursor, so hovering writes
  `view.currentIndex` (gated on `delegateHoverEnabled` and `view.activeFocus`) **and the hover fill is
  suppressed while the view is focused** — one paint source per list in both orders: hover-then-arrow
  must not leave the row under a resting pointer painting next to the keyboard cursor (measured at the
  first fix, which only equalized the two but kept the hover term alive), and arrow-then-hover likewise.
  Measured dead ends on Qt 6.8 first: a binding scanning siblings over `ListView.view.children` is
  never re-evaluated when a sibling's `hovered` flips (dynamic member access registers no dependency);
  QQuickItem rejects added properties, so no view or popup can hold a shared hover claim; a
  `HoverHandler` reparented onto the view at runtime works but crashes `QQmlData::destroyed` during
  popup teardown (the desktopFlows segfault), and one created via `createObject` never registers as an
  input handler. Delegate properties (`index`, `modelData`) are visible only at the instantiation
  site — bare `index` throws and `row.index` is `undefined` inside a separate-file type. Do **not**
  derive the index by rank among `row.parent.children` sorted by `y`: y order is correct among realized
  rows, but a list taller than its viewport realizes only rows near the viewport (measured: opening at
  cursor 30 of 40 keeps just "Goal 25..39" as children), so rank silently differs from the model index
  and Enter activates the wrong item. `view.indexAt(row.x + 1, row.y + 1)` resolves through the view's
  own spatial map — correct after recycling, in contentItem coordinates, no scene mapping involved.
- **A Controls `TextField` does not expose the `TextInput` metrics.** Reading `contentX` or
  `availableHeight` off a `TextField` yields `undefined` — no load error, no warning — and every
  position computed from it collapses to `(0, 0)`. The capture field's date-word marks all piled up
  in the field's top-left corner until rewritten as `leftPadding + preMark.width` and
  `topPadding + (height - topPadding - bottomPadding - markHeight) / 2`; when the text does scroll,
  hide the overlay (`contentWidth <= innerWidth`) instead of misplacing it.
- **TextMetrics-derived geometry must not read from possibly-empty text.** The same date-word marks
  sized their height from `preMark` — the metrics of the text *before* the match — and a phrase at
  offset 0 ("13 Uhr Zahnarzt am Dienstag") has an empty prefix whose `height` is 0: the mark was in
  the tree, reported `visible`, passed geometry checks that only looked at x and width, and painted
  nothing (issue #42 — this is why leading times "were never highlighted"). Derive shared metrics
  (height, ascent) from a term that is always non-empty; when asserting marks in tests, check
  height and width are positive, not just that the delegate exists.
- **A highlight must cover the phrase the user reads, not just the matched tokens.** The capture
  field marked "morgen" and "13 uhr" as two separate marks and left the connecting "um" bare, so
  `Am dienstag um 13 Uhr` looked half-highlighted — read as a rendering bug, not as recognition
  (issue #42). The parser now merges adjacent recognised spans into one continuous section when
  only whitespace or a single connector (`um`/`at`) sits between them; the mark layer paints
  sections, and Backspace-pullback restores exactly what was marked. Any future in-field highlight
  must decide its merge rule at the parser, where the gap text is known — not by gluing delegates.
- **A `Shape` delegate inside a scrolling, clipped column leaves stale copies painted outside the
  viewport.** The agenda's dashed planned blocks (issue #27) rendered correctly in the day view but
  week-view screenshots showed ghost outlines ~240px above the scroll area, over the weekday header —
  no item existed there in the scene graph (`isVisible` true only at the real positions), it survived
  a software-renderer grab and appeared instantly with the new delegates while a clean build without
  them was pristine. Dashed or outlined geometry in the timeline therefore uses `Rectangle` +
  `Canvas` stroke (see the planned-block delegate in `AgendaTimeline.qml`); `Shape` stays out of the
  scrolling columns. Manual check: week view, scrolled to midday — nothing paints above the day-name
  header row.
- **One live state gets one feedback channel.** The capture box showed recognized dates twice —
  soft marks behind the words *and* a day/time chip bar with × buttons — and the chips added a Tab
  station, label formatting and contrast work for information already on screen. Removing them
  (#42) meant migrating every affordance to the surviving channel: pullback now works per marked
  section, Esc drops all marks, and the tests that asserted chip visibility were rewritten to
  assert the chips are *absent* plus the mark counts — never just deleted. When two channels show
  the same state, removing one silently strands its interactions; pick the channel first and give
  it all of them.
- **Huge display type centres with `Layout.fillWidth` + `horizontalAlignment`, never with
  `Layout.alignment: Qt.AlignHCenter`.** Layout alignment centres the *measured* box, and at
  140 px digits the advance width overshoots that box asymmetrically — the interval countdown
  (issue #74) spilled past the card edge and lost pixels at 560 px while looking fine at 1150.
  Let the Label fill the column and align the text inside it instead; small labels are forgiving,
  tabular display numerals are not.
- **Genuinely overlapping blocks split the column sideways — a label may never rely on stacking
  order to stay readable.** Both agenda delegates drew every block at full column width
  (`x: 3`, `width: dayColumn.width - 6`), so two planned blocks in the same time window stacked
  their label columns exactly: past the 28 px floor where title and time row render, one block's
  time row printed onto the other's title (issue #48; measured 860×3 px of overlap in day view,
  fully garbled at 560 px). Rule: every rendered block — planned *and* booked — gets a lane from
  `AgendaTimeline.layoutLanes` (clusters of transitively overlapping blocks, lanes handed out
  greedily by start time), and both delegates derive `x`/`width` from `[lane, laneCount]` with a
  2 px minimum side-by-side gap; a block that overlaps nothing keeps `[0, 1]` and therefore exactly
  the geometry it had before. Why not dimming or shifting one label: translucent fills keep both
  texts visible underneath, and a sideways nudge collides again with three overlapping blocks or a
  long title — only separation along the axis the labels share makes them all readable at once.
  Manual check: two tasks on one day, 09:00+60 and 09:15+45 — the blocks sit side by side in
  half-width lanes, every title and time row unobstructed; `overlappingPlannedLabelsKeepTheirColumns`
  locks pairwise label non-intersection across planned and booked delegates.
- **A control row that cannot shrink needs a narrow breakpoint that sheds text before its implicit
  width exceeds the column it lands in.** The calendar header's week-navigation row (chevrons + range
  label + "Diese Woche" pill + "Arbeit erfassen", 445 px implicit in de) sat in the second column of
  the wrapping header grid. Below ~590 px window width the layout deficit hit the stretch column
  first, stopped at its content minimum — and the row ran past the right window edge: the button was
  cut off and unhittable at the 560 px minimum (issue #50). Layouts do not protect you: an item
  without `fillWidth` keeps its implicit size and overflows rather than shrinking. Rule: measure a
  row's implicit width against the narrowest column it can ever get, give the least essential control
  a compact variant at that point (icon-only + `ToolTip` + full `Accessible.name` — the repeatButton
  pattern), and pin containment in a test at minimum window width **in de** — English fit with 34 px
  spare and would have passed. `calendarHeaderLogWorkFitsNarrow` locks geometry, no-elision and
  right-edge hover-hit at 560/740/1150.
- **Never let rendered order ride on `Array.sort` with tied ranks — QML's sort is not stable in
  Qt 6.8.** Home ordered its cards by overdue rank alone (`sort((a,b) => overdueRank(a) -
  overdueRank(b))`) and expected stored order within each rank; the engine returned equal-rank
  elements in an arbitrary permutation on a freshly loaded window (measured: `[1..8]` came back as
  `[7,6,8,5,4,1,3,2]`, and even `sort(() => 0)` permutes), so card order and the completed-stack
  head deviated from `shownTasks` without any user action (issue #87). Repeater and ColumnLayout
  were innocent — they faithfully render the model array they are handed, and that array was
  already scrambled. Rule: where ties are expected (any list sorted by a few boolean-ish keys),
  build order structurally — partition with `filter` or a loop and `concat`, as `taskSection.tasks`
  now does; call `.sort()` only when the comparator yields a total order, tie-breaking down to a
  unique id. Manual check: six open cards plus two completed for today, restart Aion — cards read
  in stored order with the stack at the bottom headed by the first completed task;
  `homeCardOrderFollowsModelOnFreshLoad` locks child order and stack head against `shownTasks`.
- **Finish every comparator behind visible order with a unique key — a rank-only sort is a coin toss
  wherever entries tie.** #87 was fixed in one place and left the same defect standing in three more,
  so the check is not "did we fix it" but "does this comparator ever return 0 on things people can
  see". `layoutLanes` ordered a day column's blocks by start, then longer-first: two tasks planned for
  exactly one span are equal under both keys, and the greedy pass hands out lanes in encounter order,
  so four blocks sharing 09:00–10:00 came back as lanes `[2,5,3,4]` — and as `[4,3,5,2]` when the same
  rows were handed over reversed. The day's completion dots sorted by `minute` alone, and because a
  marker group renders from its front (`slice(0, visibleCount)` inline, the rest behind "+N"), a tie
  decided which checks you could see without opening a popup: the same seven tasks read
  `22,23,21,24,25,27,26` one way round and `21,23,22,24,25,26,27` the other. The overdue jump took
  `[0]` of tasks sorted by day, so with several open tasks on the oldest day it scrolled to an
  arbitrary representative (issue #107). Rule: before any `.sort()` that feeds a Repeater, a lane or a
  "first element" pick, name the key that makes the comparator a total order and put it last —
  `|| a.id - b.id`, the pattern `TaskCard.steps` already used; ties that must keep stored order get
  built structurally instead (#87). A final key is also what makes such an order testable at all: hand
  the same set over in two permutations and demand one answer.
  `agendaLaneAssignmentIgnoresTiedInputOrder`, `completionMarkerGroupsIgnoreTiedInputOrder` and
  `overdueJumpPickIsDeterministicForSameDay` do exactly that, and each of them fails again the moment
  its tie-break is dropped — worth re-running when touching these three comparators. Manual check: two
  tasks at the same clock and estimate plus three completed within a minute, restart Aion twice — the
  side-by-side blocks, the row of completion checks and the card the overdue line jumps to all stay put.

## Reference measurements (Referenzmaße)

Measured from the running app at **1150×780, dark, `de`, Qt 6.8.2 offscreen, commit `c3e2440`**, by
reading scene geometry (`mapToScene`) — not by eye. Future UI reviews check against these numbers
instead of taste questions. Where Home and Plan disagree, the majority value is the reference and
the deviation is noted.

| Measurement | Home | Plan (WeekBoard) | Reference |
| --- | --- | --- | --- |
| Page side inset | 32 px (20 px below 620 px window width) | header content 32 px; the week carousel runs edge-to-edge | **32 px / 20 px** |
| Nav bar → first page content (title top, nav bottom = 56) | 45 px | 43 px | **45 px**; Plan is 2 px tighter (fixed header: `outerColumn` top margin 41 + grid offset) |
| Input field height | QuickCapture shell 42 px, inner GoalField 36 px | identical (compact capture measures the same) | **42 px shell / 36 px field** |
| Input left padding | GoalField `leftPadding: 10`; inside a capture the text starts 12 px from the box edge (2 px shell inset) | identical | **10 px** (+2 inside QuickCapture) |
| Task row height | 69 px single-line; grows with wrapped title (~+42 px per extra line) | same component, same measurements in compact columns | **content-driven, base 69 px** |
| Row gap in task lists | 9 px | 7 px inside a day column's stack | per list — Home 9, Plan 7; do not mix |
| Section label → next content | 18 px visual (micro-label centred in a 32 px row + 9 px layout spacing) | day header block is 34 px incl. underline; 6 px below to the capture field | different roles — micro-labels ride section spacing, day headers sit 6 px over their column's field |

The Inbox page matches this table after the padding fix: heading at nav+45, side insets 32/20, and
the capture is the shared `QuickCapture` component (42/36, padding 10) — no per-page overrides.

## Panels and rails

- **A tinted panel either hugs its content or bleeds to an edge.** The goal editor's colour rail did
  neither: it stretched to the height of the notes column, so two hundred pixels of empty fill sat
  under ten swatches. Size a panel to what it holds (`implicitHeight` from its own content), or let
  it run flush to the dialog edges — floating in between reads as unfinished.
- **Never square off corners with overlapping rectangles.** Two same-colour rectangles placed over a
  rounded `Rectangle` to keep one corner round leave a rounded corner floating against another
  radius, which looks like a rendering bug. Round all corners, or clip the panel to the container's
  own radius.
- **A lasting condition belongs in the section that is visible while it lasts, bound to engine
  state — not in a transient message.** Issue #60 first reported "your existing data stayed local"
  through `pairMessage`, which sits in the *unpaired* column: exactly when pairing succeeded and the
  condition began, the text vanished with the view that carried it. Anything true beyond the next
  repaint needs a `Q_PROPERTY` on the engine bound to a `visible:` inside the section shown in that
  state; one-shot signals are only fit for immediate feedback. Mind QML enum truthiness when testing
  such labels: `Text.ElideNone` is **3**, so `verify(!label.elide)` fails on correctly wrapped text —
  compare against the enum (`compare(label.elide, Text.ElideNone)`).

## State and persistence

- **A persistent gate value needs a write path and a once-per-period test.** The week-carry hint
  (#82) read `seenWeek` from `devicePreferences` to bound itself to one ask per week — but nothing
  ever saved it, so with open carry-overs the banner asked again on every start: a reader without a
  writer is decoration, not a gate. Showing the hint now stamps the current Monday into
  `seenWeek`, and visibility compares against the value as it stood at launch (`seenWeekAtLaunch`)
  — comparing against the live preference instead would hide the banner mid-session and strand the
  undo that brings it back. Rule: every persistent seen-marker or timestamp that bounds a
  repetition gets its write path on the trigger itself, a deliberate reference value for the
  comparison (as-of-open vs live is a decision, not an accident), and a test with both halves — a
  second call inside the same period stays quiet, the first in the following period fires again
  (`weekCarryHintUi` pins exactly this pair).
- **A failure that survives in the backend must survive on the surface too — as its own state, not
  borrowed render slots.** When hold-back marking fails during pairing (issue #63), the engine was
  honest: it set `errorText` and a calm pairing message. Neither was ever seen: `errorText` renders
  only at `state === "error"` — and a failed marking leaves the state `"idle"` — while `pairMessage`
  lives in the unpaired column, which hides the moment pairing succeeds. The critical case ("neither
  held back nor announced") was invisible again, exactly what #60 had closed. Rule: any backend
  failure whose consequence outlives the action gets a dedicated persisted property and a notice
  bound to that property in the section that owns the feature — not routed through whatever label
  happens to render nearby. The flag persists with the same all-or-nothing discipline as the data it
  guards (`syncHoldbackFlagRollsBackWhenCommitFails` pins the write inside the transaction via a
  deferred-FK injection), clears when the pairing is removed, and a restart re-reads it —
  `syncHoldbackFailureSurvivesRestart` holds both halves.

## Overflow and elision

- **The goal chip has one width ladder, in `GoalChip.qml`.** Full name → elided at a word boundary
  keeping at least eight characters of the name (`Publishing…`, never `Publis…`) → the colour dot
  alone. No mid-word cuts, no second line, and never wider than the `maxWidth` the call site hands it.
  Every place that draws a goal pill (task card, focus page, time-entry goal flow) uses that component;
  per-call-site `elide: Text.ElideRight` on a goal title is how "Review pull requests and land the…"
  and "Publis…" both ended up in the product. The measurement is driven by the budget the call site
  passes in, never by the chip's own width, which would be circular inside a layout.
- **A truncated name stays reachable at every width.** The tooltip reveals it on hover *and* on
  keyboard focus (the card's goal pill is focusable and opens its menu with Enter or Space), and
  `Accessible.description` carries the full title always — plus `Accessible.name` in the dot-only
  state, where nothing of the name is on screen. A tooltip that only answers the mouse is not a
  fallback for keyboard users.
- **A transient overlay label must not clamp to the width of the thing it annotates.** The drag
  preview on planned blocks (issue #68) sized itself `Math.min(implicitWidth, block.width)`, so in a
  narrow week column "8:00 – 9:15 · 1.3h" elided to "…:15 – 1.3h" — the one number being dragged was
  hidden behind an ellipsis. Labels that only paint during an interaction (`visible: adjusting`) can
  overflow into the gutter at elevated `z` instead; clamping is only for text that shares space with
  other permanent content. Caught by the 560-wide week cell of the matrix, invisible at default size.
- **Tooltips over a scrolling area are parented to `Overlay.overlay`.** An attached tooltip is
  clipped by the week board's flickable, and `ToolTip.background` / `.contentItem` cannot be
  assigned on an attached property — use a standalone `ToolTip { parent: Overlay.overlay }` with a
  `mapToItem` origin.
- **A tooltip that follows an anchor places itself imperatively; `mapToItem` inside a binding
  freezes at first evaluation.** The task editor's goal-row tooltip computed `x`/`y` from
  `choiceRow.mapToItem(Overlay.overlay, …)` in a binding: evaluated once mid dialog-enter, it never
  followed rail scrolling, grid re-splits or window resizes — frozen over the notes at 560px
  (issue #38 review). Rule: compute in a `place()` function driven by `onVisibleChanged` and
  `Connections` on every signal that can move the anchor (the flickable's `contentY`, the row's own
  x/y/height, the rail's and dialog's geometry incl. enter `scale`), feeding pass-through instance
  bindings (`property point placed: …; x: placed.x`). Without instance-level `x`/`y`, the style's own
  `ToolTip.qml` bindings (`x: (parent.width - implicitWidth) / 2`) re-assert on every relayout and
  undo imperative writes. And note for tests: `Popup.x` reports the *effective* position — the popup
  positioner pushes a tip overflowing the right or bottom edge flush with the window
  (`overlayW − margins − size`), so assert against that clamp, not the raw anchor.

- **Text inside a fixed-height block hides itself below the floor it cannot fill.** A 15-minute
  agenda block renders at the 11px height floor while its vertically centred title measures ~14px,
  so the glyphs ran past the block's bottom edge into the neighbouring block's text (issue #27
  review: glyph lines y=317–339 against a block ending at 325). Rule: every timeline block delegate
  switches its title off below `AgendaTimeline.labelMinHeight` (16px) — the tooltip already carries
  the full text and the block keeps its `Accessible.name`. Centring text in an item shorter than the
  text is not a layout; hide it or grow the floor, never let it spill.
- **Labels inset identically across all delegates that draw the same kind of block.** The planned
  block column padded its label by 6px while the booked delegate used 5px, so titles in one day
  column stood 1px apart (issue #27 review). Rule: one shared inset for every delegate of a block
  family (currently x 5, width − 10); a new delegate copies the existing numbers instead of picking
  its own.

## Popups, menus and pickers

- **One shell for all of them** (`PlannerPopup`, `src/PlannerPopup.qml`): `Theme.surfaceRaised` fill,
  1px `Theme.border`, radius 8, 4px padding, a two-slab offset shadow from `Theme.popupShadow`, enter
  as opacity plus `Motion.enterScale` over `Motion.popover`, exit as opacity over `Motion.exit`. It
  places itself against `trigger` (defaults to the parent): below by default, flipped above when the
  side below cannot show it, x clamped into the window. Call sites set flags
  (`alignRight`, `matchWidth`, `gap`, `preferAbove`) and never write `x:`/`y:` or their own
  `background:` — before this, every menu restated a card and three of them drifted (radius 6, 7, 8,
  10; `palette.alternateBase` in one file, `Theme.surface` in another).
- **One row for all of them** (`PlannerMenuItem`): 32px, radius 6 highlight from `Theme.fillHover`,
  fixed-width leading check slot so labels line up checked or not, optional icon/colour-dot column,
  optional trailing shortcut in `Theme.textTertiary`, label elided. Highlight follows hover, the
  keyboard current item of a focused `ListView`, or an external `active` flag for typeahead lists
  whose highlight lives outside the view. Destructive rows are `dangerText` only — no fill at rest.
  Rows used to be raw `ItemDelegate`s with per-file backgrounds (`palette.button`, `fillSelected`,
  radius 4/5/6), so the same action looked different in every menu.
- **Menus that move by keyboard are `ListView`s**, not `ColumnLayout` + `Repeater`: arrow keys need
  `currentItem`, and `Keys.onReturnPressed: currentItem?.clicked()` with the index seeded on open.
  The app menu, goal filters and the time editor's goal menu were `Repeater`s and could not be walked.
- **A `ListView` does not size its delegates.** A row left to its own devices is exactly as wide as
  its text, so the highlight stopped short of the popup edge and a trailing shortcut trailed the label
  ("Settings Ctrl+,") instead of sitting at the row end. `PlannerMenuItem` binds its own width to
  `ListView.view.width`, and inside a `Loader` delegate — where the attached view is not reliable — to
  the loader's width. Call sites must not restate it.
- **A trailing shortcut is pinned to the row end**: label `Layout.fillWidth`, 8px right padding on the
  row, and a minimum 24px gap from the label (`Layout.leftMargin: 16` on top of the layout's 8px
  spacing, so it holds when the label elides). The popup is then wide enough for its longest row —
  icon + longest label + gap + longest shortcut — measured with hidden `Text` elements whose
  `implicitWidth` is the widest joined line; never narrower than that.
- **A selection must have exactly one paint source.** `background: parent.hovered || view.currentIndex === index`
  lights two rows the moment hover and keyboard disagree — issue #55, found twice: quick capture (fixed by #30),
  then still live in the task editor's goal rows and the command palette. Pick one of two shapes: let real pointer
  motion *move* the shared state (command palette's `commands.trackPointer`, gated on the scene position actually
  changing so a scroll under a resting cursor steals nothing), or suppress the selection fill while any row is
  hovered (`hoverCount` per Repeater in `TaskEditor.qml`). A row's own hover never paints next to the current index.
  Menu popups with `PlannerMenuItem` adopt the write-back shape inside the row itself (hover sets `view.currentIndex`).
- **Hover-dependent acceptance needs hover switched on in the test.** Offscreen harnesses start without
  `QT_QUICK_CONTROLS_HOVER_ENABLED`, so a delegate that only lights on hover never lights — #30's first repair was
  reviewed against exactly this blind spot. Tests for selection rows set `hoverEnabled` on every delegate themselves
  (`row->setProperty("hoverEnabled", true)`) and count painted backgrounds via the bound `background.color.a > 0`;
  run them both with and without the env var. Popup delegates live in the *visual* tree only — walk `childItems()`,
  `findChildren` finds nothing — and a popup's `onOpened` (state resets!) fires only after the enter transition, so
  wait for the `opened` property before driving input.
- **Shadow is drawn, not blurred.** `MultiEffect`'s shadow pass renders nothing on this software GL
  stack (and Qt5Compat is not available), so elevation is two translucent offset fills behind the
  card. Do not reach for a shader shadow here.
- **Pickers use a fixed-column grid.** Goal colours: `columns: 6`, equal cells, 8px gap, custom "+"
  last. Selection is a 2px ring offset 2px, never a size change.
- **Every access path to an action carries the same state gate.** The overdue move menu (#82) was
  wired on every task card: done and future rows raised a right-click `PlannerPopup` offering *Auf
  heute/morgen verschieben* — moves that never fit those cards — while the hover buttons for the
  same two moves were correctly gated. The fix binds one condition, `!compact &&
  planner.isOverdue(task)`, to both hover buttons and the right-click `TapHandler`'s `enabled`, and
  re-checks it in `openTaskMoveMenu`, so no route — hover, context menu, key — opens an action for
  an object it is wrong for. Rule: one visibility condition per action, shared by every entry
  point, plus a guard in the open routine itself (a visibility binding describes where something
  may appear; only the handler decides whether it does), tested in both directions — present and
  working on a matching object, absent or refused on a non-matching one (`overdueDirectActionsUi`
  asserts the handler disabled *and* the menu refused for today/future/done cards). Sibling of the
  choice-dialog rule under Dialogs: there an ungated opener turns a no-op into a modal blocker;
  here it puts wrong actions under the pointer.

### Traps when writing these components

- **`ItemDelegate`'s `text` and `checked` are final.** Redeclaring either in a delegate subclass fails
  at load with `Cannot override FINAL property`, and the whole window refuses to appear; name the row's
  own properties something else (`label`, `selected`).
- **`Popup.contentWidth` / `contentHeight` are final too.** The same trap one level up: a Popup-derived
  component that declares its own `contentWidth` fails at load with `Cannot override FINAL property`,
  and the error surfaces far from home — every screen instantiating it reports only
  `Type X unavailable`. Name local sizing properties differently (`bodyWidth`).
- **An `id` inside a popup shadows a root property of the same name** for every binding in the file —
  `readonly property var taskChoices` became a `QQuickListView` once a `ListView { id: taskChoices }`
  was added below it. Give inner items distinct ids.
- **A `Rectangle` with no `color` is white**, so a separator or shadow slab drawn as a bare
  `Rectangle { color: Theme.border }` in a themed popup reads as a white bar. Set the colour in the
  declaration, and give overlay slabs `"transparent"` until they are positioned.
- **A `Rectangle` pill around a label must take its width from that label.** Rectangles do not size
  to their children: the timeline's pre-release badge had `height: 18` and no width, so it measured 0
  wide while its centred `Label` painted over whatever sat left of it — „21.12.2026" collided with
  „Vorabversion" in every pre-release row (issue #92 matrix). Bind `width: theLabel.implicitWidth`
  (a Label's implicit width already includes its side padding) and assert the pill sits right of its
  neighbour in a test, not just that the tag text exists.
- **Layout children have margins, not padding.** `Layout.leftPadding` does not exist and fails at load
  with `Cannot assign to non-existent property`; per-item spacing adjustments are `Layout.leftMargin`
  (which, unlike a bare gap, also counts towards the layout's implicit width).
- **A shell that clamps its own height must remember what it clamped to** (`clampedHeight`) before
  restoring `implicitHeight`. Unconditionally assigning `height = implicitHeight` on re-placement
  collapses a popup whose size comes from a content binding (`Math.min(count, 8) * rowHeight`).
- **A custom component must alias every property call sites assign.** A hand-rolled `Field` (a
  `Rectangle` wrapping a `TextInput`) rejected `validator:` and `inputMethodHints:` at load —
  `Cannot assign to non-existent property` — and took the whole window down with it, because one
  broken type makes every screen that instantiates it fail. Same for properties that simply do not
  exist (`Accessible.live` is not a thing in Qt 6.8). The failure surfaces only as `QWARN` lines, so
  a suite grepped to `^FAIL|Totals` shows dozens of unexplained `rootObjects().isEmpty()` failures —
  check the QWARN output first.

- **A standalone `ToolTip` positioned by `mapToItem` needs a trigger that actually fires.** A binding
  like `origin: dot.mapToItem(Overlay.overlay, …)` cannot observe position — `mapToItem` tracks nothing,
  so it evaluates once at instantiation and freezes there. GoalChip's hint survives only because
  `chip.visible` toggles on scroll; a Home card never hides, and its priority-marker tooltip parked in
  the overlay corner at pre-layout coordinates until the hover state itself (`markerHover.hovered`) was
  added to the binding (issue #84). Assert the popup lands near its source, not merely that it exists.

## Icons

- **Sibling glyphs share their rendering logic.** `LineIcon` filled `play` but stroked `pause`, so
  the focus timer's pause button drew two hollow rectangles. If one glyph in a pair is solid, the
  other is solid.

## Cards and rows

- **A count must count the population a user sees in that view.** The week header's "N done" pill
  filtered `planner.taskCompletions()` by `task.minute === undefined` — which selects only legacy rows
  with `completed_at IS NULL`, not the day's completions; freshly finished tasks appear as ticks in the
  grid and never joined the count, so a fully completed day still read "1 done" (owner report, issue
  #28). Before shipping a counter, trace where its source rows come from and check one fresh record
  lands in it; if nothing current feeds the number, remove the counter instead of repairing it.
- **Metadata that costs a line goes to the trailing edge of the row it belongs to.** A task card's
  scheduled time used to be drawn under the title, so recurring cards came out taller than their
  neighbours and the week board's edges did not line up. It now sits top-right, baseline-aligned with
  the title, and the title reserves room for it — capped at a fraction of the card width so long
  titles wrap instead of colliding with it.
- **Reserve space for hover-only controls.** The task card's overflow menu bleeds in from the card's
  padding; anything anchored to the trailing edge has to leave it that room or it is covered on hover.
- **An inline glyph before wrapping text aligns to the first line, never to the block.** The 6 px
  priority dot anchored `verticalCenter` to the title centred itself on the whole wrapped block, so in
  compact week columns it read as prefixing a middle line. Centre it on a hidden one-line ruler `Text`
  that inherits the title's font and `lineHeight` instead (issue #84).
- **Two delegates sharing chrome get a component, not a copy.** The agenda's session and plan blocks
  each carried their own label column, bottom resize handle and adjusting-time pill; over three issues
  the copies drifted — different ids, and one variant clamped the adjusting label to the block so a
  narrow week column hid the start time behind „…". They are now the inline `BlockLabels`,
  `BlockResizeHandle` and `AdjustingLabel` components bound to `card`; a delegate keeps only what
  genuinely differs: colour, fill pattern, tooltip text and write target (found reviewing #68, shipped in #71).

## Keyboard and focus

- **A window-level `Shortcut` on a bare key beats every item to the key** — shortcuts are matched
  before key delivery, so the page-switch `Tab` shortcut swallowed each Tab pressed while a capture
  chip's × button held focus (`keysFree` only exempts `TextInput`/`TextEdit`, and chips are neither).
  Custom controls outside text fields that need Tab or Shift+Tab for themselves must mark their
  container (QuickCapture exposes `captureKeepsTabFocus`) and the shortcut guards on it
  (`window.focusInsideCapture`). Wire the hops with explicit `KeyNavigation.tab`/`.backtab` so the
  chain does not ride tree order, and prove it by walking stations with real key events —
  `Regressions::dateChipTabChain` presses Tab and asserts input → day × → clock × adjacency.
- **Interactive non-text controls need an activeFocus presentation, not hover colour alone.** The
  chip × buttons showed focus only as a fill change bound to `containsMouse`, i.e. nothing for a
  keyboard user. They now draw `border.width: activeFocus ? 1 : 0` in `Theme.accent` — the same ring
  language as the rest of the app — while pure mouse use stays unchanged.
- **A field's border is its focus indicator; a caret alone is not one.** Every input in Home/Plan says
  "focused" the same way — its 1px border switches to the accent (`GoalField`, `DateField`, `GoalSelect`,
  `IntervalStepper`) — but the quick-capture box draws no field border at all: its only edge is the dashed
  outline it paints itself, bound unconditionally to `Theme.borderInput`. Focused read identical to
  unfocused except for the caret (issue #36). A component that owns its outline therefore has to bind that
  outline's *colour* to focus too — `Theme.accent` while the field holds activeFocus, `Theme.borderInput`
  idle, animated over `Motion.fast`, colour only: width and dash pattern stay fixed so the box never reads
  as heavier and the marking stays a single channel. Two traps come with it. (1) Hover must not add a second
  paint source beside the ring: with `QT_QUICK_CONTROLS_HOVER_ENABLED=1` and the pointer resting on the field,
  the grabbed pixel band across the outline shows exactly one accent line — same as without hover. (2) For
  assertions, `Shape.paths` does not resolve from QML JS on Qt 6.8 (`undefined`, no error), so name the
  `ShapePath` itself and read `strokeColor`/`strokeWidth` off it — see `captureBorder()` in
  `tst_QuickCapture.qml`. Offscreen test windows also report `active: true` before focus has actually been
  handed over; call `requestActivate()` once, or `forceActiveFocus()` silently leaves `activeFocus` false.

## Motion

- **All timing comes from the `Motion` singleton** (`src/aion/Motion.qml`, module `aion`; screens
  write `import aion` and read `Motion.fast` etc.). It owns the ease-out bezier `[0.23, 1, 0.32, 1]`
  and the durations: `fast` 140 (press, hover), `enter` 180 (dialogs, cards, panels entering),
  `exit` 100 (fade out), `popover` 150 (popups and menus). Dialog enter is opacity plus scale
  `Motion.enterScale` to 1; exit is opacity only. QML files must not write literal durations or
  bezier curves. Decorative loops (live-task dot pulse, agenda now-line breathing, celebration
  sparks) get named tokens (`pulse`, `nowBreath`, `sparkleRise/In/Out`) and are switched off under
  reduced motion at the call site with `running` / `enabled` instead of shortened.
- **Reduced motion lives in the token layer, not at call sites.** `Motion.reduceMotion` is fed once
  from Main (the way `Theme.appearance` is); `window.reduceMotion` is an alias to be deleted next
  release. When it is on, durations collapse to a 100 ms fade and movement values (`enterScale`,
  `pressScale`, `riseOffset`) resolve to their end state — reduced motion degrades feedback to
  opacity fades instead of removing it. Call sites must not write `reduceMotion ? x : y` ternaries
  for animation durations, curves or offsets; the tokens already answer that.
- **Hover and press feedback animates colour, opacity and scale only** — never layout properties
  (width/height/x/y). Movement that is part of an entrance or shake rides a `Translate` transform,
  not geometry.

## Copy and translation

- **A new user-visible string lands with its `de.json` entry in the same commit.** The Inbox capture
  placeholder shipped as English `What's next?` inside the German UI, and two strings on the same
  screen (`Add goal`, the undo label `Task deleted`) had been missing for releases — all three were
  only caught by screenshotting the `de` column of the matrix. Every `qsTr`/`tr` addition needs its
  map entry, and dead entries for strings that were renamed away get deleted in the same change.
- **Count strings need number-independent wording.** `Offline · %1 changes waiting` shipped as
  „Offline · 1 Änderungen warten" — wrong in German at exactly the count a screenshot is most likely
  to show. The translation map has no plural forms, so either word around the number („Offline",
  with the detail next to it) or phrase the placeholder so any count reads right; never `%n` unless
  the map mechanism actually supports plurals.
- **Duplicate keys in a translation map silently overwrite each other.** `de.json` carried
  `"An estimate must be between 0 and 1440 minutes."` twice (caught reviewing #70) — harmless while both
  copies agree, but JSON keeps only the last, so the next edit to one copy diverges unnoticed. After
  touching `de.json`, check: `grep -oE '"[^"]*"[[:space:]]*:' src/de.json | sort | uniq -d`.
- **Dates that follow the app's language setting get formatted in C++ with an explicit `QLocale`.**
  `Qt.formatDate(date, Locale.LongFormat)` uses the *system* locale — a German UI running on an
  English system rendered „Mon Dec 21 2026" in the update-notes modal (issue #92); no error, just the
  wrong language. And `Date.prototype.toLocaleDateString(locale, opts)` with an options object throws
  `Invalid date format` on this Qt/ICU path — a runtime exception inside a binding, so the label goes
  blank. Rule: locale-sensitive strings leave the C++ service as finished text (`dateText`,
  `dateShort`), formatted against a `QLocale` derived from the language preference; QML displays and
  never localises data.

## The Omarchy shell plugin (`omarchy/plugin/`)

The bar widget runs inside omarchy-shell, so it is reviewed through a stub harness rather than the
app's own screens — and it fails in ways the app does not:

- **A `Row` spacer must be sized from named siblings, not `childrenRect`.**
  `Item { width: parent.width - childrenRect.width }` reads the *spacer's own* rect, which is empty,
  so the item after it starts at the row's full width and paints outside the popup card — visible as
  text floating beside the card, not inside it. Give both labels ids and subtract their
  `implicitWidth`s plus the row spacing (issue #79 header).
- **Anything declared inline in a `ListView` joins its content model.** The empty-state label placed
  beside the delegate became a content item, so the view's own `height`, measured from
  `contentItem.height`, fed back into itself: `Binding loop detected for property "height"` and an
  unstable list. Put such overlays in a wrapper `Item` around the view and measure
  `contentHeight`, not `contentItem`.
- **Do not call `.arg()` on a translated string in the plugin.** It only works while the value is a
  QString-backed wrapper, and it silently mis-renders when the catalog misses the key (`t()` falls
  back to the bare key, which has no `%1`). Fill `%1`/`%2` with a small local helper instead.
- **QV4 in Qt 6.8 has no `String.prototype.trimEnd` / `padStart`.** Task titles arriving from C++ or
  JSON hit that immediately (`Property 'trimEnd' of object … is not a function`, and the binding
  stops). Use `replace(/\s+$/, "")` and build zero padding by hand.

## Verifying a UI change

- Screenshot every screen touched at **560×530, 1150×780 and 1600×1000**, in **en and de**, in
  **dark and light**. Half of the defects above are invisible in exactly one cell of that matrix.
- **Screenshots of new or changed UI go up on the GitHub issue under discussion** (and inline in the
  pull request), so the owner's review path has them without opening artifacts: fresh images with the
  fix attached as a comment to the issue, not only described in text. The Inbox padding defect lived
  for a whole round of review inside screenshots nobody had looked at on the issue.
- `tests/` must pass; build commands and known-flake triage are in [AGENTS.md](../AGENTS.md).
- **Assert overlay geometry, not just existence** — a mark or badge that collapsed to `(0, 0)` is
  “visible” to every property check and only looks wrong in the grab. And when C++ walks QML items,
  remember `Repeater` delegates hang in the *visual* tree: `findChildren()` misses them, walk
  `childItems()` recursively instead.
- **A click target must sit inside every scrollable ancestor's own viewport band.** At 560×530 the
  home page stacks the agenda raster below the task lists' fold, so a harness tap only lands after both
  the timeline Flickable *and* the page ScrollView have moved; centring on window bounds reports clipped
  points as “inside” and the TapHandler never fires. Walk ancestors innermost-first and centre against
  each one's `mapToScene` top + height (issue #71 harness).
- **A ticking readout needs its source signal to tick too — and a test that watches it move.** The
  interval countdown reads `remaining` off `focusIntervalChanged`, which originally fired only on
  phase changes, so the label froze at its start value while the engine counted down correctly
  (issue #74). Screenshots of two clock-override states showing identical text exposed it; a
  running phase now emits every tick and `focusIntervalsRefreshesCountdownEachTick` asserts signal
  count grows across ticks — while deliberately quiet phases (paused, awaiting an answer) are
  asserted *not* to churn. Any derived on-screen value needs both halves: emit-per-change source,
  assert-movement test.

- **Pointer-hover states cannot be captured on the offscreen platform.** Neither `QTest::mouseMove`
  nor posted `QHoverEvent`s reach `MouseArea.containsMouse` there — grabs are pixel-identical with and
  without, verified by diffing them. Say so on the issue instead of attaching an unchanged “hover” shot.
  This is about `MouseArea`: a `HoverHandler` (and anything driven off it, like the priority-marker
  tooltip) does receive `QTest::mouseMove` offscreen and its state captures — set
  `QT_QUICK_CONTROLS_HOVER_ENABLED=1` in the harness environment as well (issue #84).
- **A `Popup` is a QObject, not a QQuickItem.** `qobject_cast<QQuickItem *>` on a Dialog returns null
  even while it is visible, and any tree walk from it finds nothing. Its complete visual tree — header,
  content, footer as siblings — hangs off the item hosting `background`: start C++ walks at
  `background->parentItem()`; `contentItem` alone misses header and footer (issue #92 test harness).
- **A stub module has to reproduce the real one's contract, not just its names.** The plugin card's
  stand-in could not be a Controls `Pane` (`open` is final there, and the widget drives `open`), so it
  forwards its children through `default property alias` to an inner padded item; a stub that skips
  the padding shows content glued to the border and hides real overflow.

- **A layout insertion must not swallow the sibling below it.** Adding a block into a `ColumnLayout`
  by replacing the neighbour's opening lines silently deleted that neighbour's `Layout.fillWidth`,
  `Layout.preferredHeight` and `spacing` — cards stayed one or two pixels apart in height, which only
  an equality assertion (issue #84's "priority never adds a line") caught, and only when the suite ran
  in full order. After inserting anything into a layout, re-read the diff hunk's trailing context and
  confirm the following sibling still carries its own `Layout.*` lines.
- **A chrome band above scrolling content must be dirtied on every scroll change.** Scrolled Home
  content (the QuickCapture dashed box, the insertion pills) painted into the nav band and *stayed*
  there: the renderer's partial-update pass can write scrolled pixels outside a clipped Flickable's
  viewport, and nothing marks the bar dirty afterwards, so the ghost survives until some unrelated
  full repaint. Being opaque and stacked above the page is not enough — a stale pixel is never
  re-composited. So whenever content scrolls under a chrome band, `update()` that band on every
  scroll change (Main.qml: `Connections` on `scroll.contentItem` → `navBar.update()`, issue #51).
- **Verify scroll artifacts with live per-step grabs, never post-settle alone.** A stale-ghost defect
  is stable across consecutive grabs — "settled" screenshots look intentional — and any forced full
  repaint (even a resize) clears it and fakes a fix. Step `contentY` like a wheel does, grab after
  each step, and diff the band rows against the resting image; zero at every step or not fixed
  (issue #51 harness).

## Working rules

Commit prefixes, one concern per pull request, the body format and screenshot handling are the
working rules in [AGENTS.md](../AGENTS.md); they are not repeated here.
