-- The pause menu: Escape (or Start on a gamepad) opens and closes it. The
-- layout and look live in ui/menu.rml and ui/menu.rcss; this script only
-- reacts to what the player clicks.
local Menu = {}

local function setOpen(self, open)
  world.set(self.entity, "UiDocument", {visible = open})
  game.setTimeScale(open and 0 or 1) -- time stops while the menu is open
end

function Menu:start()
  ui.setValue(self.entity, "volume", tostring(audio.volume()))
end

function Menu:update(dt)
  if input.pressed("menu") then
    setOpen(self, not world.get(self.entity, "UiDocument").visible)
  end
end

-- Clicks and form changes in this entity's UiDocument arrive here.
function Menu:onUi(event)
  if event.type == "click" and event.id == "resume" then
    setOpen(self, false)
  elseif event.type == "click" and event.id == "restart" then
    game.setTimeScale(1)
    scene.load(scene.current())
  elseif event.type == "click" and event.id == "quit" then
    game.quit()
  elseif event.type == "change" and event.id == "volume" then
    audio.setVolume(tonumber(event.value) or 1)
  end
end

return Menu
