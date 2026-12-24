-- tests/lua/city_scene.lua - semantic and serialization guard for the city sample.

local function fail(msg)
    io.stderr:write("city_scene FAIL: " .. msg .. "\n")
    os.exit(1)
end

local scene = Scene.GetActive()
if not scene then fail("no active scene") end
local root = scene:GetRootNode()
root:Recompose(true)

local function require_node(name)
    local node = root:FindChildRecursively(name)
    if not node then fail("node missing: " .. name) end
    return node
end

for _, name in ipairs({
    "Roads", "Pavement", "BuildingsCommercial", "BuildingsIndustrial", "StreetProps",
    "Terrain", "Ocean", "Sky", "DefaultSun", "MainCamera", "PlayerSpawn",
    "FactorySmoke", "SmokePlume", "GrassField", "PalmTreeGrove",
    "MiniMaleA", "MiniFemaleB", "CubeHuman", "CubeDog", "CubeCat",
}) do require_node(name) end

for _, name in ipairs({ "Roads", "Pavement", "BuildingsCommercial", "BuildingsIndustrial", "StreetProps" }) do
    local render = require_node(name):GetMeshRender()
    if not render or not render:GetMesh() then fail("merged static mesh missing: " .. name) end
    if render:GetMesh():GetSubmeshCount() < 1 then fail("merged group has no submeshes: " .. name) end
end

local terrain = require_node("Terrain"):GetTerrain()
if not terrain or not terrain:HasHeights() then fail("terrain heights missing") end
if math.abs(terrain:GetHeight(0.0, 0.0) - 600.0) > 2.0 then fail("city plateau height changed") end
local ocean = require_node("Ocean"):GetOceanComponent()
if not ocean or ocean:GetMode() ~= 1 then fail("infinite ocean missing") end
if math.abs(ocean:GetWaterLevel() - 400.0) > 0.01 then fail("ocean level changed") end
if ocean:GetResolvedSource() ~= 1 then fail("ocean waves unresolved: " .. ocean:GetResolvedReason()) end

local sky = require_node("Sky"):GetSkyAtmosphere()
if not sky then fail("sky atmosphere missing") end
if math.abs(sky:GetTimeHours() - 8.0) > 0.001 then fail("sky time is not static 08:00") end
if sky:GetAutoAdvance() then fail("sky time must not advance") end
if not sky:GetCloudsEnabled() then fail("clouds disabled") end
local sun = require_node("DefaultSun"):GetLight()
if not sun or sun:GetType() ~= LightType.DIRECTIONAL or not sun:GetCastShadows() then
    fail("shadowed sun missing")
end

local street_lights = 0
for i = 1, 9 do
    local light = require_node(string.format("StreetLight%02d", i)):GetLight()
    if not light or light:GetType() ~= LightType.POINT or not light:GetCastShadows() then
        fail("shadowed street light missing: " .. i)
    end
    street_lights = street_lights + 1
end
if street_lights ~= 9 then fail("street light count changed") end

local particle_count = 0
Scene.ForEachNode(scene, function(node)
    local renderer = node:GetParticleRenderer()
    if renderer then
        if not renderer:GetSystem() then fail("unresolved particle renderer: " .. node:GetName()) end
        particle_count = particle_count + 1
    end
end)
if particle_count ~= 1 then fail("expected one factory smoke particle renderer") end
if not scene:GetParticleSystem("SmokePlume") then fail("factory smoke particle system missing") end
for _, name in ipairs({ "Campfire", "Feu", "FireEmber", "FireLight" }) do
    if root:FindChildRecursively(name) then fail("removed campfire node still present: " .. name) end
end
local grass = require_node("GrassField"):GetInstancedMeshRender()
if not grass or grass:GetInstanceCount() < 1000 then fail("city grass field missing or sparse") end
local palms = require_node("PalmTreeGrove"):GetInstancedMeshRender()
if not palms or palms:GetInstanceCount() < 36 then fail("coastal palm grove missing") end

