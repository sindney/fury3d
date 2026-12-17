-- Seed isolated settings, restart the demo headless, and verify options sync.
-- Engine-wide rows come from the staged scene's config; the cfg keeps only
-- window, input and postprocess options and must not import legacy values.
local CFG = os.getenv("FURY_GAME_SETTINGS") or "/tmp/fury_game_ui_settings_persist.cfg"

local IslandScene = dofile((arg[0]:match("^(.*[/\\])") or "") .. "island_scene.lua")
local SCENE, SCENE_CONFIG = IslandScene.stage("/tmp/fury_game_ui_settings_persist/ocean_island.bin")
_G.ISLAND_SCENE = SCENE
IslandScene.write_config(SCENE_CONFIG, { ["r.csm"] = "1", ["r.csm.mapSize"] = "4096", ["r.hdr"] = "0" })

local f = assert(io.open(CFG, "wb"))
f:write("shadow_quality=1\nfps_cap=60\nvsync=true\nhide_cursor=false\nsens=2.5\n")
f:close()

local function check(label, fn)
	local ok, res = pcall(fn)
	if not ok or not res then
		print("PERSIST FAIL: " .. label)
		os.exit(1)
	end
end

_G.ISLANDGAME_NO_RUN = true
dofile("IslandGame.lua")
_G.ISLANDGAME.on_init()

Menu_OpenOptions("main")
local doc = rmlui.contexts["main"].documents["ui/options.rml"]
check("options doc", function() return doc ~= nil end)

check("shadow-3 active from the scene config", function()
	return doc:GetElementById("shadow-3"):IsClassSet("active")
end)
check("shadow-1 inactive (legacy cfg value ignored)", function()
	return not doc:GetElementById("shadow-1"):IsClassSet("active")
end)
check("shadow-3 label=HIGH", function()
	return doc:GetElementById("shadow-3").inner_rml == "HIGH"
end)
check("hdr OFF from the scene config", function()
	return doc:GetElementById("hdr").inner_rml == "OFF"
end)
check("fps-60 active", function()
	return doc:GetElementById("fps-60"):IsClassSet("active")
end)
check("fps-144 inactive", function()
	return not doc:GetElementById("fps-144"):IsClassSet("active")
end)
check("vsync ON", function()
	return doc:GetElementById("vsync").inner_rml == "ON"
end)
check("hide_cursor OFF", function()
	return doc:GetElementById("hide_cursor").inner_rml == "OFF"
end)
check("sens label=2.5", function()
	return doc:GetElementById("sens-value").inner_rml == "2.5"
end)

print("game_ui_settings_persist OK")
os.exit(0)
