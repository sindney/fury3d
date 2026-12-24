local function fail(message)
    io.stderr:write("probe_overlap_render FAIL: " .. message .. "\n")
    os.exit(1)
end

local directory = arg and arg[1]
local mode = arg and arg[2] or "priority"
local low_path = arg and arg[3] or "ProbeVolumes/low.apv"
local high_path = arg and arg[4] or "ProbeVolumes/high.apv"
if not directory then fail("expected artifact directory") end
if mode ~= "low" and mode ~= "high" and mode ~= "priority" and mode ~= "tie" then
    fail("mode must be low, high, priority, or tie")
end
os.execute("mkdir -p '" .. directory .. "'")
local scene = Importer.LoadScene("Projects/city/city.bin")
if not scene then fail("cannot load city scene") end
Scene.SetActive(scene)
local oceans = {}
local anim_states = {}
Scene.ForEachNode(scene, function(node)
    local ocean = node:GetOceanComponent()
    if ocean then table.insert(oceans, ocean) end
    local animator = node:GetAnimator()
    if animator then
        for i = 0, animator:GetStateCount() - 1 do
            local state = animator:GetStateAt(i)
            if state then
                state:SetSpeed(0.0)
                table.insert(anim_states, state)
            end
        end
    end
end)
local target
local function walk(node)
    if target then return end
    local render = node:GetMeshRender()
    if render and render:GetMesh() and render:GetRenderable() then target = node end
    for i = 0, node:GetChildCount() - 1 do walk(node:GetChildAt(i)) end
end
walk(scene:GetRootNode())
if not target then fail("no renderable target") end
local bounds = target:GetWorldAABB()
local center = (bounds:GetMin() + bounds:GetMax()) * 0.5
local size = bounds:GetSize()
local spacing = math.max(size.x, size.y, size.z, 1.0)
local emitter_mesh = MeshUtil.CreateCube()
emitter_mesh:SetName("ProbeOverlapEmitterMesh")
scene:AddMesh(emitter_mesh)
local emitter_material = Material.Create("ProbeOverlapEmitterMaterial")
emitter_material:SetUniform("diffuse_color", { 0.0, 0.0, 0.0 })
emitter_material:SetUniform("ambient_color", { 1.0, 0.1, 0.05 })
emitter_material:SetUniform("ambient_factor", 1.0)
emitter_material:SetUniform("emissive_color", { 1.0, 0.1, 0.05 })
emitter_material:SetUniform("emissive_factor", 10.0)
scene:AddMaterial(emitter_material)
local emitter_node = SceneNode.Create("ProbeOverlapEmitter")
emitter_node:AddComponent(MeshRender.Create(emitter_material, emitter_mesh))
emitter_node:SetLocalPosition(center - Vector4(0.0, spacing, 0.0))
emitter_node:SetLocalScale(Vector4(spacing * 4.0, 0.01, spacing * 4.0))
scene:GetRootNode():AddChild(emitter_node)

local function add_volume(name, path, priority)
    local node = SceneNode.Create(name)
    local volume = AdaptiveProbeVolume.Create()
    volume:SetBounds(bounds:GetMin() - Vector4(spacing * 2.0, spacing * 2.0, spacing * 2.0),
        bounds:GetMax() + Vector4(spacing * 2.0, spacing * 2.0, spacing * 2.0))
    volume:SetMinSpacing(spacing)
    volume:SetMaxSpacing(spacing)
    volume:SetSamples(32)
    volume:SetBounces(1)
    volume:SetDilationIterations(0)
    volume:SetOverlapPriority(priority)
    volume:SetAssetPath(path)
    node:AddComponent(volume)
    scene:GetRootNode():AddChild(node)
    return volume
end
local low = add_volume("Low", low_path, 0)
local high = add_volume("High", high_path, 10)
local baked, low_stats = ProbeBaker.Bake(low, 32, 1, 4, low_path)
if not baked then fail("low bake: " .. tostring(low_stats)) end
emitter_material:SetUniform("ambient_color", { 0.05, 1.0, 0.1 })
emitter_material:SetUniform("emissive_color", { 0.05, 1.0, 0.1 })
local high_baked, high_stats = ProbeBaker.Bake(high, 32, 1, 4, high_path)
if not high_baked then fail("high bake: " .. tostring(high_stats)) end
if low_stats.hash == high_stats.hash then fail("volume fixtures did not produce distinct lighting") end
low:SetEnabled(mode == "low" or mode == "priority" or mode == "tie")
high:SetEnabled(mode == "high" or mode == "priority" or mode == "tie")
if mode == "tie" then high:SetOverlapPriority(0) end

local sun_node = SceneNode.Create("ProbeOverlapSun")
local sun = Light.Create()
sun:SetType(0)
sun_node:AddComponent(sun)
scene:GetRootNode():AddChild(sun_node)
local sky_node = SceneNode.Create("ProbeOverlapSky")
local sky = SkyAtmosphere.Create()
sky:SetAutoAdvance(false)
sky:SetSunLightName("ProbeOverlapSun")
sky:SetSunFromTod(true)
sky:SetTimeHours(12.0)
sky:SetCloudsEnabled(false)
sky_node:AddComponent(sky)
scene:GetRootNode():AddChild(sky_node)

local pipeline
local function on_init()
    Pipeline.SetActive(DeferredPipeline.Create("pipeline"))
    pipeline = Pipeline.GetActive()
    FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath("Resource/Pipeline/DeferredLightingPBR.json"))
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    local settings = scene:GetRenderSettings()
    settings:SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
    Console.Execute("r.hdr 1")
    Pipeline.ApplyRenderSettings(pipeline, settings)
    local camera_node = SceneNode.Create("ProbeOverlapCamera")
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
    scene:GetRootNode():AddChild(camera_node)
    pipeline:SetCurrentCamera(camera_node)
end

local frame = 0
local function on_update()
    frame = frame + 1
    Engine.SetTime(8.0)
    for _, ocean in ipairs(oceans) do ocean:SetWaveTime(8.0) end
    for _, state in ipairs(anim_states) do state:SetTime(1.0) end
    pipeline:Execute(scene:GetSceneManager())
    if frame >= 40 then Window.Close() end
end
Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0 })
print("probe_overlap_render: " .. mode .. " low=" .. low_stats.hash .. " high=" .. high_stats.hash)
