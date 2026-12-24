local default_scene = "../tests/lua/_fixtures/streaming_gallery/streaming_gallery.bin"
local scene_path = (arg and arg[1]) or default_scene
if not scene_path:match("%.pak$") then scene_path = default_scene end
local octree
local camera_node
local frame = 0
local streamed_meshes = {}
local near_meshes = {}
local far_meshes = {}
local streamed_textures = {}
local promotions_before = 0
local evictions_before = 0
local enabled = true

local NEAR_EYE = Vector4(-5.0, 11.0, 34.0, 1.0)
local NEAR_TARGET = Vector4(-5.0, 7.0, 0.0, 0.0)
local FAR_EYE = Vector4(3990.0, 200.0, 600.0, 1.0)
local FAR_TARGET = Vector4(3990.0, 140.0, 0.0, 0.0)

local function fail(message)
    io.stderr:write("streaming_gallery FAIL: " .. message .. "\n")
    os.exit(1)
end

local function aim(node, eye, target)
    node:SetLocalPosition(eye)
    local direction = (target - eye):Normalized()
    local yaw = math.atan(-direction.x, -direction.z)
    local pitch = math.asin(math.max(-1.0, math.min(1.0, direction.y)))
    node:SetLocalRoattion(MathUtil.EulerRadToQuat(yaw, pitch, 0.0))
    node:Recompose(false)
end

local function check_full_residency(label)
    for _, mesh in ipairs(streamed_meshes) do
        local r = Streaming.GetMeshResidency(mesh)
        if not r or not r.base_ready or r.resident_finest ~= 0 then
            fail(label .. ": " .. mesh:GetName() .. " not at LOD0 residency="
                .. tostring(r and r.resident_finest))
        end
    end
end

local function report(checkpoint)
    local counters = Streaming.GetCounters()
    local pool = Streaming.GetPoolStats("mesh")
    io.stderr:write(string.format("GALLERY_CHECKPOINT %s frame=%d requests=%d promotions=%d evictions=%d failures=%d resident=%d base=%d over=%s\n",
        checkpoint, frame, counters.requests, counters.promotions, counters.evictions,
        counters.failures, pool.resident_bytes, pool.base_bytes, tostring(pool.over_budget)))
    for _, texture in ipairs(streamed_textures) do
        local r = Streaming.GetTextureResidency(texture)
        if r and r.failures > 0 then
            io.stderr:write(string.format("GALLERY_TEXTURE_FAILURE %s %s failures=%d error=%s\n",
                checkpoint, texture:GetFilePath(), r.failures, r.last_error))
        end
    end
    for _, mesh in ipairs(streamed_meshes) do
        local r = Streaming.GetMeshResidency(mesh)
        io.stderr:write(string.format("GALLERY_ASSET %s %s desired=%d resident=%d pending=%s failures=%d\n",
            checkpoint, mesh:GetName(), r.desired_level, r.resident_finest,
            tostring(r.pending), r.failures))
    end
end

