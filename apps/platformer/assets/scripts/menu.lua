-- The pause menu: Escape (or Start on a gamepad, or Back on a phone) opens and
-- closes it, and so does the "II" button on touch screens. The
-- layout and look live in ui/menu.rml and ui/menu.rcss; this script only
-- reacts to what the player clicks. F5 and F9 quick-save and quick-load.
local Menu = {}

local function setOpen(self, open)
  world.set(self.entity, "UiDocument", {visible = open})
  game.setTimeScale(open and 0 or 1) -- time stops while the menu is open
end

-- The controls screen; nil in games saved before it existed.
local function controlsVisible()
  local controls = world.find("controls")
  return controls and world.get(controls, "UiDocument").visible
end

local function showControls(self, show)
  local controls = world.find("controls")
  if not controls then return end
  world.set(controls, "UiDocument", {visible = show})
  world.set(self.entity, "UiDocument", {visible = not show})
end

local SLOT = "quicksave"

local function refreshLoadButton(self)
  ui.setClass(self.entity, "load", "disabled", not save.exists(SLOT))
end

-- Goes to the next language there is, in the order of their codes.
local function nextLanguage()
  local languages = loc.languages()
  for i, language in ipairs(languages) do
    if language.code == loc.language() then
      loc.setLanguage(languages[i % #languages + 1].code)
      loc.saveLanguage()
      return
    end
  end
end

function Menu:start()
  ui.setValue(self.entity, "volume", tostring(audio.volume()))
  for _, bus in ipairs({"music", "effects"}) do
    ui.setValue(self.entity, bus, tostring(audio.bus(bus).volume))
  end
  refreshLoadButton(self)
  if game.platform() == "ios" then -- apps there do not end themselves; players swipe them away
    ui.setStyle(self.entity, "quit", "display", "none")
  end
end

function Menu:update(dt)
  if input.pressed("menu") and controlsVisible() then
    showControls(self, false) -- back out one screen at a time
  elseif input.pressed("menu") then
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

-- The game went to the background: wait for the player to come back and resume.
function Menu:onSuspend()
  if not controlsVisible() then
    setOpen(self, true)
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
  elseif event.type == "click" and event.id == "controls" then
    showControls(self, true)
  elseif event.type == "click" and event.id == "language" then
    nextLanguage()
  elseif event.type == "click" and event.id == "restart" then
    game.setTimeScale(1)
    scene.load(scene.current())
  elseif event.type == "click" and event.id == "quit" then
    game.quit()
  elseif event.type == "change" and event.id == "volume" then
    audio.setVolume(tonumber(event.value) or 1)
  elseif event.type == "change" and (event.id == "music" or event.id == "effects") then
    audio.setBus(event.id, {volume = tonumber(event.value) or 1})
  end
end

return Menu
