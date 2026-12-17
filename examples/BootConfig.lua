-- BootConfig.lua - applies a boot scene's config before Engine.run.
--
-- Startup-read-only settings (r.rhi, r.renderThread) are resolved when
-- the device is created, so a game reads its boot scene's sibling config
-- here and applies it with Console.SetStartup. Runtime-capable entries are
-- applied again from the file when the scene loads.
--
--   local BootConfig = dofile("BootConfig.lua")
--   BootConfig.apply("Projects/ocean/ocean_island.bin")

local M = {}

function M.apply(scene_path)
    if not scene_path or scene_path == "" then return end
    local config = Scene.ReadConfig(scene_path)
    for _, name in ipairs({ "r.rhi", "r.renderthread" }) do
        if config[name] ~= nil then
            local status, text = Console.SetStartup(name, config[name])
            if status ~= "success" then
                print("BootConfig: " .. tostring(text))
            end
        end
    end
end

return M
