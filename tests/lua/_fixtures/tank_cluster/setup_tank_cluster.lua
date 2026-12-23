-- setup_tank_cluster.lua - build the tank/cluster-LOD test fixture.
-- Idempotent: always builds a FRESH scene and overwrites tank_cluster.bin.
--
--   ./fury exec ../tests/lua/_fixtures/tank_cluster/tank_cluster.bin tests/lua/_fixtures/tank_cluster/setup_tank_cluster.lua
--
-- Result: tests/lua/_fixtures/tank_cluster/tank_cluster.bin with TankGroup
-- (six tank nodes sharing the Tank.005 mesh, 3 submeshes / 22163 triangles),
-- Ground, Sun/KeySpot lights and MainCamera copied verbatim from
-- ../tests/lua/_fixtures/tank_cluster/tank_cluster.bin, plus the HDR/CSM render settings the cluster
-- tests need. Fox/James/campfire/particles are not carried over; grass.jpg,
-- body.jpg and wheels.jpg are copied next to the scene.

local FEATURE_DIR = "Projects/feature"
local FIXTURE_DIR = "../tests/lua/_fixtures/tank_cluster"
local KEEPERS = { "TankGroup", "Ground", "Sun", "KeySpot", "MainCamera" }
local TEXTURE_KEYS = { "diffuse_texture", "specular_texture", "normal_texture",
                       "metallic_roughness_texture", "occlusion_texture" }
local CONFIG_KEYS = { "r.hdr", "r.csm", "r.csm.mapSize", "r.csm.far",
                      "r.csm.splitBlend", "r.vegetation.prez" }

local function fail(msg)
    io.stderr:write("setup_tank_cluster FAIL: " .. msg .. "\n")
    os.exit(1)
end

local function file_copy(src, dst)
    local fin, err = io.open(src, "rb")
    if not fin then return false, err end
    local bytes = fin:read("a")
    fin:close()
    local fout, werr = io.open(dst, "wb")
    if not fout then return false, werr end
    fout:write(bytes)
    fout:close()
    return true
end

local function find_node(node, want)
    if node:GetName() == want then return node end
    for i = 0, node:GetChildCount() - 1 do
        local hit = find_node(node:GetChildAt(i), want)
        if hit then return hit end
    end
    return nil
end

local donor = Scene.GetActive()
if not donor then fail("exec must load the feature scene first") end
local donor_root = donor:GetRootNode()

local tank_group = find_node(donor_root, "TankGroup")
if not tank_group then fail("TankGroup not found in feature scene") end
local tanks = {}
for i = 0, tank_group:GetChildCount() - 1 do
    local child = tank_group:GetChildAt(i)
    if not child:GetMeshRender() then fail("TankGroup child has no mesh: " .. child:GetName()) end
    tanks[#tanks + 1] = child
end
if #tanks ~= 6 then fail("TankGroup must have six tank nodes, got " .. #tanks) end
local shared_name = tanks[1]:GetMeshRender():GetMesh():GetName()
local shared_submeshes = tanks[1]:GetMeshRender():GetMesh():GetSubmeshCount()
for _, tank in ipairs(tanks) do
    local mesh = tank:GetMeshRender():GetMesh()
    if mesh:GetName() ~= shared_name or mesh:GetSubmeshCount() ~= shared_submeshes then
        fail("tank " .. tank:GetName() .. " does not share the " .. shared_name .. " mesh")
    end
end
io.write("setup_tank_cluster: six tanks share mesh " .. shared_name ..
    " (" .. shared_submeshes .. " submeshes)\n")

local scene = Scene.Create("tank_cluster", FIXTURE_DIR .. "/", OcTree.Create())
Scene.SetActive(scene)
local root = scene:GetRootNode()

for _, name in ipairs(KEEPERS) do
    local node = find_node(donor_root, name)
    if not node then fail("keeper missing from feature scene: " .. name) end
    node:RemoveFromParent()
    root:AddChild(node)
end

-- Register the kept meshes/materials with the new scene's EntityManager so
-- they serialize with the document; collect the texture paths the kept
-- materials sample.
local wanted_textures = {}
local function register_node(node)
    local mr = node:GetMeshRender()
    if mr then
        local mesh = mr:GetMesh()
        if not mesh then fail("mesh pointer nil on " .. node:GetName()) end
        scene:AddMesh(mesh)
        for i = 0, mr:GetMaterialCount() - 1 do
            local mat = mr:GetMaterial(i)
            if not mat then fail("material " .. i .. " nil on " .. node:GetName()) end
            scene:AddMaterial(mat)
            for _, key in ipairs(TEXTURE_KEYS) do
                local path = mat:GetTexture(key)
                if path then wanted_textures[path] = true end
            end
        end
    end
    for i = 0, node:GetChildCount() - 1 do register_node(node:GetChildAt(i)) end
end
register_node(root)

-- Register the matching donor texture objects and copy their files beside
-- the fixture (paths are bare names resolved against the scene dir).
local textures = 0
donor:ForEachTexture(function(t)
    local path = t:GetFilePath()
    if wanted_textures[path] then
        scene:AddTexture(t)
        local ok, err = file_copy(FEATURE_DIR .. "/" .. path, FIXTURE_DIR .. "/" .. path)
        if not ok then fail("copy " .. path .. ": " .. tostring(err)) end
        wanted_textures[path] = nil
        textures = textures + 1
    end
end)
for path in pairs(wanted_textures) do fail("texture not registered in donor scene: " .. path) end
io.write("setup_tank_cluster: registered " .. textures .. " textures\n")

-- Same HDR/CSM render settings as the feature scene (cluster tests drive
-- r.hdr/r.csm through the scene config; the soak scripts set the rest).
local rs = scene:GetRenderSettings()
rs:SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
rs:ClearChain()
rs:AddEffect("ACES", true)
rs:AddEffect("FXAA", true)

local config_entries = {}
for _, key in ipairs(CONFIG_KEYS) do
    local value = donor:GetConfig(key)
    if value then
        scene:SetConfig(key, value)
        config_entries[#config_entries + 1] = { key, value }
    end
end

root:Recompose(true)

if not FileUtil.SaveCompressedFile(scene, FileUtil.GetAbsPath(FIXTURE_DIR .. "/tank_cluster.bin")) then
    fail("save failed: " .. FIXTURE_DIR .. "/tank_cluster.bin")
end

-- Scene.SaveConfig needs a loaded file path; a fresh scene has none, so emit
-- the same loose document beside the bin.
local lines = { "{", '    "version": 1,', '    "variables": {' }
for i, entry in ipairs(config_entries) do
    local comma = i < #config_entries and "," or ""
    lines[#lines + 1] = string.format('        "%s": "%s"%s', entry[1], entry[2], comma)
end
lines[#lines + 1] = "    }"
lines[#lines + 1] = "}"
lines[#lines + 1] = ""
local fout, werr = io.open(FIXTURE_DIR .. "/tank_cluster.config.json", "wb")
if not fout then fail("config write failed: " .. tostring(werr)) end
fout:write(table.concat(lines, "\n"))
fout:close()

io.write("setup_tank_cluster: wrote " .. FIXTURE_DIR .. "/tank_cluster.bin\n")
io.write("setup_tank_cluster: DONE\n")
