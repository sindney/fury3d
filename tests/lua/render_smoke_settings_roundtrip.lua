-- tests/lua/render_smoke_settings_roundtrip.lua
-- Verifies that a scene's renderSettings block (pipeline path, chain) and
-- its sibling config file survive save/reload. Engine-wide settings are
-- console variables in the sibling config, never fields of renderSettings.
--
-- Usage:
--   ./fury exec scene.json tests/lua/render_smoke_settings_roundtrip.lua

local function fail(msg)
    io.stderr:write("smoke_render_settings_roundtrip: " .. msg .. "\n")
    os.exit(1)
end

local scene = Scene.GetActive()
if not scene then fail("Scene.GetActive() returned nil") end

local rs = scene:GetRenderSettings()
if not rs then fail("GetRenderSettings() returned nil") end

local function config_path(scene_path)
    return (scene_path:gsub("%.[^./\\]+$", "")) .. ".config.json"
end

local function read_file(path)
    local file = io.open(path, "rb")
    if not file then fail("cannot read " .. path) end
    local text = file:read("a")
    file:close()
    return text
end

local function write_file(path, text)
    local file = io.open(path, "wb")
    if not file then fail("cannot write " .. path) end
    file:write(text)
    file:close()
end

local function save(scene_path)
    if not Scene.SaveActive(scene_path) then fail("SaveActive failed: " .. scene_path) end
    local ok, err = Scene.SaveConfig()
    if not ok then fail("SaveConfig failed: " .. tostring(err)) end
end

local function reload(scene_path)
    Scene.GetActive():Clear()
    if not Scene.LoadActive(scene_path) then fail("LoadActive failed: " .. scene_path) end
    return Scene.GetActive()
end

-- A known config: scene data in renderSettings, engine-wide settings in
-- the sibling config.
rs:SetPipelinePath("Resource/Pipeline/DeferredLightingLambert.json")
rs:ClearChain()
rs:AddEffect("ACES", true)
rs:AddEffect("FXAA", true)
rs:AddEffect("CRT", false) -- disabled entry - should still round-trip
local ok, err = scene:SetConfig("r.hdr", "0")
if not ok then fail("SetConfig r.hdr: " .. tostring(err)) end
scene:SetConfig("r.clustered", "1")
scene:SetConfig("r.csm", "1")
scene:SetConfig("r.csm.mapSize", "1024")

local out_path = os.tmpname() .. ".json"
save(out_path)

-- The document carries scene data only.
local document = read_file(out_path)
if document:find('"hdr"', 1, true) or document:find('"clustered_lighting"', 1, true) then
    fail("the scene document carries engine-wide render settings")
end
if document:find('"config"', 1, true) then fail("the scene document carries console variable values") end

-- An unknown entry in the sibling config is kept and not applied.
local sibling = config_path(out_path)
local config_text = read_file(sibling)
if not config_text:find('"r.csm.mapsize"', 1, true) then fail("the sibling config was not written") end
write_file(sibling, config_text:gsub('"variables": {', '"variables": { "r.future.setting": "42",', 1))

local scene2 = reload(out_path)
local rs2 = scene2:GetRenderSettings()

if rs2:GetPipelinePath() ~= "Resource/Pipeline/DeferredLightingLambert.json" then
    fail("pipeline path mismatch")
end
local chain2 = rs2:GetChain()
if #chain2 ~= 3 then fail("chain size mismatch (got " .. #chain2 .. ")") end
if chain2[1].effectName ~= "ACES" or not chain2[1].enabled then fail("chain[1] mismatch") end
if chain2[2].effectName ~= "FXAA" or not chain2[2].enabled then fail("chain[2] mismatch") end
if chain2[3].effectName ~= "CRT" or chain2[3].enabled then fail("chain[3] (disabled CRT) mismatch") end

if scene2:GetConfig("r.hdr") ~= "0" then fail("r.hdr did not round-trip") end
if scene2:GetConfig("r.clustered") ~= "1" then fail("r.clustered did not round-trip") end
if scene2:GetConfig("r.csm") ~= "1" then fail("r.csm did not round-trip") end
if scene2:GetConfig("r.csm.mapSize") ~= "1024" then fail("r.csm.mapSize did not round-trip") end
if scene2:GetConfig("r.future.setting") ~= "42" then fail("an unknown config entry was dropped") end
if Console.Get("r.clustered") ~= "1" then fail("the loaded scene's config was not applied") end
if Console.Get("r.csm.mapSize") ~= "1024" then fail("the loaded scene's CSM map size was not applied") end

-- A console edit is live-only: saving the config keeps the scene's value.
if select(1, Console.Execute("r.csm 0")) ~= "success" then fail("console edit of r.csm failed") end
if Console.Get("r.csm") ~= "0" then fail("the console edit did not change the running session") end
if scene2:GetConfig("r.csm") ~= "1" then fail("the console edit leaked into the scene's config") end
save(out_path)
if not read_file(sibling):find('"r.csm": "1"', 1, true) then
    fail("the saved config does not hold the scene's r.csm value")
end

-- A scene whose config omits a name returns it to the default layers.
local second_path = os.tmpname() .. ".json"
rs2:SetPipelinePath("Resource/Pipeline/DeferredLightingLambert.json")
scene2:SetConfig("r.clustered", "0")
save(second_path)
local scene3 = reload(second_path)
if scene3:GetConfig("r.clustered") ~= "0" then fail("r.clustered=0 did not round-trip") end
if Console.Get("r.clustered") ~= "0" then fail("r.clustered=0 was not applied") end

-- A scene without a config file loads with the defaults.
local bare_path = os.tmpname() .. ".json"
if not Scene.SaveActive(bare_path) then fail("bare SaveActive failed") end
local bare = reload(bare_path)
if #bare:GetConfigNames() ~= 0 then fail("a scene without a config file has config entries") end
if Console.Get("r.clustered") ~= "0" then fail("a scene without a config file did not load the defaults") end

os.remove(out_path)
os.remove(sibling)
os.remove(second_path)
os.remove(config_path(second_path))
os.remove(bare_path)
os.remove(config_path(bare_path))

print("OK: renderSettings and scene config round-trip")
os.exit(0)
