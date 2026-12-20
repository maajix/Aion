# Omarchy integration concept

Goal: manage Aion from the Omarchy desktop without switching to the app window: see the running focus timer in the bar, capture a task, start or stop focus, and check off today's tasks.

## Feasibility

It can be done with stock Omarchy extension points: a user shell plugin, menu entries and Hyprland bindings. Nothing under `/usr/share/omarchy/` changes.

One blocker sits in the app: `src/main.cpp` takes an exclusive `desktop.lock` for every process, the CLI included. While the window is open, no other process can read or write the planner. The CLI also knows only `export --json`. The integration therefore starts in the app.

## Layer 1: control channel in the app (required)

- The running app listens on a local socket, `$XDG_RUNTIME_DIR/aion.sock` (Qt `QLocalServer`).
- `aion <command>` sends the command to the running app when the lock is held. Otherwise it opens the database itself, headless, as `export` does today. Both paths call the same `Planner` methods, so validation stays in `planner.cpp`.
- A second `aion` launch without arguments raises the existing window instead of failing.

| Command | Planner call |
| --- | --- |
| `status --json` | `active`, focus elapsed, today's open and done counts |
| `today --json` | tasks for `today`, with id, title, goal, done |
| `add "Title" [--goal Name] [--day today\|YYYY-MM-DD\|none]` | `saveTask` |
| `done <id>` | `setDone` |
| `focus start <id>`, `focus stop`, `focus finish` | `startFocus`, `stopFocus(false\|true)` |
| `show [plan\|focus\|capture\|task <id>]` | raise the window on that view |
| `watch --json` | one JSON line per `Planner::changed`, so the bar updates without polling |

## Layer 2: shell plugin `aion.focus` (bar-widget)

- Bar: a goal icon. During focus it shows the task title and the elapsed time (`Write report 0:23`); otherwise the count of open tasks today (` 4`).
- Quick capture lives in the shell panel, not the app window, so it works while the app is closed; Enter adds the task to today.
- Click opens a `KeyboardPanel` with a quick-add field, today's tasks (check off, start focus), Stop and Finish buttons for the running session, and "Open Aion".
- Data comes from one long-lived `aion watch --json` process. Actions run `aion <command>` with arguments passed as a list, never interpolated into a shell string.
- Task and goal titles render with `Text.PlainText`. Strings ship in `i18n/en.json` and `i18n/de.json`.
- Lives in this repository (`omarchy/plugin/`) and `bin/install` links it to `~/.config/omarchy/plugins/aion.focus`.

## Layer 3: menu and keys

- `~/.config/omarchy/extensions/omarchy-menu.jsonc`: an "Aion" submenu with Quick add, Start or stop focus, Today and Plan.
- `~/.config/hypr/bindings.lua`: one key for quick capture, one to toggle the focus timer.
- Optional: a desktop notification when a focus session stops or finishes.

## Order of work

1. Control channel and CLI commands; testable from a terminal alone.
2. Bar widget that shows status and stops focus.
3. Panel with quick add and today's list.
4. Menu entries and key bindings.

## As implemented (#79)

All four steps shipped on the `experimental` branch:

- **Layer 1** — `src/controlchannel.{h,cpp}` plus the forwarding logic in `src/main.cpp`.
  Socket `$XDG_RUNTIME_DIR/aion.sock`, owner-only `0600`; commands exactly as tabled above.
  Tests live in `tests/regressions.cpp` (`controlChannel*`).
- **Layer 2** — the plugin lives at `omarchy/plugin/aion.focus/` (manifest, `BarWidget.qml`,
  `i18n/en.json|de.json`). Install with `bin/install-omarchy-plugin`, put it on the bar with
  `omarchy bar put aion.focus --section right`. The click card carries quick add, today's list,
  Stop/Finish and Open Aion; right-clicking the bar widget stops a running session.
- **Layer 3** — snippets to merge into user config: `omarchy/menu/aion.jsonc` (Aion submenu)
  and `omarchy/hypr/aion-focus.lua` (`SUPER+SHIFT+A` quick capture, `SUPER+ALT+A` focus toggle).
  The optional stop notification is not implemented.

Deliberate deviations from the concept: the panel opens as a `PopupCard` anchored to the bar
widget (Omarchy's click-card pattern) rather than a hotkey-summoned `KeyboardPanel`; elapsed
time ticks locally in the widget between watch events, since `Planner::changed` fires per data
change, not per second.
