local scene = Scene.GetActive()
if not scene then
    scene = Importer.LoadScene("Projects/feature/feature.bin")
    Scene.SetActive(scene)
end
assert(scene, "console live render requires a scene")
local pipeline
local frame = 0

local function console(line)
    local status, text = Console.Execute(line)
    assert(status == "success", line .. ": " .. tostring(text))
end

local function on_init()
    Pipeline.SetActive(DeferredPipeline.Create("console_pipeline"))
    pipeline = Pipeline.GetActive()
    assert(FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath("Resource/Pipeline/DeferredLightingPBR.json")))
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    local settings = scene:GetRenderSettings()
    settings:SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
    settings:SetHDR(true)
    Pipeline.ApplyRenderSettings(pipeline, settings)
    local camera_node = SceneNode.Create("ConsoleRenderCamera")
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
        console("r.csm 1")
        console("r.csm.split 3")
        console("r.csm.splitBlend 0.6")
        console("r.debug.meshBounds 1")
        console("r.effect FXAA 0")
        assert(scene:GetRenderSettings():GetCsmSplitCount() == 3)
    elseif frame == 3 then
        assert(pipeline:IsSwitchOn(0), "CSM switch did not apply")
    elseif frame == 5 then
        console("r.csm.split 1")
        console("r.debug.meshBounds 0")
        assert(scene:GetRenderSettings():GetCsmSplitCount() == 1)
    elseif frame == 6 then
        console("r.streaming 0")
        assert(not Streaming.GetConfig().enabled)
    elseif frame == 8 then
        console("r.streaming 1")
        assert(Streaming.GetConfig().enabled)
        console("r.streaming.flush")
    end
    pipeline:Execute(scene:GetSceneManager())
    if frame >= 12 then Window.Close() end
end

Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0 })
print("OK: live console rendering")
