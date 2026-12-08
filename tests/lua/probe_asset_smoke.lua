local function fail(message)
    io.stderr:write("probe_asset_smoke FAIL: " .. message .. "\n")
    os.exit(1)
end

local directory = arg and arg[1]
local expected_hash = arg and arg[2]
if not directory then fail("expected artifact directory") end
local scene_path = directory .. "/probe_scene.json"
local scene = Scene.GetActive()
if not scene then fail("no active scene") end
local gi_node = scene:GetRootNode():FindChildRecursively("GI")
local gi = gi_node and gi_node:GetAdaptiveProbeVolume()
if not gi then fail("GI component missing") end
local asset = gi:GetAsset()
if not asset or not asset:IsValid() then fail("GI asset did not load without RHI") end
if asset:GetBrickCount() ~= 1 or asset:GetProbeCount() ~= 64 then fail("GI asset counts changed") end
if expected_hash and asset:GetContentHash() ~= expected_hash then
    fail("GI asset hash " .. asset:GetContentHash() .. " does not match " .. expected_hash)
end
if gi:GetRuntimeStatus() ~= "current" then fail("GI asset is not current") end
if expected_hash then
    local baked, stats = ProbeBaker.Bake(gi, 32, 1, 1, "ProbeVolumes/inprocess.apv")
    if not baked then fail("in-process bake failed: " .. tostring(stats)) end
    if stats.hash ~= expected_hash then fail("CLI and in-process hashes differ") end
    gi:SetAssetPath("ProbeVolumes/gi.apv")
    if not gi:GetAsset() then fail("cannot restore CLI asset after in-process bake") end
    local previous_hash = gi:GetAsset():GetContentHash()
    local job = ProbeBaker.Start(gi, 32, 1, 4, "ProbeVolumes/gi.apv")
    if not job then fail("cannot start asynchronous bake") end
    job:Cancel()
    job:Wait()
    if job:Integrate() then fail("cancelled bake published an asset") end
    if gi:GetAsset():GetContentHash() ~= previous_hash then fail("cancellation replaced the previous asset") end
    gi:SetSamples(99)
    if gi:GetStaleMask() ~= 32 or gi:GetRuntimeStatus() ~= "stale" then fail("quality edit did not mark stale") end
    gi:SetDebugMode(4)
    if gi:GetStaleMask() ~= 32 then fail("debug edit changed stale categories") end
    gi:SetAssetPath("")
    gi:SetAssetPath("ProbeVolumes/gi.apv")
    if gi:GetRuntimeStatus() ~= "current" then fail("asset did not recover for staleness fixture") end
    gi_node:SetLocalPosition(100.0, 0.0, 0.0)
    gi_node:Recompose(false)
    if gi:GetStaleMask() ~= 2 then fail("volume transform did not mark transform category") end
    gi_node:SetLocalPosition(0.0, 0.0, 0.0)
    gi_node:Recompose(false)
    if gi:GetRuntimeStatus() ~= "current" then fail("restored volume transform remained stale") end
    local light_node = SceneNode.Create("ProbeStaleLight")
    light_node:AddComponent(Light.Create())
    scene:GetRootNode():AddChild(light_node)
    if not FileUtil.SaveByExtension(scene, directory .. "/stale.json") then fail("stale scene save failed") end
    if (gi:GetStaleMask() & 8) == 0 or gi:GetRuntimeStatus() ~= "stale" then
        fail("save did not detect changed lights: mask=" .. gi:GetStaleMask() .. " status=" .. gi:GetRuntimeStatus())
    end
    scene:GetRootNode():RemoveChild(light_node)
    gi:SetAssetPath("")
    gi:SetAssetPath("ProbeVolumes/gi.apv")
end

local second_node = scene:GetRootNode():FindChildRecursively("Second")
local second = second_node and second_node:GetAdaptiveProbeVolume()
if not second or not second:GetAsset() then fail("second volume asset missing") end
local corrupt = io.open(directory .. "/ProbeVolumes/corrupt.apv", "wb")
if not corrupt then fail("cannot create corrupt fixture") end
corrupt:write("APV0 corrupt")
corrupt:close()
second:SetAssetPath("ProbeVolumes/corrupt.apv")
if second:GetAsset() ~= nil then fail("corrupt asset was accepted") end
if second:GetRuntimeStatus():find("missing or invalid", 1, true) == nil then
    fail("corrupt asset did not report fail-closed status")
end
second:SetAssetPath("ProbeVolumes/second.apv")
if not second:GetAsset() then fail("valid asset did not recover after corrupt path") end

local loaded = Importer.LoadScene(scene_path)
if not loaded then fail("cannot reload scene for merge") end
Scene.SetActive(loaded)
for _, name in ipairs({"GI", "Second"}) do
    local volume = loaded:GetRootNode():FindChildRecursively(name):GetAdaptiveProbeVolume()
    if not volume:GetAsset() then fail("merge setup could not resolve " .. name) end
end
local target = Scene.Create("ProbeMergeTarget", directory .. "/")
if Importer.MergeInto(target, loaded) <= 0 then fail("MergeInto merged nothing") end
Scene.SetActive(target)
if not target:GetProbeVolumeAsset("ProbeVolumes/gi.apv") then fail("MergeInto stranded GI asset") end
if not target:GetProbeVolumeAsset("ProbeVolumes/second.apv") then fail("MergeInto stranded second asset") end
local merged_gi = target:GetRootNode():FindChildRecursively("GI"):GetAdaptiveProbeVolume()
if merged_gi:GetRuntimeStatus() ~= "current" then fail("merged GI asset is not current") end
print("probe_asset_smoke: OK")
