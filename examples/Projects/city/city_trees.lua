local function fail(msg)
    io.stderr:write("city_trees FAIL: " .. msg .. "\n")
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
    local path = FileUtil.GetAbsPath("Resource/Trees/PalmTree2/PalmTree2.bin")
    local fragment = Importer.LoadScene(path)
    if not fragment then fail("failed to load PalmTree2.bin") end
    if Importer.MergeInto(scene, fragment) < 1 then fail("palm merge produced no nodes") end

    local root = scene:GetRootNode()
    local node = root:FindChildRecursively("PalmTree2_LOD0")
    local render = node and node:GetMeshRender()
    if not node or not render or not render:GetMesh() then fail("palm LOD0 mesh missing") end
    local instances = InstancedMeshRender.Create(render:GetMesh(), render:GetMaterial(0))
    for i = 1, render:GetMaterialCount() - 1 do
        instances:SetMaterial(render:GetMaterial(i), i)
    end
    node:RemoveComponent(render)
    node:AddComponent(instances)
    node:SetName("PalmTreeGrove")
    node:SetLocalPosition(Vector4(0.0, 0.0, 0.0, 1.0))
    instances:SetCullDistance(22000.0)

    local rand = prng(2919)
    local positions = {}
    local attempts = 0
    while #positions < 42 and attempts < 12000 do
        attempts = attempts + 1
        local x = (rand() * 2.0 - 1.0) * 7000.0
        local z = (rand() * 2.0 - 1.0) * 6700.0
        local city = (math.abs(x) / 3700.0) ^ 4 + (math.abs(z) / 3500.0) ^ 4
        local h = terrain:GetHeight(x, z)
        if city > 1.0 and h > 550.0 and h < 900.0 then
            local dx = math.abs(terrain:GetHeight(x + 40.0, z) - terrain:GetHeight(x - 40.0, z))
            local dz = math.abs(terrain:GetHeight(x, z + 40.0) - terrain:GetHeight(x, z - 40.0))
            local clear = math.max(dx, dz) < 22.0
            for _, p in ipairs(positions) do
                if (p[1] - x) ^ 2 + (p[2] - z) ^ 2 < 550.0 ^ 2 then clear = false break end
            end
            if clear then
                positions[#positions + 1] = { x, z }
                instances:AddInstance(Vector4(x / 100.0, h / 100.0, z / 100.0, 1.0),
                    rand() * math.pi * 2.0, 0.75 + rand() * 0.45)
            end
        end
    end
    if #positions < 36 then fail("too few palm sites: " .. #positions) end

    local paths = {
        ["Palm1.tga"] = "Engine/Trees/PalmTree2/Palm1.tga",
        ["PalmTree.tga"] = "Engine/Trees/PalmTree2/PalmTree.tga",
        ["PalmTree2_BillboardAtlas.png"] = "Engine/Trees/PalmTree2/PalmTree2_BillboardAtlas.png",
        ["PalmTree2_BillboardNormals.png"] = "Engine/Trees/PalmTree2/PalmTree2_BillboardNormals.png",
    }
    scene:ForEachTexture(function(texture)
        local name = texture:GetFilePath():match("[^/\\]+$") or ""
        if paths[name] then
            texture:SetFilePathAndSRGB(paths[name], name ~= "PalmTree2_BillboardNormals.png")
        end
    end)
    io.stdout:write("city_trees: " .. instances:GetInstanceCount() .. " palms\n")
    return node
end
