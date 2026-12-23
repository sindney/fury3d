-- setup_city_scene.lua - build the city feature-showcase scene.
--
--   ./fury merge Projects/city/city.merge.json Projects/city/city_static.bin
--   ./fury exec Projects/city/city_static.bin Projects/city/setup_city_scene.lua
--
-- Project inputs live under Projects/city; ocean and vegetation use shared resources.

local CITY_DIR = "Projects/city"
local GROUND_Y = 612.0 -- plateau 600 + 12 cm road/pavement surface

local function fail(msg)
    io.stderr:write("setup_city_scene FAIL: " .. msg .. "\n")
    os.exit(1)
end

local function out(msg)
    io.stdout:write("setup_city_scene: " .. msg .. "\n")
end

local function find_node(node, name)
    if node:GetName() == name then return node end
    for i = 0, node:GetChildCount() - 1 do
        local hit = find_node(node:GetChildAt(i), name)
        if hit then return hit end
    end
    return nil
end

local function aim_at(node, target)
    local p = node:GetLocalPosition()
    local dir = Vector4(target[1] - p.x, target[2] - p.y, target[3] - p.z, 0.0):Normalized()
    local yaw = math.atan(-dir.x, -dir.z)
    local pitch = math.asin(math.max(-1.0, math.min(1.0, dir.y)))
    node:SetLocalRoattion(MathUtil.EulerRadToQuat(yaw, pitch, 0.0))
end

local scene = Scene.Create("city", CITY_DIR .. "/", OcTree.Create())
Scene.SetActive(scene)
local root = scene:GetRootNode()

-- -- 1. Merged static city ---------------------------------------------------
local static_scene = Importer.LoadScene(CITY_DIR .. "/city_static.bin")
if not static_scene then fail("city_static.bin did not load; run fury merge first") end
Importer.MergeInto(scene, static_scene)
for _, name in ipairs({ "Roads", "Pavement", "BuildingsCommercial", "BuildingsIndustrial", "StreetProps" }) do
    if not find_node(root, name) then fail("merged city group missing: " .. name) end
end
out("merged static city")

-- -- 2. Island terrain and infinite ocean -----------------------------------
local terrain_node = SceneNode.Create("Terrain")
local terrain = Terrain.Create()
terrain:SetHeightmapPath("Terrain/height.r16")
terrain:SetSplatmapPath("Terrain/splat.png")
terrain:SetChunkCount(16)
terrain:SetLodCount(4)
terrain:SetLayer(0, "grass", "Terrain/grass.png", 900.0)
terrain:SetLayer(1, "rock",  "Terrain/rock.png",  1200.0)
terrain:SetLayer(2, "sand",  "Terrain/mud.png",   700.0)
terrain:SetLayer(3, "snow",  "Terrain/snow.png",  1000.0)
terrain_node:AddComponent(terrain)
if not terrain:HasHeights() then fail("city terrain heightmap did not load") end
local terrain_body = BodySetup.Create()
terrain_body:SetShapeType(3)
terrain_node:AddComponent(terrain_body)
root:AddChild(terrain_node)
local plateau = terrain:GetHeight(0.0, 0.0)
if math.abs(plateau - 600.0) > 2.0 then fail("city plateau is not at 600 cm: " .. plateau) end

local ocean_node = SceneNode.Create("Ocean")
local ocean = OceanComponent.Create()
ocean:SetMode(1)
ocean:SetWaterLevel(400.0)
ocean:SetShoreFoamDepthCm(250.0)
ocean:SetWaveAssetPath("Engine/Ocean/ocean.json")
ocean_node:AddComponent(ocean)
if ocean:GetResolvedSource() ~= 1 then fail("ocean did not resolve: " .. ocean:GetResolvedReason()) end
root:AddChild(ocean_node)

local grass = dofile(CITY_DIR .. "/city_grass.lua")
grass(scene, terrain)
local trees = dofile(CITY_DIR .. "/city_trees.lua")
trees(scene, terrain)
out("island grass and palms")

local spawn = SceneNode.Create("PlayerSpawn")
spawn:SetLocalPosition(Vector4(1200.0, GROUND_Y, 1750.0, 1.0))
root:AddChild(spawn)
out("terrain plateau and infinite ocean")

-- -- 3. Static 08:00 sky and shadowed sun ------------------------------------
local sun_node = SceneNode.Create("DefaultSun")
local sun = Light.Create()
sun:SetType(LightType.DIRECTIONAL)
sun:SetColor(Color(1.0, 0.94, 0.84, 1.0))
sun:SetIntensity(3.0)
sun:SetCastShadows(true)
sun_node:AddComponent(sun)
root:AddChild(sun_node)

