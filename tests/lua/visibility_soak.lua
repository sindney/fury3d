local function fail(msg)
    error("visibility_soak FAIL: " .. msg)
end

local function find_node(node, want)
    if node:GetName() == want then return node end
    for i = 0, node:GetChildCount() - 1 do
        local hit = find_node(node:GetChildAt(i), want)
        if hit then return hit end
    end
    return nil
end

local scene_path = "Projects/feature/feature.bin"
local octree = OcTree.Create()
Scene.SetActive(Scene.Create("visibility_soak", "Projects/feature/", octree))
if not Scene.LoadActive(scene_path) then fail("initial scene load") end
local scene = Scene.GetActive()
local rs = scene:GetRenderSettings()
rs:SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
rs:SetHDR(true)
rs:SetClusteredLighting(false)
rs:SetClusterLodEnabled(true)
rs:SetClusterLodScreenError(0.0)
rs:SetVisibilityBufferEnabled(true)
rs:SetVisibilitySoftwareThreshold(64.0)

local pl = DeferredPipeline.Create("pipeline")
Pipeline.SetActive(pl)
pl = Pipeline.GetActive()
FileUtil.LoadPipelineFromFile(pl, FileUtil.GetAbsPath(rs:GetPipelinePath()))
PostProcess.LoadFromDirectory("Resource/PostProcess")
Pipeline.ApplyRenderSettings(pl, rs)

local cam_node = find_node(scene:GetRootNode(), "MainCamera")
if not cam_node then fail("MainCamera missing") end
pl:SetCurrentCamera(cam_node)
local tank_group = find_node(scene:GetRootNode(), "TankGroup")
local tank_position = nil

local frame = 0
local toggles = 0
local reloads = 0
local resizes = 0
local offscreen = 0

local function on_update()
    frame = frame + 1
    if frame % 10 == 0 then
        rs:SetVisibilityBufferEnabled(not rs:IsVisibilityBufferEnabled())
        if frame % 20 == 0 then
            rs:SetClusterLodEnabled(not rs:IsClusterLodEnabled())
        end
        Pipeline.ApplyRenderSettings(pl, rs)
        toggles = toggles + 1
    end
    if frame % 5 == 0 then
        local sizes = { { 960, 540 }, { 1280, 720 }, { 1600, 900 } }
        local size = sizes[(resizes % #sizes) + 1]
        Window.SetResolution(size[1], size[2])
        local camera = cam_node:GetCamera()
        camera:PerspectiveFov(camera:GetFov(), size[1] / size[2], camera:GetNear(), camera:GetFar())
        resizes = resizes + 1
    end
    if frame % 15 == 0 and tank_group then
        if tank_position then
            tank_group:SetLocalPosition(tank_position)
            tank_position = nil
        else
            tank_position = tank_group:GetLocalPosition()
            tank_group:SetLocalPosition(tank_position + Vector4(1000000.0, 0.0, 0.0, 0.0))
        end
        offscreen = offscreen + 1
    end
    if frame % 30 == 0 then
        local visibility = rs:IsVisibilityBufferEnabled()
        local clusters = rs:IsClusterLodEnabled()
        Scene.GetActive():Clear()
        if not Scene.LoadActive(scene_path) then fail("scene reload " .. frame) end
        scene = Scene.GetActive()
        rs = scene:GetRenderSettings()
        rs:SetVisibilityBufferEnabled(visibility)
        rs:SetVisibilitySoftwareThreshold(64.0)
        rs:SetClusterLodEnabled(clusters)
        rs:SetClusterLodScreenError(0.0)
        cam_node = find_node(scene:GetRootNode(), "MainCamera")
        if not cam_node then fail("camera missing after reload") end
        tank_group = find_node(scene:GetRootNode(), "TankGroup")
        tank_position = nil
        pl:SetCurrentCamera(cam_node)
        Pipeline.ApplyRenderSettings(pl, rs)
        reloads = reloads + 1
    end
    pl:Execute(octree)
    if frame >= 120 then
        io.stderr:write(string.format("VISIBILITY_SOAK_OK toggles=%d reloads=%d resizes=%d offscreen=%d\n",
            toggles, reloads, resizes, offscreen))
        Window.Close()
    end
end

Engine.run({ on_update = on_update })
