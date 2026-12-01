local timer = { initial_class = "^aion$", title = "^Aion Focus Timer( — Aion)?$" }
o.window(timer, {
  float = true,
  pin = true,
  move = { "monitor_w-window_w-24", "60" },
  no_initial_focus = true,
  no_dim = true,
  no_blur = true,
  decorate = false,
})

if hl.plugin.hyprbars then
  hl.window_rule({ match = timer, ["hyprbars:no_bar"] = true })
end
