-- setup_streaming_gallery.lua - build the streaming gallery fixture.
-- Idempotent: always builds a FRESH scene and overwrites streaming_gallery.bin
-- plus its .config.json, copied textures, and ddc/ and clod/ sidecars.
--
-- Run from examples/ with fixture-local sidecar roots:
--   FURY_DDC="$PWD/../tests/lua/_fixtures/streaming_gallery/ddc" \
--   FURY_CLOD_ROOT="$PWD/../tests/lua/_fixtures/streaming_gallery/clod" \
--   ./fury exec ../tests/lua/_fixtures/streaming_gallery/streaming_gallery.bin \
--       ../tests/lua/_fixtures/streaming_gallery/setup_streaming_gallery.lua

local TANK_FBX = "Projects/samples/tank/tank.fbx"
local TANK_TEX = "Projects/samples/tank"
local CITY_PARTS = "Projects/city/Parts"
local FIXTURE_DIR = "../tests/lua/_fixtures/streaming_gallery"
local OUT = FIXTURE_DIR .. "/streaming_gallery.bin"
local TEXTURE_KEYS = { "diffuse_texture", "specular_texture", "normal_texture",
                       "metallic_roughness_texture", "occlusion_texture", "emissive_texture" }
local CONFIG = {
    { "r.hdr", "1" },
    { "r.csm", "1" },
    { "r.csm.mapSize", "2048" },
    { "r.csm.far", "6000" },
    { "r.csm.splitBlend", "0.7" },
    { "r.vegetation.prez", "1" },
}

local function fail(msg)
    io.stderr:write("setup_streaming_gallery FAIL: " .. msg .. "\n")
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

local function find_mesh_node_named(node, mesh_name)
    local mr = node:GetMeshRender()
    if mr and mr:GetMesh():GetName() == mesh_name then return node end
    for i = 0, node:GetChildCount() - 1 do
        local hit = find_mesh_node_named(node:GetChildAt(i), mesh_name)
        if hit then return hit end
    end
    return nil
end

local function find_mesh_node(node)
    if node:GetMeshRender() then return node end
    for i = 0, node:GetChildCount() - 1 do
        local hit = find_mesh_node(node:GetChildAt(i))
        if hit then return hit end
    end
    return nil
end

local ddc = os.getenv("FURY_DDC")
local clod_root = os.getenv("FURY_CLOD_ROOT")
if not ddc or ddc == "" or not clod_root or clod_root == ""
    or not ddc:match("streaming_gallery/ddc/?$") or not clod_root:match("streaming_gallery/clod/?$") then
    fail("set FURY_DDC and FURY_CLOD_ROOT to the fixture ddc/ and clod/ directories")
end
os.execute("mkdir -p '" .. ddc .. "' '" .. clod_root .. "'")
local marker = ddc .. "/.setup_marker"
do
    local f = assert(io.open(marker, "w"))
    f:write("setup\n")
    f:close()
end
local material_refs = {}

local COPIES = {
    { TANK_TEX .. "/body.jpg", FIXTURE_DIR .. "/body.jpg" },
    { TANK_TEX .. "/wheels.jpg", FIXTURE_DIR .. "/wheels.jpg" },
    { CITY_PARTS .. "/industrial/Textures/colormap.png", FIXTURE_DIR .. "/industrial_colormap.png" },
    { CITY_PARTS .. "/commercial/Textures/colormap.png", FIXTURE_DIR .. "/commercial_colormap.png" },
}
for _, pair in ipairs(COPIES) do
    if not file_copy(pair[1], pair[2]) then fail("texture copy failed: " .. pair[1]) end
end

local owned_textures = {}
local function remap_diffuse(mat, target)
    for k = 2, #TEXTURE_KEYS do
        local other = mat:GetTexture(TEXTURE_KEYS[k])
        if other and other ~= "" then fail("unexpected texture slot " .. TEXTURE_KEYS[k]) end
    end
    local tex = mat:SetTexture("diffuse_texture", target)
    if not tex or not tex:IsContentValid() then fail("invalid remapped texture " .. target) end
    owned_textures[target] = owned_textures[target] or tex
end

