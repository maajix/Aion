# Aion Focus — Omarchy shell plugin

A bar widget for the [Omarchy](https://omacomputer.club) desktop that mirrors the
running [Aion](https://github.com/maajix/Aion) planner: while a focus session runs it shows
the task title and elapsed time (`Write report 0:23`), otherwise the count of open tasks
today. Clicking it opens a card with quick add, today's list (check off, start focus),
Stop/Finish for the running session, and Open Aion; right-click stops a running session.

Everything runs through `aion <command>` on the control channel (issue #79) — arguments are
always passed as a list, never interpolated into a shell string, and one long-lived
`aion watch --json` process feeds every update without polling. When Aion is closed the
widget goes quiet and retries every five seconds; quick add still works headless.

## Install

```sh
bin/install-omarchy-plugin     # symlinks this folder into ~/.config/omarchy/plugins/
```

Then put it on the bar: **Omarchy Settings → Bar → Widgets → Aion Focus**, or:

```sh
omarchy bar put aion.focus --section right
```

Requires `aion` on `PATH` (the `aion` package). The plugin reloads live when its files change.

## Files

| File | Purpose |
| --- | --- |
| `manifest.json` | Quickshell plugin manifest (`schemaVersion: 1`, kind `bar-widget`) |
| `BarWidget.qml` | widget, watch stream, actions and the click card |
| `i18n/en.json`, `i18n/de.json` | strings, following Omarchy's language setting |

Strings missing from a language fall back to English; add a file per Omarchy locale code to
translate further. Task and goal titles render as plain text — markup in a title can never
be interpreted.
