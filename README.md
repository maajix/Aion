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

In **Repeat**, give a series a start time and duration. For weekly tasks, **Customize weekdays** lets you set different times or durations on selected days.

[![Aion Plan with goal-colored tasks across the week](docs/screenshots/plan.webp)](docs/screenshots/plan.webp)

### Focus on one task

Start a task in **Focus** to track time as you work.

[![Aion’s full Focus screen with the running timer and task controls](docs/screenshots/focus.webp)](docs/screenshots/focus.webp)

Switch to the **floating desktop timer** to keep your session visible while you work in another app. Use its expand button or the tray icon to return to Aion.

![Aion’s floating desktop timer with elapsed time and controls](docs/screenshots/focus-widget.webp)

### See where your time went

**Calendar** lays out your logged work by day and goal. Add time you tracked elsewhere, or move and resize existing entries to correct the record.

[![Aion Calendar with a week of color-coded time entries](docs/screenshots/calendar.webp)](docs/screenshots/calendar.webp)

### Work toward bigger goals

Group related tasks under color-coded **Goals**, each with its own notes and time history. Use **Review** to see how your actual hours compare with your weekly target, where they went, and how they’ve changed over time.

[![Aion Goals with three color-coded goals and their time histories](docs/screenshots/goals.webp)](docs/screenshots/goals.webp)
[![Aion Weekly Review with goal hours, a daily breakdown, and a recent-weeks trend](docs/screenshots/review.webp)](docs/screenshots/review.webp)

## Install

**Arch Linux and Omarchy (x86-64)** · [Download the ready-to-install package](https://github.com/maajix/Aion/releases/latest/download/aion-x86_64.pkg.tar.zst). In your download folder, run:

```sh
sudo pacman -U ./aion-x86_64.pkg.tar.zst
```

Open **Aion** from your app launcher or run `aion`. To upgrade, download the latest package and run the same command.

**Other Linux distributions (x86-64)** · Set up [Flatpak](https://flatpak.org/setup/) and [download the Aion Flatpak](https://github.com/maajix/Aion/releases/latest/download/aion-x86_64.flatpak). In your download folder, run:

```sh
flatpak remote-add --user --if-not-exists flathub https://dl.flathub.org/repo/flathub.flatpakrepo
flatpak install --user --or-update ./aion-x86_64.flatpak
```

Open **Aion** from your app launcher or run `flatpak run io.github.maajix.Aion`. Flatpak downloads the required runtime on first install.

<details>
<summary>Build from source</summary>

On Arch Linux or Omarchy, run `./bin/install` from a checkout to build and install the desktop package.

To build a native binary, install a C++17 compiler, Make, qmake6, Qt 6.8 or newer with Qt Quick and Qt Widgets, and Qt’s SQLite driver. Then run:

```sh
./bin/build
./build/aion
```

Run every test suite (C++ and QML) with `tests/run.sh`; see [docs/testing.md](docs/testing.md) for what each suite covers and how to run Mull mutation testing.

</details>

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

The Flatpak stores its planner database at `~/.var/app/io.github.maajix.Aion/data/aion/planner.sqlite3`.

Close the desktop app before copying the database or exporting it. To export from an installed copy, run:

```sh
aion export --json > aion-export.json
```

From a source build, replace `aion` with `./build/aion`. With Flatpak, use `flatpak run io.github.maajix.Aion export --json`. The export includes tasks, goals, and sessions, with timestamps in Unix seconds.

## Sync between devices

Keep your devices in sync through `aion-syncserver`, a small LAN relay that only hands changes over — every device keeps its own copy, and the relay deletes each change once all paired devices have confirmed it (while fewer than two devices are paired it keeps everything, so a device that joins later can still catch up). The relay runs **standalone**: download `aion-syncserver-linux-x86_64.tar.zst` from the [releases page](https://github.com/maajix/Aion/releases), unpack it, and start it with a data folder — no Aion installation and no system Qt needed on that machine. It prints a six-digit pairing code to enter under Settings → Sync server. See [docs/sync-relay.md](docs/sync-relay.md) for TLS, firewall, and systemd setup.

## Updates

Aion checks GitHub Releases when it starts and once a day while it runs. In **Settings → Updates**, both channels offer newer stable releases. **Experimental** also offers prereleases: `vX.Y.Z-rcN` release candidates and the older `vX.Y.Z-experimental.N` builds, which are always ordered experimental < rc < final within one version. A stable version supersedes previews with the same version number, such as `v0.1.6-rc2` → `v0.1.6`. The check sends no planner data.

Choose **Skip this version** in Settings to hide the update notice until a newer release appears. Releases whose title contains "security" cannot be skipped and show a **Security update** notice.

Switching from Experimental to Stable keeps the current build installed. Aion offers a stable update when a newer stable release is available.

On Arch or Omarchy, choose **Install update**, authorize the installation in the terminal if prompted, and confirm the package shown by pacman. Direct installation requires `xdg-terminal-exec`, `sudo`, and a trusted package signature. After installation, the terminal closes and Aion restarts once any active focus session or editor is closed. If the installation is interrupted, you can retry it in Aion. When direct installation is unavailable, **Download update** opens the release page. Use **Check for updates** in the app menu to fetch the latest release files again.

To enable direct installation for an Arch release, attach the package and its detached signature with matching names, for example `aion-x86_64.pkg.tar.zst` and `aion-x86_64.pkg.tar.zst.sig`. Pacman verifies the signature against the system keyring.

Maintainers publish stable tags such as `v0.1.2` from `main` and GitHub prereleases such as `v0.1.6-rc1` (older previews used `v0.1.3-experimental.1`) from `experimental`. Run `bin/release X.Y.Z`, `bin/release X.Y.Z-rcN`, or `bin/release X.Y.Z-experimental.N` to set `VERSION` and the PKGBUILD version together (prereleases become `X.Y.ZrcN` so pacman can upgrade them) and create the tag.

Fetch the current branches and tags before releasing. Use a stable version at least as high as the latest preview’s base — rc or experimental — so preview users receive the stable update. After publishing, merge `main` into `experimental` and use a higher base version for the next preview. Publish stable tags as regular GitHub Releases so both channels can detect them.

New features generally go through `experimental` first. Bundle docs, internal cleanup, and small polish changes into the next release. Give a security fix a release title containing "security".

## License

Aion is [MIT-licensed](LICENSE). The bundled Inter font is distributed under the [SIL Open Font License](src/fonts/OFL.txt).
