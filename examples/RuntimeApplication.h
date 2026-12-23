#ifndef FURY_RUNTIME_APPLICATION_H_
#define FURY_RUNTIME_APPLICATION_H_

#include <memory>

#include <sol/sol.hpp>

#include <Fury/Editor/Editor.h>
#include <Fury/GameUI.h>
#include <Fury/Gui.h>
#include <Fury/LuaBindings.h>
#include <Fury/Platform/PlatformWindow.h>

namespace fury
{
	class RuntimeApplication
	{
	public:
		RuntimeApplication(LuaBindings::LauncherEngineOptions& options, PlatformWindow& window)
			: m_Options(&options), m_Lua(std::make_unique<sol::state>())
		{
			m_Lua->open_libraries(
				sol::lib::base,
				sol::lib::string,
				sol::lib::math,
				sol::lib::table,
				sol::lib::io,
				sol::lib::os,
				sol::lib::package);
			LuaBindings::Register(*m_Lua);
			m_Lua->script(R"(
local function fury_asset_loadfile(path, ...)
    if type(path) ~= "string" then return nil, "path must be a string" end
    local source = FileUtil.LoadString(path)
    if not source then return nil, "cannot open " .. path end
    return load(source, "@" .. path, ...)
end
loadfile = fury_asset_loadfile
dofile = function(path)
    local chunk, message = fury_asset_loadfile(path)
    if not chunk then error(message, 2) end
    return chunk()
end
table.insert(package.searchers, 1, function(name)
    local path = name:gsub("%.", "/") .. ".lua"
    local chunk = fury_asset_loadfile(path)
    if chunk then return chunk end
    return "\n\tno Fury asset '" .. path .. "'"
end)
)");
			LuaBindings::SetLauncherOptions(m_Options);
			(*m_Lua)["__window"] = &window;
		}

		~RuntimeApplication() { Close(); }

		RuntimeApplication(const RuntimeApplication&) = delete;
		RuntimeApplication& operator=(const RuntimeApplication&) = delete;

		sol::state& Lua() { return *m_Lua; }

		void Close()
		{
			if (m_Lua == nullptr) return;
			LuaBindings::SetLauncherOptions(nullptr);
			Gui::SetMenuBarCallback({});
#if WITH_EDITOR
			Editor::ClearSceneIO();
			Editor::ClearSceneTreeProvider();
			Editor::ClearCommandHandler();
			Editor::ClearCameraControls();
#endif
			Editor::Shutdown();
			GameUI::Shutdown();
			m_Lua.reset();
			m_Options = nullptr;
		}

	private:
		LuaBindings::LauncherEngineOptions* m_Options = nullptr;
		std::unique_ptr<sol::state> m_Lua;
	};
}

#endif
