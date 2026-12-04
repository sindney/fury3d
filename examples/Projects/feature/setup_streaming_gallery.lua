local OUT = "Projects/feature/streaming_gallery.bin"

local function fail(message)
    io.stderr:write("setup_streaming_gallery FAIL: " .. message .. "\n")
    os.exit(1)
end

local function copy_file(source, target)
    local input = io.open(source, "rb")
    if not input then return false end
    local bytes = input:read("a")
    input:close()
    local output = io.open(target, "wb")
    if not output then return false end
    output:write(bytes)
    output:close()
    return true
end

local scene = Scene.GetActive()
if not scene then fail("no active feature scene") end
local root = scene:GetRootNode()
local first_merged_child = root:GetChildCount()
local sponza = Importer.LoadScene("Projects/samples/sponza/Sponza.bin")
if not sponza then fail("Sponza load") end
if Importer.MergeInto(scene, sponza) < 1 then fail("Sponza merge") end
for i = first_merged_child, root:GetChildCount() - 1 do
    local child = root:GetChildAt(i)
    child:SetLocalPosition(Vector4(4000.0, 0.0, 0.0, 1.0))
    child:Recompose(false)
end

local generated = 0
local ddc = os.getenv("FURY_DDC") or "DDC"
scene:ForEachMesh(function(mesh)
    if mesh:IsSkinnedMesh() or mesh:GetLodCount() > 1 then return end
    local positions = mesh:GetPositions()
    local tangents = mesh:GetTangents()
    if #tangents > 0 and #tangents < #positions then
        for i = #tangents + 1, #positions do tangents[i] = 0.0 end
        mesh:SetTangents(tangents)
    end
    local simplified = MeshSimplifier.SimplifyMesh(mesh, {
        lod_count = 2, reduction_ratio = 0.5, target_error = 0.1, method = 0,
    })
    if not simplified.lod_meshes or #simplified.lod_meshes == 0 then
        fail("LOD generation for " .. mesh:GetName())
    end
    mesh:SetLodMeshes(simplified.lod_meshes, simplified.thresholds)
    local cluster = ClusterLodTest.Prepare(mesh, ddc)
    if not cluster.ok then fail("cluster preparation for " .. mesh:GetName()) end
    generated = generated + 1
end)
if generated ~= 4 then fail("expected four streamed meshes, got " .. tostring(generated)) end

if not FileUtil.SaveByExtension(scene, OUT) then fail("gallery save") end
scene:ForEachTexture(function(texture)
    local path = texture:GetFilePath()
    local source = "Projects/samples/sponza/" .. path
    local probe = io.open(source, "rb")
    if probe then
        probe:close()
        if not copy_file(source, "Projects/feature/" .. path) then fail("texture copy " .. path) end
    end
end)
print(string.format("setup_streaming_gallery: PASS meshes=%d output=%s", generated, OUT))
