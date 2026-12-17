#include "Fury/ConfigLayers.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <system_error>

#include <rapidjson/document.h>
#include <rapidjson/error/en.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>

#include "Fury/AssetBackend.h"

namespace fury
{
	namespace
	{
		constexpr const char* kBaseEnginePath = "Resource/Config/BaseEngine.json";
		constexpr const char* kDefaultEnginePath = "Config/DefaultEngine.json";
		constexpr const char* kBaseEditorPath = "Resource/Config/BaseEditor.json";
		constexpr const char* kDefaultEditorPath = "Config/DefaultEditor.json";

		std::string Lower(std::string value)
		{
			std::transform(value.begin(), value.end(), value.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return value;
		}

		bool HasGroup(const std::vector<std::string>& groups, const std::string& group)
		{
			return std::find(groups.begin(), groups.end(), group) != groups.end();
		}
	}

	ConfigLayers::ConfigLayers(ConsoleManager& manager)
		: m_Manager(manager)
	{
	}

	ConfigLayers& ConfigLayers::Instance()
	{
		static ConfigLayers* layers = [] {
			ConfigLayers* created = new ConfigLayers(ConsoleManager::Instance());
			created->Load(false);
			return created;
		}();
		return *layers;
	}

	void ConfigLayers::SetWarningHandler(WarningHandler handler)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		m_WarningHandler = std::move(handler);
	}

