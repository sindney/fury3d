-- The island game's RHI choice persists to the staged scene's sibling
-- config file, applies at the next launch through BootConfig, and never
-- reaches the cfg. A legacy cfg RHI value is not imported.
local cfg_path = os.getenv("FURY_GAME_SETTINGS")
assert(cfg_path, "island RHI settings require an isolated cfg path")

local IslandScene = dofile((arg[0]:match("^(.*[/\\])") or "") .. "island_scene.lua")
local SCENE, SCENE_CONFIG = IslandScene.stage("/tmp/fury_game_ui_rhi_settings/ocean_island.bin")
_G.ISLAND_SCENE = SCENE
IslandScene.write_config(SCENE_CONFIG, { ["r.rhi"] = "opengl", ["r.renderThread"] = "0" })

local cfg = assert(io.open(cfg_path, "wb"))
cfg:write("rhi=vulkan\nfps_cap=60\n")
cfg:close()

_G.ISLANDGAME_NO_RUN = true
dofile("IslandGame.lua")
local island = _G.ISLANDGAME
local frame = 0

local function on_init()
    island.on_init()
    -- The boot scene's config decided the startup values.
    local status, text = Console.Execute("r.rhi")
    assert(status == "success" and text:find("set by scene", 1, true), tostring(text))
    status, text = Console.Execute("r.renderThread")
    assert(status == "success" and text:find("set by scene", 1, true), tostring(text))
    assert(Engine.GetRhiBackend() == "opengl", "boot scene config did not select the backend")

    local other = nil
    for _, name in ipairs(Engine.GetSupportedRhiBackends()) do
        if name ~= "opengl" then other = name break end
    end
    assert(other, "no second supported backend to switch to")
    Opt_Rhi(other)
    Menu_CloseOptions()
end

local function on_update(dt)
    frame = frame + 1
    island.on_update(dt)
    if frame >= 3 then Window.Close() end
end

dofile("BootConfig.lua").apply(SCENE)
Engine.run({ on_init = on_init, on_update = on_update })

local scene = Scene.GetActive()
assert(scene:GetConfig("r.rhi") ~= "opengl", "the RHI choice was not stored in the scene's config")
local json = assert(IslandScene.read(SCENE_CONFIG))
assert(json:find('"r.rhi"', 1, true), json)
assert(not json:find('"opengl"', 1, true), json)
assert(Engine.GetRhiBackend() == "opengl", "the active backend changed without a restart")
cfg = assert(io.open(cfg_path, "rb"))
local saved = cfg:read("*a")
cfg:close()
assert(saved:find("fps_cap=60", 1, true), saved)
assert(not saved:find("rhi=", 1, true), saved)
print("OK: island RHI choice saved beside the scene, cfg untouched")