local function on_init()
    if scene_path:match("%.pak$") then
        local mounted, error = AssetBackend.MountPak(scene_path)
        if not mounted then fail("pak mount: " .. tostring(error)) end
        scene_path = AssetBackend.MountedBootEntry()
        if scene_path == "" then fail("pak boot entry") end
    end
    local scene_dir = scene_path:match("^(.*[/\\])") or ""
    octree = OcTree.Create()
    Scene.SetActive(Scene.Create("streaming_gallery", scene_dir, octree))
    if not Scene.LoadActive(scene_path) then fail("scene load") end
    local scene = Scene.GetActive()
    scene:ForEachMesh(function(mesh)
        if mesh:IsStreamed() then streamed_meshes[#streamed_meshes + 1] = mesh end
    end)
    scene:ForEachTexture(function(texture)
        if texture:IsStreamed() then streamed_textures[#streamed_textures + 1] = texture end
    end)
    enabled = Streaming.GetConfig().enabled
    if enabled and #streamed_meshes ~= 4 then fail("expected four streamed meshes, got " .. tostring(#streamed_meshes)) end
    local near_group = scene:GetRootNode():FindChildRecursively("NearDepotGroup")
    if near_group then
        for i = 0, near_group:GetChildCount() - 1 do
            local render = near_group:GetChildAt(i):GetMeshRender()
            if render and render:GetMesh():IsStreamed() then
                near_meshes[#near_meshes + 1] = render:GetMesh()
            end
        end
    end
    if enabled and #near_meshes ~= 2 then fail("expected two near-group streamed meshes, got " .. tostring(#near_meshes)) end
    local far_group = scene:GetRootNode():FindChildRecursively("FarCityGroup")
    if far_group then
        for i = 0, far_group:GetChildCount() - 1 do
            local render = far_group:GetChildAt(i):GetMeshRender()
            if render and render:GetMesh():IsStreamed() then
                far_meshes[#far_meshes + 1] = render:GetMesh()
            end
        end
    end
    if enabled and #far_meshes ~= 2 then fail("expected two far-group streamed meshes, got " .. tostring(#far_meshes)) end

    Pipeline.SetActive(DeferredPipeline.Create("pipeline"))
    local pipeline = Pipeline.GetActive()
    local settings = scene:GetRenderSettings()
    local pipeline_path = settings and settings:GetPipelinePath() or "Resource/Pipeline/DeferredLightingPBR.json"
    FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath(pipeline_path))
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    if settings then Pipeline.ApplyRenderSettings(pipeline, settings) end

    camera_node = SceneNode.Create("StreamingGalleryCamera")
    camera_node:AddComponent(Transform.Create())
    local camera = Camera.Create()
    camera:PerspectiveFov(0.7854, 1.778, 0.5, 50000.0)
    camera_node:AddComponent(camera)
    scene:GetRootNode():AddChild(camera_node)
    pipeline:SetCurrentCamera(camera_node)
    aim(camera_node, NEAR_EYE, NEAR_TARGET)

    if enabled then
        Streaming.ResizePools(false, 128, 128, 128)
        Streaming.Flush(true)
        check_full_residency("initial")
        report("initial")
    end
end

local function on_update()
    frame = frame + 1
    Engine.SetTime(frame * 5.0)
    if frame == 10 then
        aim(camera_node, FAR_EYE, FAR_TARGET)
    elseif frame == 15 and enabled then
        Streaming.Flush(false)
        report("far")
        local coarse = 0
        for _, mesh in ipairs(far_meshes) do
            local r = Streaming.GetMeshResidency(mesh)
            if r and r.desired_level > 0 then coarse = coarse + 1 end
        end
        if coarse == 0 then fail("far-group camera did not request a lower LOD") end
    elseif frame == 20 then
        aim(camera_node, NEAR_EYE, NEAR_TARGET)
    elseif frame == 22 and enabled then
        Streaming.Flush(false)
        evictions_before = Streaming.GetCounters().evictions
        promotions_before = Streaming.GetCounters().promotions
    elseif frame == 24 and enabled then
        Streaming.ResizePools(false, 0, 0, 0)
        Streaming.Flush(false)
        report("evicted")
        if Streaming.GetCounters().evictions <= evictions_before then fail("no gallery eviction") end
        for _, mesh in ipairs(streamed_meshes) do
            local r = Streaming.GetMeshResidency(mesh)
            if not r or not r.base_ready or r.resident_finest ~= 2 then
                fail("mesh did not fall back to coarse base LOD: " .. mesh:GetName()
                    .. " resident=" .. tostring(r and r.resident_finest))
            end
        end
    elseif frame == 26 and enabled then
        Streaming.ResizePools(false, 128, 128, 128)
        Streaming.Flush(false)
        report("reloaded")
        if Streaming.GetCounters().promotions <= promotions_before then fail("no gallery reload") end
        for _, mesh in ipairs(near_meshes) do
            local r = Streaming.GetMeshResidency(mesh)
            if not r or r.resident_finest ~= 0 then
                fail("near mesh did not reload to LOD0 under demand: " .. mesh:GetName()
                    .. " resident=" .. tostring(r and r.resident_finest))
            end
        end
    elseif frame == 30 and enabled then
        Streaming.ResizePools(false, 1024, 256, 256)
        Streaming.Flush(true)
        check_full_residency("converged")
        report("converged")
        if Streaming.GetCounters().failures ~= 0 or Streaming.GetCounters().upload_failures ~= 0 then
            fail("gallery read/upload failures")
        end
    elseif frame == 40 then
        report("capture")
    end
    Pipeline.GetActive():Execute(octree)
    if frame >= 45 then Window.Close() end
end

Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0 })