local sky_node = SceneNode.Create("Sky")
local sky = SkyAtmosphere.Create()
sky:SetEnabled(true)
sky:SetSunLightName("DefaultSun")
sky:SetSunFromTod(true)
sky:SetTimeHours(8.0)
sky:SetAutoAdvance(false)
sky:SetCloudsEnabled(true)
sky:SetCloudAltitudeKm(1.5)
sky:SetCloudThicknessKm(2.5)
sky:SetCloudFadeKm(20.0)
sky:SetCloudDensity(22.0)
sky:SetCloudScale(0.15)
sky:SetCloudTypeBias(0.15)
sky:SetCloudCoverage(0.35)
sky:SetMoonTexturePath("Engine/Texture/Sky/moon.png")
sky:SetCloudNoisePath("Engine/Texture/Sky/cloud_noise.png")
sky_node:AddComponent(sky)
root:AddChild(sky_node)

-- -- 4. Factory smoke particles ----------------------------------------------
local smoke_scene = Importer.LoadScene(CITY_DIR .. "/FactorySmoke.bin")
if not smoke_scene then fail("FactorySmoke.bin did not load") end
Importer.MergeInto(scene, smoke_scene)
local factory_smoke = find_node(root, "FactorySmoke")
if not factory_smoke then fail("FactorySmoke node missing after merge") end
factory_smoke:SetLocalPosition(Vector4(-620.0, 2113.5, 630.0, 1.0))
factory_smoke:SetLocalScale(1.0)
if not scene:GetParticleSystem("SmokePlume") then fail("factory smoke particle system missing") end
out("factory smoke particles")

