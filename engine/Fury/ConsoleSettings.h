#ifndef _FURY_CONSOLE_SETTINGS_H_
#define _FURY_CONSOLE_SETTINGS_H_

#include <filesystem>
#include <functional>
#include <map>
#include <string>

#include "ConsoleManager.h"

namespace fury
{
	class FURY_API ConsoleSettings
	{
	public:
		using WarningHandler = std::function<void(const std::string&)>;

		explicit ConsoleSettings(ConsoleManager& manager);

		static ConsoleSettings& Instance();

		void Initialize();
		void SetPath(const std::filesystem::path& path, bool enabled = true);
		void SetWarningHandler(WarningHandler handler) { m_WarningHandler = std::move(handler); }

		bool Load(std::string& error);
		void ApplyStartup();
		void ApplyDeferred();
		void CaptureInteractive(const std::string& line, const ConsoleResult& result);

		ConsoleResult Reload();
		ConsoleResult Reset(const std::string& name);
		ConsoleResult SetStartup(const std::string& name, const std::string& value);
		bool Flush(std::string& error);

		bool IsEnabled() const { return m_Initialized && m_Enabled; }
		bool IsLoaded() const { return m_Loaded; }
		bool Dirty() const { return m_Dirty; }
		const std::filesystem::path& Path() const { return m_Path; }
		bool HasOverride(const std::string& name) const;
		std::string OverrideValue(const std::string& name) const;

	private:
		void Warn(const std::string& text) const;
		void Apply(const std::string& name, const std::string& value, bool deferUnavailable);
		void MarkDirty();

		ConsoleManager& m_Manager;
		std::filesystem::path m_Path;
		std::map<std::string, std::string> m_Values;
		WarningHandler m_WarningHandler;
		bool m_Initialized = false;
		bool m_Enabled = true;
		bool m_Loaded = false;
		bool m_Writable = true;
		bool m_Dirty = false;
	};
}

#endif // _FURY_CONSOLE_SETTINGS_H_
