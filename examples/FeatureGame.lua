-- FeatureGame.lua - city showcase demo shell.
--   ./fury FeatureGame.lua [hdr=0|hdr=1]   (or FEATUREGAME_HDR=0|1)
-- Loads Projects/city/city.bin with its saved render settings
-- (PBR pipeline + CSM + ACES/FXAA); hdr= overrides the saved HDR flag.
-- No IslandGame menus, options, or player state machine here.

local BootConfig = require("BootConfig")

local octree = nil
local scene = nil
local pl = nil
local ocean = nil
local animators = {}
local smoke = nil

local DOC_OVERLAY = "ui/feature_overlay.rml"
local DETERMINISTIC = rawget(_G, "FURY_DETERMINISTIC") == 1
local BOOT_SCENE = rawget(_G, "FURY_BOOT_SCENE") or "Projects/city/city.bin"

-- ---------------------------------------------------------------- hdr seam

-- nil = keep the scene's saved setting; "0"/"1" = force HDR off/on.
local hdr_override = rawget(_G, "FURY_HDR")
do
	if hdr_override ~= nil then hdr_override = tostring(hdr_override) end
	local env = os.getenv("FEATUREGAME_HDR")
	if env ~= nil and env ~= "" then hdr_override = env end
	local a = arg and arg[1]
	if a then
		local v = a:match("^hdr=(%w+)$")
		if v then hdr_override = v end
	end
end
if hdr_override ~= nil then
	hdr_override = (hdr_override ~= "0" and hdr_override ~= "false") and "1" or "0"
end

-- ---------------------------------------------------------------- boot

