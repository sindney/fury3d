local function fail(msg)
    io.stderr:write("scene_sample_scenes FAIL: " .. msg .. "\n")
    os.exit(1)
end

local scene = Scene.GetActive()
if not scene then fail("no active scene") end
local kind = arg and arg[1] or ""
if kind ~= "island" then fail("expected island argument") end
local root = scene:GetRootNode()
root:Recompose(true)

local function require_node(name)
    local node = root:FindChildRecursively(name)
    if not node then fail(kind .. " node missing: " .. name) end
    return node
end

local function resolve(path)
    if path:sub(1, 7) == "Engine/" then return "Resource/" .. path:sub(8) end
    if path:sub(1, 1) == "/" or path:match("^%a:[/\\]") then return path end
    if path:sub(1, 9) == "Projects/" or path:sub(1, 9) == "Resource/" then return path end
    return scene:GetWorkingDir() .. path
end

local texture_count = 0
scene:ForEachTexture(function(texture)
    local path = texture:GetFilePath()
    if path == "" then fail("texture has no persistent path: " .. texture:GetName()) end
    if not FileUtil.FileExist(resolve(path)) then fail("texture path does not resolve: " .. path) end
    texture_count = texture_count + 1
end)

local rs = scene:GetRenderSettings()
if not rs then fail(kind .. " render settings missing") end
if scene:GetConfig("r.hdr") ~= "1" then fail(kind .. " HDR setting was not retained") end
if scene:GetConfig("r.csm") ~= "1" then fail(kind .. " CSM setting was not retained") end

for _, name in ipairs({ "DefaultSun", "Sky", "Ocean", "Terrain", "MainCamera", "PlayerSpawn" }) do
    require_node(name)
end
if root:FindChildRecursively("Tree1") then fail("orphaned Tree1 content remains") end

local terrain_node = require_node("Terrain")
local terrain = terrain_node:GetTerrain()
if not terrain or not terrain:HasHeights() then fail("island terrain heights missing") end
local body = terrain_node:GetBodySetup()
if not body or body:GetShapeType() ~= 3 then fail("island terrain collision missing") end
if not FileUtil.FileExist(resolve(terrain:GetHeightmapPath())) then fail("heightmap path does not resolve") end
if not FileUtil.FileExist(resolve(terrain:GetSplatmapPath())) then fail("splatmap path does not resolve") end

local ocean = require_node("Ocean"):GetOceanComponent()
if not ocean or ocean:GetMode() ~= 1 then fail("infinite ocean missing") end
if ocean:GetResolvedSource() ~= 1 then fail("ocean waves did not resolve: " .. ocean:GetResolvedReason()) end
if not require_node("DefaultSun"):GetLight() then fail("DefaultSun light missing") end
if not require_node("Sky"):GetSkyAtmosphere() then fail("Sky atmosphere missing") end
if not require_node("MainCamera"):GetCamera() then fail("MainCamera camera missing") end
local spawn = require_node("PlayerSpawn"):GetWorldPosition()
if spawn.y <= ocean:GetWaterLevel() then fail("PlayerSpawn is below the waterline") end

local canonical_textures = {
    ["Palm1.tga"] = "Engine/Trees/PalmTree2/Palm1.tga",
    ["PalmTree.tga"] = "Engine/Trees/PalmTree2/PalmTree.tga",
    ["PalmTree2_BillboardAtlas.png"] = "Engine/Trees/PalmTree2/PalmTree2_BillboardAtlas.png",
    ["GrassClump_D.png"] = "Engine/Trees/Grass/GrassClump_D.png",
    ["GrassClump_Billboard.png"] = "Engine/Trees/Grass/GrassClump_Billboard.png",
}
local canonical_count = 0
scene:ForEachTexture(function(texture)
    local path = texture:GetFilePath()
    local name = path:match("[^/\\]+$") or ""
    if canonical_textures[name] then
        if path ~= canonical_textures[name] then fail("vegetation texture is not shared: " .. path) end
        canonical_count = canonical_count + 1
    end
end)
if canonical_count < 5 then fail("shared vegetation textures missing") end

local hism_count = 0
local lod_count = 0
Scene.ForEachNode(scene, function(node)
    local renderer = node:GetInstancedMeshRender()
    if not renderer then return end
    if renderer:GetInstanceCount() == 0 then fail("empty kraut HISM: " .. node:GetName()) end
    local mesh = renderer:GetMesh()
    if not mesh or mesh:GetLodCount() < 2 then fail("kraut LOD chain missing: " .. node:GetName()) end
    hism_count = hism_count + 1
    lod_count = lod_count + mesh:GetLodCount()
end)
if hism_count < 1 or lod_count < 2 then fail("nonempty kraut vegetation missing") end

print("scene_sample_scenes: " .. kind .. " OK")
