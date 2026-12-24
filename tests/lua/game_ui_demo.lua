-- tests/lua/game_ui_demo.lua -- headless menu-flow test for IslandGame.lua.
--
-- Sets ISLANDGAME_NO_RUN so the demo skips Engine.run and exports on_init /
-- on_update / to_pause / state on _G.ISLANDGAME, then drives the real state
-- machine: menu -> game -> pause -> options -> menu, plus settings
-- persistence asserted at the cfg file level.
--
-- ESC cannot be simulated headless (InputUtil has no key-injection seam), so
-- the pause transition is asserted through the exported to_pause() -- the
-- same function on_update's ESC edge calls -- plus the real user path back
-- to the pause screen via Menu_OpenOptions('pause') / Menu_CloseOptions().
--
--   ./fury exec Projects/ocean/ocean_island.bin ../tests/lua/game_ui_demo.lua

local CFG = os.getenv("FURY_GAME_SETTINGS") or "/tmp/fury_game_ui_demo.cfg"
os.remove(CFG)

-- Engine-wide options save to the scene's sibling config: run against a
-- staged copy so the repository scene is never written.
local IslandScene = dofile((arg[0]:match("^(.*[/\\])") or "") .. "island_scene.lua")
local SCENE, SCENE_CONFIG = IslandScene.stage(os.getenv("FURY_ISLAND_SCENE") or "/tmp/fury_game_ui_demo/ocean_island.bin")
_G.ISLAND_SCENE = SCENE

local function cfg_value(key)
    local f = io.open(CFG, "rb")
    if not f then return nil end
    local s = f:read("*a") f:close()
    return s:match(key .. "=([^\r\n]+)")
end

local function fail(msg)
    io.stderr:write("game_ui_demo FAIL: " .. msg .. "\n")
    os.exit(1)
end

Physics.SetEnabled(true)

_G.ISLANDGAME_NO_RUN = true
dofile("IslandGame.lua")

local IG = _G.ISLANDGAME
if type(IG) ~= "table" or type(IG.on_init) ~= "function" then
    fail("ISLANDGAME hooks missing (flag must be set before dofile)")
end

IG.on_init()

local ctx = rmlui.contexts["main"]
if ctx == nil then fail("rmlui.contexts['main'] missing") end

local DOC_MENU = "ui/main_menu.rml"
local DOC_PAUSE = "ui/pause_menu.rml"
local DOC_OPTIONS = "ui/options.rml"
local DOC_HUD = "ui/hud.rml"

local function expect_vis(path, want)
    local d = ctx.documents[path]
    if d == nil then fail("document not loaded: " .. path) end
    ctx:Update()
    local v = d.style.visibility
    if v ~= want then
        fail(path .. " visibility=" .. tostring(v) .. ", want " .. want)
    end
end

-- boot: menu up, everything else down
for _, p in ipairs({ DOC_MENU, DOC_PAUSE, DOC_OPTIONS, DOC_HUD }) do
    if not GameUI.IsLoaded(p) then fail("GameUI.IsLoaded false: " .. p) end
end
if IG.state() ~= "menu" then fail("initial state=" .. tostring(IG.state())) end
expect_vis(DOC_MENU, "visible")
expect_vis(DOC_PAUSE, "hidden")
expect_vis(DOC_OPTIONS, "hidden")
expect_vis(DOC_HUD, "hidden")

-- menu -> game via the real button click (inline onclick -> Menu_Start)
local start_btn = ctx.documents[DOC_MENU]:GetElementById("start")
if start_btn == nil then fail("main_menu #start missing") end
start_btn:DispatchEvent("click", { button = 0 })
if IG.state() ~= "game" then fail("after Start state=" .. tostring(IG.state())) end
expect_vis(DOC_MENU, "hidden")
expect_vis(DOC_HUD, "visible")
expect_vis(DOC_PAUSE, "hidden")

-- one on_update tick: menu drift camera + pl:Execute run headless
IG.on_update(1.0 / 60.0)

-- game -> pause (ESC edge path: same to_pause on_update calls)
IG.to_pause()
if IG.state() ~= "pause" then fail("after to_pause state=" .. tostring(IG.state())) end
expect_vis(DOC_PAUSE, "visible")
expect_vis(DOC_HUD, "hidden")
expect_vis(DOC_MENU, "hidden")

-- pause -> game via Continue
Menu_Continue()
if IG.state() ~= "game" then fail("after Continue state=" .. tostring(IG.state())) end
expect_vis(DOC_HUD, "visible")

-- user path back to the pause screen: options opened from pause return to it
Menu_OpenOptions("pause")
expect_vis(DOC_OPTIONS, "visible")
expect_vis(DOC_PAUSE, "hidden")
Menu_CloseOptions()
expect_vis(DOC_PAUSE, "visible")
expect_vis(DOC_OPTIONS, "hidden")

-- pause -> menu
Menu_ExitToMain()
if IG.state() ~= "menu" then fail("after ExitToMain state=" .. tostring(IG.state())) end
expect_vis(DOC_MENU, "visible")
expect_vis(DOC_PAUSE, "hidden")

-- options from the main menu: toggles flip the segment text, close saves
Menu_OpenOptions("main")
expect_vis(DOC_OPTIONS, "visible")
expect_vis(DOC_MENU, "hidden")

local vsync_seg = ctx.documents[DOC_OPTIONS]:GetElementById("vsync")
if vsync_seg == nil then fail("options #vsync missing") end
local vsync_before = (cfg_value("vsync") == "true") -- S seeded from cfg/default
Opt_Toggle("vsync")
ctx:Update()
local seg_want = vsync_before and "OFF" or "ON"
if vsync_seg.inner_rml ~= seg_want then
    fail("vsync segment=" .. tostring(vsync_seg.inner_rml) .. ", want " .. seg_want)
end
Opt_FpsCap(90)
Opt_ShadowQuality(3)

Menu_CloseOptions() -- saves cfg, back to the main menu
expect_vis(DOC_MENU, "visible")

if cfg_value("vsync") ~= tostring(not vsync_before) then
    fail("cfg vsync=" .. tostring(cfg_value("vsync")) .. ", want " .. tostring(not vsync_before))
end
-- numbers may round-trip through the slider widget as floats ("90.0")
if tonumber(cfg_value("fps_cap")) ~= 90 then
    fail("cfg fps_cap=" .. tostring(cfg_value("fps_cap")) .. ", want 90")
end
-- Shadow quality is engine-wide: it belongs to the scene's config, not the cfg.
local active = Scene.GetActive()
if active:GetConfig("r.csm") ~= "1" or active:GetConfig("r.csm.mapSize") ~= "4096" then
    fail("scene config r.csm=" .. tostring(active:GetConfig("r.csm")) ..
        " r.csm.mapSize=" .. tostring(active:GetConfig("r.csm.mapSize")) .. ", want 1 / 4096")
end
local saved_config = IslandScene.read(SCENE_CONFIG) or ""
if not saved_config:find('"r.csm.mapsize": "4096"', 1, true) then
    fail("the sibling config file does not hold the shadow quality: " .. saved_config)
end
if cfg_value("shadow_quality") ~= nil then fail("shadow quality leaked into the cfg") end

-- Exit to Desktop saves again (Window.Close is a no-op headless)
Menu_Exit()
if cfg_value("vsync") ~= tostring(not vsync_before) then
    fail("cfg vsync after Menu_Exit=" .. tostring(cfg_value("vsync")))
end

print("game_ui_demo OK")
os.exit(0)