local function on_init()
	octree = OcTree.Create()

	Scene.SetActive(Scene.Create("feature_game", BOOT_SCENE:match("^(.*[/\\])") or "", octree))
	if not Scene.LoadActive(BOOT_SCENE) then
		io.stderr:write("FeatureGame: failed to load " .. BOOT_SCENE .. "\n")
		if _G.Web then Web.Fatal("Scene", "failed to load " .. BOOT_SCENE) end
		Window.Close()
		return
	end
	scene = Scene.GetActive()
	if DETERMINISTIC then
		ocean = scene:GetRootNode():FindChildRecursively("Ocean"):GetOceanComponent()
		for _, name in ipairs({ "MiniMaleA", "MiniFemaleB", "CubeHuman", "CubeDog", "CubeCat" }) do
			local node = scene:GetRootNode():FindChildRecursively(name)
			if node then animators[#animators + 1] = node:GetAnimator() end
		end
	end
	smoke = scene:GetParticleSystem("SmokePlume")
	if smoke then
		if DETERMINISTIC then smoke:SetExternallyDriven(true) end
		smoke:SetRandomSeed(17)
		for _ = 1, 720 do smoke:Update(1.0 / 60.0) end
	end

	Pipeline.SetActive(DeferredPipeline.Create("pipeline"))
	pl = Pipeline.GetActive()
	local rs = scene:GetRenderSettings()
	local pipe_path = rs and rs:GetPipelinePath() or ""
	if pipe_path == "" then
		pipe_path = "Resource/Pipeline/DeferredLightingPBR.json"
	end
	local full_pipe = FileUtil.GetAbsPath(pipe_path)
	-- The pipeline file needs a GL context; headless tests (FEATUREGAME_NO_RUN) skip it.
	if FileUtil.FileExist(full_pipe) and not _G.FEATUREGAME_NO_RUN then
		FileUtil.LoadPipelineFromFile(pl, full_pipe)
	end
	PostProcess.LoadFromDirectory("Resource/PostProcess")

	-- HDR seam: identical scene/camera/content, only the output config flips.
	if rs then
		-- A live console write: the override never touches the scene's config.
		if hdr_override and not _G.FEATUREGAME_NO_RUN then Console.Execute("r.hdr " .. hdr_override) end
		Pipeline.ApplyRenderSettings(pl, rs)
		print(string.format("FeatureGame: hdr=%s csm=%s pipeline=%s",
			tostring(Console.Get("r.hdr") == "1"), tostring(Console.Get("r.csm") == "1"),
			rs:GetPipelinePath()))
	end

	-- saved inspection camera
	local cam_node = scene:GetRootNode():FindChildRecursively("MainCamera")
	if cam_node then pl:SetCurrentCamera(cam_node) end

	-- overlay (fonts first: the document resolves LatoLatin via the shared stylesheet)
	rmlui:LoadFontFace("Engine/Ui/Fonts/LatoLatin-Regular.ttf")
	rmlui:LoadFontFace("Engine/Ui/Fonts/LatoLatin-Bold.ttf")
	rmlui.contexts["main"]:Update()
	GameUI.LoadDocument(DOC_OVERLAY)
	-- Show then Update so RmlUi resolves fonts and text metrics before the first frame.
	local doc = rmlui.contexts["main"].documents[DOC_OVERLAY]
	if not doc and _G.Web then
		Web.Fatal("UI", "failed to load " .. DOC_OVERLAY)
		Window.Close()
		return
	end
	if doc then
		local badge = doc:GetElementById("hdr-badge")
		if badge then
			local on = Console.Get("r.hdr") == "1"
			badge.inner_rml = on and "HDR ON" or "HDR OFF"
			badge:SetClass("active", on and true or false)
		end
	end
	GameUI.Show(DOC_OVERLAY)
	rmlui.contexts["main"]:Update()
	rmlui.contexts["main"]:Update()
	if DETERMINISTIC then
		local el = doc and doc:GetElementById("fps")
		if el then el.inner_rml = "60" end
	end
end

local fps_accum, fps_frames = 0.0, 0
local esc_was = false
local deterministic_frames = 0

local function on_update(dt)
	local input = InputUtil.Instance()
	if input then
		local esc_now = input:GetKeyDown(Key.Escape)
		if esc_now and not esc_was then Window.Close() end
		esc_was = esc_now
	end

	-- Headless tests have no GL context; nothing renders.
	if DETERMINISTIC then
		Engine.SetTime(8.0)
		if ocean then ocean:SetWaveTime(8.0) end
		for _, animator in ipairs(animators) do
			for i = 0, animator:GetStateCount() - 1 do
				local state = animator:GetStateAt(i)
				if state then
					local length = state:GetLength()
					local t = 0.8
					if length > 0.0 then t = t % length end
					state:SetEnabled(true)
					state:SetSpeed(0.0)
					state:SetTime(t)
				end
			end
		end
		if smoke then
			smoke:Reset()
			smoke:SetRandomSeed(17)
			for _ = 1, 720 do smoke:Update(1.0 / 60.0) end
		end
	end
	if not _G.FEATUREGAME_NO_RUN then
		pl:Execute(octree)
	end
	if DETERMINISTIC then
		deterministic_frames = deterministic_frames + 1
		if deterministic_frames == 40 and _G.Web then Web.Mark("deterministic_ready") end
	end

	-- overlay fps counter, refreshed 4x per second
	fps_accum = fps_accum + dt
	fps_frames = fps_frames + 1
	if fps_accum >= 0.25 and not DETERMINISTIC then
		local doc = rmlui.contexts["main"].documents[DOC_OVERLAY]
		local el = doc and doc:GetElementById("fps")
		if el then
			el.inner_rml = tostring(math.floor(fps_frames / fps_accum + 0.5))
		end
		fps_accum, fps_frames = 0.0, 0
	end
end

-- Headless tests set FEATUREGAME_NO_RUN and drive these hooks instead of Engine.run.
if _G.FEATUREGAME_NO_RUN then
	_G.FEATUREGAME = {
		on_init = on_init,
		on_update = on_update,
		hdr = function()
			local value = Console.Get("r.hdr")
			if value == nil then return nil end
			return value == "1"
		end,
	}
else
	BootConfig.apply(BOOT_SCENE)
	Engine.run({ on_init = on_init, on_update = on_update })
end
