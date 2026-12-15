local scene
local pipeline
local frame = 0

local function execute(line)
    local status, text = Console.Execute(line)
    assert(status == "success", line .. ": " .. tostring(text))
    return text
end

local function on_init()
    scene = Importer.LoadScene("Projects/feature/feature.bin")
    Scene.SetActive(scene)
    assert(scene)
    Pipeline.SetActive(DeferredPipeline.Create("settings_persist_pipeline"))
    pipeline = Pipeline.GetActive()
    assert(FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath("Resource/Pipeline/DeferredLightingPBR.json")))
    local camera_node = SceneNode.Create("SettingsPersistCamera")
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
        if os.getenv("VERIFY_PERSISTED") == "1" then
            assert(scene:GetRenderSettings():GetCsmSplitCount() == 3)
            assert(Streaming.GetConfig().pool_mib == 384)
            assert(execute("r.renderthread"):find("r.renderthread = 0", 1, true))
            assert(execute("r.rhi"):find("r.rhi = opengl", 1, true))
        else
            execute("r.csm.split 3")
            execute("r.streaming.poolMiB 384")
            execute("console.save")
            local file = assert(io.open(os.getenv("FURY_CONSOLE_CONFIG"), "rb"))
            local text = file:read("*a")
            file:close()
            assert(text:find('"r.csm.split": "3"', 1, true), text)
            assert(text:find('"r.streaming.poolmib": "384"', 1, true), text)
        end
    end
    pipeline:Execute(scene:GetSceneManager())
    if frame >= 3 then Window.Close() end
end

Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0 })
print("OK: console settings persistence phase " .. tostring(os.getenv("VERIFY_PERSISTED") or "write"))