local function load_city_mesh(relative, target_texture)
    local imported = Importer.LoadScene(FileUtil.GetAbsPath(CITY_PARTS .. "/" .. relative))
    if not imported then fail("city import failed: " .. relative) end
    local node = find_mesh_node(imported:GetRootNode())
    if not node then fail("no mesh node in " .. relative) end
    local mr = node:GetMeshRender()
    local mesh = mr:GetMesh()
    if mesh:IsSkinnedMesh() or mesh:GetLodCount() ~= 1 then
        fail(relative .. " is not a single-LOD static mesh")
    end
    for i = 0, mr:GetMaterialCount() - 1 do
        local mat = mr:GetMaterial(i)
        material_refs[#material_refs + 1] = mat
        if not mat or mat:GetTexture("diffuse_texture") == "" then
            fail("missing diffuse texture on " .. relative .. " material " .. i)
        end
        remap_diffuse(mat, target_texture)
    end
    node:RemoveFromParent()
    return node, mesh
end

local scene = Scene.Create("streaming_gallery", FIXTURE_DIR .. "/", OcTree.Create())
Scene.SetActive(scene)
local root = scene:GetRootNode()

local near_group = SceneNode.Create("NearDepotGroup")
near_group:AddComponent(Transform.Create())
root:AddChild(near_group)
local far_group = SceneNode.Create("FarCityGroup")
far_group:AddComponent(Transform.Create())
root:AddChild(far_group)

local tank_import = Importer.LoadScene(FileUtil.GetAbsPath(TANK_FBX))
if not tank_import then fail("tank fbx import failed") end
local tank_node = find_mesh_node_named(tank_import:GetRootNode(), "Tank.005")
if not tank_node then fail("Tank.005 mesh node not found in tank.fbx") end
tank_node:RemoveFromParent()
near_group:AddChild(tank_node)

local tank_mr = tank_node:GetMeshRender()
for i = 0, tank_mr:GetMaterialCount() - 1 do
    local mat = tank_mr:GetMaterial(i)
    material_refs[#material_refs + 1] = mat
    local name = mat and mat:GetName() or ""
    if name == "Material_Wheel" then
        remap_diffuse(mat, "wheels.jpg")
    elseif name == "Material_Body" then
        remap_diffuse(mat, "body.jpg")
    elseif name ~= "Material_Glass" then
        fail("unexpected tank material " .. name)
    end
end

local streamed_specs = {
    { node = tank_node, position = Vector4(9.0, 0.0, 8.0, 1.0), scale_mul = 1.5, label = "tank" },
}

local hall_node, hall_mesh = load_city_mesh("industrial/building-a.glb", "industrial_colormap.png")
near_group:AddChild(hall_node)
streamed_specs[#streamed_specs + 1] = { node = hall_node, mesh = hall_mesh,
    position = Vector4(-10.0, 0.0, -3.0, 1.0), scale = 12.0, yaw = -18.0, label = "industrial_hall" }

local b1_node, b1_mesh = load_city_mesh("commercial/building-g.glb", "commercial_colormap.png")
far_group:AddChild(b1_node)
streamed_specs[#streamed_specs + 1] = { node = b1_node, mesh = b1_mesh,
    position = Vector4(3880.0, 0.0, 40.0, 1.0), scale = 12.0, yaw = 12.0, label = "commercial_block" }

local b2_node, b2_mesh = load_city_mesh("commercial/building-skyscraper-a.glb", "commercial_colormap.png")
far_group:AddChild(b2_node)
streamed_specs[#streamed_specs + 1] = { node = b2_node, mesh = b2_mesh,
    position = Vector4(4100.0, 0.0, -60.0, 1.0), scale = 12.0, yaw = -15.0, label = "skyscraper" }

for _, spec in ipairs(streamed_specs) do
    local node = spec.node
    local s = spec.scale or (node:GetLocalScale().x * spec.scale_mul)
    node:SetLocalScale(Vector4(s, s, s, 1.0))
    if spec.yaw then node:SetLocalRoattion(MathUtil.EulerRadToQuat(math.rad(spec.yaw), 0.0, 0.0)) end
    node:SetLocalPosition(Vector4(0.0, 0.0, 0.0, 1.0))
end
root:Recompose(true)
for _, spec in ipairs(streamed_specs) do
    local bounds = spec.node:GetWorldAABB()
    local mn, mx = bounds:GetMin(), bounds:GetMax()
    local target = spec.position
    spec.node:SetLocalPosition(Vector4(target.x - (mn.x + mx.x) * 0.5, -mn.y, target.z - (mn.z + mx.z) * 0.5, 1.0))
    spec.node:Recompose(false)
end

local sun_node = SceneNode.Create("DefaultSun")
local sun = Light.Create()
sun:SetType(LightType.DIRECTIONAL)
sun:SetColor(Color(1.0, 0.94, 0.84, 1.0))
sun:SetIntensity(3.0)
sun:SetCastShadows(true)
sun:CalculateAABB()
sun_node:AddComponent(sun)
root:AddChild(sun_node)

local sky_node = SceneNode.Create("Sky")
local sky = SkyAtmosphere.Create()
sky:SetEnabled(true)
sky:SetSunLightName("DefaultSun")
sky:SetSunFromTod(true)
sky:SetTimeHours(10.0)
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
root:Recompose(true)

local ground_mesh = MeshUtil.CreateCube()
ground_mesh:SetName("gallery_ground")
scene:AddMesh(ground_mesh)
local ground_material = Material.Create("gallery_ground_material")
ground_material:SetUniform("diffuse_color", { 0.32, 0.34, 0.36 })
scene:AddMaterial(ground_material)
for _, spec in ipairs({
    { position = Vector4(0.0, -1.0, 0.0, 1.0), scale = Vector4(100.0, 1.0, 100.0, 1.0) },
    { position = Vector4(4000.0, -1.0, 0.0, 1.0), scale = Vector4(200.0, 1.0, 200.0, 1.0) },
}) do
    local node = SceneNode.Create("GroundPad")
    node:AddComponent(MeshRender.Create(ground_material, ground_mesh))
    node:SetLocalPosition(spec.position)
    node:SetLocalScale(spec.scale)
    root:AddChild(node)
end
for _, spec in ipairs({
    { position = Vector4(0.0, 500.0, 200.0, 1.0), radius = 1000.0 },
    { position = Vector4(4000.0, 500.0, 200.0, 1.0), radius = 1400.0 },
}) do
    local node = SceneNode.Create("GalleryFill")
    node:SetLocalPosition(spec.position)
    local light = Light.Create()
    light:SetType(LightType.POINT)
    light:SetIntensity(5.0)
    light:SetRadius(spec.radius)
    light:SetCastShadows(false)
    node:AddComponent(light)
    root:AddChild(node)
end
root:Recompose(true)

for path, tex in pairs(owned_textures) do
    scene:AddTexture(tex)
end

local mesh_seen = {}
local material_seen = {}
local clod_keep = {}
for _, spec in ipairs(streamed_specs) do
    local mr = spec.node:GetMeshRender()
    local mesh = spec.mesh or mr:GetMesh()
    spec.mesh = mesh
    if mesh_seen[mesh] then fail("duplicate streamed mesh object for " .. spec.label) end
    mesh_seen[mesh] = true
    mesh:SetName(spec.label .. "_mesh")
    local positions = mesh:GetPositions()
    local tangents = mesh:GetTangents()
    if #tangents > 0 and #tangents < #positions then
        for i = #tangents + 1, #positions do tangents[i] = 0.0 end
        mesh:SetTangents(tangents)
    end
    local lod1 = MeshSimplifier.SimplifyMesh(mesh, {
        lod_count = 1, reduction_ratio = 0.5, target_error = 0.05, method = 0, lock_borders = false,
    }).lod_meshes
    if not lod1 or #lod1 ~= 1 or #lod1[1]:GetPositions() == 0 then
        fail("LOD1 generation for " .. spec.label)
    end
    local lod2 = MeshSimplifier.SimplifyMesh(lod1[1], {
        lod_count = 1, reduction_ratio = 0.5, target_error = 0.05, method = 0, lock_borders = false,
    }).lod_meshes
    if not lod2 or #lod2 ~= 1 or #lod2[1]:GetPositions() == 0 then
        fail("LOD2 generation for " .. spec.label)
    end
    if #lod1[1]:GetPositions() + #lod1[1]:GetIndices() >= #mesh:GetPositions() + #mesh:GetIndices() then
        fail("LOD1 did not reduce " .. spec.label)
    end
    if #lod2[1]:GetPositions() + #lod2[1]:GetIndices() >= #lod1[1]:GetPositions() + #lod1[1]:GetIndices() then
        fail("LOD2 did not reduce " .. spec.label)
    end
    mesh:SetLodMeshes({ lod1[1], lod2[1] }, { 0.5, 0.08 })
    if mesh:GetLodCount() ~= 3 then fail("expected 3 LODs for " .. spec.label) end
    local cluster = ClusterLodTest.Prepare(mesh, ddc)
    if not cluster.ok then fail("cluster preparation for " .. spec.label .. ": " .. tostring(cluster.error)) end
    clod_keep[cluster.key .. ".clod"] = true
    scene:AddMesh(mesh)
    if mr:GetMaterialCount() ~= mesh:GetSubmeshCount() then
        fail(spec.label .. " material/submesh count mismatch")
    end
    for i = 0, mr:GetMaterialCount() - 1 do
        local mat = mr:GetMaterial(i)
        mat:SetName(spec.label .. "_material_" .. tostring(i))
        if not material_seen[mat] then
            scene:AddMaterial(mat)
            material_seen[mat] = true
        end
    end
end

local texture_count = 0
scene:ForEachTexture(function(t) texture_count = texture_count + 1 end)
if texture_count ~= 4 then fail("expected 4 registered textures before save, got " .. texture_count) end

local rs = scene:GetRenderSettings()
rs:SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
rs:ClearChain()
rs:AddEffect("ACES", true)
rs:AddEffect("FXAA", true)

for _, entry in ipairs(CONFIG) do scene:SetConfig(entry[1], entry[2]) end
root:Recompose(true)
if not FileUtil.SaveCompressedFile(scene, FileUtil.GetAbsPath(OUT)) then
    fail("save failed: " .. OUT)
end

local lines = { "{", '    "version": 1,', '    "variables": {' }
for i, entry in ipairs(CONFIG) do
    local comma = i < #CONFIG and "," or ""
    lines[#lines + 1] = string.format('        "%s": "%s"%s', entry[1], entry[2], comma)
end
lines[#lines + 1] = "    }"
lines[#lines + 1] = "}"
lines[#lines + 1] = ""
local fout = io.open(FIXTURE_DIR .. "/streaming_gallery.config.json", "wb")
if not fout then fail("config write failed") end
fout:write(table.concat(lines, "\n"))
fout:close()

-- Drop import-time cluster sidecars for unsimplified meshes that the scene no longer uses.
for _, dir in ipairs({ clod_root, ddc .. "/CL/OD" }) do
    local pipe = io.popen("ls -1 '" .. dir .. "' 2>/dev/null")
    local stale = {}
    if pipe then
        for name in pipe:lines() do
            if name:match("^CLOD_.*%.clod$") and not clod_keep[name] then stale[#stale + 1] = name end
        end
        pipe:close()
    end
    for _, name in ipairs(stale) do os.remove(dir .. "/" .. name) end
end

local stale_mstr = io.popen("find '" .. ddc .. "' -name '*.mstr' -type f ! -newer '" .. marker .. "'")
if stale_mstr then
    local stale = {}
    for path in stale_mstr:lines() do stale[#stale + 1] = path end
    stale_mstr:close()
    for _, path in ipairs(stale) do os.remove(path) end
end
os.remove(marker)

local mstr_count = 0
local mstr_pipe = io.popen("find '" .. ddc .. "' -name '*.mstr' -type f")
if mstr_pipe then
    for _ in mstr_pipe:lines() do mstr_count = mstr_count + 1 end
    mstr_pipe:close()
end
if mstr_count ~= 4 then fail("expected 4 .mstr sidecars, got " .. tostring(mstr_count)) end

print(string.format("setup_streaming_gallery: PASS streamed_meshes=%d textures=%d mstr=%d output=%s",
    #streamed_specs, texture_count, mstr_count, OUT))
