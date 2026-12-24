local scene
local pipeline
local oceans = {}

local function fail(message)
    io.stderr:write("csm_cascade_check FAIL: " .. message .. "\n")
    os.exit(1)
end

local function on_init()
    local octree = OcTree.Create()
    Scene.SetActive(Scene.Create("csm_cascade_check", "Projects/city/", octree))
    if not Scene.LoadActive("Projects/city/city.bin") then fail("city load") end
    scene = Scene.GetActive()
    Scene.ForEachNode(scene, function(node)
        local ocean = node:GetOceanComponent()
        if ocean then table.insert(oceans, ocean) end
        local sky = node:GetSkyAtmosphere()
        if sky then sky:SetAutoAdvance(false) end
        local animator = node:GetAnimator()
        if animator then
            for i = 0, animator:GetStateCount() - 1 do
                local state = animator:GetStateAt(i)
                if state then state:SetSpeed(0.0); state:SetTime(0.8) end
            end
        end
    end)

    local px, py, pz, yaw, pitch = os.getenv("FURY_CAM"):match(
        "^%s*([-%d.]+)%s*,%s*([-%d.]+)%s*,%s*([-%d.]+)%s*,%s*([-%d.]+)%s*,%s*([-%d.]+)%s*$")
    if not px then fail("FURY_CAM must be px,py,pz,yaw,pitch") end
    local camera_node = scene:GetRootNode():FindChildRecursively("MainCamera")
    camera_node:SetLocalPosition(Vector4(tonumber(px), tonumber(py), tonumber(pz), 1.0))
    camera_node:SetLocalRoattion(MathUtil.EulerRadToQuat(
        math.rad(tonumber(yaw)), math.rad(tonumber(pitch)), 0.0))
    local camera = camera_node:GetCamera()
    camera:PerspectiveFov(0.7854, 1.778, 1.0, 500000.0)
    camera:SetShadowFar(2000.0)
    camera_node:Recompose(false)

    Pipeline.SetActive(DeferredPipeline.Create("pipeline"))
    pipeline = Pipeline.GetActive()
    local settings = scene:GetRenderSettings()
    FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath(settings:GetPipelinePath()))
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    Pipeline.ApplyRenderSettings(pipeline, settings)
    if Console.Execute("r.debug.csmColors 1") ~= "success" then fail("enable CSM colors") end
    pipeline:SetCurrentCamera(camera_node)
end

local function on_update()
    Engine.SetTime(8.0)
    for _, ocean in ipairs(oceans) do ocean:SetWaveTime(8.0) end
    pipeline:Execute(scene:GetSceneManager())
end

Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0 })
