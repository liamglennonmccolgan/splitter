-- The controls screen: click a binding, then press what should replace it.
-- The engine waits for the press (input.capture) and stores the result
-- (input.saveBindings); this script decides what to list and what happens when
-- a key is already taken.
local Controls = {}

local ROWS = {
  {action = "left", title = "Move left"},
  {action = "right", title = "Move right"},
  {action = "jump", title = "Jump"},
  {action = "restart", title = "Restart"},
  {action = "quicksave", title = "Quick save"},
  {action = "quickload", title = "Quick load"},
}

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
  for _, row in ipairs(ROWS) do
    for _, gamepad in ipairs({false, true}) do
      local bindings = input.bindings(row.action)
      local at = find(bindings, gamepad)
      local id = (gamepad and "pad-" or "key-") .. row.action
      ui.setText(self.entity, id, at and input.label(bindings[at]) or "none")
      ui.setClass(self.entity, id, "waiting", false)
    end
  end
  ui.setText(self.entity, "hint", "Click a binding to change it.")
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
  for _, row in ipairs(ROWS) do
    rows = rows .. '<div class="row"><span class="action">' .. row.title .. '</span>'
      .. '<button class="slot" id="key-' .. row.action .. '"></button>'
      .. '<button class="slot" id="pad-' .. row.action .. '"></button></div>'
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
    ui.setText(self.entity, "hint", "Press the new control, or Escape to cancel.")
  end
end

return Controls
