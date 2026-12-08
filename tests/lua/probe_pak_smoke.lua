local function fail(message)
    io.stderr:write("probe_pak_smoke FAIL: " .. message .. "\n")
    os.exit(1)
end

local expected_hash = arg and arg[1]
local expected_second_hash = arg and arg[2] or expected_hash
local scene = Scene.GetActive()
if not scene then fail("no active packaged scene") end
for _, name in ipairs({"GI", "Second"}) do
    local node = scene:GetRootNode():FindChildRecursively(name)
    local volume = node and node:GetAdaptiveProbeVolume()
    if not volume then fail(name .. " component missing") end
    local asset = volume:GetAsset()
    if not asset or not asset:IsValid() then fail(name .. " packaged asset did not load") end
    if asset:GetBrickCount() ~= 1 or asset:GetProbeCount() ~= 64 then fail(name .. " asset counts changed") end
    local wanted_hash = name == "GI" and expected_hash or expected_second_hash
    if wanted_hash and asset:GetContentHash() ~= wanted_hash then fail(name .. " asset hash changed") end
    if volume:GetRuntimeStatus() ~= "current" then fail(name .. " packaged asset is not current") end
    if io.open("ProbeVolumes/" .. (name == "GI" and "gi.apv" or "second.apv"), "rb") then
        fail("isolation test has a loose probe asset")
    end
end
print("probe_pak_smoke: OK")
