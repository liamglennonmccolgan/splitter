-- A trigger pad: lights up green when the player steps on it.
local Pad = {}

function Pad:start()
  self.reached = false
  -- The fountain chime and nearby shots echo as the listener approaches.
  world.set(self.entity, "AudioReverbZone", {
    innerRadius = 3, outerRadius = 9, wet = 0.42, decay = 1.8, damping = 0.55
  })
end

function Pad:onContact(other)
  if (world.name(other) == "player" or world.name(other) == "guest") and not self.reached then
    self.reached = true
    log("The player reached the pad")
    world.set(self.entity, "AudioSource", {sound = "sounds/chime.wav", volume = 0.6, minDistance = 3})
    world.set(self.entity, "MeshRenderer", {color = {r = 0.3, g = 1, b = 0.45, a = 0.7}})
    particles.play(self.entity) -- the fountain starts
  end
end

return Pad
