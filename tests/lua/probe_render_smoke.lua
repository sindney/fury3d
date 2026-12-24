local function fail(message)
    io.stderr:write("probe_render_smoke FAIL: " .. message .. "\n")
    os.exit(1)
end

local directory = arg and arg[1]
local mode = arg and arg[2] or "on"
local time_mode = arg and arg[3]
local receiver_kind = arg and arg[4] or "static"
local receiver_offset = arg and tonumber(arg[5]) or 0.0
local asset_path = arg and arg[6] or "ProbeVolumes/render.apv"
if receiver_kind ~= "static" and receiver_kind ~= "dynamic" then fail("receiver kind must be static or dynamic") end
local sky
if not directory then fail("expected artifact directory") end
os.execute("mkdir -p '" .. directory .. "'")
local scene = Scene.GetActive()
if not scene then
    scene = Importer.LoadScene("Projects/city/city.bin")
    if not scene then fail("cannot load city scene") end
    Scene.SetActive(scene)
end
local oceans = {}
Scene.ForEachNode(scene, function(node)
    local ocean = node:GetOceanComponent()
    if ocean then table.insert(oceans, ocean) end
end)
scene:SetPhysicsGravity(Vector4(0.0, 0.0, 0.0))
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
local receiver_mesh = MeshUtil.CreateCube()
receiver_mesh:SetName("ProbeReceiverMesh")
scene:AddMesh(receiver_mesh)
local receiver_material = Material.Create("ProbeReceiverMaterial")
receiver_material:SetUniform("diffuse_color", { 0.8, 0.8, 0.8 })
receiver_material:SetUniform("ambient_color", { 0.8, 0.8, 0.8 })
scene:AddMaterial(receiver_material)
local receiver_node = SceneNode.Create("ProbeReceiver")
receiver_node:AddComponent(MeshRender.Create(receiver_material, receiver_mesh))
receiver_node:SetLocalPosition(center + Vector4(0.0, spacing * 0.5, 0.0))
receiver_node:SetLocalScale(Vector4(spacing * 0.25, spacing * 0.25, spacing * 0.25))
scene:GetRootNode():AddChild(receiver_node)
target = receiver_node
local emitter_mesh = MeshUtil.CreateCube()
emitter_mesh:SetName("ProbeEmitterMesh")
scene:AddMesh(emitter_mesh)
local emitter_material = Material.Create("ProbeEmitterMaterial")
emitter_material:SetUniform("diffuse_color", { 0.0, 0.0, 0.0 })
emitter_material:SetUniform("ambient_color", { 1.0, 0.2, 0.05 })
emitter_material:SetUniform("ambient_factor", 1.0)
emitter_material:SetUniform("emissive_color", { 1.0, 0.2, 0.05 })
emitter_material:SetUniform("emissive_factor", 10.0)
scene:AddMaterial(emitter_material)
local emitter_node = SceneNode.Create("ProbeEmitter")
emitter_node:AddComponent(MeshRender.Create(emitter_material, emitter_mesh))
emitter_node:SetLocalPosition(center - Vector4(0.0, spacing, 0.0))
emitter_node:SetLocalScale(Vector4(spacing * 4.0, 0.01, spacing * 4.0))
scene:GetRootNode():AddChild(emitter_node)
local node = SceneNode.Create("ProbeRenderGI")
local volume = AdaptiveProbeVolume.Create()
volume:SetBounds(bounds:GetMin() - Vector4(spacing * 2.0, spacing * 2.0, spacing * 2.0),
    bounds:GetMax() + Vector4(spacing * 2.0, spacing * 2.0, spacing * 2.0))
volume:SetMinSpacing(spacing)
volume:SetMaxSpacing(spacing)
volume:SetSamples(32)
volume:SetBounces(1)
volume:SetDilationIterations(0)
volume:SetAssetPath(asset_path)
node:AddComponent(volume)
scene:GetRootNode():AddChild(node)
local baked, stats = ProbeBaker.Bake(volume, 32, 1, 4, asset_path)
if not baked then fail("bake: " .. tostring(stats)) end
if stats.probes < 64 then fail("expected at least one fixture brick") end
local baked_asset = volume:GetAsset()
local max_sh = 0.0
for probe = 0, stats.probes - 1 do
    for channel = 0, 26 do
        max_sh = math.max(max_sh, math.abs(baked_asset:GetStaticSHValue(probe, channel)))
    end
end
print("probe_render_smoke: max_static_sh=" .. max_sh)
local original_sky_occlusion = volume:GetSkyOcclusion()
local original_debug_mode = volume:GetDebugMode()
local function console(line)
    local status, text = Console.Execute(line)
    if status ~= "success" then fail("console " .. line .. ": " .. tostring(text)) end
end
console("r.gi 0")
console("r.gi.skyOcclusion " .. (original_sky_occlusion and "0" or "1"))
console("r.gi.debug 5")
if volume:GetSkyOcclusion() ~= original_sky_occlusion or volume:GetDebugMode() ~= original_debug_mode then
    fail("GI console overrides mutated the volume component")
end
console("r.gi 1")
console("r.gi.skyOcclusion " .. (original_sky_occlusion and "1" or "0"))
console("r.gi.debug " .. tostring(original_debug_mode))
if receiver_offset ~= 0.0 then
    target:SetLocalPosition(target:GetLocalPosition() + Vector4(0.0, spacing * receiver_offset, 0.0))
end
if receiver_kind == "dynamic" then
    local body = BodySetup.Create()
    body:SetMotionType(1)
    target:AddComponent(body)
end
if receiver_kind == "dynamic" or receiver_offset ~= 0.0 then target:Recompose(false) end
scene:GetSceneManager():AddSceneNodeRecursively(target)
if time_mode then
    local sun_node = SceneNode.Create("Sun")
    local sun = Light.Create()
    sun:SetType(0)
    sun_node:AddComponent(sun)
    scene:GetRootNode():AddChild(sun_node)
    local sky_node = SceneNode.Create("ProbeSky")
    sky = SkyAtmosphere.Create()
    sky:SetAutoAdvance(false)
    sky:SetSunLightName("Sun")
    sky:SetSunFromTod(true)
    sky:SetTimeHours(time_mode == "sunset" and 18.0 or 12.0)
    sky:SetCloudsEnabled(false)
    sky_node:AddComponent(sky)
    scene:GetRootNode():AddChild(sky_node)
end
volume:SetEnabled(mode ~= "off")

local pipeline
local function on_init()
    Pipeline.SetActive(DeferredPipeline.Create("pipeline"))
    pipeline = Pipeline.GetActive()
    FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath("Resource/Pipeline/DeferredLightingPBR.json"))
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    local settings = scene:GetRenderSettings()
    if settings then
        settings:SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
        Console.Execute("r.hdr 1")
        if mode == "visibility" then
            Console.Execute("r.clusterLod 1")
            Console.Execute("r.visibility 1")
        elseif mode == "cluster" then
            Console.Execute("r.clusterLod 1")
            Console.Execute("r.visibility 0")
        end
        Pipeline.ApplyRenderSettings(pipeline, settings)
    end
    local camera_node = SceneNode.Create("ProbeRenderCamera")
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
    if sky and frame == 20 and sky:GetAmbientSHGenerationCount() ~= 1 then
        fail("ambient SH regenerated during steady state")
    end
    Engine.SetTime(8.0)
    for _, ocean in ipairs(oceans) do ocean:SetWaveTime(8.0) end
    pipeline:Execute(scene:GetSceneManager())
    if frame >= 40 then Window.Close() end
end
Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0 })
print("probe_render_smoke: " .. mode .. " hash=" .. stats.hash)
