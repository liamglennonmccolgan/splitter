-- The controls screen: click a binding, then press what should replace it.
-- The engine waits for the press (input.capture) and stores the result
-- (input.saveBindings); this script decides what to list and what happens when
-- a key is already taken.
local Controls = {}

-- What each is called is in locales/*.json, as "controls.left" and so on.
local ACTIONS = {"left", "right", "jump", "restart", "quicksave", "quickload"}

local function isGamepad(binding)
  return binding:match("^Pad:") ~= nil or binding:match("^Axis:") ~= nil
end

-- Where an action's first keyboard/mouse or gamepad binding is in its list.
local function find(bindings, gamepad)
  for i, binding in ipairs(bindings) do
    if isGamepad(binding) == gamepad then return i end
  end
end

local function refresh(self)
  for _, action in ipairs(ACTIONS) do
    for _, gamepad in ipairs({false, true}) do
      local bindings = input.bindings(action)
      local at = find(bindings, gamepad)
      local id = (gamepad and "pad-" or "key-") .. action
      ui.setText(self.entity, id, at and input.label(bindings[at]) or loc.text("controls.none"))
      ui.setClass(self.entity, id, "waiting", false)
    end
  end
  ui.setText(self.entity, "hint", loc.text("controls.hint"))
end

-- Puts `binding` in the action's slot. An action that already used it gets the
-- old one in exchange, so nothing is left without a control.
local function rebind(action, gamepad, binding)
  local bindings = input.bindings(action)
  for _, b in ipairs(bindings) do
    if b == binding then return end -- this action has it already
  end
  local at = find(bindings, gamepad)
  local old = at and bindings[at]
  for _, other in ipairs(input.usedBy(binding)) do
    local theirs = {}
    for _, b in ipairs(input.bindings(other)) do
      if b ~= binding then
        table.insert(theirs, b)
      elseif old then
        table.insert(theirs, old)
      end
    end
    input.setBindings(other, theirs)
  end
  bindings[at or #bindings + 1] = binding
  input.setBindings(action, bindings)
end

function Controls:start()
  local rows = ""
  for _, action in ipairs(ACTIONS) do
    rows = rows .. '<div class="row"><span class="action" loc="controls.' .. action .. '"></span>'
      .. '<button class="slot" id="key-' .. action .. '"></button>'
      .. '<button class="slot" id="pad-' .. action .. '"></button></div>'
  end
  ui.setRml(self.entity, "rows", rows)
  refresh(self)
end

function Controls:update(dt)
  local visible = world.get(self.entity, "UiDocument").visible
  if visible ~= self.visible then
    self.visible = visible
    self.waiting = nil
    input.cancelCapture()
    refresh(self) -- saved bindings may have loaded since start
  end
  local binding = self.waiting and input.captured()
  if binding then
    -- Escape always means "never mind" here, so it cannot be bound by accident.
    -- For a gamepad slot, any other key is ignored too.
    if binding ~= "Key:Escape" and isGamepad(binding) == self.waiting.gamepad then
      rebind(self.waiting.action, self.waiting.gamepad, binding)
      input.saveBindings()
    end
    self.waiting = nil
    refresh(self)
  end
end

-- Texts with a `loc` attribute change by themselves; the ones set here do not.
function Controls:onLanguage(language)
  refresh(self)
end

function Controls:onUi(event)
  if event.type ~= "click" then return end
  local device, action = event.id:match("^(%a+)-(%a+)$")
  if event.id == "back" then
    world.set(self.entity, "UiDocument", {visible = false})
    world.set(world.find("menu"), "UiDocument", {visible = true})
  elseif event.id == "defaults" then
    input.cancelCapture()
    self.waiting = nil
    input.resetBindings()
    input.saveBindings()
    refresh(self)
  elseif device then
    refresh(self)
    self.waiting = {action = action, gamepad = device == "pad"}
    -- The keyboard is always heard, so Escape can cancel a gamepad binding.
    input.capture({keyboard = true, mouse = device == "key", gamepad = device == "pad"})
    ui.setText(self.entity, event.id, "...")
    ui.setClass(self.entity, event.id, "waiting", true)
    ui.setText(self.entity, "hint", loc.text("controls.waiting"))
  end
end

return Controls
