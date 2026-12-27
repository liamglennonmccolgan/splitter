-- Walking, sprinting, and jumping live in the C++ FpsController; this script
-- adds the rest of the game: shooting, the crosshair, and restart and quit.
local Player = {}

local SHOT_RANGE = 60   -- meters
local SHOT_PUSH = 40    -- newton-seconds (a 10 kg crate flies off at 4 m/s)
local FALL_LIMIT = -10  -- below this height, go back to the start
local BLAST_RADIUS = 4  -- meters an exploding barrel reaches
local BLAST_PUSH = 120  -- newton-seconds at the barrel, falling to 0 at the edge

local WHITE = {r = 1, g = 1, b = 1, a = 0.85}

function Player:start()
  self.spawn = world.get(self.entity, "Transform3D").position
  self.camera = world.find("camera")
  world.set(self.camera, "AudioListener", {})
  self.hits = 0
  input.captureMouse(true)
  self.role = net.role()
  if self.role ~= "offline" then
    self:startNetwork()
  end
end

function Player:shoot(view, shooter)
  view = view or world.get(self.camera, "Transform3D")
  local dir = math3d.forward(view.rotation)
  audio.play("sounds/shot.wav", 0.4)
  local hit, point, normal, distance = physics.raycast(view.position, dir, SHOT_RANGE, shooter or self.entity)
  self:splash(view.position, dir, hit and distance or SHOT_RANGE)
  if not hit then
    return
  end
  if world.name(hit) == "barrel" then
    self:explode(hit)
    return
  end
  local body = world.get(hit, "RigidBody")
  if body and body.motion == "dynamic" then
    physics.impulse(hit, {x = dir.x * SHOT_PUSH, y = dir.y * SHOT_PUSH, z = dir.z * SHOT_PUSH}, point)
    self.hits = self.hits + 1
  end
  -- Sparks and a puff of dust where the shot landed, thrown off the surface.
  particles.spawn("effects/impact_sparks.particles.json", point, normal)
  particles.spawn("effects/impact_dust.particles.json", point, normal)
end

-- Shots make a splash where they enter a liquid on their way.
function Player:splash(from, dir, distance)
  for along = 0.5, math.min(distance, 25), 0.1 do
    local p = {x = from.x + dir.x * along, y = from.y + dir.y * along, z = from.z + dir.z * along}
    if fluid.at(p) then
      fluid.burst({x = p.x, y = p.y - 0.15, z = p.z}, 0.5, 4)
      return
    end
  end
end

-- A barrel goes up in fire, smoke, and burning debris, and throws what is near.
function Player:explode(barrel)
  local at = world.get(barrel, "Transform3D").position
  world.destroy(barrel)
  audio.play("sounds/shot.wav", {source = at, minDistance = 5, maxDistance = 40})
  particles.spawn("effects/explosion_fire.particles.json", at)
  particles.spawn("effects/explosion_smoke.particles.json", at)
  particles.spawn("effects/explosion_debris.particles.json", at)
  fluid.burst(at, BLAST_RADIUS, 8)
  for _, e in ipairs(physics.overlap(at, BLAST_RADIUS)) do
    local body = world.get(e, "RigidBody")
    if body and body.motion == "dynamic" then
      local p = world.get(e, "Transform3D").position
      local d = {x = p.x - at.x, y = p.y - at.y + 0.5, z = p.z - at.z}
      local len = math.max(math.sqrt(d.x * d.x + d.y * d.y + d.z * d.z), 0.1)
      local push = BLAST_PUSH * (1 - math.min(len / BLAST_RADIUS, 1))
      physics.impulse(e, {x = d.x / len * push, y = d.y / len * push, z = d.z / len * push})
    end
  end
end

-- Identical room assets give both sides the same body order, even when the
-- host has already blown up a barrel by the time a guest joins.
function Player:startNetwork()
  local client = self.role == "client"
  for i, e in ipairs(world.each("RigidBody")) do
    world.set(e, "Replicated", {id = "body" .. i, components = {"Transform3D"}, despawn = true})
    if client then
      world.remove(e, "RigidBody")
      world.remove(e, "Collider")
    end
  end
  world.set(world.find("pad"), "Replicated",
            {id = "pad", components = {"MeshRenderer", "ParticleEmitter"}})
  self.guest = world.spawn("guest")
  self.guestSpawn = {x = 2, y = 0, z = 8}
  world.set(self.guest, "Transform3D", {position = self.guestSpawn})
  world.set(self.entity, "Replicated", {id = "host", components = {"Transform3D"}})
  world.set(self.guest, "Replicated", {id = "guest", components = {"Transform3D"}})
  if client then
    world.remove(self.entity, "CharacterController")
    world.set(self.camera, "FirstPersonCamera", {follow = "guest"})
  else
    world.set(self.guest, "CharacterController", {})
  end
  -- Only draw the other player. The local camera sits inside its own body.
  -- Its look (pitch and shots) comes in messages, the rest with Transform3D.
  self.other = client and self.entity or self.guest
  self.seats = {}
  self.timeout = 0
  self.cooldown = 0
  self.shots = 0
end

-- The other player's body: a robot whose legs follow how it moves, while its
-- arms aim and fire (anims/fighter.anim.json).
function Player:showOther(visible)
  if visible == world.has(self.other, "MeshRenderer") then
    return
  end
  if visible then
    world.set(self.other, "MeshRenderer", {mesh = "models/robot.gltf"})
    world.set(self.other, "AnimationStateMachine", {graph = "anims/fighter.anim.json"})
    self.gun = world.spawnPrefab("prefabs/gun.json")
    world.setParent(self.gun, self.other, false)
  else
    world.destroy(self.gun)
    world.remove(self.other, "AnimationStateMachine")
    world.remove(self.other, "MeshRenderer")
  end
