#include "ConsoleSettings.h"

#include <cstdlib>
#include <fstream>
#include <system_error>

#include <rapidjson/document.h>
#include <rapidjson/error/en.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>

namespace fury
{
	ConsoleSettings::ConsoleSettings(ConsoleManager& manager)
		: m_Manager(manager)
	{
	}

	ConsoleSettings& ConsoleSettings::Instance()
	{
		static ConsoleSettings settings(ConsoleManager::Instance());
		return settings;
	}

	void ConsoleSettings::Initialize()
	{
		if (const char* overridePath = std::getenv("FURY_CONSOLE_CONFIG"))
		{
			const std::string value(overridePath);
			if (value == "off")
			{
				SetPath({}, false);
				return;
			}
			if (!value.empty())
			{
				SetPath(value);
				return;
			}
		}
		std::error_code error;
		const auto root = std::filesystem::current_path(error);
		SetPath(error ? std::filesystem::path("Saved/Config/Console.json") : root / "Saved/Config/Console.json");
	}

	void ConsoleSettings::SetPath(const std::filesystem::path& path, bool enabled)
	{
		m_Path = path;
		m_Enabled = enabled;
		m_Initialized = true;
		m_Loaded = false;
		m_Writable = true;
		m_Dirty = false;
		m_Values.clear();
	}

	bool ConsoleSettings::Load(std::string& error)
	{
		error.clear();
		if (!IsEnabled()) return true;

		std::ifstream input(m_Path, std::ios::binary);
		if (!input)
		{
			std::error_code filesystemError;
			const bool exists = std::filesystem::exists(m_Path, filesystemError);
			if (!exists && !filesystemError)
			{
				m_Values.clear();
						m_Loaded = true;
				m_Writable = true;
				m_Dirty = false;
				return true;
			}
			error = "cannot read console settings '" + m_Path.string() + "'";
			m_Writable = false;
			Warn(error);
			return false;
		}

		const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
		rapidjson::Document document;
		document.Parse(text.data(), text.size());
		auto fail = [&](const std::string& message)
		{
			error = message;
			m_Loaded = false;
			m_Writable = false;
			Warn(message);
			return false;
		};
		if (document.HasParseError())
			return fail("cannot parse console settings '" + m_Path.string() + "': " + rapidjson::GetParseError_En(document.GetParseError()));
		if (!document.IsObject() || !document.HasMember("version") || !document["version"].IsInt() ||
			document["version"].GetInt() != 1 || !document.HasMember("variables") || !document["variables"].IsObject())
			return fail("console settings '" + m_Path.string() + "' must contain version 1 and a variables object");

		std::map<std::string, std::string> values;
		for (auto it = document["variables"].MemberBegin(); it != document["variables"].MemberEnd(); ++it)
		{
			if (!it->value.IsString()) return fail("console setting '" + std::string(it->name.GetString()) + "' must use a string value");
			values.emplace(ConsoleManager::CanonicalName(it->name.GetString()), it->value.GetString());
		}
		m_Values = std::move(values);
		m_Loaded = true;
		m_Writable = true;
		m_Dirty = false;
		return true;
	}

	void ConsoleSettings::ApplyStartup()
	{
		if (!IsEnabled()) return;
		if (!m_Loaded)
		{
			std::string error;
			if (!Load(error)) return;
		}
		for (const auto& pair : m_Values) Apply(pair.first, pair.second, true);
	}

	void ConsoleSettings::ApplyDeferred()
	{
		if (IsEnabled())
		{
			for (const auto& pair : m_Values)
			{
				auto entry = m_Manager.Find(pair.first);
				if (!entry || HasConsoleFlag(entry->Descriptor().flags, ConsoleFlags::StartupReadOnly) ||
					static_cast<int>(entry->LastSetBy()) > static_cast<int>(ConsoleSetBy::Settings)) continue;
				ConsoleResult result = m_Manager.Set(pair.first, pair.second, ConsoleSetBy::Settings);
				if (result.status != ConsoleStatus::Success)
					Warn("console setting '" + pair.first + "' was not applied: " + result.text);
			}
			}
		m_Manager.CloseStartupWindow();
	}

	void ConsoleSettings::Apply(const std::string& name, const std::string& value, bool deferUnavailable)
	{
		auto entry = m_Manager.Find(name);
		if (entry && static_cast<int>(entry->LastSetBy()) > static_cast<int>(ConsoleSetBy::Settings)) return;
		ConsoleResult result = m_Manager.Set(name, value, ConsoleSetBy::Settings);
		if (result.status == ConsoleStatus::Success) return;
		if (result.status == ConsoleStatus::Unhandled)
		{
			Warn("unknown console setting '" + name + "' preserved");
			return;
		}
		if (!deferUnavailable) Warn("console setting '" + name + "' was not applied: " + result.text);
	}

	void ConsoleSettings::CaptureInteractive(const std::string& line, const ConsoleResult& result)
	{
		if (!IsEnabled() || !m_Loaded || result.status != ConsoleStatus::Success) return;
		std::vector<std::string> tokens;
		std::string error;
		if (!ConsoleManager::Tokenize(line, tokens, error) || tokens.size() != 2) return;
		auto entry = m_Manager.Find(tokens[0]);
		if (!entry || entry->Descriptor().kind != ConsoleKind::Variable || entry->LastSetBy() != ConsoleSetBy::Console ||
			HasConsoleFlag(entry->Descriptor().flags, ConsoleFlags::StartupReadOnly)) return;
		std::string value;
		if (!entry->GetValue(value, error)) return;
		const std::string name = entry->Descriptor().name;
		auto found = m_Values.find(name);
		if (found != m_Values.end() && found->second == value) return;
		m_Values[name] = value;
		MarkDirty();
	}

