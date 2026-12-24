local function fail(message)
    io.stderr:write("streaming_disabled FAIL: " .. message .. "\n")
    os.exit(1)
end

local scene = Scene.GetActive()
if not scene then fail("no active scene") end
if Streaming.GetConfig() ~= nil then fail("streaming manager should not be active in fury exec") end
local streamed_lods = 0
local mesh_count = 0
local total_meshes = 0
scene:ForEachMesh(function(mesh)
    total_meshes = total_meshes + 1
    if mesh:IsStreamed() then fail("mesh remained streamed in immediate mode") end
    if mesh:GetLodCount() > 1 then
        mesh_count = mesh_count + 1
        if mesh:GetLodCount() ~= 3 then fail("expected 3 LODs per streamed mesh, got " .. tostring(mesh:GetLodCount())) end
        for lod = 0, mesh:GetLodCount() - 1 do
            if #mesh:GetLodMesh(lod):GetPositions() == 0 then fail("empty immediate LOD " .. tostring(lod)) end
            streamed_lods = streamed_lods + 1
        end
    end
end)
if total_meshes ~= 5 or mesh_count ~= 4 or streamed_lods ~= 12 then
    fail("expected 5 total/4 multi-LOD meshes and 12 full LODs, got "
        .. tostring(total_meshes) .. "/" .. tostring(mesh_count) .. "/" .. tostring(streamed_lods))
end
local textures = 0
scene:ForEachTexture(function(texture)
    if not texture:IsContentValid() then fail("invalid immediate texture") end
    textures = textures + 1
end)
if textures ~= 4 then fail("expected 4 textures, got " .. tostring(textures)) end
print(string.format("streaming_disabled PASS meshes=%d lods=%d textures=%d", mesh_count, streamed_lods, textures))
