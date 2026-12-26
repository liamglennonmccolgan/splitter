-- A crowd of animated characters: skins, state machines with layers, things held in
-- hands, and a script on each one.
local Horde = {}

local COUNT = 300

function Horde:start()
  math.randomseed(2)
  local count = stress.count(COUNT)
  local columns = math.max(1, math.ceil(math.sqrt(count * 2)))
  for i = 0, count - 1 do
    world.spawnPrefab("prefabs/walker.json",
      {x = (i % columns - columns / 2) * 1.8, y = 0, z = 16 - (i // columns) * 1.8})
  end
end

return Horde
