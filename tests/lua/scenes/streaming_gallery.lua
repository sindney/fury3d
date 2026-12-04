local scene_path = arg and arg[1] or "Projects/feature/streaming_gallery.bin"
local octree
local camera_node
local frame = 0
local streamed_meshes = {}
local streamed_textures = {}
local promotions_before = 0
local evictions_before = 0
local enabled = true
local base_pool_mib = 0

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
    camera:PerspectiveFov(0.7854, 1.778, 1.0, 500000.0)
    camera_node:AddComponent(camera)
    scene:GetRootNode():AddChild(camera_node)
    pipeline:SetCurrentCamera(camera_node)
    aim(camera_node, Vector4(-7.0, 5.0, 20.0, 1.0), Vector4(-7.0, 1.0, -6.0, 0.0))

    if enabled then
        Streaming.ResizePools(false, 192, 192, 192)
        Streaming.Flush(false)
        base_pool_mib = math.ceil(Streaming.GetPoolStats("mesh").base_bytes / 1048576)
        Streaming.ResizePools(false, base_pool_mib + 16, base_pool_mib + 16, base_pool_mib + 16)
        report("bases")
        promotions_before = Streaming.GetCounters().promotions
        evictions_before = Streaming.GetCounters().evictions
    end
end

local function on_update()
    frame = frame + 1
    Engine.SetTime(frame * 5.0)
    if frame == 10 then
        aim(camera_node, Vector4(4000.0, 350.0, 2200.0, 1.0), Vector4(4000.0, 400.0, 0.0, 0.0))
    elseif frame == 15 and enabled then
        Streaming.Flush(false)
        report("sponza")
        evictions_before = Streaming.GetCounters().evictions
    elseif frame == 20 then
        aim(camera_node, Vector4(-7.0, 5.0, 20.0, 1.0), Vector4(-7.0, 1.0, -6.0, 0.0))
    elseif frame == 25 and enabled then
        Streaming.ResizePools(false, math.max(1, base_pool_mib - 1), base_pool_mib, base_pool_mib)
        Streaming.Flush(false)
        report("return")
        if Streaming.GetCounters().evictions == evictions_before then fail("no gallery eviction") end
        if Streaming.GetCounters().promotions <= promotions_before then fail("no gallery reload") end
        promotions_before = Streaming.GetCounters().promotions
    elseif frame == 30 and enabled then
        Streaming.ResizePools(false, 1024, 256, 256)
        Streaming.Flush(true)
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
