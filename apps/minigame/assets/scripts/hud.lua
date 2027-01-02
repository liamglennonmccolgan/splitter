-- Counters, messages, and retrying (ShroomedUI.cs).
local shared = require("scripts/shared.lua")

local Hud = {}

local INTRO = 6    -- seconds

local function show(self, id, visible)
  ui.setClass(self.entity, id, "hidden", not visible)
end

function Hud:start()
  self.intro = INTRO
  self.ended = false
end

function Hud:update(dt)
  if input.pressed("quit") then game.quit() end
  if self.intro > 0 then
    self.intro = self.intro - dt
    if self.intro <= 0 then show(self, "intro", false) end
  end
  ui.setText(self.entity, "rocks", loc.text("rocks", {count = shared.rocks}))
  ui.setText(self.entity, "shrooms", loc.text("shrooms", {count = shared.shrooms}))

  -- The original only looks for this once the rat is beaten, so it cannot be won.
  if shared.shrooms <= 0 then shared.over = true end
  if shared.over and not self.ended then self:finish() end
  if self.ended and input.pressed("retry") then
    shared.reset()
    game.setTimeScale(1)
    scene.load(scene.current())
  end
end

function Hud:finish()
  self.ended = true
  game.setTimeScale(0)
  show(self, "counters", false)
  show(self, "intro", false)
  show(self, shared.shrooms > 0 and "lost" or "won", true)
  show(self, "retry", true)
  world.set(world.find("touch_retry"), "TouchButton", {visible = true})
end

return Hud
