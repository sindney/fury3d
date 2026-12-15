local expected_thread = os.getenv("EXPECT_RENDER_THREAD") or "0"
local expected_source = os.getenv("EXPECT_STARTUP_SOURCE") or "settings"
local expected_pool = tonumber(os.getenv("EXPECT_POOL") or "320")
local scene
local pipeline
local frame = 0

local function execute(line)
    local status, text = Console.Execute(line)
    assert(status == "success", line .. ": " .. tostring(text))
    return text
end

local function execute_error(line)
    local status, text = Console.Execute(line)
    assert(status == "error", line .. ": expected error, got " .. tostring(text))
end

local function output_count(needle)
    local count = 0
    for _, line in ipairs(Console.GetOutput()) do
        local offset = 1
        while true do
            local position = line:find(needle, offset, true)
            if not position then break end
            count = count + 1
            offset = position + #needle
        end
    end
    return count
end

assert(execute("r.debug.grid"):find("r.debug.grid = 0", 1, true))
assert(Console.GetStartup("r.rhi") == "opengl")

local function on_init()
    scene = Importer.LoadScene("Projects/feature/feature.bin")
    Scene.SetActive(scene)
    assert(scene, "console settings startup requires a scene")
    Pipeline.SetActive(DeferredPipeline.Create("console_settings_pipeline"))
    pipeline = Pipeline.GetActive()
    assert(FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath("Resource/Pipeline/DeferredLightingPBR.json")))
    local settings = scene:GetRenderSettings()
    settings:SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
    settings:SetHDR(true)
    Pipeline.ApplyRenderSettings(pipeline, settings)
    local camera_node = SceneNode.Create("ConsoleSettingsCamera")
    camera_node:AddComponent(Transform.Create())
    local camera = Camera.Create()
    camera:PerspectiveFov(0.7854, 1.778, 1.0, 50000.0)
    camera_node:AddComponent(camera)
    camera_node:SetLocalPosition(Vector4(0.0, 100.0, 500.0, 1.0))
    camera_node:Recompose(false)
    scene:GetRootNode():AddChild(camera_node)
    pipeline:SetCurrentCamera(camera_node)
end

local function on_update()
    frame = frame + 1
    if frame == 1 then
        local thread = execute("r.renderthread")
        assert(thread:find("r.renderthread = " .. expected_thread, 1, true), thread)
        assert(thread:find("set by " .. expected_source, 1, true), thread)
        local rhi = execute("r.rhi")
        assert(rhi:find("r.rhi = opengl", 1, true), rhi)
        assert(rhi:find("set by " .. expected_source, 1, true), rhi)
        assert(scene:GetRenderSettings():GetCsmSplitCount() == 2)
        assert(Streaming.GetConfig().pool_mib == expected_pool)
        execute_error("r.renderthread 0")
        execute_error("r.rhi vulkan")
        assert(output_count("RHI backend 'opengl' selected by") >= 1)
        Console.Submit("r.renderthread 0")
        execute("stat rendering")
        execute("stat streaming")
        execute("stat pak")
    elseif frame == 2 then
        assert(output_count("r.renderthread is startup-read-only") == 1)
    end
    pipeline:Execute(scene:GetSceneManager())
    if frame >= 3 then Window.Close() end
end

local options = { max_fps = 0 }
if os.getenv("LUA_STARTUP_OPTIONS") == "1" then
    options.render_thread = true
    options.rhi = "opengl"
end
if os.getenv("LUA_STREAMING_POOL") then
    options.streaming_pool_mib = tonumber(os.getenv("LUA_STREAMING_POOL"))
end
Engine.run({ on_init = on_init, on_update = on_update }, options)
print("OK: console settings startup source " .. expected_source)
