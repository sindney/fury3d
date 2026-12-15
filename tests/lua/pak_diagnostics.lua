local mounted, mount_error = AssetBackend.MountPak("/tmp/fury-feature-diagnostics.pak")
assert(mounted, mount_error)
local status, text = Console.Execute("dump pak")
assert(status == "success", text)
assert(text:find("1 paks", 1, true), text)
local output = table.concat(Console.GetOutput(), "\n")
assert(output:find("path=/tmp/fury-feature-diagnostics.pak", 1, true), output)
assert(output:find("uncompressed=", 1, true), output)

local frame = 0
local function on_update()
    frame = frame + 1
    if frame == 1 then
        assert(Console.Execute("stat pak") == "success")
    elseif frame >= 3 then
        Window.Close()
    end
end
Engine.run({ on_init = function() end, on_update = on_update }, { max_fps = 0 })
print("OK: mounted pak diagnostics")
