local scene_path = arg and arg[1] or "Projects/ocean/ocean_island.bin"
local octree
local frame = 0
local initial_requests = 0
local instanced_nodes = 0

local function fail(message)
    io.stderr:write("streaming_island FAIL: " .. message .. "\n")
    os.exit(1)
end

local function on_init()
    local scene_dir = scene_path:match("^(.*[/\\])") or ""
    octree = OcTree.Create()
    Scene.SetActive(Scene.Create("streaming_island", scene_dir, octree))
    if not Scene.LoadActive(scene_path) then fail("scene load") end
    local scene = Scene.GetActive()
    local assets = 0
    scene:ForEachTexture(function(texture)
        if texture:IsStreamed() then assets = assets + 1 end
    end)
    scene:ForEachMesh(function(mesh)
        if mesh:IsStreamed() then assets = assets + 1 end
    end)
    Scene.ForEachNode(scene, function(node)
        if node:GetInstancedMeshRender() then instanced_nodes = instanced_nodes + 1 end
    end)
    if instanced_nodes == 0 then fail("no instanced nodes") end
    Streaming.Flush(false)
    initial_requests = Streaming.GetCounters().requests
    if initial_requests ~= assets then
        fail("initial requests " .. tostring(initial_requests) .. " != canonical assets " .. tostring(assets))
    end

    Pipeline.SetActive(DeferredPipeline.Create("pipeline"))
    local pipeline = Pipeline.GetActive()
    local settings = scene:GetRenderSettings()
    local pipeline_path = settings and settings:GetPipelinePath() or "Resource/Pipeline/DeferredLightingPBR.json"
    FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath(pipeline_path))
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    if settings then Pipeline.ApplyRenderSettings(pipeline, settings) end

    local camera_node = SceneNode.Create("StreamingIslandCamera")
    camera_node:AddComponent(Transform.Create())
    local camera = Camera.Create()
    camera:PerspectiveFov(0.7854, 1.778, 1.0, 500000.0)
    local min, max = scene:ComputeWorldAABB()
    local center = min and (min + max) * 0.5 or Vector4(0.0, 0.0, 0.0, 1.0)
    center.w = 1.0
    camera_node:SetLocalPosition(center + Vector4(2000.0, 1200.0, 3000.0, 0.0))
    local direction = (center - camera_node:GetLocalPosition()):Normalized()
    camera_node:SetLocalRoattion(MathUtil.EulerRadToQuat(
        math.atan(-direction.x, -direction.z), math.asin(direction.y), 0.0))
    camera_node:Recompose(false)
    camera_node:AddComponent(camera)
    scene:GetRootNode():AddChild(camera_node)
    pipeline:SetCurrentCamera(camera_node)
end

local function on_update()
    frame = frame + 1
    Pipeline.GetActive():Execute(octree)
    if frame == 5 then
        Streaming.Flush(false)
        local counters = Streaming.GetCounters()
        if counters.requests < initial_requests or counters.failures ~= 0 or counters.upload_failures ~= 0 then
            fail("instanced streaming counters")
        end
        print(string.format("streaming_island PASS instanced_nodes=%d initial_requests=%d requests=%d completions=%d",
            instanced_nodes, initial_requests, counters.requests, counters.completions))
    elseif frame >= 6 then
        Window.Close()
    end
end

Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0 })
