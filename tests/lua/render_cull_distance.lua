-- tests/lua/render_cull_distance.lua - cull distance guards for lights and
-- mesh renderables.
--
-- Round-trip part (before the window opens): Light and MeshRender
-- cull_distance survives save/reload, and a negative value reads as 0.
-- Render part (Engine.run on a tiny scene): a mesh beyond its cull distance
-- is not drawn, a point light beyond it is not gathered, a mesh culled from
-- the camera still casts into a nearby light's shadow, a directional light
-- ignores the value, and moving the camera closer brings both back. Shadow
-- refreshes run every frame so the caster-count guard covers both storage modes.
--
-- Usage (from examples/):
--   ./fury /abs/path/tests/lua/render_cull_distance.lua [--rhi=metal]

local function fail(msg)
    io.stderr:write("render_cull_distance: FAIL: " .. msg .. "\n")
    os.exit(1)
end

local function config_path(scene_path)
    return (scene_path:gsub("%.[^./\\]+$", "")) .. ".config.json"
end

local function check_round_trip()
    Scene.SetActive(Scene.Create("cull_distance_roundtrip", ""))
    local scene = Scene.GetActive()
    if not scene then fail("Scene.Create returned nil") end

    local mat = Material.Create("cull_roundtrip_mat")
    mat:SetUniform("diffuse_color", { 0.8, 0.8, 0.8 })
    scene:AddMaterial(mat)
    local cube = MeshUtil.CreateCube()
    scene:AddMesh(cube)

    local mesh_node = SceneNode.Create("RoundTripMesh")
    local render = MeshRender.Create(mat, cube)
    mesh_node:AddComponent(render)
    scene:GetRootNode():AddChild(mesh_node)

    local light_node = SceneNode.Create("RoundTripLight")
    local light = Light.Create()
    light:SetType(LightType.POINT)
    light_node:AddComponent(light)
    scene:GetRootNode():AddChild(light_node)

    if render:GetCullDistance() ~= 0 or light:GetCullDistance() ~= 0 then
        fail("the default cull distance is not 0")
    end
    render:SetCullDistance(5000)
    light:SetCullDistance(2500)
    render:SetCullDistance(-100)
    light:SetCullDistance(-100)
    if render:GetCullDistance() ~= 0 or light:GetCullDistance() ~= 0 then
        fail("a negative cull distance is not treated as 0")
    end
    render:SetCullDistance(5000)
    light:SetCullDistance(2500)

    local out_path = os.tmpname() .. ".json"
    if not Scene.SaveActive(out_path) then fail("SaveActive failed: " .. out_path) end
    Scene.GetActive():Clear()
    if not Scene.LoadActive(out_path) then fail("LoadActive failed: " .. out_path) end

    local function find(node, want)
        if node:GetName() == want then return node end
        for i = 0, node:GetChildCount() - 1 do
            local hit = find(node:GetChildAt(i), want)
            if hit then return hit end
        end
        return nil
    end
    local root = Scene.GetActive():GetRootNode()
    local reloaded_mesh = find(root, "RoundTripMesh")
    local reloaded_light = find(root, "RoundTripLight")
    if not reloaded_mesh or not reloaded_light then fail("the nodes did not survive the reload") end
    if reloaded_mesh:GetMeshRender():GetCullDistance() ~= 5000 then fail("MeshRender cull distance did not round-trip") end
    if reloaded_light:GetLight():GetCullDistance() ~= 2500 then fail("Light cull distance did not round-trip") end

    os.remove(out_path)
    os.remove(config_path(out_path))
    print("round trip: cull distance persists, negative reads as 0")
end

check_round_trip()

local octree
local scene
local pipeline
local frame = 0
local nodes = {}

