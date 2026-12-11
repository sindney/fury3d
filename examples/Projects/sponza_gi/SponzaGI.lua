local function fail(message)
    io.stderr:write("SponzaGI FAIL: " .. message .. "\n")
    os.exit(1)
end

local scenario = arg and arg[1] or "open"
local mode = arg and arg[2] or "on"
local time_mode = arg and arg[3] or "noon"
local cameras = {
    open = "Camera_Open",
    overview = "Camera_Overview",
    covered = "Camera_Covered",
    seam = "Camera_Seam",
    thin_wall = "Camera_ThinWall",
    receivers = "Camera_Receivers",
}
if not cameras[scenario] then fail("unknown scenario: " .. scenario) end
if time_mode ~= "noon" and time_mode ~= "sunset" then fail("time must be noon or sunset") end
local debug_modes = {
    on = 0, no_sky = 0, level = 1, validity = 2, retry = 3, weight = 4,
    bricks = 5, probe_sh = 6, original_validity = 7, dilated = 8, sky = 9,
}
if mode ~= "off" and debug_modes[mode] == nil then fail("unknown probe mode: " .. mode) end

local scene
local asset
local hash
local function on_init()
    scene = Importer.LoadScene("Projects/sponza_gi/sponza_gi.bin")
    if not scene then fail("cannot load sponza_gi.bin; run setup_sponza_gi.lua") end
    Scene.SetActive(scene)
    local root = scene:GetRootNode()
    local gi_node = root:FindChildRecursively("GI")
    local volume = gi_node and gi_node:GetAdaptiveProbeVolume()
    if not volume then fail("GI component missing") end
    asset = volume:GetAsset()
    if not asset or not asset:IsValid() then fail("bake ProbeVolumes/gi.apv with furye-cli first") end
    hash = asset:GetContentHash()
    volume:SetEnabled(mode ~= "off")
    volume:SetSkyOcclusion(mode ~= "no_sky")
    volume:SetDebugMode(mode == "off" and 0 or debug_modes[mode])
    io.stderr:write(string.format("SponzaGI: scenario=%s mode=%s time=%s hash=%s bricks=%d probes=%d invalid=%d sky_occlusion=%d\n",
        scenario, mode, time_mode, hash, asset:GetBrickCount(), asset:GetProbeCount(), asset:GetInvalidProbeCount(),
        volume:GetSkyOcclusion() and 1 or 0))
    if scenario == "receivers" and (not root:FindChildRecursively("StaticReceiver")
        or not root:FindChildRecursively("DynamicReceiver")) then
        fail("receiver fixtures missing")
    end

    local sky_node = root:FindChildRecursively("Sky")
    local sky = sky_node and sky_node:GetSkyAtmosphere()
    if not sky then fail("Sky component missing") end
    sky:SetAutoAdvance(false)
    sky:SetTimeHours(time_mode == "sunset" and 18.0 or 12.0)
    if time_mode == "sunset" then
        io.stderr:write("SponzaGI: sky-occlusion-only relight; noon directional and punctual bounce data is unchanged\n")
    end

    Pipeline.SetActive(DeferredPipeline.Create("pipeline"))
    local pipeline = Pipeline.GetActive()
    FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath("Resource/Pipeline/DeferredLightingPBR.json"))
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    Pipeline.ApplyRenderSettings(pipeline, scene:GetRenderSettings())
    local camera = root:FindChildRecursively(cameras[scenario])
    if not camera then fail("inspection camera missing: " .. cameras[scenario]) end
    pipeline:SetCurrentCamera(camera)
end

local frame = 0
local function on_update()
    frame = frame + 1
    if asset:GetContentHash() ~= hash then fail("probe asset changed during capture") end
    Pipeline.GetActive():Execute(scene:GetSceneManager())
    if frame == 30 then
        io.stderr:write(string.format("SponzaGI: probe_cpu_ms=%.4f fallback_volumes=%d\n",
            Pipeline.GetLastProbePassMs(Pipeline.GetActive()), Pipeline.GetLastProbeFallbackVolumes(Pipeline.GetActive())))
    end
    if frame >= 160 then Window.Close() end
end
Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0 })
print("SponzaGI: DONE hash=" .. hash)