	ConsoleResult ConsoleSettings::Reload()
	{
		if (!IsEnabled()) return ConsoleResult::Error("console settings are unavailable");
		std::string error;
		if (!Load(error)) return ConsoleResult::Error(error);
		int applied = 0;
		for (const auto& pair : m_Values)
		{
			auto entry = m_Manager.Find(pair.first);
			if (!entry)
			{
				Warn("unknown console setting '" + pair.first + "' preserved");
				continue;
			}
			if (HasConsoleFlag(entry->Descriptor().flags, ConsoleFlags::StartupReadOnly)) continue;
			ConsoleResult result = m_Manager.Set(pair.first, pair.second, ConsoleSetBy::Console);
			if (result.status != ConsoleStatus::Success)
			{
				Warn("console setting '" + pair.first + "' was not reloaded: " + result.text);
				continue;
			}
			entry->MarkSetBy(ConsoleSetBy::Settings);
			++applied;
		}
		return ConsoleResult::Success("reloaded " + std::to_string(applied) + " console settings; startup-only values apply next launch");
	}

	ConsoleResult ConsoleSettings::Reset(const std::string& name)
	{
		if (!IsEnabled()) return ConsoleResult::Error("console settings are unavailable");
		auto entry = m_Manager.Find(name);
		if (!entry || entry->Descriptor().kind != ConsoleKind::Variable)
			return ConsoleResult::Error("unknown console variable '" + name + "'");
		const std::string canonical = entry->Descriptor().name;
		const bool startup = HasConsoleFlag(entry->Descriptor().flags, ConsoleFlags::StartupReadOnly);
		if (!startup)
		{
			ConsoleResult result = m_Manager.Set(canonical, entry->Descriptor().default_text, ConsoleSetBy::Console);
			if (result.status != ConsoleStatus::Success) return result;
		}
		m_Values.erase(canonical);
		MarkDirty();
		return ConsoleResult::Success(startup ? canonical + " reset for next launch" : canonical + " reset to " + entry->Descriptor().default_text);
	}

	ConsoleResult ConsoleSettings::SetStartup(const std::string& name, const std::string& value)
	{
		if (!IsEnabled()) return ConsoleResult::Error("console settings are unavailable");
		auto entry = m_Manager.Find(name);
		if (!entry || entry->Descriptor().kind != ConsoleKind::Variable)
			return ConsoleResult::Error("unknown console variable '" + name + "'");
		if (!HasConsoleFlag(entry->Descriptor().flags, ConsoleFlags::StartupReadOnly))
			return ConsoleResult::Error(name + " is not a startup-read-only variable");
		std::string canonicalValue;
		std::string error;
		if (!entry->ValidateValue(value, canonicalValue, error)) return ConsoleResult::Error(error);
		m_Values[entry->Descriptor().name] = canonicalValue;
		MarkDirty();
		return ConsoleResult::Success(entry->Descriptor().name + " = " + canonicalValue + " for next launch; restart required");
	}

	bool ConsoleSettings::Flush(std::string& error)
	{
		error.clear();
		if (!IsEnabled() || !m_Dirty) return true;
		if (!m_Writable)
		{
			error = "console settings are read-only after a load error: '" + m_Path.string() + "'";
			return false;
		}

		std::error_code filesystemError;
		if (m_Path.has_parent_path()) std::filesystem::create_directories(m_Path.parent_path(), filesystemError);
		if (filesystemError)
		{
			error = "cannot create console settings directory: " + filesystemError.message();
			return false;
		}

		rapidjson::StringBuffer buffer;
		rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
		writer.StartObject();
		writer.Key("version");
		writer.Int(1);
		writer.Key("variables");
		writer.StartObject();
		for (const auto& pair : m_Values)
		{
			writer.Key(pair.first.c_str());
			writer.String(pair.second.c_str());
		}
		writer.EndObject();
		writer.EndObject();

		std::filesystem::path temporary = m_Path;
		temporary += ".tmp";
		{
			std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
			if (!output)
			{
				error = "cannot open console settings temporary file '" + temporary.string() + "'";
				return false;
			}
			output.write(buffer.GetString(), static_cast<std::streamsize>(buffer.GetSize()));
			output.put('\n');
			output.close();
			if (!output)
			{
				error = "failed while writing console settings '" + temporary.string() + "'";
				return false;
			}
		}
		std::filesystem::rename(temporary, m_Path, filesystemError);
		if (filesystemError)
		{
			std::filesystem::remove(temporary);
			error = "cannot replace console settings '" + m_Path.string() + "': " + filesystemError.message();
			return false;
		}
		m_Dirty = false;
		return true;
	}

	bool ConsoleSettings::HasOverride(const std::string& name) const
	{
		return m_Values.find(ConsoleManager::CanonicalName(name)) != m_Values.end();
	}

	std::string ConsoleSettings::OverrideValue(const std::string& name) const
	{
		auto found = m_Values.find(ConsoleManager::CanonicalName(name));
		return found == m_Values.end() ? std::string() : found->second;
	}

	void ConsoleSettings::Warn(const std::string& text) const
	{
		if (m_WarningHandler) m_WarningHandler(text);
	}

	void ConsoleSettings::MarkDirty()
	{
		if (IsEnabled()) m_Dirty = true;
	}
}