	void ConfigLayers::SetBatchHooks(std::function<void()> begin, std::function<void()> end)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		m_BeginBatch = std::move(begin);
		m_EndBatch = std::move(end);
	}

	void ConfigLayers::SetEditor(bool editor)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		m_Editor = editor;
	}

	ConfigVariables& ConfigLayers::MutableLayer(ConfigLayerId id)
	{
		return m_Layers[static_cast<std::size_t>(id)];
	}

	const ConfigVariables& ConfigLayers::Layer(ConfigLayerId id) const
	{
		return m_Layers[static_cast<std::size_t>(id)];
	}

	void ConfigLayers::SetLayer(ConfigLayerId id, ConfigVariables values)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		MutableLayer(id) = std::move(values);
	}

	void ConfigLayers::Warn(const std::string& text) const
	{
		if (m_WarningHandler) m_WarningHandler(text);
		else std::cerr << text << std::endl;
	}

	void ConfigLayers::ReadInto(const std::string& text, ConfigLayerId id, const std::string& path)
	{
		ConfigVariables variables;
		std::vector<std::string> warnings;
		std::string error;
		if (!ParseDocument(text, variables, warnings, error))
		{
			Warn(path + ": " + error);
			return;
		}
		for (const std::string& warning : warnings) Warn(path + ": " + warning);
		MutableLayer(id) = std::move(variables);
	}

	void ConfigLayers::Load(bool editor)
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		m_Editor = editor;
		LoadFiles();
	}

	void ConfigLayers::ReloadFiles()
	{
		std::lock_guard<std::mutex> lock(m_Mutex);
		LoadFiles();
	}

	void ConfigLayers::LoadFiles()
	{
		auto readAsset = [this](const char* path, ConfigLayerId id) {
			MutableLayer(id).clear();
			std::vector<unsigned char> bytes;
			if (!AssetBackend::ReadAssetBytes(path, bytes)) return;
			ReadInto(std::string(bytes.begin(), bytes.end()), id, path);
		};
		auto readLoose = [this](const char* path, ConfigLayerId id) {
			MutableLayer(id).clear();
			std::ifstream input(path, std::ios::binary);
			if (!input) return;
			ReadInto(std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>()), id, path);
		};
		readAsset(kBaseEnginePath, ConfigLayerId::BaseEngine);
		readLoose(kDefaultEnginePath, ConfigLayerId::DefaultEngine);
		readAsset(kBaseEditorPath, ConfigLayerId::BaseEditor);
		readLoose(kDefaultEditorPath, ConfigLayerId::DefaultEditor);
	}

	bool ConfigLayers::Remember(const std::string& name, const std::string& value, ConsoleSetBy source)
	{
		ConfigLayerId id = ConfigLayerId::LaunchDefaults;
		switch (source)
		{
		case ConsoleSetBy::LuaStartup: id = ConfigLayerId::LaunchDefaults; break;
		case ConsoleSetBy::Editor: id = ConfigLayerId::EditorValues; break;
		case ConsoleSetBy::Environment: id = ConfigLayerId::Environment; break;
		case ConsoleSetBy::CommandLine: id = ConfigLayerId::CommandLine; break;
		default: return false;
		}
		const std::string canonicalName = ConsoleManager::CanonicalName(name);
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			MutableLayer(id)[canonicalName] = value;
		}
		return m_Manager.Set(canonicalName, value, source).status == ConsoleStatus::Success;
	}

	bool ConfigLayers::IsEditorLayerName(const std::string& name) const
	{
		const std::string canonicalName = ConsoleManager::CanonicalName(name);
		std::lock_guard<std::mutex> lock(m_Mutex);
		const ConfigVariables& base = Layer(ConfigLayerId::BaseEditor);
		const ConfigVariables& defaults = Layer(ConfigLayerId::DefaultEditor);
		return base.find(canonicalName) != base.end() || defaults.find(canonicalName) != defaults.end();
	}

	std::string ConfigLayers::LayerDefault(const std::string& name) const
	{
		auto entry = m_Manager.Find(name);
		if (!entry) return std::string();
		const std::string canonicalName = ConsoleManager::CanonicalName(name);
		std::string value = entry->Descriptor().default_text;
		for (ConfigLayerId id : { ConfigLayerId::BaseEngine, ConfigLayerId::DefaultEngine, ConfigLayerId::LaunchDefaults })
		{
			const ConfigVariables& layer = Layer(id);
			auto found = layer.find(canonicalName);
			if (found == layer.end()) continue;
			std::string canonical;
			std::string error;
			if (entry->ValidateValue(found->second, canonical, error)) value = canonical;
		}
		return value;
	}

	bool ConfigLayers::ApplyStored(const std::string& name, const std::string& value, std::string& error)
	{
		auto entry = m_Manager.Find(name);
		if (!entry || entry->Descriptor().kind != ConsoleKind::Variable)
		{
			error = "unknown console variable '" + name + "'";
			return false;
		}
		const ConsoleSetBy current = entry->LastSetBy();
		if (current == ConsoleSetBy::Editor || current == ConsoleSetBy::Environment ||
			current == ConsoleSetBy::CommandLine)
		{
			error = name + " is set by " + ConsoleSetByName(current) + "; the scene value was not applied";
			return false;
		}
		const bool live = current == ConsoleSetBy::Code || current == ConsoleSetBy::Console;
		const ConsoleResult result = live
			? m_Manager.SetWithCurrentPriority(name, value)
			: m_Manager.Set(name, value, ConsoleSetBy::Scene);
		if (result.status != ConsoleStatus::Success)
		{
			error = result.text;
			return false;
		}
		return true;
	}

	void ConfigLayers::ApplyLayer(const ConfigVariables& values, ConsoleSetBy source, const std::string& label)
	{
		const bool startupOpen = m_Manager.StartupWindowOpen();
		for (const auto& pair : values)
		{
			auto entry = m_Manager.Find(pair.first);
			if (!entry)
			{
				Warn(label + ": unknown console variable '" + pair.first + "'");
				continue;
			}
			const ConsoleDescriptor& descriptor = entry->Descriptor();
			if (descriptor.kind != ConsoleKind::Variable)
			{
				Warn(label + ": '" + pair.first + "' is a command");
				continue;
			}
			if (HasConsoleFlag(descriptor.flags, ConsoleFlags::StartupReadOnly) && !startupOpen) continue;
			std::string canonical;
			std::string error;
			if (!entry->ValidateValue(pair.second, canonical, error))
			{
				Warn(label + ": '" + pair.first + "' was not applied: " + error);
				continue;
			}
			if (entry->LastSetBy() > source) continue;
			if (entry->LastSetBy() == ConsoleSetBy::Constructor && canonical == descriptor.default_text)
			{
				entry->MarkSetBy(source);
				continue;
			}
			const ConsoleResult result = m_Manager.Set(pair.first, canonical, source);
			if (result.status != ConsoleStatus::Success)
				Warn(label + ": '" + pair.first + "' was not applied: " + result.text);
		}
	}

	void ConfigLayers::ApplyScene(const ConfigVariables& values, const std::string& label)
	{
		const std::string prefix = label.empty() ? std::string("scene config")
			: "scene config '" + label + "'";
		const bool startupOpen = m_Manager.StartupWindowOpen();
		for (const auto& pair : values)
		{
			auto entry = m_Manager.Find(pair.first);
			if (!entry)
			{
				Warn(prefix + ": unknown console variable '" + pair.first + "' kept but not applied");
				continue;
			}
			const ConsoleDescriptor& descriptor = entry->Descriptor();
			if (descriptor.kind != ConsoleKind::Variable)
			{
				Warn(prefix + ": '" + pair.first + "' is a command; kept but not applied");
				continue;
			}
			std::string canonical;
			std::string error;
			if (!entry->ValidateValue(pair.second, canonical, error))
			{
				Warn(prefix + ": '" + pair.first + "' kept but not applied: " + error);
				continue;
			}
			if (HasConsoleFlag(descriptor.flags, ConsoleFlags::StartupReadOnly) && !startupOpen)
			{
				std::string live;
				if (!entry->GetValue(live, error) || live != canonical)
				{
					Warn(prefix + ": startup value '" + pair.first + "' = '" + canonical +
						"' was not applied; the running session uses '" + live + "' (restart required)");
				}
				continue;
			}
			// Environment and command line outrank the scene.
			const ConfigVariables& commandLine = Layer(ConfigLayerId::CommandLine);
			const ConfigVariables& environment = Layer(ConfigLayerId::Environment);
			const auto commandLineEntry = commandLine.find(pair.first);
			const auto environmentEntry = environment.find(pair.first);
			if (commandLineEntry != commandLine.end() || environmentEntry != environment.end())
			{
				const bool fromCommandLine = commandLineEntry != commandLine.end();
				const std::string& higher = fromCommandLine ? commandLineEntry->second : environmentEntry->second;
				std::string higherValue;
				if (entry->ValidateValue(higher, higherValue, error) && higherValue != canonical)
					Warn(prefix + ": '" + pair.first + "' = '" + canonical + "' was not applied; " +
						(fromCommandLine ? "the command line" : "the environment") + " sets '" + higherValue + "'");
				continue;
			}
			const ConsoleResult result = m_Manager.Set(pair.first, canonical, ConsoleSetBy::Scene);
			if (result.status != ConsoleStatus::Success)
				Warn(prefix + ": '" + pair.first + "' was not applied: " + result.text);
		}
	}

	void ConfigLayers::Rebuild(const ConfigVariables* scene, const std::string& sceneLabel)
	{
		std::function<void()> begin;
		std::function<void()> end;
		{
			std::lock_guard<std::mutex> lock(m_Mutex);
			begin = m_BeginBatch;
			end = m_EndBatch;
		}
		if (begin) begin();
		m_Manager.ResetToDefaults();
		ApplyLayer(Layer(ConfigLayerId::BaseEngine), ConsoleSetBy::Base, kBaseEnginePath);
		ApplyLayer(Layer(ConfigLayerId::DefaultEngine), ConsoleSetBy::Default, kDefaultEnginePath);
		ApplyLayer(Layer(ConfigLayerId::LaunchDefaults), ConsoleSetBy::LuaStartup, "per-launch default");
		if (scene) ApplyScene(*scene, sceneLabel);
		if (m_Editor)
		{
			ApplyLayer(Layer(ConfigLayerId::BaseEditor), ConsoleSetBy::Editor, kBaseEditorPath);
			ApplyLayer(Layer(ConfigLayerId::DefaultEditor), ConsoleSetBy::Editor, kDefaultEditorPath);
			ApplyLayer(Layer(ConfigLayerId::EditorValues), ConsoleSetBy::Editor, "imgui.ini");
		}
		ApplyLayer(Layer(ConfigLayerId::Environment), ConsoleSetBy::Environment, "environment");
		ApplyLayer(Layer(ConfigLayerId::CommandLine), ConsoleSetBy::CommandLine, "command line");
		if (end) end();
	}

	bool ConfigLayers::GenerateBaseFiles(const std::string& layersPath, const std::string& outputDirectory,
		std::string& error)
	{
		std::ifstream input(layersPath, std::ios::binary);
		if (!input)
		{
			error = "cannot read layer mapping '" + layersPath + "'";
			return false;
		}
		const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
		rapidjson::Document document;
		document.Parse(text.data(), text.size());
		if (document.HasParseError() || !document.IsObject() || !document.HasMember("version") ||
			!document["version"].IsInt() || document["version"].GetInt() != 1)
		{
			error = "layer mapping '" + layersPath + "' must contain version 1";
			return false;
		}
		auto readGroups = [&document](const char* key, std::vector<std::string>& groups) {
			if (!document.HasMember(key) || !document[key].IsArray()) return;
			for (const auto& value : document[key].GetArray())
				if (value.IsString()) groups.push_back(Lower(value.GetString()));
		};
		std::vector<std::string> engineGroups;
		std::vector<std::string> editorGroups;
		readGroups("engine", engineGroups);
		readGroups("editor", editorGroups);

		ConfigVariables engine;
		ConfigVariables editor;
		for (const ConsoleDescriptor& descriptor : m_Manager.Enumerate())
		{
			if (descriptor.kind != ConsoleKind::Variable) continue;
			const std::string group = Lower(descriptor.group);
			if (HasGroup(engineGroups, group)) engine[descriptor.name] = descriptor.default_text;
			if (HasGroup(editorGroups, group)) editor[descriptor.name] = descriptor.default_text;
		}

		std::error_code filesystemError;
		std::filesystem::create_directories(outputDirectory, filesystemError);
		if (filesystemError)
		{
			error = "cannot create '" + outputDirectory + "': " + filesystemError.message();
			return false;
		}
		const std::filesystem::path directory(outputDirectory);
		if (!WriteLooseFile((directory / "BaseEngine.json").string(), engine, error)) return false;
		return WriteLooseFile((directory / "BaseEditor.json").string(), editor, error);
	}

	bool ConfigLayers::ParseDocument(const std::string& text, ConfigVariables& out,
		std::vector<std::string>& warnings, std::string& error)
	{
		out.clear();
		error.clear();
		rapidjson::Document document;
		document.Parse(text.data(), text.size());
		if (document.HasParseError())
		{
			error = std::string("cannot parse: ") + rapidjson::GetParseError_En(document.GetParseError());
			return false;
		}
		if (!document.IsObject() || !document.HasMember("version") || !document["version"].IsInt() ||
			document["version"].GetInt() != 1 || !document.HasMember("variables") ||
			!document["variables"].IsObject())
		{
			error = "expected version 1 and a variables object";
			return false;
		}
		for (auto it = document["variables"].MemberBegin(); it != document["variables"].MemberEnd(); ++it)
		{
			const std::string name = it->name.GetString();
			if (!it->value.IsString())
			{
				warnings.push_back("'" + name + "' must use a string value");
				continue;
			}
			out.emplace(ConsoleManager::CanonicalName(name), it->value.GetString());
		}
		return true;
	}

	std::string ConfigLayers::WriteDocument(const ConfigVariables& variables)
	{
		rapidjson::StringBuffer buffer;
		rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
		writer.StartObject();
		writer.Key("version");
		writer.Int(1);
		writer.Key("variables");
		writer.StartObject();
		for (const auto& pair : variables)
		{
			writer.Key(pair.first.c_str());
			writer.String(pair.second.c_str());
		}
		writer.EndObject();
		writer.EndObject();
		return std::string(buffer.GetString(), buffer.GetSize()) + "\n";
	}

	bool ConfigLayers::ReadLooseFile(const std::string& path, ConfigVariables& out,
		std::vector<std::string>& warnings, std::string& error)
	{
		out.clear();
		error.clear();
		std::ifstream input(path, std::ios::binary);
		if (!input)
		{
			std::error_code filesystemError;
			if (!std::filesystem::exists(path, filesystemError)) return false;
			error = "cannot read '" + path + "'";
			return false;
		}
		const std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
		return ParseDocument(text, out, warnings, error);
	}

	ConfigVariables ConfigLayers::ReadLooseOrPacked(const std::string& path,
		std::vector<std::string>& warnings)
	{
		ConfigVariables variables;
		std::string error;
		if (!ReadLooseFile(path, variables, warnings, error))
		{
			if (!error.empty()) warnings.push_back(error);
			std::vector<unsigned char> bytes;
			if (!AssetBackend::ReadAssetBytes(path, bytes)) return {};
			if (!ParseDocument(std::string(bytes.begin(), bytes.end()), variables, warnings, error))
			{
				warnings.push_back(error);
				return {};
			}
		}
		return variables;
	}

	bool ConfigLayers::WriteLooseFile(const std::string& path, const ConfigVariables& variables,
		std::string& error)
	{
		error.clear();
		const std::filesystem::path target(path);
		std::error_code filesystemError;
		if (target.has_parent_path()) std::filesystem::create_directories(target.parent_path(), filesystemError);
		if (filesystemError)
		{
			error = "cannot create '" + target.parent_path().string() + "': " + filesystemError.message();
			return false;
		}
		const std::string text = WriteDocument(variables);
		std::filesystem::path temporary = target;
		temporary += ".tmp";
		{
			std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
			if (!output)
			{
				error = "cannot open '" + temporary.string() + "' for writing";
				return false;
			}
			output.write(text.data(), static_cast<std::streamsize>(text.size()));
			output.close();
			if (!output)
			{
				error = "failed while writing '" + temporary.string() + "'";
				return false;
			}
		}
		std::filesystem::rename(temporary, target, filesystemError);
		if (filesystemError)
		{
			std::filesystem::remove(temporary);
			error = "cannot replace '" + path + "': " + filesystemError.message();
			return false;
		}
		return true;
	}
}
