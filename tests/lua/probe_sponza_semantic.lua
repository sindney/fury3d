local function fail(message)
    io.stderr:write("probe_sponza_semantic FAIL: " .. message .. "\n")
    os.exit(1)
end

local scene = Scene.GetActive()
if not scene then fail("no active Sponza GI scene") end
local root = scene:GetRootNode()
local gi_node = root:FindChildRecursively("GI")
local volume = gi_node and gi_node:GetAdaptiveProbeVolume()
if not volume then fail("GI component missing") end
if volume:GetMinSpacing() ~= 100.0 or volume:GetMaxSpacing() ~= 900.0 then fail("spacing changed") end
if volume:GetSamples() ~= 64 or volume:GetBounces() ~= 2 then fail("bake quality changed") end
if not volume:GetSkyOcclusion() then fail("sky occlusion disabled") end
local asset = volume:GetAsset()
if not asset or not asset:IsValid() then fail("probe asset invalid: " .. volume:GetRuntimeStatus()) end
if asset:GetBrickCount() ~= 678 or asset:GetProbeCount() ~= 20674 or asset:GetInvalidProbeCount() ~= 2173 then
    fail("unexpected baked placement or validity counts")
end
if volume:GetStaleMask() ~= 0 then fail("saved Sponza bake is stale") end
volume:SetDebugMode(1)
if volume:GetStaleMask() ~= 0 then fail("debug mode changed staleness") end
volume:SetDebugMode(0)

local ready, preview = ProbeBaker.Preview(volume)
if not ready then fail("preview: " .. tostring(preview)) end
if preview.bricks ~= asset:GetBrickCount() or preview.probes ~= asset:GetProbeCount() then
    fail("preview and baked placement differ")
end
if preview.atlas_bytes ~= 3594240 or preview.indirection_bytes ~= 6160 then fail("unexpected probe memory budget") end
local inspected, snapshot = ProbeBaker.Inspect(volume)
if not inspected then fail("inspect: " .. tostring(snapshot)) end
if snapshot.triangles ~= 227338 or snapshot.materials ~= 23 then
    fail("full-detail opaque snapshot or dynamic exclusion changed")
end

for _, name in ipairs({ "Camera_Open", "Camera_Overview", "Camera_Covered", "Camera_Seam", "Camera_ThinWall", "Camera_Receivers" }) do
    if not root:FindChildRecursively(name) then fail("missing camera: " .. name) end
end
local static_node = root:FindChildRecursively("StaticReceiver")
local dynamic_node = root:FindChildRecursively("DynamicReceiver")
if not static_node or not dynamic_node then fail("receiver pair missing") end
if static_node:GetMeshRender():GetMesh() ~= dynamic_node:GetMeshRender():GetMesh() then fail("receiver meshes differ") end
if static_node:GetMeshRender():GetMaterial(0) ~= dynamic_node:GetMeshRender():GetMaterial(0) then
    fail("receiver materials differ")
end
if not dynamic_node:GetBodySetup() or dynamic_node:GetBodySetup():GetMotionType() ~= 1 then
    fail("dynamic receiver is not dynamic physics content")
end

local texture_count = 0
scene:ForEachTexture(function(texture)
    local path = texture:GetFilePath()
    if path:sub(1, 7) == "Engine/" then return end
    local file = io.open("Projects/sponza_gi/" .. path, "rb")
    if not file then fail("missing generated texture: " .. path) end
    file:close()
    texture_count = texture_count + 1
end)
if texture_count ~= 25 then fail("expected 25 generated textures, got " .. texture_count) end
print(string.format("probe_sponza_semantic: OK hash=%s bricks=%d probes=%d invalid=%d atlas=%d indirection=%d",
    asset:GetContentHash(), asset:GetBrickCount(), asset:GetProbeCount(), asset:GetInvalidProbeCount(),
    preview.atlas_bytes, preview.indirection_bytes))
