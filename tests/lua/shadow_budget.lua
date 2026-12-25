-- tests/lua/shadow_budget.lua - local-light shadow budget and dominant
-- directional light guards.
--
-- Settings part (before the window opens): defaults, validator rejection,
-- and the scene-config round trip on a throwaway scene.
-- Render part (Engine.run on the city): the default budget caps point
-- shadow maps at 4 of the 9 casting street lights, a single sun is dominant
-- without an error, a second casting sun falls back to intensity with one
-- error, an explicit selection overrides intensity, and the budget of 0 / 16
-- bounds the rendered maps.
--
-- Usage (from examples/):
--   ./fury /abs/path/tests/lua/shadow_budget.lua [--rhi=metal]

local function fail(msg)
    io.stderr:write("shadow_budget: FAIL: " .. msg .. "\n")
    os.exit(1)
end

local function config_path(scene_path)
    return (scene_path:gsub("%.[^./\\]+$", "")) .. ".config.json"
end

local function expect_rejected(scene, name, value)
    local ok, err = scene:SetConfig(name, value)
    if ok then fail(name .. " accepted " .. value) end
    if not tostring(err):find(name, 1, true) then
        fail("the rejection of " .. name .. " does not name it: " .. tostring(err))
    end
    if scene:GetConfig(name) ~= nil then fail("the rejected " .. name .. " value was stored") end
end

local function check_settings()
    Scene.SetActive(Scene.Create("shadow_budget_settings", ""))
    local scene = Scene.GetActive()
    if not scene then fail("Scene.Create returned nil") end

    local defaults = {
        ["r.shadow.maxPoint"] = "4",
        ["r.shadow.maxSpot"] = "4",
        ["r.shadow.dominantLight"] = "",
        ["r.shadow.mega"] = "1",
        ["r.shadow.atlasSize"] = "4096",
        ["r.shadow.updateInterval"] = "8",
    }
    for name, value in pairs(defaults) do
        if Console.Get(name) ~= value then
            fail("default " .. name .. " is '" .. tostring(Console.Get(name)) .. "', expected '" .. value .. "'")
        end
    end

    expect_rejected(scene, "r.shadow.maxPoint", "17")
    expect_rejected(scene, "r.shadow.maxSpot", "-1")
    expect_rejected(scene, "r.shadow.atlasSize", "3000")
    expect_rejected(scene, "r.shadow.updateInterval", "65")
    if Console.Get("r.shadow.atlasSize") ~= "4096" then fail("a rejected atlas size changed the running value") end

    local values = {
        ["r.shadow.maxPoint"] = "2",
        ["r.shadow.maxSpot"] = "3",
        ["r.shadow.dominantLight"] = "DefaultSun",
        ["r.shadow.mega"] = "0",
        ["r.shadow.atlasSize"] = "2048",
        ["r.shadow.updateInterval"] = "0",
    }
    for name, value in pairs(values) do
        local ok, err = scene:SetConfig(name, value)
        if not ok then fail("SetConfig " .. name .. ": " .. tostring(err)) end
    end

    local out_path = os.tmpname() .. ".json"
    if not Scene.SaveActive(out_path) then fail("SaveActive failed: " .. out_path) end
    local ok, err = Scene.SaveConfig()
    if not ok then fail("SaveConfig failed: " .. tostring(err)) end

    Scene.GetActive():Clear()
    if not Scene.LoadActive(out_path) then fail("LoadActive failed: " .. out_path) end
    local reloaded = Scene.GetActive()
    for name, value in pairs(values) do
        if reloaded:GetConfig(name) ~= value then
            fail(name .. " did not round-trip (got " .. tostring(reloaded:GetConfig(name)) .. ")")
        end
        if Console.Get(name) ~= value then fail(name .. " was not applied on reload") end
    end

    -- A scene whose config omits the names loads with the defaults.
    local bare_path = os.tmpname() .. ".json"
    if not Scene.SaveActive(bare_path) then fail("bare SaveActive failed: " .. bare_path) end
    Scene.GetActive():Clear()
    if not Scene.LoadActive(bare_path) then fail("bare LoadActive failed: " .. bare_path) end
    if #Scene.GetActive():GetConfigNames() ~= 0 then fail("the bare scene has config entries") end
    for name, value in pairs(defaults) do
        if Console.Get(name) ~= value then fail("the bare scene did not load the default " .. name) end
    end

    os.remove(out_path)
    os.remove(config_path(out_path))
    os.remove(bare_path)
    os.remove(config_path(bare_path))
    print("settings: defaults, rejection, and round trip OK")
end

local function walk(node, fn)
    fn(node)
    for i = 0, node:GetChildCount() - 1 do
        walk(node:GetChildAt(i), fn)
    end
end

local function dominant_errors()
    local file = io.open("Log.txt", "rb")
    if not file then return 0 end
    local text = file:read("a")
    file:close()
    local count = 0
    for line in text:gmatch("[^\n]+") do
        if line:find("r.shadow.dominantLight", 1, true) then count = count + 1 end
    end
    return count
end

check_settings()

local scene = Importer.LoadScene("Projects/city/city.bin")
if not scene then fail("cannot load Projects/city/city.bin") end
Scene.SetActive(scene)

