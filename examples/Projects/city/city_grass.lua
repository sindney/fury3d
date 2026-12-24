local function fail(msg)
    io.stderr:write("city_grass FAIL: " .. msg .. "\n")
    os.exit(1)
end

local function prng(seed)
    local a = seed & 0xffffffff
    return function()
        a = (a + 0x6d2b79f5) & 0xffffffff
        local t = a
        t = ((t ~ (t >> 15)) * (t | 1)) & 0xffffffff
        t = (t ~ (t + (((t ~ (t >> 7)) * (t | 61)) & 0xffffffff))) & 0xffffffff
        return ((t ~ (t >> 14)) & 0xffffffff) / 4294967296.0
    end
end

return function(scene, terrain)
    local fragment = Importer.LoadScene(FileUtil.GetAbsPath("Resource/Trees/Grass/GrassClump.bin"))
    if not fragment then fail("failed to load GrassClump.bin") end
    for _, name in ipairs({ "GrassClump_D.png", "GrassClump_Billboard.png" }) do
        local texture = fragment:GetTexture(name)
        if not texture then fail("grass texture not found: " .. name) end
        texture:SetFilePathAndSRGB("Engine/Trees/Grass/" .. name, true)
    end
    if Importer.MergeInto(scene, fragment) < 1 then fail("grass merge produced no nodes") end

    local root = scene:GetRootNode()
    local mesh, materials
    Scene.ForEachNode(scene, function(node)
        local render = node:GetMeshRender()
        if render and render:GetMesh() and render:GetMesh():GetName() == "GrassClump_LOD0" then
            mesh = render:GetMesh()
            materials = {}
            for i = 0, render:GetMaterialCount() - 1 do
                materials[#materials + 1] = render:GetMaterial(i)
            end
            node:RemoveFromParent()
        end
    end)
    if not mesh then fail("merged grass mesh not found") end

    local field = SceneNode.Create("GrassField")
    field:AddComponent(Transform.Create())
    local instances = InstancedMeshRender.Create(mesh, materials[1])
    for i = 2, #materials do instances:SetMaterial(materials[i], i - 1) end
    instances:SetCastShadows(false)
    instances:SetCullDistance(22000.0)

    local rand = prng(1907)
    local placed = 0
    local attempts = 0
    while placed < 1800 and attempts < 30000 do
        attempts = attempts + 1
        local x = (rand() * 2.0 - 1.0) * 7200.0
        local z = (rand() * 2.0 - 1.0) * 6800.0
        local city = (math.abs(x) / 3650.0) ^ 4 + (math.abs(z) / 3450.0) ^ 4
        local h = terrain:GetHeight(x, z)
        if city > 1.0 and h > 535.0 and h < 900.0 then
            local dx = math.abs(terrain:GetHeight(x + 35.0, z) - terrain:GetHeight(x - 35.0, z))
            local dz = math.abs(terrain:GetHeight(x, z + 35.0) - terrain:GetHeight(x, z - 35.0))
            if math.max(dx, dz) < 24.0 then
                instances:AddInstance(Vector4(x, h, z, 1.0), rand() * math.pi * 2.0, 65.0 + rand() * 55.0)
                placed = placed + 1
            end
        end
    end
    if placed < 1000 then fail("too little grass placed: " .. placed) end
    field:AddComponent(instances)
    root:AddChild(field)
    io.stdout:write("city_grass: " .. placed .. " instances\n")
    return field
end
