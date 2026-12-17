local function fail(message)
    io.stderr:write("probe_lifetime_smoke FAIL: " .. message .. "\n")
    os.exit(1)
end

local directory = arg and arg[1]
local asset_path = arg and arg[2]
if not directory or not asset_path then fail("expected artifact directory and scene-relative asset path") end
os.execute("mkdir -p '" .. directory .. "'")
local scene
local volume
local pipeline
local hash
local function bake(samples)
    local ok, stats = ProbeBaker.Bake(volume, samples, 1, 4, asset_path)
    if not ok then fail("replacement bake: " .. tostring(stats)) end
    hash = stats.hash
end

local function on_init()
    scene = Importer.LoadScene("Projects/feature/feature.bin")
    if not scene then fail("feature scene load") end
    Scene.SetActive(scene)
    local root = scene:GetRootNode()
    local target = root:FindChildRecursively("Ground")
    if not target then fail("receiver target missing") end
    local bounds = target:GetWorldAABB()
    local center = (bounds:GetMin() + bounds:GetMax()) * 0.5
    local size = bounds:GetSize()
    local spacing = math.max(size.x, size.y, size.z, 1.0)

    local emitter_mesh = MeshUtil.CreateCube()
    emitter_mesh:SetName("ProbeLifetimeEmitterMesh")
    scene:AddMesh(emitter_mesh)
    local emitter_material = Material.Create("ProbeLifetimeEmitterMaterial")
    emitter_material:SetUniform("diffuse_color", { 0.0, 0.0, 0.0 })
    emitter_material:SetUniform("emissive_color", { 1.0, 0.25, 0.05 })
    emitter_material:SetUniform("emissive_factor", 4.0)
    scene:AddMaterial(emitter_material)
    local emitter = SceneNode.Create("ProbeLifetimeEmitter")
    emitter:AddComponent(MeshRender.Create(emitter_material, emitter_mesh))
    emitter:SetLocalPosition(center - Vector4(0.0, spacing, 0.0))
    emitter:SetLocalScale(Vector4(spacing * 4.0, 0.01, spacing * 4.0))
    root:AddChild(emitter)

    local node = SceneNode.Create("ProbeLifetimeGI")
    volume = AdaptiveProbeVolume.Create()
    volume:SetBounds(bounds:GetMin() - Vector4(spacing * 2.0, spacing * 2.0, spacing * 2.0),
        bounds:GetMax() + Vector4(spacing * 2.0, spacing * 2.0, spacing * 2.0))
    volume:SetMinSpacing(spacing)
    volume:SetMaxSpacing(spacing)
    volume:SetSamples(32)
    volume:SetBounces(1)
    volume:SetDilationIterations(0)
    volume:SetAssetPath(asset_path)
    node:AddComponent(volume)
    root:AddChild(node)
    bake(32)

    Pipeline.SetActive(DeferredPipeline.Create("pipeline"))
    pipeline = Pipeline.GetActive()
    FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath("Resource/Pipeline/DeferredLightingPBR.json"))
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    local settings = scene:GetRenderSettings()
    settings:SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
    Console.Execute("r.hdr 1")
    Pipeline.ApplyRenderSettings(pipeline, settings)
    local camera_node = SceneNode.Create("ProbeLifetimeCamera")
    camera_node:AddComponent(Transform.Create())
    local camera = Camera.Create()
    camera:PerspectiveFov(0.7854, 1.778, math.max(0.1, spacing * 0.01), spacing * 20.0 + 10000.0)
    camera_node:AddComponent(camera)
    local eye = center + Vector4(spacing * 1.5, spacing, spacing * 1.5)
    local direction = (center - eye):Normalized()
    local yaw = math.atan(-direction.x, -direction.z)
    local pitch = math.asin(math.max(-1.0, math.min(1.0, direction.y)))
    camera_node:SetLocalPosition(eye)
    camera_node:SetLocalRoattion(MathUtil.EulerRadToQuat(yaw, pitch, 0.0))
    camera_node:Recompose(false)
    root:AddChild(camera_node)
    pipeline:SetCurrentCamera(camera_node)
end

local frame = 0
local function on_update()
    frame = frame + 1
    if frame == 10 then volume:SetEnabled(false) end
    if frame == 15 then volume:SetEnabled(true) end
    if frame == 20 then Window.SetResolution(640, 480) end
    if frame == 25 then bake(16) end
    if frame == 30 then Window.SetResolution(1280, 720) end
    if frame == 35 then bake(32) end
    if frame == 40 then volume:SetEnabled(false) end
    if frame == 45 then volume:SetEnabled(true) end
    local asset = volume:GetAsset()
    if not asset or not asset:IsValid() or asset:GetContentHash() ~= hash then fail("asset generation invalid") end
    pipeline:Execute(scene:GetSceneManager())
    if frame >= 60 then Window.Close() end
end
Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0 })
print("probe_lifetime_smoke: OK hash=" .. hash)
