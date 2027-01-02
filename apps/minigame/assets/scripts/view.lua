-- The camera (FollowPlayer.cs): straight above the rat, without turning with it.
local View = {}

local HEIGHT = 37

function View:update()
  local rat = world.find("player")
  if not rat then return end -- beaten; stay where it was
  local p = world.get(rat, "Transform3D").position
  world.set(self.entity, "Transform3D", {position = {x = p.x, y = p.y + HEIGHT, z = p.z}})
end

return View
