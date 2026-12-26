-- Headless supported/active RHI query probe.
-- Usage: fury exec <scene> d3d12_backend_list.lua <result_file> [expected_csv]
--        furye-cli exec-script d3d12_backend_list.lua <result_file> [expected_csv]

local out_path = arg and arg[1]
local expected = arg and arg[2] or ""
local supported = table.concat(Engine.GetSupportedRhiBackends(), ",")
local active = Engine.GetRhiBackend()

if out_path and out_path ~= "" then
    local f = assert(io.open(out_path, "w"))
    f:write("supported=" .. supported .. "\nactive=" .. active .. "\n")
    f:close()
end

if expected ~= "" and supported ~= expected then
    error("expected supported list '" .. expected .. "', got '" .. supported .. "'")
end
