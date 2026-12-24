local function fail(message)
    io.stderr:write("probe_streaming_bake FAIL: " .. message .. "\n")
    os.exit(1)
end

local directory = arg and arg[1]
if not directory then fail("expected artifact directory") end
os.execute("mkdir -p '" .. directory .. "'")
local configured, configure_error = Streaming.Configure(true)
if not configured then fail("streaming configure: " .. tostring(configure_error)) end
local scene = Importer.LoadScene("../tests/lua/_fixtures/streaming_gallery/streaming_gallery.bin")
if not scene then fail("cannot reload scene with streaming enabled") end
Scene.SetActive(scene)

local source_node
local function walk(node)
    if source_node then return end
    local render = node:GetMeshRender()
    if render then
        local mesh = render:GetMesh()
        if mesh and mesh:IsStreamed() then source_node = node end
    end
    for i = 0, node:GetChildCount() - 1 do walk(node:GetChildAt(i)) end
end
walk(scene:GetRootNode())
if not source_node then fail("no streamed mesh node") end
local bounds = source_node:GetWorldAABB()
local min = bounds:GetMin()
local max = bounds:GetMax()
local size = max - min
local spacing = math.max(size.x, size.y, size.z, 1.0)
local node = SceneNode.Create("ProbeStreamingGI")
local volume = AdaptiveProbeVolume.Create()
volume:SetBounds(min - Vector4(1.0, 1.0, 1.0), max + Vector4(1.0, 1.0, 1.0))
volume:SetMinSpacing(spacing)
volume:SetMaxSpacing(spacing)
volume:SetSamples(16)
volume:SetBounces(0)
volume:SetDilationIterations(0)
volume:SetAssetPath("ProbeVolumes/low.apv")
node:AddComponent(volume)
scene:GetRootNode():AddChild(node)

local function config_values()
    local config = Streaming.GetConfig()
    return config.pool_mib, config.texture_pool_mib, config.mesh_pool_mib,
        config.separate_pools, config.force_full_detail
end
local function check_config(pool, texture, mesh, separate, forced)
    local a, b, c, d, e = config_values()
    if a ~= pool or b ~= texture or c ~= mesh or d ~= separate or e ~= forced then
        fail("bake changed streaming configuration")
    end
end

Streaming.ResizePools(false, 0, 0, 0)
Streaming.Flush(false)
local pool, texture, mesh, separate, forced = config_values()
local preview_ok, preview = ProbeBaker.Preview(volume)
if not preview_ok then fail("low-residency preview: " .. tostring(preview)) end
local ok, low = ProbeBaker.Bake(volume, 16, 0, 1, directory .. "/low.apv")
if not ok then fail("low-residency bake: " .. tostring(low)) end
check_config(pool, texture, mesh, separate, forced)
if preview.bricks ~= low.bricks or preview.probes ~= low.probes then
    fail("preview and bake placement differ")
end

Streaming.ResizePools(false, 1024, 1024, 1024)
Streaming.Flush(true)
pool, texture, mesh, separate, forced = config_values()
local full_ok, full = ProbeBaker.Bake(volume, 16, 0, 1, directory .. "/full.apv")
if not full_ok then fail("full-residency bake: " .. tostring(full)) end
check_config(pool, texture, mesh, separate, forced)
if low.hash ~= full.hash then
    fail("residency changed asset hash: " .. low.hash .. " vs " .. full.hash)
end
if low.bricks ~= full.bricks or low.probes ~= full.probes then
    fail("residency changed placement")
end
print("probe_streaming_bake: OK hash=" .. low.hash .. " bricks=" .. low.bricks .. " probes=" .. low.probes)
Streaming.Shutdown()
