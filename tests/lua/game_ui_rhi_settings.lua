local config_path = os.getenv("FURY_CONSOLE_CONFIG")
local cfg_path = os.getenv("FURY_GAME_SETTINGS")
assert(config_path and cfg_path, "island RHI migration requires isolated settings paths")

local cfg = assert(io.open(cfg_path, "wb"))
cfg:write("rhi=opengl\nfps_cap=60\n")
cfg:close()

_G.ISLANDGAME_NO_RUN = true
dofile("IslandGame.lua")
local island = _G.ISLANDGAME
local frame = 0

local function on_init()
    island.on_init()
    Opt_Rhi("opengl")
    Menu_CloseOptions()
end

local function on_update(dt)
    frame = frame + 1
    island.on_update(dt)
    if frame >= 3 then Window.Close() end
end

Engine.run({ on_init = on_init, on_update = on_update })

assert(Console.GetStartup("r.rhi") == "opengl")
local json_file = assert(io.open(config_path, "rb"))
local json = json_file:read("*a")
json_file:close()
assert(json:find('"r.rhi": "opengl"', 1, true), json)
cfg = assert(io.open(cfg_path, "rb"))
local saved = cfg:read("*a")
cfg:close()
assert(saved:find("fps_cap=60", 1, true), saved)
assert(not saved:find("rhi=", 1, true), saved)
print("OK: island RHI migrated to shared settings and unrelated cfg options preserved")