local expected = {
    MiniMaleA = { mesh = "MiniMaleA_body-mesh", clip = "MiniMaleA_idle", skinned = true },
    MiniFemaleB = { mesh = "MiniFemaleB_body-mesh", clip = "MiniFemaleB_idle", skinned = true },
    CubeHuman = { mesh = "CubeHuman_characterMedium", clip = "CubeHuman_idle", skinned = true },
    CubeDog = { mesh = "CubeDog_body", clip = "CubeDog_idle", skinned = false },
    CubeCat = { mesh = "CubeCat_body", clip = "CubeCat_idle", skinned = false },
}
for wrapper_name, info in pairs(expected) do
    local wrapper = require_node(wrapper_name)
    local animator = wrapper:GetAnimator()
    if not animator or animator:GetStateCount() < 1 then fail("animator missing: " .. wrapper_name) end
    if not animator:IsPlaying(info.clip) then fail("wrong animation on " .. wrapper_name .. ": " .. info.clip) end
    local state = animator:GetStateAt(0)
    if not state or state:GetName() ~= info.clip or not state:GetClip() then
        fail("idle clip binding missing: " .. wrapper_name)
    end
    if not state:GetEnabled() then fail("idle state disabled: " .. wrapper_name) end
    local mesh = scene:GetMesh(info.mesh)
    if not mesh then fail("character mesh missing: " .. info.mesh) end
    if mesh:IsSkinnedMesh() ~= info.skinned then fail("skinning mismatch: " .. info.mesh) end
    if info.skinned and mesh:GetJointCount() < 1 then fail("joints missing: " .. info.mesh) end
end
for _, name in ipairs({ "CubeHuman_idle", "CubeHuman_walk", "CubeHuman_run" }) do
    local found = false
    scene:ForEachAnimationClip(function(clip) if clip:GetName() == name then found = true end end)
    if not found then fail("cube human clip missing: " .. name) end
end

local texture_count = 0
local palm_normals_found = false
scene:ForEachTexture(function(texture)
    local path = texture:GetFilePath()
    if path == "" then fail("texture has no path: " .. texture:GetName()) end
    if path:match("^%a:[/\\]") or path:sub(1, 1) == "/" then fail("machine-local texture path: " .. path) end
    if path:match("PalmTree2_BillboardNormals%.png$") then
        if path ~= "Engine/Trees/PalmTree2/PalmTree2_BillboardNormals.png" then
            fail("palm billboard normals have a non-portable path: " .. path)
        end
        if texture:IsSRGB() then fail("palm billboard normals must not use sRGB") end
        palm_normals_found = true
    end
    texture_count = texture_count + 1
end)
if not palm_normals_found then fail("palm billboard normal texture missing") end
if texture_count < 8 then fail("city textures missing") end

local save_path = arg and arg[1] or "/tmp/city_scene_roundtrip.bin"
if not FileUtil.SaveCompressedFile(scene, save_path) then fail("round-trip save failed") end
if not Scene.LoadActive(save_path) then fail("round-trip reload failed") end
scene = Scene.GetActive()
root = scene:GetRootNode()
for _, name in ipairs({ "Roads", "Terrain", "Ocean", "Sky", "FactorySmoke", "GrassField", "PalmTreeGrove", "MiniMaleA", "CubeHuman", "CubeDog" }) do
    if not root:FindChildRecursively(name) then fail("node missing after round-trip: " .. name) end
end
for wrapper_name, info in pairs(expected) do
    local animator = require_node(wrapper_name):GetAnimator()
    if not animator or not animator:IsPlaying(info.clip) then
        fail("idle animation did not survive the round-trip: " .. wrapper_name)
    end
    local state = animator:GetStateAt(0)
    if not state or not state:GetClip() or not state:GetEnabled() then
        fail("idle binding did not survive the round-trip: " .. wrapper_name)
    end
end
grass = require_node("GrassField"):GetInstancedMeshRender()
if not grass or grass:GetInstanceCount() < 1000 then fail("grass instances did not survive the round-trip") end
palms = require_node("PalmTreeGrove"):GetInstancedMeshRender()
if not palms or palms:GetInstanceCount() < 36 then fail("palm instances did not survive the round-trip") end

io.stdout:write("city_scene: OK (merged statics, island, static sky, lights, factory smoke, vegetation, animation, round-trip)\n")