local function on_init()
    octree = OcTree.Create()
    Scene.SetActive(Scene.Create("cull_distance", "", octree))
    scene = Scene.GetActive()
    local root = scene:GetRootNode()

    local mat = Material.Create("cull_mat")
    mat:SetUniform("diffuse_color", { 0.8, 0.8, 0.8 })
    scene:AddMaterial(mat)
    local cube = MeshUtil.CreateCube()

    local function add_mesh(name, x, y, z, cull, cast)
        local node = SceneNode.Create(name)
        local render = MeshRender.Create(mat, cube)
        render:SetCullDistance(cull)
        render:SetCastShadows(cast)
        node:AddComponent(render)
        node:SetLocalPosition(Vector4(x, y, z, 1.0))
        node:SetLocalScale(Vector4(50.0, 50.0, 50.0, 1.0))
        root:AddChild(node)
        nodes[name] = node
    end

    local function add_light(name, ltype, x, y, z, intensity, radius, cull)
        local node = SceneNode.Create(name)
        local light = Light.Create()
        light:SetType(ltype)
        light:SetIntensity(intensity)
        light:SetRadius(radius)
        light:SetCastShadows(true)
        light:SetCullDistance(cull)
        node:AddComponent(light)
        node:SetLocalPosition(Vector4(x, y, z, 1.0))
        root:AddChild(node)
        light:CalculateAABB()
        nodes[name] = node
    end

    -- The octree's caster query is conservative, so the far mesh does not
    -- cast; that keeps the near light's caster count exact.
    add_mesh("NearMesh", 0.0, 0.0, -1000.0, 5000.0, true)
    add_mesh("FarMesh", 0.0, 0.0, -8000.0, 5000.0, false)
    add_mesh("Building", 0.0, 0.0, -5600.0, 5000.0, true)
    add_light("NearLight", LightType.POINT, 0.0, 300.0, -3000.0, 4.0, 4000.0, 0.0)
    add_light("FarLight", LightType.POINT, 0.0, 0.0, -8000.0, 4.0, 750.0, 5000.0)
    add_light("Sun", LightType.DIRECTIONAL, 0.0, 0.0, 0.0, 3.0, 0.0, 100.0)

    local cam = SceneNode.Create("CullCamera")
    cam:AddComponent(Transform.Create())
    local camera = Camera.Create()
    camera:PerspectiveFov(0.7854, 1.778, 1.0, 50000.0)
    cam:AddComponent(camera)
    root:AddChild(cam)
    nodes["CullCamera"] = cam

    root:Recompose(true)
    octree:AddSceneNodeRecursively(root)

    Pipeline.SetActive(DeferredPipeline.Create("cull_distance_pipeline"))
    pipeline = Pipeline.GetActive()
    if not FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath("Resource/Pipeline/DeferredLightingPBR.json")) then
        fail("cannot load the PBR pipeline")
    end
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    local settings = scene:GetRenderSettings()
    settings:SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
    if select(1, Console.Execute("r.hdr 1")) ~= "success" then fail("r.hdr 1 failed") end
    if select(1, Console.Execute("r.shadow.updateInterval 0")) ~= "success" then
        fail("r.shadow.updateInterval 0 failed")
    end
    Pipeline.ApplyRenderSettings(pipeline, settings)
    pipeline:SetCurrentCamera(cam)
end

local function active()
    return Pipeline.GetActive()
end

local function check_far()
    local stats = Pipeline.GetFrameGatherStats(active())
    if not stats then fail("GetFrameGatherStats returned nil") end
    if stats.opaqueUnits ~= 1 then fail("expected 1 drawn mesh from the far camera, got " .. stats.opaqueUnits) end
    if stats.lights ~= 2 then fail("expected 2 gathered lights (near point + sun), got " .. stats.lights) end
    if Pipeline.GetLastLightCasterCount(active(), nodes["FarLight"]) ~= -1 then
        fail("the far light was gathered")
    end
    if Pipeline.GetLastShadowTexture(active(), nodes["FarLight"]) then
        fail("the far light rendered a shadow map")
    end
    local casters = Pipeline.GetLastLightCasterCount(active(), nodes["NearLight"])
    if casters ~= 2 then
        fail("the near light's caster set holds " .. casters .. " meshes, expected 2 (near mesh + culled building)")
    end
    if not Pipeline.GetLastShadowTexture(active(), nodes["NearLight"]) then
        fail("the near light rendered no shadow map")
    end
    if not Pipeline.GetLastShadowTexture(active(), nodes["Sun"]) then
        fail("the directional light was culled by its cull distance")
    end
end

local function check_near()
    local stats = Pipeline.GetFrameGatherStats(active())
    -- The near mesh is behind the camera now; the far mesh and the building are drawn.
    if stats.opaqueUnits ~= 2 then fail("expected 2 drawn meshes from the near camera, got " .. stats.opaqueUnits) end
    if stats.lights ~= 3 then fail("expected 3 gathered lights from the near camera, got " .. stats.lights) end
    if Pipeline.GetLastLightCasterCount(active(), nodes["FarLight"]) < 0 then
        fail("the far light is still skipped after the camera approached")
    end
end

local function on_update()
    frame = frame + 1
    if frame == 6 then
        check_far()
        print("far camera: far mesh and far light skipped, culled building still casts, sun unaffected")
        nodes["CullCamera"]:SetLocalPosition(Vector4(0.0, 0.0, -4000.0, 1.0))
        nodes["CullCamera"]:Recompose(false)
    elseif frame == 12 then
        check_near()
        print("near camera: far mesh and far light are back")
        Window.Close()
    end
    pipeline:Execute(scene:GetSceneManager())
end

Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0 })
print("OK: cull distance")
