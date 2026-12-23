-- verify_tank_cluster.lua - reload the fixture and check the invariants the
-- cluster tests depend on: six TankGroup children sharing the Tank.005 mesh
-- (3 submeshes / 22163 triangles), kept transforms identical to the feature
-- scene, ground/light/camera present, HDR/CSM config, and unchanged cluster
-- topology (Tank.005: 251 leaf clusters; Ground: 27).
--
--   ./fury exec ../tests/lua/_fixtures/tank_cluster/tank_cluster.bin tests/lua/_fixtures/tank_cluster/verify_tank_cluster.lua

local function fail(msg)
    io.stderr:write("verify_tank_cluster FAIL: " .. msg .. "\n")
    os.exit(1)
end

local function out(s) io.write(s .. "\n") end

local function find_node(node, want)
    if node:GetName() == want then return node end
    for i = 0, node:GetChildCount() - 1 do
        local hit = find_node(node:GetChildAt(i), want)
        if hit then return hit end
    end
    return nil
end

local donor = Importer.LoadScene("../tests/lua/_fixtures/tank_cluster/tank_cluster.bin")
if not donor then fail("feature scene failed to load") end
local fixture = Importer.LoadScene("../tests/lua/_fixtures/tank_cluster/tank_cluster.bin")
if not fixture then fail("fixture failed to load") end

local function local_matrix_text(node)
    local p = node:GetLocalPosition()
    local s = node:GetLocalScale()
    return string.format("%s pos=(%.6f,%.6f,%.6f) scale=%.6f", node:GetName(), p.x, p.y, p.z, s.x)
end

for _, name in ipairs({ "TankGroup", "Ground", "Sun", "KeySpot", "MainCamera" }) do
    local a = find_node(donor:GetRootNode(), name)
    local b = find_node(fixture:GetRootNode(), name)
    if not a then fail("donor missing " .. name) end
    if not b then fail("fixture missing " .. name) end
    local pa, pb = a:GetLocalPosition(), b:GetLocalPosition()
    if math.abs(pa.x - pb.x) > 1e-4 or math.abs(pa.y - pb.y) > 1e-4 or math.abs(pa.z - pb.z) > 1e-4 then
        fail(name .. " position drifted: " .. local_matrix_text(a) .. " vs " .. local_matrix_text(b))
    end
    if a:GetChildCount() ~= b:GetChildCount() then
        fail(name .. " child count " .. b:GetChildCount() .. " != donor " .. a:GetChildCount())
    end
end
out("verify_tank_cluster: keeper transforms and child counts match the reference scene")

local tank_group = find_node(fixture:GetRootNode(), "TankGroup")
if not tank_group then fail("TankGroup missing") end
if tank_group:GetChildCount() ~= 6 then fail("TankGroup children = " .. tank_group:GetChildCount() .. ", want 6") end
local shared_name, shared_submeshes = nil, nil
for i = 0, tank_group:GetChildCount() - 1 do
    local child = tank_group:GetChildAt(i)
    local mr = child:GetMeshRender()
    if not mr then fail("tank child without mesh render: " .. child:GetName()) end
    local mesh = mr:GetMesh()
    if not mesh then fail("tank child without mesh: " .. child:GetName()) end
    if not shared_name then
        shared_name = mesh:GetName()
        shared_submeshes = mesh:GetSubmeshCount()
        if shared_name ~= "Tank.005" then fail("shared mesh is " .. shared_name .. ", want Tank.005") end
        if shared_submeshes ~= 3 then fail("shared mesh submeshes = " .. shared_submeshes .. ", want 3") end
    elseif mesh:GetName() ~= shared_name or mesh:GetSubmeshCount() ~= shared_submeshes then
        fail(child:GetName() .. " does not share " .. shared_name)
    end
    if mr:GetMaterialCount() ~= 3 then
        fail(child:GetName() .. " materials = " .. mr:GetMaterialCount() .. ", want 3")
    end
end
out("verify_tank_cluster: six TankGroup children share " .. shared_name ..
    " (" .. shared_submeshes .. " submeshes, 3 materials each)")

local mesh_count = 0
local tank_mesh, ground_mesh
fixture:ForEachMesh(function(m)
    mesh_count = mesh_count + 1
    if m:GetName() == "Tank.005" then tank_mesh = m end
    if m:GetName() == "Ground" then ground_mesh = m end
end)
if mesh_count ~= 2 then fail("fixture meshes = " .. mesh_count .. ", want 2") end
if not tank_mesh then fail("Tank.005 mesh not registered in fixture scene") end
if not ground_mesh then fail("Ground mesh not registered in fixture scene") end

local tank_report = ClusterLodTest.BuildShared({ tank_mesh })
if not tank_report.ok then fail("tank cluster build: " .. tostring(tank_report.error)) end
if tank_report.source_triangle_count ~= 22163 then
    fail("Tank.005 triangles = " .. tank_report.source_triangle_count .. ", want 22163")
end
if tank_report.leaf_cluster_count ~= 251 then
    fail("Tank.005 leaf clusters = " .. tank_report.leaf_cluster_count .. ", want 251")
end
local ground_report = ClusterLodTest.BuildShared({ ground_mesh })
if not ground_report.ok then fail("ground cluster build: " .. tostring(ground_report.error)) end
if ground_report.source_triangle_count ~= 1682 or ground_report.leaf_cluster_count ~= 27 then
    fail("Ground tris/clusters = " .. ground_report.source_triangle_count .. "/" ..
        ground_report.leaf_cluster_count .. ", want 1682/27")
end
out("verify_tank_cluster: cluster topology unchanged (Tank.005 251 leaves/22163 tris, Ground 27/1682)")
out(string.format("verify_tank_cluster: leaf totals selected=%d triangles=%d",
    6 * tank_report.leaf_cluster_count + ground_report.leaf_cluster_count,
    6 * tank_report.source_triangle_count + ground_report.source_triangle_count))

local rs = fixture:GetRenderSettings()
if rs:GetPipelinePath() ~= "Resource/Pipeline/DeferredLightingPBR.json" then
    fail("pipeline path = " .. rs:GetPipelinePath())
end
if fixture:GetConfig("r.hdr") ~= "1" or fixture:GetConfig("r.csm") ~= "1" then
    fail("fixture lost HDR/CSM config")
end
for _, key in ipairs({ "diffuse_texture" }) do
    local ground_mat = find_node(fixture:GetRootNode(), "Ground"):GetMeshRender():GetMaterial(0)
    if not ground_mat:GetTexture(key) then fail("ground material lost its " .. key) end
end
out("verify_tank_cluster: HDR/CSM config, pipeline path and textures intact")
out("verify_tank_cluster: OK")
