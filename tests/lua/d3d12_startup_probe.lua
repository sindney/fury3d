-- Windowed startup RHI selection/fallback probe (launcher path).
-- Env:
--   FURY_SELECTION_EXPECT_ACTIVE     expected Engine.GetRhiBackend() value
--   FURY_SELECTION_EXPECT_SUPPORTED  expected GetSupportedRhiBackends CSV
--   FURY_SELECTION_LUA_RHI           optional Engine.run { rhi = ... } value
--   FURY_SELECTION_STARTUP_RRHI      optional Console.SetStartup("r.rhi", ...) value
--   FURY_SELECTION_RESULT            required result key=value output path

local expect_active = os.getenv("FURY_SELECTION_EXPECT_ACTIVE") or "opengl"
local expect_supported = os.getenv("FURY_SELECTION_EXPECT_SUPPORTED") or ""
local lua_rhi = os.getenv("FURY_SELECTION_LUA_RHI") or ""
local startup_rrhi = os.getenv("FURY_SELECTION_STARTUP_RRHI") or ""
local result_path = os.getenv("FURY_SELECTION_RESULT") or ""

local startup_set_ok = true
if startup_rrhi ~= "" then
    local status, text = Console.SetStartup("r.rhi", startup_rrhi)
    startup_set_ok = (status == "success")
end

local ran = false
local active = "none"
local supported = ""
local frames = 0

Engine.run({
    on_init = function()
        active = Engine.GetRhiBackend()
        supported = table.concat(Engine.GetSupportedRhiBackends(), ",")
        ran = true
        local f = assert(io.open(result_path, "w"))
        f:write("active=" .. active .. "\nsupported=" .. supported .. "\n")
        f:close()
    end,
    on_update = function()
        Window.Close()
        frames = frames + 1
        if frames >= 3 then
            local ok_now = active == expect_active and startup_set_ok
                and (expect_supported == "" or supported == expect_supported)
            if not ok_now then
                os.exit(1)
            end
            os.exit(0)
        end
    end,
}, {
    rhi = lua_rhi ~= "" and lua_rhi or nil,
    render_thread = false,
    max_fps = 60,
})

local ok = ran and startup_set_ok and active == expect_active
if expect_supported ~= "" and supported ~= expect_supported then
    ok = false
end
if not ok then
    error(string.format("startup selection mismatch: ran=%s active=%s supported=%s",
        tostring(ran), tostring(active), tostring(supported)))
end
