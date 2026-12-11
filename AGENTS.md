# Notes for agents working in this repository

## Read before touching the interface

[docs/ui-guidelines.md](docs/ui-guidelines.md) lists how Aion's QML UI specifically fails — theme
literals that break light mode, Basic-style dialog footers that ignore padding, elision that hides
meaning, popup styling, and the screenshot matrix that catches them. Fix a UI bug, add its rule to
that file in the same pull request.

## Build and test

```sh
./bin/build          # native binary at ./build/aion
qmake6 tests/regressions.pro && make -j8 && ./aion-regressions
```

`desktopFlows` has a known hover-timing flake under load; reproduce it on a clean `main` build in
the same session before attributing it to your change.

## QML gotchas that cost time

- **An injected property must not reuse a context-property name.** `QuickCapture` takes its planner
  as `store`, not `planner`: bindings written *on an instance* (`QuickCapture { day: planner.today }`)
  resolve names in that instance's scope first, so a same-named property shadows the global context
  property there and `planner: planner` becomes a self-reference that evaluates to undefined.
- **`QQmlContext::objectForName` is not recursive.** It finds objects created directly in the root
  context only; nested ones (a button inside a toast) need `window->findChild<QQuickItem *>("name")`.

## Pull requests

- One concern per pull request.
- Commit subjects start with an uppercase prefix: `FIX:`, `UPT:`, `CHORE:`, `FEAT:`.
- Body is Problem / Change / Verified, under 400 words, with before and after screenshots attached
  through the PR (`gh --attach`) rather than committed.
- No AI attribution in commits, bodies or comments.
