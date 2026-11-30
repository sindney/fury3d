local SCENE = "streaming_mesh_check_scene.json"

local function fail(message)
    io.stderr:write("streaming_mesh_check FAIL: " .. message .. "\n")
    os.exit(1)
end

local function camera_node(scene)
    local node = SceneNode.Create("StreamingMeshCamera")
    node:AddComponent(Transform.Create())
    local camera = Camera.Create()
    camera:PerspectiveFov(0.7854, 1.778, 0.01, 1000.0)
    node:SetLocalPosition(Vector4(0.0, 0.0, 1.0, 1.0))
    node:Recompose(false)
    node:AddComponent(camera)
    scene:GetRootNode():AddChild(node)
    return node
end

local function on_init()
    local scene = Scene.Create("streaming_mesh_author", "", OcTree.Create())
    Scene.SetActive(scene)
    local source = MeshUtil.CreateIcoSphere(2)
    source:SetName("streamed_sphere")
    local simplified = MeshSimplifier.SimplifyMesh(source, {
        lod_count = 2, reduction_ratio = 0.5, target_error = 0.1, method = 0,
    })
    if not simplified.lod_meshes or #simplified.lod_meshes ~= 2 then fail("LOD generation") end
    source:SetLodMeshes(simplified.lod_meshes, simplified.thresholds)
    local submesh = SubMesh.Create()
    submesh:SetIndices(source:GetIndices())
    source:AddSubMesh(submesh)
    if not scene:AddMesh(source) then fail("mesh registration") end
    local material = Material.Create("streaming_mesh_material")
    scene:AddMaterial(material)
    local node = SceneNode.Create("StreamingMeshNode")
    node:AddComponent(Transform.Create())
    local render = MeshRender.Create(material, source)
    node:AddComponent(render)
    scene:GetRootNode():AddChild(node)

    local ddc = os.getenv("FURY_DDC") or "DDC"
    local cluster = ClusterLodTest.Prepare(source, ddc)
    if not cluster.ok then fail("cluster preparation: " .. tostring(cluster.error)) end
    if not FileUtil.SaveByExtension(scene, SCENE) then fail("stream scene save") end

    source = nil
    simplified = nil
    render = nil
    scene:Clear()
    scene = nil
    collectgarbage("collect")
    scene = Scene.Create("streaming_mesh_runtime", "", OcTree.Create())
    Scene.SetActive(scene)
    if not Scene.LoadActive(SCENE) then fail("stream scene reload") end
    scene = Scene.GetActive()
    local mesh = scene:GetMesh("streamed_sphere")
    if not mesh or not mesh:IsStreamed() or mesh:GetLodCount() ~= 3 then fail("metadata shell") end
    if mesh:GetSubmeshCount() ~= 1 or mesh:GetLodMesh(2):GetSubmeshCount() ~= 1 then
        fail("submesh metadata")
    end
    local cluster_state = ClusterLodTest.Inspect(mesh)
    if not cluster_state.has_descriptor or not cluster_state.has_payload then fail("cluster payload reload") end
    node = scene:GetRootNode():FindChildRecursively("StreamingMeshNode")
    render = node and node:GetMeshRender()
    if not render or not render:GetMaterial(0) or render:GetMaterial(0):GetName() ~= "streaming_mesh_material" then
        fail("material binding")
    end
    local camera = camera_node(scene)

    render:UpdateActiveLod(camera)
    if render:GetActiveMesh() ~= nil then fail("base-pending draw was not skipped") end
    camera:SetLocalPosition(Vector4(0.0, 0.0, 1000.0, 1.0))
    camera:Recompose(false)
    render:UpdateActiveLod(camera)
    Streaming.Flush(false)
    local residency = Streaming.GetMeshResidency(mesh)
    if not residency or not residency.base_ready or residency.resident_finest ~= 2 then
        fail("base LOD: " .. tostring(residency and residency.base_ready) .. " finest="
            .. tostring(residency and residency.resident_finest) .. " error=" .. tostring(residency and residency.last_error))
    end
    render:UpdateActiveLod(camera)
    if render:GetDesiredLod() ~= 2 or render:GetActiveLod() ~= 2 then
        fail("base LOD fallback: desired=" .. tostring(render:GetDesiredLod()) .. " active="
            .. tostring(render:GetActiveLod()) .. " coverage=" .. tostring(render:GetLastCoverage()))
    end
    if render:GetActiveMesh() ~= mesh:GetLodMesh(2) then fail("base LOD mesh") end
    camera:SetLocalPosition(Vector4(0.0, 0.0, 1.0, 1.0))
    camera:Recompose(false)
    render:UpdateActiveLod(camera)
    if render:GetDesiredLod() ~= 0 or render:GetActiveLod() ~= 2 then fail("pending LOD fallback") end

    Streaming.Flush(true)
    residency = Streaming.GetMeshResidency(mesh)
    if residency.resident_finest ~= 0 then fail("full LOD residency") end
    render:UpdateActiveLod(camera)
    if render:GetDesiredLod() ~= 0 or render:GetActiveLod() ~= 0 then fail("full LOD selection") end

    Engine.SetTime(1000.0)
    Streaming.ResizePools(false, 0, 0, 0)
    Streaming.Flush(false)
    if Streaming.GetCounters().evictions ~= 1 then fail("LOD eviction: " .. tostring(Streaming.GetCounters().evictions)) end
    if not Streaming.GetPoolStats("mesh").over_budget then fail("mesh over-budget state") end
    render:UpdateActiveLod(camera)
    if render:GetActiveLod() ~= 2 then fail("evicted LOD fallback") end

    Streaming.ResizePools(false, 512, 256, 256)
    Streaming.Flush(true)
    if Streaming.GetCounters().promotions ~= 2 then fail("LOD reload") end
    render:UpdateActiveLod(camera)
    if render:GetActiveLod() ~= 0 then fail("reloaded LOD selection") end
    if Streaming.GetCounters().failures ~= 0 or Streaming.GetCounters().upload_failures ~= 0 then
        fail("mesh read/upload failure")
    end

    local positions = mesh:GetPositions()
    if #positions == 0 or mesh:IsStreamed() or not mesh:IsStreamPinned() then fail("read materialization") end
    mesh:SetPositions(positions)
    if mesh:IsStreamed() or Streaming.GetMeshResidency(mesh) ~= nil then fail("dynamic edit pinning") end
    if #mesh:GetLodMesh(1):GetPositions() == 0 then fail("child LOD materialization") end

    local counters = Streaming.GetCounters()
    print(string.format("streaming_mesh_check PASS lods=%d requests=%d promotions=%d evictions=%d vertices=%d",
        mesh:GetLodCount(), counters.requests, counters.promotions, counters.evictions, #positions / 3))
    os.remove(SCENE)
    Window.Close()
end

Engine.run({ on_init = on_init }, { max_fps = 0 })