end

-- Turns the other player's arms toward `pitch`, evening out what arrives in steps.
function Player:aimOther(pitch, dt)
  local now = anim.get(self.other, "pitch")
  if now then
    anim.set(self.other, "pitch", now + (pitch - now) * math.min(1, dt * 15))
  end
end

local function bounded(value, limit)
  if type(value) ~= "number" then return 0 end
  return math.max(-limit, math.min(limit, value))
end

function Player:networkStep(dt)
  local peers = net.peers()
  local peer = peers[1]
  if self.role == "client" then
    while true do
      local sender, message = net.receive()
      if not sender then break end
      if type(message) == "string" then
        self.seat = message
      elseif type(message) == "table" then
        self.hostPitch = bounded(message.pitch, 1.55)
        -- A count, so that a lost message does not lose a shot.
        local shots = bounded(message.shots, math.huge)
        if self.hostShots and shots > self.hostShots then anim.trigger(self.other, "fire") end
        self.hostShots = shots
      end
    end
    self:aimOther(self.hostPitch or 0, dt)
    if peer and self.seat == "playing" then
      local view = world.get(self.camera, "FirstPersonCamera")
      local fire, jump = input.pressed("fire"), input.pressed("jump")
      net.send(peer, {
        forward = input.axis("moveBack", "moveForward"),
        right = input.axis("moveLeft", "moveRight"),
        sprint = input.down("sprint"), jump = jump, fire = fire,
        yaw = view.yaw, pitch = view.pitch
      }, fire or jump)
    end
  else
    local present = false
    for _, id in ipairs(peers) do
      if id == self.peer then present = true end
    end
    if not present then
      self.peer = peer
      self.command = nil
    end
    local seats = {}
    for _, id in ipairs(peers) do
      local seat = id == self.peer and "playing" or "spectating"
      if self.seats[id] == seat or net.send(id, seat) then seats[id] = seat end
    end
    self.seats = seats
    local jump, fire = false, false
    self.timeout = self.timeout - dt
    self.cooldown = self.cooldown - dt
    while true do
      local sender, command = net.receive()
      if not sender then break end
      if sender == self.peer and type(command) == "table" then
        self.command = command
        self.timeout = 0.25
        jump = jump or command.jump == true
        fire = fire or command.fire == true
      end
    end
    local cmd = self.timeout > 0 and self.command or {}
    local yaw = bounded(cmd.yaw, math.pi)
    local x, z = bounded(cmd.right, 1), -bounded(cmd.forward, 1)
    local settings = world.get(self.entity, "FpsController")
    local speed = cmd.sprint == true and settings.sprintSpeed or settings.walkSpeed
    local scale = speed / math.max(1, math.sqrt(x*x + z*z))
    local move = math3d.rotate(math3d.euler(0, yaw), {x = x*scale, y = 0, z = z*scale})
    world.set(self.guest, "CharacterController", {move = move, jump = jump})
    world.set(self.guest, "Transform3D", {rotation = math3d.euler(0, yaw)})
    self:aimOther(bounded(cmd.pitch, 1.55), dt)
    -- The host's own body faces where its camera does, for the guests to see.
    local view = world.get(self.camera, "FirstPersonCamera")
    world.set(self.entity, "Transform3D", {rotation = math3d.euler(0, view.yaw)})
    for _, id in ipairs(peers) do
      net.send(id, {pitch = view.pitch, shots = self.shots})
    end
    local p = world.get(self.guest, "Transform3D").position
    if p.y < FALL_LIMIT then
      world.set(self.guest, "Transform3D", {position = self.guestSpawn})
    elseif fire and self.cooldown <= 0 then
      self.cooldown = 0.1
      anim.trigger(self.guest, "fire")
      self:shoot({position = {x = p.x, y = p.y + 1.6, z = p.z},
                  rotation = math3d.euler(bounded(cmd.pitch, 1.55), yaw)}, self.guest)
    end
  end
  self:showOther(peer ~= nil)
  local status = peer and (self.seat or "connected") or "waiting"
  ui.text(16, 16, self.role .. " / " .. status, {size = 18})
end

function Player:update(dt)
  if self.role ~= "offline" then self:networkStep(dt) end
  if input.pressed("fire") then
    input.captureMouse(true)
    if self.role ~= "client" then
      self.shots = (self.shots or 0) + 1
      self:shoot()
    end
  end
  if input.pressed("release") then
    if input.device() == "touch" then
      game.quit() -- the Back button of a phone, which has no mouse to free
    end
    input.captureMouse(false)
  end

  if self.role ~= "client" and world.get(self.entity, "Transform3D").position.y < FALL_LIMIT then
    world.set(self.entity, "Transform3D", {position = self.spawn})
  end
  if self.role == "offline" and input.pressed("restart") then
    scene.load(scene.current())
  end
  if input.pressed("quit") then
    game.quit()
  end

  -- Crosshair.
  local w, h = ui.size()
  ui.rect(w / 2 - 1, h / 2 - 9, 2, 18, WHITE)
  ui.rect(w / 2 - 9, h / 2 - 1, 18, 2, WHITE)
end

return Player
