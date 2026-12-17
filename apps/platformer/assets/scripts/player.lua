-- Movement lives in the C++ PlatformerController, which steers the player's
-- CharacterController2D through Box2D physics (so the player can shove the
-- crates). This script adds the game rules around it: sounds, falling off the
-- world, restart and quit.
local Player = {}

function Player:start()
  self.spawn = world.get(self.entity, "Transform2D").position
  -- Crates and other bodies fall as fast as the player does (the controller's
  -- gravity is 38 units per second squared; see PlatformerController).
  physics.setGravity({x = 0, y = -38})
  -- Globals outlive scene reloads, so the music keeps playing across restarts.
  if not (MUSIC and audio.playing(MUSIC)) then
    MUSIC = audio.play("sounds/music.ogg", 0.3, true)
  end
end

function Player:update(dt)
  if world.get(self.entity, "PlatformerController").jumped then
    audio.play("sounds/jump.wav", 0.6)
  end

  local pos = world.get(self.entity, "Transform2D").position
  if pos.y < -4 then
    log("Fell off the world; back to the start")
    world.set(self.entity, "Transform2D", {position = self.spawn})
    world.set(self.entity, "CharacterController2D", {velocity = {x = 0, y = 0}})
  end

  if input.pressed("restart") then
    scene.load(scene.current())
  end
  if input.pressed("quit") then
    game.quit()
  end
end

return Player