-- -- 5. Animated characters --------------------------------------------------
local function rename_import_assets(imported, prefix, material_prefix)
    material_prefix = material_prefix or prefix
    imported:ForEachTexture(function(texture)
        local normalized = texture:GetFilePath():gsub("\\", "/")
        local start = normalized:find(CITY_DIR .. "/", 1, true)
        if start then texture:SetFilePathAndSRGB(normalized:sub(start + #CITY_DIR + 1), texture:IsSRGB()) end
    end)
    local meshes, materials, clips = {}, {}, {}
    local function walk(node)
        local render = node:GetMeshRender()
        if render then
            local mesh = render:GetMesh()
            if mesh and not meshes[mesh] then
                meshes[mesh] = true
                if mesh:GetName():sub(1, #prefix) ~= prefix then mesh:SetName(prefix .. mesh:GetName()) end
            end
            for i = 0, render:GetMaterialCount() - 1 do
                local mat = render:GetMaterial(i)
                if mat and not materials[mat] then
                    materials[mat] = true
                    if mat:GetName():sub(1, #material_prefix) ~= material_prefix then
                        mat:SetName(material_prefix .. mat:GetName())
                    end
                    mat:SetTwoSided(true)
                    mat:SetUniform("metallic_factor", 0.0)
                    mat:SetUniform("roughness_factor", 0.8)
                end
            end
        end
        for i = 0, node:GetChildCount() - 1 do walk(node:GetChildAt(i)) end
    end
    walk(imported:GetRootNode())
    imported:ForEachAnimationClip(function(clip)
        if not clips[clip] then
            clips[clip] = true
            clip:SetName(prefix .. clip:GetName())
        end
    end)
end

local function import_character(opts)
    local imported = Importer.LoadScene(FileUtil.GetAbsPath(CITY_DIR .. "/" .. opts.file))
    if not imported then fail("character import failed: " .. opts.file) end
    rename_import_assets(imported, opts.prefix, opts.material_prefix)
    Importer.MergeInto(scene, imported)
    local imported_root = find_node(root, opts.root_name)
    if not imported_root then fail("character root not found: " .. opts.root_name) end
    local wrapper = SceneNode.Create(opts.name)
    root:AddChild(wrapper)
    imported_root:RemoveFromParent()
    wrapper:AddChild(imported_root)
    wrapper:SetLocalScale(opts.scale)
    wrapper:SetLocalPosition(Vector4(opts.position[1], opts.position[2], opts.position[3], 1.0))
    wrapper:SetLocalRoattion(MathUtil.EulerRadToQuat(math.rad(opts.yaw or 0.0), 0.0, 0.0))
    local animator = Animator.Create()
    wrapper:AddComponent(animator)
    if opts.clip and not animator:Play(opts.prefix .. opts.clip) then
        fail("character clip did not play: " .. opts.prefix .. opts.clip)
    end
    root:Recompose(true)
    out(opts.name .. " animator attached")
    return wrapper
end

import_character({
    name = "MiniMaleA", file = "Parts/mini/character-male-a.glb", root_name = "character-male-a",
    prefix = "MiniMaleA_", material_prefix = "Mini_", scale = 250.0, position = { 880.0, GROUND_Y, 1030.0 }, yaw = -25.0, clip = "idle",
})
import_character({
    name = "MiniFemaleB", file = "Parts/mini/character-female-b.glb", root_name = "character-female-b",
    prefix = "MiniFemaleB_", material_prefix = "Mini_", scale = 250.0, position = { 1520.0, GROUND_Y, 1060.0 }, yaw = 40.0, clip = "idle",
})
import_character({
    name = "CubeDog", file = "Parts/pets/animal-dog.glb", root_name = "animal-dog",
    prefix = "CubeDog_", material_prefix = "Pets_", scale = 55.0, position = { 960.0, GROUND_Y, 1480.0 }, yaw = 70.0, clip = "idle",
})
import_character({
    name = "CubeCat", file = "Parts/pets/animal-cat.glb", root_name = "animal-cat",
    prefix = "CubeCat_", material_prefix = "Pets_", scale = 55.0, position = { 1480.0, GROUND_Y, 1510.0 }, yaw = -45.0, clip = "idle",
})
local cube_human = import_character({
    name = "CubeHuman", file = "Parts/cube-human/character-medium.glb", root_name = "Root",
    prefix = "CubeHuman_", scale = 48.0, position = { 1200.0, GROUND_Y, 800.0 }, yaw = 180.0,
})

local human_mesh_node = find_node(cube_human, "characterMedium")
if not human_mesh_node or not human_mesh_node:GetMeshRender() then fail("cube human skinned mesh missing") end
local human_mat = human_mesh_node:GetMeshRender():GetMaterial(0)
local human_tex = human_mat:SetTexture("diffuse_texture", "Parts/cube-human/adventurer.png")
scene:AddTexture(human_tex)
for _, clip_name in ipairs({ "idle", "walk", "run" }) do
    local animation = Importer.LoadScene(FileUtil.GetAbsPath(CITY_DIR .. "/Parts/cube-human/Animations/" .. clip_name .. ".glb"))
    if not animation then fail("cube human animation import failed: " .. clip_name) end
    local found = false
    animation:ForEachAnimationClip(function(clip)
        if clip:GetName():lower() == clip_name then
            clip:SetName("CubeHuman_" .. clip_name)
            scene:AddAnimationClip(clip)
            found = true
        end
    end)
    if not found then fail("cube human clip missing from animation file: " .. clip_name) end
end
local human_animator = cube_human:GetAnimator()
if not human_animator:Play("CubeHuman_idle") then fail("cube human idle did not play") end

-- -- 6. Shadowed dynamic street lights ---------------------------------------
local light_positions = {
    { -270.0, -1200.0 }, { -1200.0, -270.0 }, { -1200.0, 270.0 },
    { 1200.0, -270.0 }, { 270.0, 1200.0 }, { 1200.0, 270.0 },
    { 2130.0, 1200.0 }, { 1200.0, 2130.0 }, { -2130.0, 1800.0 },
}
for index, p in ipairs(light_positions) do
    local node = SceneNode.Create(string.format("StreetLight%02d", index))
    node:SetLocalPosition(Vector4(p[1], GROUND_Y + 330.0, p[2], 1.0))
    local light = Light.Create()
    light:SetType(LightType.POINT)
    light:SetColor(Color(1.0, 0.74, 0.42, 1.0))
    light:SetIntensity(4.0)
    light:SetRadius(750.0)
    light:SetCastShadows(true)
    node:AddComponent(light)
    root:AddChild(node)
end
out("nine shadowed street lights")

-- -- 7. Camera and render settings -------------------------------------------
local cam_node = SceneNode.Create("MainCamera")
cam_node:SetLocalPosition(Vector4(6800.0, 4200.0, 8000.0, 1.0))
local cam = Camera.Create()
cam:PerspectiveFov(0.95, 16.0 / 9.0, 10.0, 800000.0)
cam_node:AddComponent(cam)
root:AddChild(cam_node)
aim_at(cam_node, { 0.0, 650.0, 0.0 })

local rs = scene:GetRenderSettings()
rs:SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
rs:ClearChain()
rs:AddEffect("SSAO", true)
rs:AddEffect("SSR", true)
rs:AddEffect("ACES", true)
rs:AddEffect("FXAA", true)
scene:SetConfig("r.hdr", "1")
scene:SetConfig("r.csm", "1")
scene:SetConfig("r.csm.mapSize", "2048")
scene:SetConfig("r.csm.far", "20000")
scene:SetConfig("r.csm.splitBlend", "0.7")

-- Relative project textures are copied beside the scene on save.
scene:ForEachTexture(function(texture)
    local path = texture:GetFilePath()
    local prefix = CITY_DIR .. "/"
    local normalized = path:gsub("\\", "/")
    local start = normalized:find(prefix, 1, true)
    if start then
        texture:SetFilePathAndSRGB(normalized:sub(start + #prefix), texture:IsSRGB())
    end
end)

root:Recompose(true)
local output = CITY_DIR .. "/city.bin"
if not FileUtil.SaveCompressedFile(scene, FileUtil.GetAbsPath(output)) then fail("save failed") end
local saved, err = Scene.SaveConfig()
if not saved then fail("config save failed: " .. tostring(err)) end
out("wrote " .. output)
out("DONE")
