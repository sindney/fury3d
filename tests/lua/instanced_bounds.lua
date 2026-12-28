-- tests/lua/instanced_bounds.lua - dual MeshRender/InstancedMeshRender bounds
-- and shadow-caster identity.
-- Usage (from examples/): ./fury /abs/path/tests/lua/instanced_bounds.lua

local function fail(msg)
    io.stderr:write("instanced_bounds: FAIL: " .. msg .. "\n")
    os.exit(1)
end

local function check_bounds()
    Scene.SetActive(Scene.Create("instanced_bounds", "", OcTree.Create()))
    local scene = Scene.GetActive()
    local root = scene:GetRootNode()
    local mat = Material.Create("dual_bounds_mat")
    scene:AddMaterial(mat)
    local cube = MeshUtil.CreateCube()

    local function make_node(name, instanced_first)
        local node = SceneNode.Create(name)
        local render = MeshRender.Create(mat, cube)
        local instanced = InstancedMeshRender.Create(cube, mat)
        instanced:AddInstance(Vector4(5000.0, 0.0, 0.0, 1.0), 0.0, 1.0)
        if instanced_first then
            node:AddComponent(instanced)
            node:AddComponent(render)
        else
            node:AddComponent(render)
            node:AddComponent(instanced)
        end
        root:AddChild(node)
        return node, render, instanced
    end

    local a = make_node("InstancedFirst", true)
    local b = make_node("MeshFirst", false)
    root:Recompose(true)
    for _, node in ipairs({ a, b }) do
        local maxv = node:GetWorldAABB():GetMax()
        if maxv.x < 4000.0 then
            fail(node:GetName() .. " uses the single-mesh AABB instead of the instance aggregate")
        end
    end

    local node, render, instanced = make_node("DetachRestore", true)
    root:Recompose(true)
    node:RemoveComponent(render)
    if node:GetWorldAABB():GetMax().x < 4000.0 then
        fail("removing MeshRender discarded the instance aggregate")
    end
    node:AddComponent(render)
    node:RemoveComponent(instanced)
    if node:GetWorldAABB():GetMax().x > 100.0 then
        fail("removing InstancedMeshRender did not restore mesh bounds")
    end
    print("dual-renderer bounds and detach restoration OK")
end

local scene
local pipeline
local frame = 0

local function on_init()
    local octree = OcTree.Create()
    Scene.SetActive(Scene.Create("instanced_bounds_render", "", octree))
    scene = Scene.GetActive()
    local root = scene:GetRootNode()
    local mat = Material.Create("dual_render_mat")
    scene:AddMaterial(mat)
    local cube = MeshUtil.CreateCube()

    local caster = SceneNode.Create("DualCaster")
    local render = MeshRender.Create(mat, cube)
    local instanced = InstancedMeshRender.Create(cube, mat)
    instanced:AddInstance(Vector4(0.0, 0.0, 0.0, 1.0), 0.0, 1.0)
    caster:AddComponent(instanced)
    caster:AddComponent(render)
    caster:SetLocalPosition(Vector4(0.0, 0.0, -1000.0, 1.0))
    caster:SetLocalScale(Vector4(50.0, 50.0, 50.0, 1.0))
    root:AddChild(caster)

    local lightNode = SceneNode.Create("BoundsLight")
    local light = Light.Create()
    light:SetType(LightType.POINT)
    light:SetIntensity(4.0)
    light:SetRadius(4000.0)
    light:SetCastShadows(true)
    lightNode:AddComponent(light)
    lightNode:SetLocalPosition(Vector4(0.0, 300.0, -1000.0, 1.0))
    root:AddChild(lightNode)
    light:CalculateAABB()

    local cameraNode = SceneNode.Create("BoundsCamera")
    cameraNode:AddComponent(Transform.Create())
    local camera = Camera.Create()
    camera:PerspectiveFov(0.7854, 1.778, 1.0, 50000.0)
    cameraNode:AddComponent(camera)
    root:AddChild(cameraNode)

    root:Recompose(true)
    octree:AddSceneNodeRecursively(root)

    Pipeline.SetActive(DeferredPipeline.Create("instanced_bounds_pipeline"))
    pipeline = Pipeline.GetActive()
    if not FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath("Resource/Pipeline/DeferredLightingPBR.json")) then
        fail("cannot load the PBR pipeline")
    end
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    scene:GetRenderSettings():SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
    Console.Execute("r.hdr 1")
    Console.Execute("r.shadow.updateInterval 0")
    Pipeline.ApplyRenderSettings(pipeline, scene:GetRenderSettings())
    pipeline:SetCurrentCamera(cameraNode)
end

local function on_update()
    frame = frame + 1
    if frame == 6 then
        local lightNode = scene:GetRootNode():FindChildRecursively("BoundsLight")
        local count = Pipeline.GetLastLightCasterCount(pipeline, lightNode)
        if count ~= 1 then
            fail("dual-renderer node was gathered " .. count .. " times, expected once")
        end
        print("OK: instanced bounds")
        Window.Close()
    end
    pipeline:Execute(scene:GetSceneManager())
end

check_bounds()
Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0, render_thread = false })
