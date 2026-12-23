-- Player.lua - runtime play-mode bootstrap (change: add-jolt-physics-play-mode).
--
-- Usage:
--   ./fury Player.lua <scene.bin>          (what the editor's Play button spawns)
--   ./fury Player.lua Projects/outdoor/outdoor_physics.bin
--
-- Contract (play-mode spec):
--   * apply the boot scene's config before Engine.run (startup settings)
--   * load the scene named by arg[1]
--   * apply its renderSettings to a fresh pipeline (HDR/CSM/postfx chain)
--   * activate the first enabled PlayerController - its bound camera renders
--   * no enabled controller -> spawn a free-fly camera framed on the scene
--   * no editor camera, no Editor.* calls (they no-op outside furye anyway)
--   * Escape closes the window (ends the play session)

local BootConfig = require("BootConfig")

local octree = nil
local cluster_lod_debug = os.getenv("FURY_CLUSTER_LOD_DEBUG") or ""
local cluster_debug_frame = 0

local function on_init()
    octree = OcTree.Create()

    local scene_path = arg and arg[1]
    if not scene_path or scene_path == "" then
        io.stderr:write("Player.lua: expected scene path as arg[1]\n")
        Window.Close()
        return
    end

    -- The scene's working dir is where bare texture paths ("fire.png")
    -- resolve against. It must be the scene file's own directory:
    -- textures upload at scene-load time via Scene::Path.
    local scene_dir = scene_path:match("^(.*[/\\])") or ""
    Scene.SetActive(Scene.Create("play", scene_dir, octree))

    if not Scene.LoadActive(scene_path) then
        io.stderr:write("Player.lua: failed to load scene " .. scene_path .. "\n")
        if _G.Web then Web.Fatal("Scene", "failed to load " .. scene_path) end
        Window.Close()
        return
    end

    local scene = Scene.GetActive()

    local dense_count = tonumber(os.getenv("FURY_CLUSTER_DENSE") or "0")
    if dense_count and dense_count > 0 then
        local source = scene:GetRootNode():FindChildRecursively("TankGroup")
        source = source and source:GetChildAt(0)
        local render = source and source:GetMeshRender()
        if render then
            local mesh = render:GetMesh()
            local origin = source:GetWorldPosition()
            local base_scale = source:GetLocalScale()
            local root = scene:GetRootNode()
            local side = math.ceil(math.sqrt(dense_count))
            for index = 1, math.floor(dense_count) do
                local node = SceneNode.Create(string.format("DenseTank_%d", index))
                local clone = MeshRender.Create(render:GetMaterial(0), mesh)
                for material = 1, render:GetMaterialCount() - 1 do
                    clone:SetMaterial(render:GetMaterial(material), material)
                end
                node:AddComponent(clone)
                local x = (index - 1) % side
                local z = math.floor((index - 1) / side)
                node:SetLocalPosition(origin + Vector4(x * 2.0, 0.0, z * 2.0, 0.0))
                node:SetLocalScale(base_scale * 0.15)
                root:AddChild(node)
                octree:AddSceneNodeRecursively(node)
                node:Recompose(false)
            end
            print(string.format("FURY_CLUSTER_DENSE: added %d instances", math.floor(dense_count)))
        end
    end

    if os.getenv("FURY_VISIBILITY_MASKED_TEST") == "1" then
        local tank = scene:GetRootNode():FindChildRecursively("TankGroup")
        tank = tank and tank:GetChildAt(0)
        local render = tank and tank:GetMeshRender()
        local masked = render and render:GetMaterial(0)
        if masked then
            masked:SetAlphaMode(1)
            render:SetMaterial(masked, 0)
            print("FURY_VISIBILITY_MASKED_TEST: applied " .. masked:GetName())
        else
            print("FURY_VISIBILITY_MASKED_TEST: no masked material available")
        end
    end

    local transform_test = os.getenv("FURY_CLUSTER_LOD_TEST_TRANSFORM")
    if transform_test == "nonuniform" or transform_test == "offscreen" then
        local tanks = scene:GetRootNode():FindChildRecursively("TankGroup")
        local tank = tanks and tanks:GetChildAt(0)
        if tank then
            if transform_test == "nonuniform" then
                tank:SetLocalScale(Vector4(1.4, 0.8, 1.1, 1.0))
            else
                tank:SetLocalPosition(Vector4(100000.0, 0.0, 0.0, 1.0))
            end
            tank:Recompose(false)
        end
    end

    -- Pipeline from the scene's renderSettings (fall back to the default
    -- LDR pipeline when the scene doesn't name one).
    Pipeline.SetActive(DeferredPipeline.Create("pipeline"))
    local pl = Pipeline.GetActive()
    local rs = scene:GetRenderSettings()
    local pipe_path = rs and rs:GetPipelinePath() or ""
    if pipe_path == "" then
        pipe_path = "Resource/Pipeline/DeferredLightingLambert.json"
    end
    local full_pipe = FileUtil.GetAbsPath(pipe_path)
    if FileUtil.FileExist(full_pipe) then
        FileUtil.LoadPipelineFromFile(pl, full_pipe)
    else
        io.stderr:write("Player.lua: pipeline not found: " .. full_pipe .. "\n")
    end

    PostProcess.LoadFromDirectory("Resource/PostProcess")
    if rs then
        Pipeline.ApplyRenderSettings(pl, rs)
    end

    -- FURY_TOD=hours: override the scene sky's time-of-day (screenshot
    -- matrix hook; no-op on scenes without a Sky node).
    local tod_env = os.getenv("FURY_TOD")
    if tod_env then
        local sky_node = scene:GetRootNode():FindChildRecursively("Sky")
        local sky = sky_node and sky_node:GetSkyAtmosphere()
        if sky then sky:SetTimeHours(tonumber(tod_env)) end
    end

    -- FURY_OCEAN_DEBUG=0..3: pin every OceanComponent's debug view
    -- (screenshot matrix hook; 1 foam mask, 2 displacement, 3 wireframe).
    local ocean_dbg = os.getenv("FURY_OCEAN_DEBUG")
    if ocean_dbg then
        local ocean_node = scene:GetRootNode():FindChildRecursively("Ocean")
        local ocean = ocean_node and ocean_node:GetOceanComponent()
        if ocean then ocean:SetDebugView(tonumber(ocean_dbg)) end
    end

    -- First enabled controller wins; its bound camera becomes the render
    -- camera (Activate does Pipeline.SetCurrentCamera).
    -- Headless verify hook: FURY_CAM="px,py,pz,yawDeg,pitchDeg" skips
    -- controller activation and pins a free-fly camera at the pose
    -- (mirrors Editor.lua's hook; the character boom would otherwise
    -- overwrite a pinned camera every frame).
    local cam_env = os.getenv("FURY_CAM")
    local controller = nil
    if not cam_env then
        controller = PlayerController.ActivateFirst(scene:GetRootNode())
    end

    if not controller then
        -- Free-fly fallback: every scene is navigable in play mode.
        if not cam_env then
            print("Player.lua: no enabled PlayerController - spawning free-fly camera")
        end
        local cam_node = SceneNode.Create("PlayFlyCamera")
        cam_node:AddComponent(Transform.Create())
        local camera = Camera.Create()

        local eye = Vector4(0.0, 170.0, 400.0, 1.0)
        local yaw, pitch = 0.0, -0.4
        -- 5 km, not 50 m: ocean/terrain horizons must not clip (matches
        -- the editor camera default)
        local far = 500000.0

        if cam_env then
            -- FURY_CAM="px,py,pz,yawDeg,pitchDeg[,farCm]" (far optional)
            local px, py, pz, yawd, pitchd, fard = cam_env:match("^([^,]+),([^,]+),([^,]+),([^,]+),([^,]+),([^,]+)$")
            if not px then
                px, py, pz, yawd, pitchd = cam_env:match("^([^,]+),([^,]+),([^,]+),([^,]+),([^,]+)$")
            end
            if px then
                eye = Vector4(tonumber(px), tonumber(py), tonumber(pz), 1.0)
                yaw = math.rad(tonumber(yawd))
                pitch = math.rad(tonumber(pitchd))
                if fard then far = tonumber(fard) end
            else
                print("Player.lua FURY_CAM: could not parse '" .. cam_env .. "' (want px,py,pz,yawDeg,pitchDeg[,farCm])")
            end
        else
            local mn, mx = scene:ComputeWorldAABB()
            if mn then
                local center = (mn + mx) * 0.5
                center.w = 1.0
                local size = mx - mn
                local radius = math.max(size.x, math.max(size.y, size.z)) * 0.5
                if radius < 1.0 then radius = 1.0 end
                far = math.max(500000.0, radius * 6.0)
                eye = center + Vector4(radius * 0.6, radius * 0.45, radius * 1.1, 0.0)
                local dir = (center - eye):Normalized()
                yaw = math.atan(-dir.x, -dir.z)
                pitch = math.asin(math.max(-1.0, math.min(1.0, dir.y)))
            end
        end

        camera:PerspectiveFov(0.7854, 1.778, 1.0, far)
        cam_node:SetLocalPosition(eye)
        cam_node:SetLocalRoattion(MathUtil.EulerRadToQuat(yaw, pitch, 0.0))
        cam_node:Recompose(false)
        cam_node:AddComponent(camera)
        scene:GetRootNode():AddChild(cam_node)

        if cam_env then
            -- Pinned verification camera: no controller, so the scene's
            -- character controller can't reclaim the render camera.
            Pipeline.GetActive():SetCurrentCamera(cam_node)
        else
            cam_node:AddComponent(FreeFlyController.Create())
            PlayerController.ActivateFirst(scene:GetRootNode())
        end
    end
end

local function on_update(dt)
    if InputUtil.Instance():GetKeyDown(Key.Escape) then
        Window.Close()
        return
    end
    cluster_debug_frame = cluster_debug_frame + 1
    local geometry_debug = cluster_lod_debug
    if os.getenv("FURY_CLUSTER_LOD_DEBUG_CYCLE") == "1" then
        if cluster_debug_frame <= 10 then
            geometry_debug = "lod"
        elseif cluster_debug_frame <= 20 then
            geometry_debug = "id"
        else
            geometry_debug = ""
        end
    end
    Pipeline.GetActive():SetSwitch(PipelineSwitch.CLUSTER_LOD_VIEW, geometry_debug == "lod")
    Pipeline.GetActive():SetSwitch(PipelineSwitch.CLUSTER_ID_VIEW, geometry_debug == "id")
    Pipeline.GetActive():Execute(octree)
end

local run_options = {}
-- Headless bench hook: FURY_MAX_FPS=0 runs uncapped (nil leaves the cap).
if os.getenv("FURY_MAX_FPS") == "0" then
    run_options.max_fps = false
end

BootConfig.apply(arg and arg[1])

Engine.run({
    on_init     = on_init,
    on_update   = on_update,
}, run_options)
