local function fail(message)
    io.stderr:write("probe_cli_fixture FAIL: " .. message .. "\n")
    os.exit(1)
end

local directory = arg and arg[1]
if not directory then fail("expected artifact directory") end
os.execute("mkdir -p '" .. directory .. "'")

local scene = Scene.Create("ProbeCliFixture", "")
local root = scene:GetRootNode()
local function add_volume(name, path)
    local node = SceneNode.Create(name)
    local volume = AdaptiveProbeVolume.Create()
    volume:SetBounds(Vector4(0.0, 0.0, 0.0), Vector4(300.0, 300.0, 300.0))
    volume:SetMinSpacing(100.0)
    volume:SetMaxSpacing(100.0)
    volume:SetSamples(32)
    volume:SetBounces(1)
    volume:SetDilationIterations(0)
    volume:SetSkyOcclusion(true)
    volume:SetAssetPath(path)
    node:AddComponent(volume)
    root:AddChild(node)
    return node
end
add_volume("GI", "ProbeVolumes/gi.apv")
local second = add_volume("Second", "ProbeVolumes/second.apv")
if arg[2] == "ambiguous" then
    second:SetName("GI")
elseif arg[2] == "disabled" then
    second:GetAdaptiveProbeVolume():SetEnabled(false)
elseif arg[2] == "missing" then
    root:FindChildRecursively("GI"):GetAdaptiveProbeVolume():SetAssetPath("ProbeVolumes/missing.apv")
end
Scene.SetActive(scene)
if not FileUtil.SaveByExtension(scene, directory .. "/probe_scene.json") then
    fail("cannot save fixture scene")
end
print("probe_cli_fixture: " .. directory .. "/probe_scene.json")