local pipeline
local frame = 0
local pointCasters = {}
local sunNodes = {}
walk(scene:GetRootNode(), function(node)
    local light = node:GetLight()
    if not light or not light:GetCastShadows() then return end
    if light:GetType() == 1 then pointCasters[#pointCasters + 1] = node end
    if light:GetType() == 0 then sunNodes[node:GetName()] = node end
end)
if #pointCasters ~= 9 then fail("expected 9 casting point lights, found " .. #pointCasters) end
if not sunNodes["DefaultSun"] then fail("DefaultSun is missing") end

local function budget_state()
    local state = Pipeline.GetShadowBudgetState(Pipeline.GetActive())
    if not state then fail("GetShadowBudgetState returned nil") end
    return state
end

local function point_shadow_maps()
    local count = 0
    for _, node in ipairs(pointCasters) do
        if Pipeline.GetLastShadowTexture(Pipeline.GetActive(), node) then count = count + 1 end
    end
    return count
end

local function set_config(name, value)
    local ok, err = scene:SetConfig(name, value)
    if not ok then fail("SetConfig " .. name .. ": " .. tostring(err)) end
end

local function on_init()
    Pipeline.SetActive(DeferredPipeline.Create("shadow_budget_pipeline"))
    pipeline = Pipeline.GetActive()
    if not FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath("Resource/Pipeline/DeferredLightingPBR.json")) then
        fail("cannot load the PBR pipeline")
    end
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    local settings = scene:GetRenderSettings()
    settings:SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
    if select(1, Console.Execute("r.hdr 1")) ~= "success" then fail("r.hdr 1 failed") end
    Pipeline.ApplyRenderSettings(pipeline, settings)

    local camera_node = SceneNode.Create("ShadowBudgetCamera")
    camera_node:AddComponent(Transform.Create())
    local camera = Camera.Create()
    camera:PerspectiveFov(0.7854, 1.778, 1.0, 50000.0)
    camera_node:AddComponent(camera)
    camera_node:SetLocalPosition(Vector4(0.0, 1500.0, 6000.0, 1.0))
    camera_node:Recompose(false)
    scene:GetRootNode():AddChild(camera_node)
    pipeline:SetCurrentCamera(camera_node)
end

local function on_update()
    frame = frame + 1
    if frame == 6 then
        local state = budget_state()
        if state.budgetedPoint ~= 4 or state.unbudgeted ~= 5 then
            fail(string.format("default budget: %d budgeted, %d unbudgeted (expected 4 / 5)",
                state.budgetedPoint, state.unbudgeted))
        end
        local maps = point_shadow_maps()
        if maps > 4 then fail("the default budget rendered " .. maps .. " point shadow maps") end
        if state.dominantLight ~= "DefaultSun" then fail("single sun: dominant is " .. tostring(state.dominantLight)) end
        if dominant_errors() ~= 0 then fail("a single sun logged a dominance error") end
        print("default budget: 4 of 9 point lights shadowed, single sun dominant, no error")

        local node = SceneNode.Create("ShadowBudgetSun")
        node:AddComponent(Transform.Create())
        local light = Light.Create()
        light:SetType(0)
        light:SetIntensity(1.0)
        light:SetCastShadows(true)
        light:CalculateAABB()
        node:AddComponent(light)
        scene:GetRootNode():AddChild(node)
        scene:GetSceneManager():AddSceneNodeRecursively(node)
        sunNodes["ShadowBudgetSun"] = node
    elseif frame == 12 then
        local state = budget_state()
        if state.dominantLight ~= "DefaultSun" then
            fail("intensity fallback: dominant is " .. tostring(state.dominantLight))
        end
        if dominant_errors() ~= 1 then fail("intensity fallback logged " .. dominant_errors() .. " errors, expected 1") end
        print("two suns: DefaultSun dominant by intensity, one error")

        set_config("r.shadow.dominantLight", "ShadowBudgetSun")
    elseif frame == 18 then
        local state = budget_state()
        if state.dominantLight ~= "ShadowBudgetSun" then
            fail("explicit selection: dominant is " .. tostring(state.dominantLight))
        end
        if dominant_errors() ~= 1 then fail("explicit selection logged another error") end
        if Pipeline.GetLastShadowTexture(Pipeline.GetActive(), sunNodes["DefaultSun"]) then
            fail("DefaultSun still casts shadows after the explicit selection")
        end
        if not Pipeline.GetLastShadowTexture(Pipeline.GetActive(), sunNodes["ShadowBudgetSun"]) then
            fail("the selected sun casts no shadows")
        end
        print("explicit selection: ShadowBudgetSun dominant, no new error")

        set_config("r.shadow.maxPoint", "0")
    elseif frame == 24 then
        local state = budget_state()
        if state.budgetedPoint ~= 0 or state.unbudgeted ~= 9 then
            fail(string.format("budget 0: %d budgeted, %d unbudgeted (expected 0 / 9)",
                state.budgetedPoint, state.unbudgeted))
        end
        if point_shadow_maps() ~= 0 then fail("budget 0 rendered point shadow maps") end
        print("budget 0: no point shadow maps")

        set_config("r.shadow.maxPoint", "16")
    elseif frame == 30 then
        local state = budget_state()
        if state.budgetedPoint ~= 9 or state.unbudgeted ~= 0 then
            fail(string.format("budget 16: %d budgeted, %d unbudgeted (expected 9 / 0)",
                state.budgetedPoint, state.unbudgeted))
        end
        if point_shadow_maps() ~= 9 then fail("budget 16 rendered " .. point_shadow_maps() .. " point shadow maps") end
        print("budget 16: all 9 point lights shadowed")
    elseif frame == 32 then
        Window.Close()
    end
    pipeline:Execute(scene:GetSceneManager())
end

Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0 })
print("OK: shadow budget and dominant light")
