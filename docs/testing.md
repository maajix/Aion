# Testing Aion

All suites run with one command from a checkout:

```sh
tests/run.sh              # every suite
tests/run.sh dates        # just the planner date-logic suite (regressions | dates | qml)
```

The script builds out-of-tree in `build-tests/`, finds `qmake6` (or `qmake`) on
the `PATH`, and falls back to Qt's `offscreen` platform when no display server
is running, so it works headless in CI. Requirements: a C++17 compiler, qmake,
and Qt 6.8 or newer with the Test module (`qt6-base-dev`, `qt6-declarative-dev-tools`
and `libqt6sql6-sqlite` on Debian/Ubuntu; `qt6-base`, `qt6-declarative` and
`qt6-sql` packages plus `qmltestrunner` on Arch).

## What each suite covers

| Suite | Runner | Covers |
| --- | --- | --- |
| `tests/regressions.cpp` (`aion-regressions`) | QTest + offscreen QML window | Whole-app behaviour: boot, views, editors, dialogs, timers, persistence round-trips through the real `Main.qml`. |
| `tests/dates.cpp` (`aion-dates`) | QTest | `Planner` date logic in depth: month/year/leap-day rollovers, Monday-based week starts, DST spring-forward and fall-back (including rejecting nonexistent wall-clock times and splitting sessions across them), malformed or empty inputs, recurrence anchors (`month:last`, `month:N:W`, `week:digits`), window boundaries for review, completions and daily-goal time. |
| `tests/qmltests/*.qml` | `qmltestrunner -input tests/qmltests` | The `.mjs` modules behind the views: `GoalToken.mjs` (the inline `#goal` grammar: query, suggestions, completion, resolution with archived goals, ambiguous prefixes, unicode) and `ClockTime.mjs` (clock/ISO conversions shared by `TimeEditor` and `DateField`). |

New tests are written test-first against the behaviour they specify; prefer
data-driven rows (`QTest::addColumn` / `test_..._data()`) for input matrices
and pin dates to fixed constants so suites do not depend on the wall clock.

## Mutation testing with Mull

`tests/mutate.sh` builds `aion-dates` and `aion-backup` instrumented with
[Mull](https://mull.lt) and runs every mutant of `src/planner.cpp` against both
suites (`mull.yml` restricts mutation to that file; test-code mutations would
only measure whether tests assert on themselves). The script fails when the
mutation score drops below `THRESHOLD` (default 35%). When new behaviour is
added to `src/planner.cpp`, add its tests to one of these suites so the
mutants actually get exercised.

Mull needs a **clang whose version matches its IR-frontend plugin**, plus
`mull-runner` and `mull-reporter`. Compile flags per Mull's IR flow:

```sh
clang++ -fpass-plugin=/usr/lib/mull-ir-frontend-18 -g -grecord-command-line ...   # build
mull-runner-18 --reporters SQLite --report-name aion --allow-surviving ./aion-dates  # run per suite
mull-reporter --mutation-score-threshold 35 aion.sqlite                              # combined gate
```

`-grecord-command-line` is what lets `mull-runner` recover the original compile
commands from the binary's debug info and rebuild each mutant. Because
`mull-runner` takes a single test program per invocation, both suites write
into one SQLite report and `mull-reporter` aggregates them: a mutant only
survives when neither suite kills it.

### Installing Mull

With root, install the two packages for your Ubuntu release (the plugin package
name carries the LLVM major version):

```sh
sudo apt install ./Mull-0.39.1-ubuntu-amd64-24.04.deb ./Mull-18-0.39.1-LLVM-18.1.3-ubuntu-amd64-24.04.deb
sudo apt install clang-18   # must match the plugin's LLVM version
```

Without root, download both `.deb` files from the [Mull
releases](https://github.com/mull-project/mull/releases) and extract them next
to a matching clang (Ubuntu noble ships `clang-18_18.1.3`, which matches the
LLVM 18.1.3 plugin):

```sh
mkdir -p mullsys && cd mullsys
dpkg-deb -x ../Mull-0.39.1-ubuntu-aarch64-24.04.deb .
dpkg-deb -x ../Mull-18-0.39.1-LLVM-18.1.3-ubuntu-aarch64-24.04.deb .
# plus clang-18, libclang-cpp18, libllvm18 and friends from the distro pool
export LD_LIBRARY_PATH=$PWD/usr/lib/aarch64-linux-gnu:$LD_LIBRARY_PATH
MULL_DIR=$PWD ../..../tests/mutate.sh
```

`tests/mutate.sh` looks for `clang++-<N>` / `mull-ir-frontend-<N>` /
`mull-runner-<N>` in `$MULL_DIR/usr/{bin,lib}` and the usual system paths;
`MULL_CLANG`, `MULL_PLUGIN` and `MULL_RUNNER` override individual tools.

### Current score

Measured on `test/testing-foundation` (v0.1.4 base), Ubuntu 24.04 aarch64,
clang 18.1.3, Mull 0.39.1, default mutator set:

> **Mutation score: 37%** — 222 mutants in `src/planner.cpp`, 84 killed by the
> `aion-dates` suite, 138 surviving.

The survivors concentrate in CRUD and formatting paths that only the full-app
`aion-regressions` suite exercises (task/goal persistence, review aggregates,
export); wiring a second test program into Mull or porting those behaviours to
fast QTest-level tests is the way to raise it. The CI mutation job enforces the
35% floor so regressions get caught while the score climbs.

## Continuous integration

`.github/workflows/ci.yml` builds and runs all three suites on every push and
pull request targeting `experimental` or `main` (Qt 6.8 via the install-qt
action, headless) and uploads the suite logs as a `test-reports` artifact.
`.github/workflows/mutation.yml` runs `tests/mutate.sh` weekly, on demand, and
on changes to the planner or its tests, uploads the report and fails below the
score threshold. CodeQL security scanning is configured separately by the repo
owner and intentionally not duplicated here.
