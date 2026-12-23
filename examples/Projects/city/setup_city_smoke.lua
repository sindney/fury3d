-- setup_city_smoke.lua - build the factory smokestack plume fragment.
--
--   ./fury exec Projects/city/Campfire.bin Projects/city/setup_city_smoke.lua
--
-- Contract: FactorySmoke root (local origin = chimney mouth) -> SmokePlume
-- child at (0,0,0) emitting along local +Y. Local units at scale 1 are cm.

local CITY_DIR = "Projects/city"
local SYSTEM_NAME = "SmokePlume"
local NODE_NAME = "SmokePlume"
local MAT_NAME = "Material_FactorySmoke"
local TEX_FILE = "FactorySmoke.png"

local function fail(msg)
    io.stderr:write("setup_city_smoke FAIL: " .. msg .. "\n")
    os.exit(1)
end

local function out(msg)
    io.stdout:write("setup_city_smoke: " .. msg .. "\n")
end

-- -- minimal JSON codec for the module round-trip ---------------------------

local JSON_NULL = setmetatable({}, { __json_null = true })
local ARRAY_MT = { __json_array = true }

local function arr(t)
    return setmetatable(t or {}, ARRAY_MT)
end

local function json_decode(s)
    local pos = 1
    local n = #s

    local function skip_ws()
        while pos <= n do
            local c = s:byte(pos)
            if c == 32 or c == 9 or c == 10 or c == 13 then pos = pos + 1 else break end
        end
    end

    local parse_value
    local escapes = { ['"'] = '"', ["\\"] = "\\", ["/"] = "/", b = "\b", f = "\f", n = "\n", r = "\r", t = "\t" }

    local function parse_string()
        pos = pos + 1
        local buf = {}
        while pos <= n do
            local c = s:sub(pos, pos)
            if c == '"' then
                pos = pos + 1
                return table.concat(buf)
            elseif c == "\\" then
                local e = s:sub(pos + 1, pos + 1)
                if e == "u" then
                    local code = tonumber(s:sub(pos + 2, pos + 5), 16) or 0
                    if code < 0x80 then
                        buf[#buf + 1] = string.char(code)
                    elseif code < 0x800 then
                        buf[#buf + 1] = string.char(0xC0 + math.floor(code / 64), 0x80 + (code % 64))
                    else
                        buf[#buf + 1] = string.char(0xE0 + math.floor(code / 4096),
                            0x80 + (math.floor(code / 64) % 64), 0x80 + (code % 64))
                    end
                    pos = pos + 6
                else
                    buf[#buf + 1] = escapes[e] or e
                    pos = pos + 2
                end
            else
                buf[#buf + 1] = c
                pos = pos + 1
            end
        end
        error("unterminated string in JSON")
    end

    parse_value = function()
        skip_ws()
        local c = s:sub(pos, pos)
        if c == "{" then
            pos = pos + 1
            local t = {}
            skip_ws()
            if s:sub(pos, pos) == "}" then pos = pos + 1 return t end
            while true do
                skip_ws()
                local k = parse_string()
                skip_ws()
                if s:sub(pos, pos) ~= ":" then error("expected ':' in JSON object") end
                pos = pos + 1
                t[k] = parse_value()
                skip_ws()
                local sep = s:sub(pos, pos)
                pos = pos + 1
                if sep == "}" then break end
                if sep ~= "," then error("expected ',' in JSON object") end
            end
            return t
        elseif c == "[" then
            pos = pos + 1
            local t = arr()
            skip_ws()
            if s:sub(pos, pos) == "]" then pos = pos + 1 return t end
            while true do
                t[#t + 1] = parse_value()
                skip_ws()
                local sep = s:sub(pos, pos)
                pos = pos + 1
                if sep == "]" then break end
                if sep ~= "," then error("expected ',' in JSON array") end
            end
            return t
        elseif c == '"' then
            return parse_string()
        elseif s:sub(pos, pos + 3) == "true" then
            pos = pos + 4
            return true
        elseif s:sub(pos, pos + 4) == "false" then
            pos = pos + 5
            return false
        elseif s:sub(pos, pos + 3) == "null" then
            pos = pos + 4
            return JSON_NULL
        else
            local num = s:match("^-?%d+%.?%d*[eE]?[+%-]?%d*", pos)
            if not num then error("unexpected token at " .. pos .. ": " .. s:sub(pos, pos + 20)) end
            pos = pos + #num
            return tonumber(num)
        end
    end

    local v = parse_value()
    return v
end

local ESCAPE_MAP = { ['"'] = '\\"', ["\\"] = "\\\\", ["\b"] = "\\b", ["\f"] = "\\f", ["\n"] = "\\n", ["\r"] = "\\r", ["\t"] = "\\t" }

local function encode_str(s)
    return '"' .. s:gsub('[%z\1-\31\\"]', function(c)
        return ESCAPE_MAP[c] or string.format("\\u%04x", string.byte(c))
    end) .. '"'
end

local function json_encode(v)
    if v == JSON_NULL then return "null" end
    local tv = type(v)
    if tv == "number" then return string.format("%.9g", v) end
    if tv == "boolean" then return tostring(v) end
    if tv == "string" then return encode_str(v) end
    if tv == "table" then
        local mt = getmetatable(v)
        local is_arr = (mt and mt.__json_array) and true or false
        local parts = {}
        if is_arr then
            for i = 1, #v do parts[#parts + 1] = json_encode(v[i]) end
            return "[" .. table.concat(parts, ",") .. "]"
        end
        for k, val in pairs(v) do
            parts[#parts + 1] = encode_str(tostring(k)) .. ":" .. json_encode(val)
        end
        return "{" .. table.concat(parts, ",") .. "}"
    end
    error("cannot encode JSON value of type " .. tv)
end

-- -- scene assembly ---------------------------------------------------------

local function find_node(node, name)
    if node:GetName() == name then return node end
    for i = 0, node:GetChildCount() - 1 do
        local hit = find_node(node:GetChildAt(i), name)
        if hit then return hit end
    end
    return nil
end

local prev_active = Scene.GetActive()
local donor = Importer.LoadScene(CITY_DIR .. "/Campfire.bin")
if not donor then fail("Campfire.bin did not load") end

local donor_smoke_node = find_node(donor:GetRootNode(), NODE_NAME)
local donor_ps = donor:GetParticleSystem("SmokePlume")
if not donor_smoke_node or not donor_smoke_node:GetParticleRenderer() then
    fail("donor SmokePlume renderer node not found")
end
if not donor_ps then fail("donor SmokePlume particle system not found") end

local mat = nil
donor:ForEachMaterial(function(m)
    if m:GetName() == "Material_Smoke" then mat = m end
end)
if not mat then fail("donor Material_Smoke not found") end

local scene = Scene.Create("FactorySmokeFragment", CITY_DIR .. "/", OcTree.Create())
Scene.SetActive(scene)
local root = scene:GetRootNode()

local factory = SceneNode.Create("FactorySmoke")
factory:SetLocalPosition(Vector4(0.0, 0.0, 0.0, 1.0))
factory:SetLocalRoattion(Quaternion(0.0, 0.0, 0.0, 1.0))
factory:SetLocalScale(1.0)
root:AddChild(factory)

donor_smoke_node:RemoveFromParent()
factory:AddChild(donor_smoke_node)
donor_smoke_node:SetLocalPosition(Vector4(0.0, 0.0, 0.0, 1.0))
donor_smoke_node:SetLocalRoattion(Quaternion(0.0, 0.0, 0.0, 1.0))
donor_smoke_node:SetLocalScale(1.0)

local pr = donor_smoke_node:GetParticleRenderer()
pr:SetSystemName(SYSTEM_NAME)
pr:SetBlendMode(0)

donor_ps:SetName(SYSTEM_NAME)
donor_ps:SetMaxParticles(512)
donor_ps:SetLifetime(12.0)
donor_ps:SetStartSize(95.0)
scene:AddParticleSystem(donor_ps)

mat:SetName(MAT_NAME)
local tex = mat:SetTexture("diffuse_texture", CITY_DIR .. "/" .. TEX_FILE)
tex:SetFilePathAndSRGB(TEX_FILE, false)
scene:AddTexture(tex)
scene:AddMaterial(mat)

root:Recompose(true)

-- Module fields have no Lua setters; round-trip through serialized JSON.
local doc = json_decode(FileUtil.SerializeSceneToString(scene))
local ps_doc = nil
for _, p in ipairs(doc.particleSystems or {}) do
    if p.name == SYSTEM_NAME then ps_doc = p end
end
if not ps_doc then fail("serialized ParticleSystem not found") end

ps_doc.uuid = "6b8e4f21-9a3c-4d7e-b5f0-2c9a1e4d7f01"
ps_doc.lifetime = 12.0
ps_doc.startSize = 95.0
ps_doc.maxParticles = 512
ps_doc.emission = { rateOverTime = 16.0, bursts = arr({}) }
ps_doc.shape = { type = 2, scale = arr({ 1.0, 1.0, 1.0, 1.0 }), radius = 30.0, angle = 72.0 }
ps_doc.velocity = { linear = arr({ 0.22, 1.0, 0.10, 0.0 }), speed = 145.0, inheritFromParent = false }
ps_doc.colorOverLifetime = {
    color = {
        keys = arr({
            { time = 0.0, color = arr({ 0.11, 0.115, 0.125, 0.32 }) },
            { time = 0.2, color = arr({ 0.14, 0.145, 0.155, 0.48 }) },
            { time = 0.7, color = arr({ 0.17, 0.175, 0.185, 0.42 }) },
            { time = 1.0, color = arr({ 0.21, 0.215, 0.225, 0.0 }) },
        }),
    },
}
ps_doc.sizeOverLifetime = {
    size = {
        keys = arr({
            { time = 0.0, value = 0.85 },
            { time = 0.3, value = 1.8 },
            { time = 1.0, value = 5.5 },
        }),
    },
}
ps_doc.rotationOverLifetime = { angularVelocity = 14.0 }
ps_doc.renderer = { materialName = MAT_NAME, blendMode = 0, receiveShadows = false }

local function fix_texture_entry(t)
    t.path = TEX_FILE
    t.srgb = false
    t.mipmap = true
    t.wrap = "clamp_to_edge"
    t.filter = "linear"
end
for _, t in ipairs(doc.textures or {}) do
    if t.path and t.path:find("FactorySmoke") then fix_texture_entry(t) end
end
for _, m in ipairs(doc.materials or {}) do
    if m.name == MAT_NAME then
        for _, t in ipairs(m.textures or {}) do fix_texture_entry(t) end
    end
end

local factory_doc = nil
for _, ch in ipairs(doc.nodes.childs or {}) do
    if ch.name == "FactorySmoke" then factory_doc = ch end
end
if not factory_doc then fail("serialized FactorySmoke node not found") end
factory_doc.uuid = "6b8e4f21-9a3c-4d7e-b5f0-2c9a1e4d7f02"
for _, ch in ipairs(factory_doc.childs or {}) do
    if ch.name == NODE_NAME then
        ch.uuid = "6b8e4f21-9a3c-4d7e-b5f0-2c9a1e4d7f03"
        for _, comp in ipairs(ch.components or {}) do
            if comp.type == "ParticleRenderer" then
                comp.system = SYSTEM_NAME
                comp.material = MAT_NAME
                comp.blendMode = 0
            end
        end
    end
end

local tmp_json = FileUtil.GetAbsPath(CITY_DIR .. "/.factory_smoke_build.json")
local f = io.open(tmp_json, "wb")
if not f then fail("cannot open temp json " .. tmp_json) end
f:write(json_encode(doc))
f:close()

local built = Importer.LoadScene(tmp_json)
os.remove(tmp_json)
if not built then fail("re-import of tuned smoke scene failed") end
Scene.SetActive(built)
local broot = built:GetRootNode()
broot:Recompose(true)

local bfactory = find_node(broot, "FactorySmoke")
local bsmoke = bfactory and find_node(bfactory, NODE_NAME)
local top_ok = false
for i = 0, broot:GetChildCount() - 1 do
    if broot:GetChildAt(i):GetName() == "FactorySmoke" then top_ok = true end
end
if not bfactory or not top_ok then fail("FactorySmoke root missing under scene root") end
if not bsmoke then fail("SmokePlume node missing under FactorySmoke") end
local function check_zero_origin(n, label)
    local p = n:GetLocalPosition()
    if math.abs(p.x) > 1e-4 or math.abs(p.y) > 1e-4 or math.abs(p.z) > 1e-4 then
        fail(label .. " local origin is not zero: " .. tostring(p))
    end
end
check_zero_origin(bfactory, "FactorySmoke")
check_zero_origin(bsmoke, "SmokePlume")

local bpr = bsmoke:GetParticleRenderer()
if not bpr or not bpr:GetSystem() then fail("SmokePlume renderer did not resolve its ParticleSystem") end
local bps = built:GetParticleSystem(SYSTEM_NAME)
if not bps then fail("ParticleSystem missing from built scene: " .. SYSTEM_NAME) end

local forbidden = { FireEmber = true, Feu = true, FireLight = true, Campfire = true }
local function verify_clean(n)
    if forbidden[n:GetName()] then fail("forbidden node present: " .. n:GetName()) end
    if n:GetMeshRender() or n:GetLight() then fail("unexpected mesh/light component on " .. n:GetName()) end
    for i = 0, n:GetChildCount() - 1 do verify_clean(n:GetChildAt(i)) end
end
verify_clean(broot)

local found_mat = false
built:ForEachMaterial(function(m)
    if m:GetName() == MAT_NAME then
        found_mat = true
        local tp = m:GetTexture("diffuse_texture")
        if tp ~= TEX_FILE then fail("unexpected smoke texture path: " .. tostring(tp)) end
    end
end)
if not found_mat then fail("Material_FactorySmoke missing") end

bps:SetExternallyDriven(true)
bps:SetRandomSeed(17)
bps:Reset()
local dt = 1.0 / 60.0
for _ = 1, 720 do bps:Update(dt) end
local alive = bps:GetAliveCount()
if alive < 120 then fail("plume simulation produced too few live particles: " .. alive) end
out(string.format("simulated 12s: alive=%d maxParticles=%d lifetime=%.2f startSize=%.1f",
    alive, bps:GetMaxParticles(), bps:GetLifetime(), bps:GetStartSize()))

local out_bin = CITY_DIR .. "/FactorySmoke.bin"
if not FileUtil.SaveCompressedFile(built, FileUtil.GetAbsPath(out_bin)) then fail("save failed") end

local check = Importer.LoadScene(FileUtil.GetAbsPath(out_bin))
if not check then fail("saved FactorySmoke.bin failed to reload") end
Scene.SetActive(check)
local croot = check:GetRootNode()
croot:Recompose(true)
local cfactory = find_node(croot, "FactorySmoke")
local csmoke = cfactory and find_node(cfactory, NODE_NAME)
local cpr = csmoke and csmoke:GetParticleRenderer()
if not cfactory or not csmoke or not cpr or not cpr:GetSystem() then
    fail("reloaded FactorySmoke.bin lost fragment root or particle resolution")
end
verify_clean(croot)

if prev_active then Scene.SetActive(prev_active) end
out("wrote " .. out_bin .. " (validated root, SmokePlume, resolved system, no fire nodes)")
