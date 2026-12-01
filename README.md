<div align="center">
  <img src="pkgbuild/aion.png" width="72" height="72" alt="">
  <h1>Aion</h1>
  <p><strong>A local-first planner for Linux.</strong></p>
  <p>Plan your week, focus on one task, and see how much time went toward the goals you care about.</p>
  <p><a href="#install">Install</a> · <a href="#product-tour">Product tour</a> · <a href="#keyboard-shortcuts">Keyboard shortcuts</a></p>
</div>

![Aion Home with today’s tasks, an active focus session, and a color-coded timeline](docs/screenshots/home.webp)

## Product tour

### Plan the week

Capture tasks as they come up, then drag them between days on the **Plan** board. Filter by goal, schedule recurring tasks, and keep ideas without a date in **Unscheduled**.

[![Aion Plan with goal-colored tasks across the week](docs/screenshots/plan.webp)](docs/screenshots/plan.webp)

### Focus on one task

Start a task in **Focus** to track time as you work. Switch to the floating timer to keep it visible while you work in another app. The tray icon takes you back to Aion.

[![Aion’s full Focus view and compact floating timer](docs/screenshots/focus.webp)](docs/screenshots/focus.webp)

### See where your time went

**Calendar** lays out your logged work by day and goal. Add time you tracked elsewhere, or move and resize existing entries to correct the record.

[![Aion Calendar with a week of color-coded time entries](docs/screenshots/calendar.webp)](docs/screenshots/calendar.webp)

### Work toward bigger goals

Group related tasks under color-coded **Goals**, each with its own notes and time history. Use **Review** to see how your actual hours compare with your weekly target, where they went, and how they’ve changed over time.

[![Aion Goals with three color-coded goals and their time histories](docs/screenshots/goals.webp)](docs/screenshots/goals.webp)
[![Aion Weekly Review with goal hours, a daily breakdown, and a recent-weeks trend](docs/screenshots/review.webp)](docs/screenshots/review.webp)

## Install

**Arch Linux and Omarchy** · From a checkout of this repository, build and install the desktop package, then start Aion from your app launcher or run `aion`.

```sh
./bin/install
```

**Other Linux distributions** · Install a C++17 compiler, Make, qmake6, Qt 6.8 or newer with Qt Quick and Qt Widgets, and Qt’s SQLite driver. Then run:

```sh
./bin/build
./build/aion
```

<details>
<summary>Pin the floating timer on Omarchy</summary>

Load [the Hyprland rule](omarchy/focus-timer.lua) from `~/.config/hypr/hyprland.lua` after the Omarchy defaults. Replace `/path/to/aion` with the path to your checkout.

```lua
dofile("/path/to/aion/omarchy/focus-timer.lua")
```

In Aion, use the compact button in **Focus** or search for **Show Focus Timer** with **Ctrl+K**. Drag the task area to place the timer.

</details>

## Keyboard shortcuts

| Key | Action |
| --- | --- |
| `N` or `Ctrl+N` | Capture a task |
| `Ctrl+K` | Search commands, tasks, and goals |
| `H` / `P` / `C` | Open Home, Plan, or Calendar |
| `F` / `G` / `R` | Open Focus, Goals, or Review |
| `Ctrl+Enter` | Finish the focused task |
| `Ctrl+,` | Open Settings |
| `V` | Show or hide work without a goal |
| `?` | Show all shortcuts |

## Your data

Aion works offline without an account. Your tasks, goals, and time entries are stored in SQLite at `${XDG_DATA_HOME:-~/.local/share}/aion/planner.sqlite3`.

Close the desktop app before copying the database or exporting it. To export from an installed copy, run:

```sh
aion export --json > aion-export.json
```

From a source build, replace `aion` with `./build/aion`. The export includes tasks, goals, and sessions, with timestamps in Unix seconds.

## License

Aion is [MIT-licensed](LICENSE). The bundled Inter font is distributed under the [SIL Open Font License](src/fonts/OFL.txt).
