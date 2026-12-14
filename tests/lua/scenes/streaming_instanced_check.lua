local SCENE = "streaming_instanced_check_scene.json"

local function fail(message)
    io.stderr:write("streaming_instanced_check FAIL: " .. message .. "\n")
    os.exit(1)
end

local function on_init()
    local scene = Scene.Create("streaming_instanced_author", "", OcTree.Create())
    Scene.SetActive(scene)
    local source = MeshUtil.CreateIcoSphere(2)
    source:SetName("streamed_instances")
    local indices = source:GetIndices()
    local first, second = {}, {}
    for i = 1, #indices do
        if i <= #indices / 2 then first[#first + 1] = indices[i]
        else second[#second + 1] = indices[i] end
    end
    local sub0, sub1 = SubMesh.Create(), SubMesh.Create()
    sub0:SetIndices(first)
    sub1:SetIndices(second)
    source:AddSubMesh(sub0)
    source:AddSubMesh(sub1)
    local simplified = MeshSimplifier.SimplifyMesh(source, {
        lod_count = 2, reduction_ratio = 0.5, target_error = 0.1, method = 0,
    })
    if not simplified.lod_meshes or #simplified.lod_meshes ~= 2 then fail("LOD generation") end
    source:SetLodMeshes(simplified.lod_meshes, simplified.thresholds)
    scene:AddMesh(source)
    local mat0, mat1 = Material.Create("instance_material_0"), Material.Create("instance_material_1")
    scene:AddMaterial(mat0)
    scene:AddMaterial(mat1)
    local node = SceneNode.Create("StreamingInstances")
    node:AddComponent(Transform.Create())
    local instances = InstancedMeshRender.Create(source, mat0)
    instances:SetMaterial(mat1, 1)
    instances:AddInstance(Vector4(0.0, 0.0, -1.0, 1.0), 0.0, 1.0)
    instances:AddInstance(Vector4(0.0, 0.0, -1000.0, 1.0), 0.0, 1.0)
    node:AddComponent(instances)
    scene:GetRootNode():AddChild(node)
    local cluster = ClusterLodTest.Prepare(source, os.getenv("FURY_DDC") or "DDC")
    if not cluster.ok then fail("cluster preparation") end
    if not FileUtil.SaveByExtension(scene, SCENE) then fail("scene save") end

    source = nil
    simplified = nil
    instances = nil
    scene:Clear()
    scene = nil
    collectgarbage("collect")
    local octree = OcTree.Create()
    scene = Scene.Create("streaming_instanced_runtime", "", octree)
    Scene.SetActive(scene)
    if not Scene.LoadActive(SCENE) then fail("scene reload") end
    scene = Scene.GetActive()
    node = scene:GetRootNode():FindChildRecursively("StreamingInstances")
    instances = node and node:GetInstancedMeshRender()
    local mesh = instances and instances:GetMesh()
    if not mesh or not mesh:IsStreamed() or instances:GetMaterialCount() ~= 2 then fail("instanced shell") end
    for lod = 0, 2 do
        if mesh:GetLodMesh(lod):GetSubmeshCount() ~= 2 then fail("multi-submesh metadata " .. tostring(lod)) end
    end

    Pipeline.SetActive(DeferredPipeline.Create("pipeline"))
    FileUtil.LoadPipelineFromFile(Pipeline.GetActive(), FileUtil.GetAbsPath("Resource/Pipeline/DeferredLightingPBR.json"))
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    local camera_node = SceneNode.Create("StreamingInstanceCamera")
    camera_node:AddComponent(Transform.Create())
    local camera = Camera.Create()
    camera:PerspectiveFov(0.7854, 1.778, 0.01, 10000.0)
    camera_node:SetLocalPosition(Vector4(0.0, 0.0, 0.0, 1.0))
    camera_node:Recompose(false)
    camera_node:AddComponent(camera)
    scene:GetRootNode():AddChild(camera_node)
    Pipeline.GetActive():SetCurrentCamera(camera_node)

    instances:BuildVisibleBatches(camera_node)
    if instances:GetBatchCount() ~= 0 then fail("base-pending instanced draw") end
    Streaming.Flush(false)
    instances:BuildVisibleBatches(camera_node)
    if instances:GetBatchCount() ~= 1 then fail("base batch count") end
    local tier, _, count = instances:GetBatchInfo(0)
    if tier ~= 2 or count ~= 2 then fail("base instanced fallback") end

    Pipeline.GetActive():Execute(octree)
    local residency = Streaming.GetMeshResidency(mesh)
    if residency.desired_level ~= 0 then fail("aggregate desired tier: " .. tostring(residency.desired_level)) end
    Streaming.Flush(false)
    if Streaming.GetCounters().promotions ~= 1 then fail("instanced promotion") end
    instances:BuildVisibleBatches(camera_node)
    if instances:GetBatchCount() ~= 2 then fail("resident fallback batch count") end
    local near_tier, _, near_count = instances:GetBatchInfo(0)
    local far_tier, _, far_count = instances:GetBatchInfo(1)
    if near_tier ~= 0 or near_count ~= 1 or far_tier ~= 2 or far_count ~= 1 then
        fail("near/far resident tiers: " .. tostring(near_tier) .. "/" .. tostring(far_tier))
    end

    Engine.SetTime(1000.0)
    Streaming.ResizePools(false, 0, 0, 0)
    Streaming.Flush(false)
    if Streaming.GetCounters().evictions ~= 1 then fail("instanced eviction") end
    instances:BuildVisibleBatches(camera_node)
    if instances:GetBatchCount() ~= 1 then fail("evicted batch count") end
    tier, _, count = instances:GetBatchInfo(0)
    if tier ~= 2 or count ~= 2 then fail("evicted instanced fallback") end

    Streaming.ResizePools(false, 512, 256, 256)
    Streaming.Flush(true)
    if Streaming.GetCounters().promotions ~= 2 then fail("instanced reload") end
    instances:BuildVisibleBatches(camera_node)
    if instances:GetBatchCount() ~= 2 then fail("reloaded batch count") end
    near_tier, _, near_count = instances:GetBatchInfo(0)
    far_tier, _, far_count = instances:GetBatchInfo(1)
    if near_tier ~= 0 or near_count ~= 1 or far_tier ~= 2 or far_count ~= 1 then fail("reloaded resident tiers") end
    if Streaming.GetCounters().failures ~= 0 or Streaming.GetCounters().upload_failures ~= 0 then
        fail("instanced read/upload failure")
    end

    local console_status, console_text = Console.Execute("r.streaming 0")
    if console_status ~= "success" then fail("streaming disable: " .. tostring(console_text)) end
    if Streaming.GetConfig().enabled or mesh:IsStreamed() or not mesh:IsStreamPinned() then fail("live streaming disable") end
    console_status, console_text = Console.Execute("r.streaming 1")
    if console_status ~= "success" then fail("streaming re-enable: " .. tostring(console_text)) end
    if not Streaming.GetConfig().enabled or not mesh:IsStreamed() then fail("live streaming re-enable") end
    Streaming.Flush(true)
    if Streaming.GetCounters().failures ~= 0 or Streaming.GetCounters().upload_failures ~= 0 then
        fail("re-enabled instanced read/upload failure")
    end

    local old_generation = Streaming.GetMeshResidency(mesh).generation
    local stale_before = Streaming.GetCounters().stale_results
    local cancellations_before = Streaming.GetCounters().cancellations
    instances = nil
    mesh = nil
    node = nil
    scene:Clear()
    scene = nil
    collectgarbage("collect")
    scene = Scene.Create("streaming_instanced_pending", "", OcTree.Create())
    Scene.SetActive(scene)
    if not Scene.LoadActive(SCENE) then fail("pending scene reload") end
    Streaming.Pump()
    mesh = scene:GetMesh("streamed_instances")
    local pending_generation = Streaming.GetMeshResidency(mesh).generation
    if pending_generation <= old_generation then fail("mesh generation did not advance") end
    mesh = nil
    scene:Clear()
    scene = nil
    collectgarbage("collect")
    scene = Scene.Create("streaming_instanced_reused", "", OcTree.Create())
    Scene.SetActive(scene)
    if not Scene.LoadActive(SCENE) then fail("reused scene reload") end
    Streaming.Flush(false)
    mesh = scene:GetMesh("streamed_instances")
    local final_residency = Streaming.GetMeshResidency(mesh)
    if not final_residency.base_ready or final_residency.generation <= pending_generation then
        fail("reused mesh generation")
    end
    local counters = Streaming.GetCounters()
    if counters.stale_results == stale_before and counters.cancellations == cancellations_before then
        fail("pending mesh work was not invalidated")
    end

    print(string.format("streaming_instanced_check PASS requests=%d promotions=%d evictions=%d near=%d far=%d stale=%d cancellations=%d",
        counters.requests, counters.promotions, counters.evictions, near_tier, far_tier,
        counters.stale_results, counters.cancellations))
    os.remove(SCENE)
    Window.Close()
end

Engine.run({ on_init = on_init }, { max_fps = 0 })
