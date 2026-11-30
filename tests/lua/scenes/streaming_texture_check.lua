local PREFIX = "streaming_texture_check_"
local SCENE = PREFIX .. "scene.json"
local formats = { 131, 132, 137, 138, 141, 143, 145, 146 }
local files = { SCENE }

local function fail(message)
    io.stderr:write("streaming_texture_check FAIL: " .. message .. "\n")
    os.exit(1)
end

local function u32(value)
    return string.char(value % 256, math.floor(value / 256) % 256,
        math.floor(value / 65536) % 256, math.floor(value / 16777216) % 256)
end

local function u64(value)
    local out = {}
    for i = 0, 7 do out[#out + 1] = string.char(math.floor(value / (256 ^ i)) % 256) end
    return table.concat(out)
end

local function block_bytes(format)
    return (format == 131 or format == 132) and 8 or 16
end

local function make_ktx2(format, size)
    local levels = math.floor(math.log(size) / math.log(2)) + 1
    local level_size = block_bytes(format)
    local index_size = 80 + levels * 24
    local offset = index_size
    local offsets = {}
    local lengths = {}
    for level = levels - 1, 0, -1 do
        local dimension = math.max(1, math.floor(size / (2 ^ level)))
        local length = math.ceil(dimension / 4) * math.ceil(dimension / 4) * level_size
        offsets[level] = offset
        lengths[level] = length
        offset = offset + length
    end
    local bytes = { "\171KTX 20\187\13\10\26\10", u32(format), u32(1), u32(size), u32(size),
        u32(0), u32(0), u32(1), u32(levels), u32(0), string.rep("\0", 32) }
    for level = 0, levels - 1 do
        bytes[#bytes + 1] = u64(offsets[level]) .. u64(lengths[level]) .. u64(lengths[level])
    end
    for level = levels - 1, 0, -1 do
        bytes[#bytes + 1] = string.rep(string.char((format + level * 37) % 256), lengths[level])
    end
    local path = PREFIX .. tostring(format) .. "_" .. tostring(size) .. ".ktx2"
    local file = assert(io.open(path, "wb"))
    file:write(table.concat(bytes))
    file:close()
    files[#files + 1] = path
    return path
end

local texture_paths = {}
for _, format in ipairs(formats) do texture_paths[#texture_paths + 1] = make_ktx2(format, 256) end
texture_paths[#texture_paths + 1] = make_ktx2(145, 32)
texture_paths[#texture_paths + 1] = "../tests/lua/_fixtures/terrain_mini/rock.png"

local function write_scene()
    local records = {}
    for i, path in ipairs(texture_paths) do
        records[#records + 1] = string.format(
            '{"name":"texture_%d","path":"%s","srgb":false,"mipmap":true}', i, path)
    end
    records[#records + 1] = string.format(
        '{"name":"duplicate","path":"%s","srgb":false,"mipmap":true}', texture_paths[1])
    local json = '{"version":3,"name":"streaming_texture_check","textures":[' .. table.concat(records, ",")
        .. '],"materials":[],"meshes":[],"nodes":{"name":"RootNode","pos":[0,0,0,1],"rot":[0,0,0,1],"scl":[1,1,1,1],"components":[],"childs":[]}}'
    local scene_file = assert(io.open(SCENE, "w"))
    scene_file:write(json)
    scene_file:close()
end
write_scene()

local function cleanup()
    for _, path in ipairs(files) do os.remove(path) end
end

local function load_scene()
    Scene.SetActive(Scene.Create("streaming_texture_check", "", OcTree.Create()))
    if not Scene.LoadActive(SCENE) then fail("scene load") end
    return Scene.GetActive()
end

local function streamed_textures(scene)
    local out = {}
    scene:ForEachTexture(function(texture)
        if texture:IsStreamed() then out[#out + 1] = texture end
    end)
    table.sort(out, function(a, b) return a:GetFilePath() < b:GetFilePath() end)
    return out
end

local function check_complete(texture, residency, label)
    if not residency.base_ready then fail(label .. " base not ready") end
    if not residency.rhi_width or not residency.rhi_mip_levels then fail(label .. " missing RHI metadata") end
    if residency.sampler_base_mip ~= 0 or residency.sampler_max_mip ~= residency.rhi_mip_levels - 1 then
        fail(label .. " sampler range")
    end
    if not texture:GetFilePath():match("%.ktx2$") then
        if residency.rhi_width ~= residency.source_width or residency.rhi_height ~= residency.source_height then
            fail(label .. " ordinary dimensions")
        end
        return
    end
    local scale = 2 ^ residency.resident_finest
    local expected_width = math.max(1, math.floor(residency.source_width / scale))
    local expected_height = math.max(1, math.floor(residency.source_height / scale))
    if residency.rhi_width ~= expected_width or residency.rhi_height ~= expected_height then
        fail(label .. " resident dimensions")
    end
    local full_levels = math.floor(math.log(math.max(residency.source_width, residency.source_height)) / math.log(2)) + 1
    if residency.rhi_mip_levels ~= full_levels - residency.resident_finest then
        fail(label .. " mip prefix length: rhi=" .. tostring(residency.rhi_mip_levels)
            .. " full=" .. tostring(full_levels) .. " finest=" .. tostring(residency.resident_finest))
    end
end

local scene
local textures = {}
local bases = {}
local expected_promotions = 0
local function on_init()
    if Engine.GetRhiBackend() == "opengl" then
        local supported = {}
        for _, path in ipairs(texture_paths) do
            if not path:match("_143_") and not path:match("_145_") and not path:match("_146_") then
                supported[#supported + 1] = path
            end
        end
        texture_paths = supported
        write_scene()
    end
    for _, path in ipairs(texture_paths) do
        if path:match("_256%.ktx2$") then expected_promotions = expected_promotions + 2 end
    end
    scene = load_scene()
    textures = streamed_textures(scene)
    if #textures ~= #texture_paths then fail("canonical texture count") end
    for _, texture in ipairs(textures) do
        if not texture:IsContentValid() or texture:IsResident() then fail("metadata shell state") end
    end

    Streaming.Flush(false)
    local counters = Streaming.GetCounters()
    if counters.requests ~= #texture_paths or counters.failures ~= 0 then fail("base requests") end
    for i, texture in ipairs(textures) do
        local residency = Streaming.GetTextureResidency(texture)
        check_complete(texture, residency, "base " .. tostring(i))
        bases[i] = residency.resident_finest
    end

    Streaming.Flush(true)
    counters = Streaming.GetCounters()
    if counters.promotions ~= expected_promotions then fail("initial promotions: " .. tostring(counters.promotions)) end
    for i, texture in ipairs(textures) do
        local residency = Streaming.GetTextureResidency(texture)
        if residency.resident_finest ~= 0 then fail("full detail " .. tostring(i)) end
        check_complete(texture, residency, "full " .. tostring(i))
    end

    Engine.SetTime(1000.0)
    Streaming.ResizePools(false, 0, 0, 0)
    Streaming.Flush(false)
    counters = Streaming.GetCounters()
    if counters.evictions ~= expected_promotions then fail("evictions: " .. tostring(counters.evictions)) end
    if not Streaming.GetPoolStats("texture").over_budget then fail("mandatory over-budget state") end
    for i, texture in ipairs(textures) do
        local residency = Streaming.GetTextureResidency(texture)
        if residency.resident_finest ~= bases[i] then fail("base fallback " .. tostring(i)) end
        check_complete(texture, residency, "evicted " .. tostring(i))
    end

    Streaming.ResizePools(false, 512, 256, 256)
    Streaming.Flush(true)
    counters = Streaming.GetCounters()
    if counters.promotions ~= expected_promotions * 2 or counters.failures ~= 0 or counters.upload_failures ~= 0 then
        fail("reload counters")
    end
    for i, texture in ipairs(textures) do
        local residency = Streaming.GetTextureResidency(texture)
        if residency.resident_finest ~= 0 then fail("reload detail " .. tostring(i)) end
        check_complete(texture, residency, "reload " .. tostring(i))
    end

    local old_generation = Streaming.GetTextureResidency(textures[1]).generation
    textures = {}
    scene:Clear()
    scene = nil
    collectgarbage("collect")
    scene = load_scene()
    Streaming.Pump()
    local pending = streamed_textures(scene)
    local pending_generation = Streaming.GetTextureResidency(pending[1]).generation
    if pending_generation <= old_generation then fail("generation did not advance") end
    textures = {}
    pending = {}
    scene:Clear()
    scene = nil
    collectgarbage("collect")
    scene = load_scene()
    Streaming.Flush(false)
    textures = streamed_textures(scene)
    if Streaming.GetTextureResidency(textures[1]).generation <= pending_generation then
        fail("reused-path generation did not advance")
    end
    for i, texture in ipairs(textures) do
        check_complete(texture, Streaming.GetTextureResidency(texture), "generation reuse " .. tostring(i))
    end
    counters = Streaming.GetCounters()
    if counters.cancellations == 0 and counters.stale_results == 0 then fail("pending replacement was not invalidated") end
    if not Streaming.IsIdle() then fail("final idle") end

    print(string.format("streaming_texture_check PASS textures=%d requests=%d promotions=%d evictions=%d stale=%d cancellations=%d",
        #textures, counters.requests, counters.promotions, counters.evictions,
        counters.stale_results, counters.cancellations))
    cleanup()
    Window.Close()
end

Engine.run({ on_init = on_init }, { max_fps = 0 })
