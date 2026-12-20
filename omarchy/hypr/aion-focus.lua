-- Aion (https://github.com/maajix/Aion) key bindings — issue #79.
-- Copy these lines into ~/.config/hypr/bindings.lua (or drop this file there).
-- Both go through `aion <command>`: the running window is raised, never a second
-- instance of the app.

-- Quick capture: raise Aion and put the cursor in the capture field.
o.bind("SUPER + SHIFT + A", "Aion quick capture", "aion show capture")

-- Focus toggle: stop a running session; otherwise raise the focus page to pick a task.
o.bind("SUPER + ALT + A", "Aion focus toggle",
  "sh -c 'aion status | grep -q sessionId && aion focus stop || aion show focus'")
