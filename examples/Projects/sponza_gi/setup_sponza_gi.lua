-- Build Projects/sponza_gi/sponza_gi.bin from the canonical Sponza scene.
-- Run from examples/:
--   ./fury exec Projects/samples/sponza/Sponza.bin Projects/sponza_gi/setup_sponza_gi.lua

local OUT = "Projects/sponza_gi/sponza_gi.bin"
local function fail(message)
    io.stderr:write("setup_sponza_gi FAIL: " .. message .. "\n")
    os.exit(1)
end

local source = Scene.GetActive()
if not source then fail("load Projects/samples/sponza/Sponza.bin with fury exec first") end
local texture_count = 0
source:ForEachTexture(function(texture)
    local path = texture:GetFilePath()
    if path:sub(1, 7) == "Engine/" then return end
    local basename = path:match("([^/\\]+)$")
    if not basename then fail("invalid Sponza texture path: " .. path) end
    texture:SetFilePathAndSRGB("../samples/sponza/" .. basename, texture:IsSRGB())
    texture_count = texture_count + 1
end)
if texture_count ~= 25 then fail("expected 25 source-relative textures, got " .. texture_count) end
os.execute("mkdir -p Projects/sponza_gi/ProbeVolumes")
local scene = Scene.Create("sponza_gi", "Projects/sponza_gi/", OcTree.Create())
Scene.SetActive(scene)
scene:SetPhysicsGravity(Vector4(0.0, 0.0, 0.0))
if Importer.MergeInto(scene, source) < 1 then fail("canonical Sponza merge failed") end
local root = scene:GetRootNode()
root:Recompose(true)

local function union_aabb(node)
    local found = false
    local min_point = Vector4(math.huge, math.huge, math.huge)
    local max_point = Vector4(-math.huge, -math.huge, -math.huge)
    local function walk(current)
        if current:GetMeshRender() then
            local bounds = current:GetWorldAABB()
            if bounds:Valid() and not bounds:GetInfinite() then
                local mn, mx = bounds:GetMin(), bounds:GetMax()
                min_point = Vector4(math.min(min_point.x, mn.x), math.min(min_point.y, mn.y), math.min(min_point.z, mn.z))
                max_point = Vector4(math.max(max_point.x, mx.x), math.max(max_point.y, mx.y), math.max(max_point.z, mx.z))
                found = true
            end
        end
        for i = 0, current:GetChildCount() - 1 do walk(current:GetChildAt(i)) end
    end
    walk(node)
    if not found then fail("no static Sponza bounds") end
    return min_point, max_point
end

local bounds_min, bounds_max = union_aabb(root)
local size = bounds_max - bounds_min
if size.x < 2900.0 or size.x > 3100.0 or size.y < 1100.0 or size.y > 1400.0 then
    fail("unexpected canonical Sponza bounds")
end

local gi_node = SceneNode.Create("GI")
local gi = AdaptiveProbeVolume.Create()
local margin = Vector4(50.0, 50.0, 50.0)
gi:SetBounds(bounds_min - margin, bounds_max + margin)
gi:SetMinSpacing(100.0)
gi:SetMaxSpacing(900.0)
gi:SetSamples(64)
gi:SetBounces(2)
gi:SetDilationIterations(1)
gi:SetNormalBias(25.0)
gi:SetSkyOcclusion(true)
gi:SetAssetPath("ProbeVolumes/gi.apv")
gi_node:AddComponent(gi)
root:AddChild(gi_node)

local cube = MeshUtil.CreateCube()
cube:SetName("SponzaReceiverCube")
scene:AddMesh(cube)
local receiver_material = Material.Create("SponzaReceiverMaterial")
receiver_material:SetUniform("diffuse_color", { 0.65, 0.68, 0.72 })
scene:AddMaterial(receiver_material)
local function add_receiver(name, x, dynamic)
    local node = SceneNode.Create(name)
    node:AddComponent(Transform.Create())
    node:AddComponent(MeshRender.Create(receiver_material, cube))
    node:SetLocalPosition(Vector4(x, 150.0, 0.0))
    node:SetLocalScale(Vector4(45.0, 45.0, 45.0))
    if dynamic then
        local body = BodySetup.Create()
        body:SetMotionType(1)
        node:AddComponent(body)
    end
    root:AddChild(node)
