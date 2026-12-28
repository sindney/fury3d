-- tests/lua/shadow_atlas.lua - atlas tile lifetime and refresh guard.
-- Usage (from examples/):
--   ./fury /abs/path/tests/lua/shadow_atlas.lua --rhi=metal

local function fail(msg)
    io.stderr:write("shadow_atlas: FAIL: " .. msg .. "\n")
    os.exit(1)
end

local scene
local pipeline
local light
local lightNode
local frame = 0
local stage = 1

local function on_init()
    local octree = OcTree.Create()
    Scene.SetActive(Scene.Create("shadow_atlas", "", octree))
    scene = Scene.GetActive()
    local root = scene:GetRootNode()

    local mat = Material.Create("atlas_mat")
    mat:SetUniform("diffuse_color", { 0.8, 0.8, 0.8 })
    scene:AddMaterial(mat)
    local cube = MeshUtil.CreateCube()
    local caster = SceneNode.Create("AtlasCaster")
    local render = MeshRender.Create(mat, cube)
    render:SetCastShadows(true)
    caster:AddComponent(render)
    caster:SetLocalPosition(Vector4(0.0, 0.0, -1000.0, 1.0))
    caster:SetLocalScale(Vector4(50.0, 50.0, 50.0, 1.0))
    root:AddChild(caster)

    lightNode = SceneNode.Create("AtlasLight")
    light = Light.Create()
    light:SetType(LightType.POINT)
    light:SetIntensity(4.0)
    light:SetRadius(4000.0)
    light:SetCastShadows(true)
    lightNode:AddComponent(light)
    lightNode:SetLocalPosition(Vector4(0.0, 300.0, -1000.0, 1.0))
    root:AddChild(lightNode)
    light:CalculateAABB()

    local cameraNode = SceneNode.Create("AtlasCamera")
    cameraNode:AddComponent(Transform.Create())
    local camera = Camera.Create()
    camera:PerspectiveFov(0.7854, 1.778, 1.0, 50000.0)
    cameraNode:AddComponent(camera)
    root:AddChild(cameraNode)

    root:Recompose(true)
    octree:AddSceneNodeRecursively(root)

    Pipeline.SetActive(DeferredPipeline.Create("shadow_atlas_pipeline"))
    pipeline = Pipeline.GetActive()
    if not FileUtil.LoadPipelineFromFile(pipeline, FileUtil.GetAbsPath("Resource/Pipeline/DeferredLightingPBR.json")) then
        fail("cannot load the PBR pipeline")
    end
    PostProcess.LoadFromDirectory("Resource/PostProcess")
    scene:GetRenderSettings():SetPipelinePath("Resource/Pipeline/DeferredLightingPBR.json")
    if select(1, Console.Execute("r.hdr 1")) ~= "success" then fail("r.hdr 1 failed") end
    if select(1, Console.Execute("r.shadow.updateInterval 8")) ~= "success" then
        fail("r.shadow.updateInterval 8 failed")
    end
    Pipeline.ApplyRenderSettings(pipeline, scene:GetRenderSettings())
    pipeline:SetCurrentCamera(cameraNode)
end

local function budget()
    local state = Pipeline.GetShadowBudgetState(pipeline)
    if not state then fail("no shadow budget state") end
    return state
end

local function tile()
    local state = Pipeline.GetLastShadowTileState(pipeline, lightNode)
    if not state then fail("the point light has no atlas tile") end
    if state.expandedWidth ~= state.width + 4 or state.expandedHeight ~= state.height + 4 then
        fail("the expanded rect does not include the two-texel gutter")
    end
    return state
end

local function on_update()
    frame = frame + 1
    if frame == 1 then
        pipeline:Execute(scene:GetSceneManager())
        return
    end
    stage = stage + 1
    if stage == 2 then
        local state = budget()
        if not state.atlasMode then
            print("SKIP: shadow atlas is disabled on this backend")
            Window.Close()
            return
        end
        if state.tilesRefreshed ~= 1 or #state.lights ~= 1 or not state.lights[1].refreshed then
            fail("the first tile was not rendered")
        end
        if tile().age ~= 0 then fail("a fresh tile has a nonzero age") end
        if Pipeline.GetLastLightCasterCount(pipeline, lightNode) < 1 then
            fail("a fresh tile did not resolve its caster")
        end
    elseif stage == 3 then
        local state = budget()
        if state.tilesRefreshed ~= 0 or state.lights[1].refreshed then
            fail("a static tile refreshed before its interval")
        end
        if tile().age ~= 1 then fail("a cached tile did not age") end
        if Pipeline.GetLastLightCasterCount(pipeline, lightNode) ~= -1 then
            fail("a cached tile resolved its casters")
        end
        if not Pipeline.GetLastShadowTexture(pipeline, lightNode) then
            fail("a cached tile has no atlas texture")
        end
        lightNode:SetLocalPosition(Vector4(200.0, 300.0, -1000.0, 1.0))
        lightNode:Recompose(false)
    elseif stage == 4 then
        if budget().tilesRefreshed ~= 1 or tile().age ~= 0 then
            fail("moving the light did not force a refresh")
        end
    elseif stage == 6 then
        if budget().tilesRefreshed ~= 0 then fail("the moved tile did not cache") end
        Console.Execute("r.shadow.updateInterval 0")
    elseif stage == 7 then
        if budget().tilesRefreshed ~= 1 then fail("interval zero did not refresh every frame") end
        Console.Execute("r.shadow.updateInterval 2")
    elseif stage == 8 then
        if budget().tilesRefreshed ~= 0 then fail("interval two refreshed after one frame") end
    elseif stage == 9 then
        if budget().tilesRefreshed ~= 1 then fail("interval two did not refresh when due") end
    elseif stage == 10 then
        Console.Execute("r.shadow.maxPoint 0")
    elseif stage == 11 then
        if Pipeline.GetLastShadowTileState(pipeline, lightNode) then
            fail("budget zero retained a sampled tile")
        end
        if Pipeline.GetLastShadowTexture(pipeline, lightNode) then
            fail("budget zero retained an atlas result")
        end
        Console.Execute("r.shadow.maxPoint 1")
        Console.Execute("r.shadow.atlasSize 2048")
    elseif stage == 12 then
        if budget().tilesRefreshed ~= 1 then fail("atlas recreation did not refresh the tile") end
        local texture = Pipeline.GetLastShadowTexture(pipeline, lightNode)
        if not texture or texture:GetWidth() ~= 2048 or texture:GetHeight() ~= 2048 then
            fail("atlas size change did not recreate the texture")
        end
        tile()
        Console.Execute("r.clustered 1")
    elseif stage == 13 then
        if not Pipeline.IsClusteredLightingEffective(pipeline) then
            local diagnostic = Pipeline.GetClusteredLightingDiagnostic(pipeline)
            if diagnostic ~= "the active backend lacks the required clustered feature set" then
                fail("clustered lighting did not use the atlas: " .. diagnostic)
            end
            print("clustered lighting unavailable; per-light atlas verified")
        end
        print("OK: shadow atlas")
        Window.Close()
    end
    pipeline:Execute(scene:GetSceneManager())
end

Engine.run({ on_init = on_init, on_update = on_update }, { max_fps = 0, render_thread = false })
