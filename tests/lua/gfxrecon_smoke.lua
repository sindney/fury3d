local session = os.getenv("FURY_GPU_CAPTURE_SESSION")
assert(session and session ~= "", "gfxrecon_smoke requires an armed session")
local scene = Scene.GetActive()
if not scene then
    scene = Importer.LoadScene("Projects/feature/feature.bin")
    Scene.SetActive(scene)
end
assert(scene, "capture smoke scene unavailable")
local pipeline
local frame = 0
local stage = 0
local artifacts = {}
local last_artifact = nil
local stop_frame = nil

local function console(line)
    local status, text = Console.Execute(line)
    assert(status == "success", line .. ": " .. tostring(text))
    return text
end

local function save_result()
    local output = assert(io.open(session .. "/fury-result.json", "w"))
    output:write("{\n  \"captures\": [\n")
    for i, path in ipairs(artifacts) do
        output:write(string.format("    %q%s\n", path, i == #artifacts and "" or ","))
    end
    output:write("  ],\n  \"app_survived_stop\": true\n}\n")
    output:close()
end

local function on_init()
    Pipeline.SetActive(DeferredPipeline.Create("capture_pipeline"))
    pipeline = Pipeline.GetActive()
    assert(FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath("Resource/Pipeline/DeferredLightingPBR.json")))
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    local settings = scene:GetRenderSettings()
    settings:SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
    Console.Execute("r.hdr 1")
    Pipeline.ApplyRenderSettings(pipeline, settings)
    local camera_node = SceneNode.Create("CaptureCamera")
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
    if frame == 5 and stage == 0 then
        console("gpucapture first")
        stage = 1
    end
    if stage == 1 or stage == 2 then
        local status = console("gpucapture.status")
        if status:find("state: failed", 1, true) then
            io.stderr:write(status .. "\n")
            os.exit(1)
        end
        local artifact = status:match("artifact: ([^\n]+)")
        if artifact and artifact ~= last_artifact then
            last_artifact = artifact
            artifacts[#artifacts + 1] = artifact
            if stage == 1 then
                console("gpucapture second")
                stage = 2
            else
                console("gpucapture.stop")
                stop_frame = frame
                stage = 3
            end
        end
    end
    pipeline:Execute(scene:GetSceneManager())
    if stop_frame and frame == stop_frame + 10 then
        save_result()
        Window.Close()
    end
    if frame > 1200 then
        io.stderr:write("capture smoke timed out\n")
        os.exit(1)
    end
end

Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0 })
assert(#artifacts == 2, "expected two captures")
print("OK: two gfxrecon captures and app survived controller stop")