end
add_receiver("StaticReceiver", -100.0, false)
add_receiver("DynamicReceiver", 100.0, true)

local sun_node = SceneNode.Create("Sun")
local sun = Light.Create()
sun:SetType(LightType.DIRECTIONAL)
sun:SetColor(Color(1.0, 0.97, 0.92, 1.0))
sun:SetIntensity(2.0)
sun:SetCastShadows(true)
sun_node:AddComponent(sun)
root:AddChild(sun_node)

local bounce_node = SceneNode.Create("BounceLight")
bounce_node:SetLocalPosition(Vector4(0.0, 400.0, 0.0))
local bounce_light = Light.Create()
bounce_light:SetType(LightType.POINT)
bounce_light:SetColor(Color(1.0, 0.82, 0.62, 1.0))
bounce_light:SetIntensity(10.0)
bounce_light:SetRadius(1000.0)
bounce_node:AddComponent(bounce_light)
root:AddChild(bounce_node)

local sky_node = SceneNode.Create("Sky")
local sky = SkyAtmosphere.Create()
sky:SetAutoAdvance(false)
sky:SetTimeHours(12.0)
sky:SetSunFromTod(true)
sky:SetSunLightName("Sun")
sky:SetCloudsEnabled(false)
sky:SetCloudNoisePath("Engine/Texture/Sky/cloud_noise.png")
sky:SetMoonTexturePath("Engine/Texture/Sky/moon.png")
sky_node:AddComponent(sky)
root:AddChild(sky_node)

local function aim_at(node, target)
    local position = node:GetLocalPosition()
    local direction = Vector4(target[1] - position.x, target[2] - position.y, target[3] - position.z, 0.0):Normalized()
    local yaw = math.atan(-direction.x, -direction.z)
    local pitch = math.asin(math.max(-1.0, math.min(1.0, direction.y)))
    node:SetLocalRoattion(MathUtil.EulerRadToQuat(yaw, pitch, 0.0))
end
local function add_camera(name, position, target)
    local node = SceneNode.Create(name)
    node:SetLocalPosition(Vector4(position[1], position[2], position[3]))
    local camera = Camera.Create()
    camera:PerspectiveFov(0.7854, 16.0 / 9.0, 2.0, 8000.0)
    node:AddComponent(camera)
    aim_at(node, target)
    root:AddChild(node)
end
add_camera("Camera_Open", { 0.0, 400.0, 0.0 }, { -500.0, 400.0, 0.0 })
add_camera("Camera_Overview", { -48.0, 3000.0, 300.0 }, { -48.0, 0.0, -500.0 })
add_camera("Camera_Covered", { 900.0, 300.0, 0.0 }, { 0.0, 300.0, 0.0 })
add_camera("Camera_Seam", { 0.0, 800.0, 0.0 }, { 0.0, 200.0, 0.0 })
add_camera("Camera_ThinWall", { 800.0, 300.0, 0.0 }, { 800.0, 300.0, -500.0 })
add_camera("Camera_Receivers", { 0.0, 300.0, 300.0 }, { 0.0, 150.0, 0.0 })

local settings = scene:GetRenderSettings()
settings:SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
settings:ClearChain()
settings:AddEffect("ACES", true)
settings:AddEffect("FXAA", true)
scene:SetConfig("r.hdr", "1")
scene:SetConfig("r.csm", "1")
scene:SetConfig("r.csm.mapSize", "2048")
scene:SetConfig("r.csm.far", "6000")
scene:SetConfig("r.csm.splitBlend", "0.7")
root:Recompose(true)

local inspected, snapshot = ProbeBaker.Inspect(gi)
if not inspected then fail("probe snapshot: " .. tostring(snapshot)) end
if snapshot.triangles < 100000 then fail("probe snapshot lost full-detail Sponza geometry: " .. snapshot.triangles) end
print(string.format("setup_sponza_gi: triangles=%d materials=%d lights=%d textures=%d",
    snapshot.triangles, snapshot.materials, snapshot.lights, texture_count))
if not FileUtil.SaveCompressedFile(scene, FileUtil.GetAbsPath(OUT)) then fail("save failed: " .. OUT) end
local saved, err = Scene.SaveConfig()
if not saved then fail("config save failed: " .. tostring(err)) end
print("setup_sponza_gi: wrote " .. OUT)
