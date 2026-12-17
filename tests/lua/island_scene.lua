-- tests/lua/island_scene.lua - stages an isolated copy of the island scene
-- (and its sibling config) so a test can save engine-wide options without
-- writing into the repository.
--
--   local IslandScene = dofile((arg[0]:match("^(.*[/\\])") or "") .. "island_scene.lua")
--   local scene, config = IslandScene.stage("/tmp/xyz/ocean_island.bin")

local M = {}

local SOURCE = "Projects/ocean/ocean_island.bin"

local function config_path(scene_path)
    return (scene_path:gsub("%.[^./\\]+$", "")) .. ".config.json"
end

local function mkdir(path)
    local windows = package.config:sub(1, 1) == "\\"
    local command = windows
        and 'if not exist "' .. path .. '" mkdir "' .. path .. '"'
        or 'mkdir -p "' .. path .. '"'
    os.execute(command)
end

local function copy(source, target)
    local input = io.open(source, "rb")
    if not input then return false end
    local bytes = input:read("a")
    input:close()
    local output = assert(io.open(target, "wb"))
    output:write(bytes)
    output:close()
    return true
end

function M.read(path)
    local file = io.open(path, "rb")
    if not file then return nil end
    local text = file:read("a")
    file:close()
    return text
end

function M.write_config(path, variables)
    local entries = {}
    for name, value in pairs(variables) do
        entries[#entries + 1] = string.format('"%s": "%s"', name, value)
    end
    table.sort(entries)
    local file = assert(io.open(path, "wb"))
    file:write('{"version": 1, "variables": {' .. table.concat(entries, ", ") .. '}}')
    file:close()
end

-- Copies the island scene and its sibling config to `target`. Returns the
-- staged scene path and its config path.
function M.stage(target)
    local dir = target:match("^(.*)[/\\][^/\\]+$")
    if dir then mkdir(dir) end
    assert(copy(SOURCE, target), "cannot stage " .. SOURCE)
    local config = config_path(target)
    os.remove(config)
    copy(config_path(SOURCE), config)
    return target, config
end

return M
