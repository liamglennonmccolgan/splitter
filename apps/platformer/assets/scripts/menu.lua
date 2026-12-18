-- The pause menu: Escape (or Start on a gamepad) opens and closes it. The
-- layout and look live in ui/menu.rml and ui/menu.rcss; this script only
-- reacts to what the player clicks. F5 and F9 quick-save and quick-load.
local Menu = {}

local function setOpen(self, open)
  world.set(self.entity, "UiDocument", {visible = open})
  game.setTimeScale(open and 0 or 1) -- time stops while the menu is open
end

local SLOT = "quicksave"

local function refreshLoadButton(self)
  ui.setClass(self.entity, "load", "disabled", not save.exists(SLOT))
end

function Menu:start()
  ui.setValue(self.entity, "volume", tostring(audio.volume()))
  refreshLoadButton(self)
end

function Menu:update(dt)
  if input.pressed("menu") then
    setOpen(self, not world.get(self.entity, "UiDocument").visible)
  end
  if input.pressed("quicksave") then
    save.game(SLOT)
    refreshLoadButton(self)
  end
  if input.pressed("quickload") then
    save.loadGame(SLOT)
  end
end

-- Clicks and form changes in this entity's UiDocument arrive here.
function Menu:onUi(event)
  if event.type == "click" and event.id == "resume" then
    setOpen(self, false)
  elseif event.type == "click" and event.id == "save" then
    setOpen(self, false) -- saved games start running, with the menu closed
    save.game(SLOT)
    refreshLoadButton(self)
  elseif event.type == "click" and event.id == "load" and save.exists(SLOT) then
    save.loadGame(SLOT) -- the saved world (menu closed) replaces this one
  elseif event.type == "click" and event.id == "restart" then
    game.setTimeScale(1)
    scene.load(scene.current())
  elseif event.type == "click" and event.id == "credits" then
    game.showCredits() -- the engine's screen: this game's credits and every license notice
  elseif event.type == "click" and event.id == "quit" then
    game.quit()
  elseif event.type == "change" and event.id == "volume" then
    audio.setVolume(tonumber(event.value) or 1)
  end
end

return Menu
