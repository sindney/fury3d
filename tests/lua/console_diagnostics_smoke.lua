local function execute(line)
    local status, text = Console.Execute(line)
    assert(status == "success", line .. ": " .. tostring(text))
    return text
end

local function output_text()
    return table.concat(Console.GetOutput(), "\n")
end

local function assert_same(first, second, label)
    if first == second then return end
    local limit = math.max(#first, #second)
    for index = 1, limit do
        if first:sub(index, index) ~= second:sub(index, index) then
            print(label .. " first difference at " .. index)
            print("FIRST: " .. first:sub(math.max(1, index - 120), index + 240))
            print("SECOND: " .. second:sub(math.max(1, index - 120), index + 240))
            break
        end
    end
    error(label)
end

local status, text = Console.Execute("stat engine")
assert(status == "error" and text:find("requires GUI support", 1, true), text)
assert(execute("help stat streaming"):find("Streaming live metrics", 1, true))
local stat_list = execute("console.list stat stat")
for _, name in ipairs({"stat streaming", "stat rendering", "stat pak", "stat engine", "stat memory"}) do
    assert(stat_list:find(name, 1, true), name)
end
local dump_list = execute("console.list dump dump")
for _, name in ipairs({"dump memory", "dump streaming", "dump pak", "dump cluster"}) do
    assert(dump_list:find(name, 1, true), name)
end
local cluster_status, cluster_text = Console.Execute("dump cluster")
assert(cluster_status == "success" or (cluster_status == "error" and cluster_text:find("active scene and pipeline", 1, true)), cluster_text)

Console.ClearOutput()
execute("dump memory")
local memory_first = output_text()
Console.ClearOutput()
execute("dump memory")
local memory_second = output_text()
assert_same(memory_first, memory_second, "dump memory is not deterministic")
assert(memory_first:find("Textures", 1, true))
assert(memory_first:find("Static Meshes", 1, true))
assert(memory_first:find("Skeletal Meshes", 1, true))
assert(memory_first:find("(none)", 1, true))

Console.ClearOutput()
execute("dump streaming")
local streaming_first = output_text()
Console.ClearOutput()
execute("dump streaming")
local streaming_second = output_text()
assert_same(streaming_first, streaming_second, "dump streaming is not deterministic")
assert(streaming_first:find("[dump streaming] config", 1, true))

Console.ClearOutput()
execute("dump pak")
local pak_first = output_text()
Console.ClearOutput()
execute("dump pak")
local pak_second = output_text()
assert_same(pak_first, pak_second, "dump pak is not deterministic")
assert(pak_first:find("[dump pak]", 1, true))

print("OK: stat discovery, headless errors, and deterministic dump snapshots")
os.exit(0)
