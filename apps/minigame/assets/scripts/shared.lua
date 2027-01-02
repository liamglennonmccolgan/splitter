-- What the scripts tell each other: the original's static variables. The table outlives the scene,
-- so retrying calls reset().
local shared = {SHROOMS = 24}

function shared.reset()
  shared.over = false
  shared.rocks = 0                 -- carried by the rat
  shared.shrooms = shared.SHROOMS  -- still to be beaten, spawned or not
end

-- A random place in the ring around the tree where rocks and mushrooms appear.
function shared.ringPoint(center)
  local angle = math.random() * 2 * math.pi
  local radius = 8 + math.random() * 22
  return {x = center.x + math.cos(angle) * radius, y = center.y, z = center.z + math.sin(angle) * radius}
end

shared.reset()
return shared
