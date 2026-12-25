-- A small village in the open, so that every kind of block is in view from a known place.
local base = 100
local function put(x, y, z, name, p2) core.set_node({ x = x, y = base + y, z = z }, { name = name, param2 = p2 or 0 }) end
local function box(x0, y0, z0, x1, y1, z1, name) for x = x0, x1 do for y = y0, y1 do for z = z0, z1 do put(x, y, z, name) end end end end
local function tree(x, z)
  box(x - 2, 4, z - 2, x + 2, 5, z + 2, "default:leaves"); box(x - 1, 6, z - 1, x + 1, 6, z + 1, "default:leaves"); box(x, 1, z, x, 5, z, "default:tree")
end
local function build()
  box(-22, -2, -14, 22, -1, 22, "default:dirt"); box(-22, 0, -14, 22, 0, 22, "default:dirt_with_grass")
  box(-1, 0, -14, 0, 0, 5, "default:cobble")
  box(-4, 1, 6, 3, 4, 12, "default:wood"); box(-3, 1, 7, 2, 4, 11, "air"); box(-5, 5, 5, 4, 5, 13, "default:brick"); box(-4, 6, 6, 3, 6, 12, "default:brick")
  box(-1, 1, 6, 0, 2, 6, "air"); box(-3, 2, 6, -2, 3, 6, "default:glass"); box(1, 2, 6, 2, 3, 6, "default:glass"); put(0, 4, 9, "default:meselamp")
  for i, n in ipairs({ "default:stone", "default:stonebrick", "default:sand", "default:desert_stone", "default:goldblock", "default:diamondblock", "default:mese", "default:obsidian" }) do box(-12, 1, i, -12, 1 + i % 3, i, n) end
  for i, n in ipairs({ "red", "orange", "yellow", "green", "cyan", "blue", "violet", "white" }) do box(8 + i % 4, 1, 3 + 2 * math.floor(i / 4), 8 + i % 4, 1 + i % 2, 3 + 2 * math.floor(i / 4), "wool:" .. n) end
  box(-9, 0, -3, -5, 0, 1, "default:water_source"); tree(-8, 9); tree(8, 12); tree(14, 2)
  put(-2, 1, 4, "default:torch", 1); put(2, 1, 3, "default:torch", 1); for _, p in ipairs({ { 3, 0 }, { 4, 1 }, { 5, -1 }, { -3, 2 } }) do put(p[1], 1, p[2], "default:grass_5") end
end
core.register_on_joinplayer(function(player)
  core.set_timeofday(0.42); player:set_physics_override({ gravity = 0 })
  core.emerge_area({ x = -24, y = base - 4, z = -16 }, { x = 24, y = base + 16, z = 24 }, function(_, _, left)
    if left > 0 then return end
    build(); player:set_pos({ x = 1, y = base + 2, z = -9 }); player:set_look_horizontal(0); player:set_look_vertical(0.12)
    core.log("action", "scene is built")
  end)
end)
