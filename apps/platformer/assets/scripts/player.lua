-- Movement lives in the C++ PlatformerController, which steers the player's
-- CharacterController2D through Box2D physics (so the player can shove the
-- crates). This script adds the game rules around it: sounds, falling off the
-- world, and restart. The pause menu (menu.lua) handles quitting.
local Player = {}

function Player:start()
  self.spawn = world.get(self.entity, "Transform2D").position
  self.shown = 0 -- shaders/appear.frag brings the picture in
  -- Crates and other bodies fall as fast as the player does (the controller's
  -- gravity is 38 units per second squared; see PlatformerController).
  physics.setGravity({x = 0, y = -38})
  -- Globals outlive scene reloads, so the music keeps playing across restarts.
  if not (MUSIC and audio.playing(MUSIC)) then
    MUSIC = audio.stream("sounds/music.ogg", {bus = "music", volume = 0.3, loop = true})
  end
end

-- A puff of dust at the player's feet.
function Player:dust(pos)
  particles.spawn("effects/dust.particles.json", {x = pos.x, y = pos.y - 0.42})
end

-- Into the pool with a splash, and slower while in it.
function Player:onFluidEnter(event)
  fluid.burst(event.point, 1, math.min(event.speed * 0.4, 5))
  local controller = world.get(self.entity, "PlatformerController")
  self.drySpeed = self.drySpeed or controller.moveSpeed
  world.set(self.entity, "PlatformerController", {moveSpeed = self.drySpeed * 0.6})
end

function Player:onFluidExit(event)
  if self.drySpeed then
    world.set(self.entity, "PlatformerController", {moveSpeed = self.drySpeed})
  end
end

function Player:update(dt)
  if self.shown < 1 then
    self.shown = math.min(self.shown + dt / 0.6, 1)
    shader.set(self.entity, "shown", self.shown)
  end
  local pos = world.get(self.entity, "Transform2D").position
  if world.get(self.entity, "PlatformerController").jumped then
    audio.play("sounds/jump.wav", {bus = "effects", volume = 0.6})
    self:dust(pos)
  end
  -- Landing after a real fall kicks up dust too.
  local body = world.get(self.entity, "CharacterController2D")
  if body.onGround and not self.wasOnGround and (self.fallSpeed or 0) < -6 then
    self:dust(pos)
  end
  self.wasOnGround = body.onGround
  self.fallSpeed = body.velocity.y

  if pos.y < -4 then
    log("Fell off the world; back to the start")
    world.set(self.entity, "Transform2D", {position = self.spawn})
    world.set(self.entity, "CharacterController2D", {velocity = {x = 0, y = 0}})
    self.shown = 0
  end

  if input.pressed("restart") then
    scene.load(scene.current())
  end
end

return Player
