#include "Fury/AssetBackend.h"
#include "Fury/ConfigLayers.h"
#include "Fury/ConsoleManager.h"
#include "Fury/PakFile.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace
{
	using namespace fury;

	int failures = 0;

	void Check(bool condition, const char* expression)
	{
		if (condition) return;
		std::cerr << "FAILED: " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression)

	bool Contains(const std::vector<std::string>& lines, const std::string& text)
	{
		for (const std::string& line : lines)
			if (line.find(text) != std::string::npos) return true;
		return false;
	}

	void WriteText(const std::filesystem::path& path, const std::string& text)
	{
		std::ofstream stream(path, std::ios::binary | std::ios::trunc);
		stream << text;
	}

	std::string ReadText(const std::filesystem::path& path)
	{
		std::ifstream stream(path, std::ios::binary);
		return std::string((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	}

	ConfigVariables ParseFile(const std::filesystem::path& path)
	{
		ConfigVariables variables;
		std::vector<std::string> warnings;
		std::string error;
		CHECK(ConfigLayers::ReadLooseFile(path.string(), variables, warnings, error));
		return variables;
	}

	void TestRebuild()
	{
		ConsoleManager manager;
		int csm = 1;
		int lod = 0;
		int startup = 1;
		ConsoleVariableRef<int> csmVariable("r.csm", csm, "CSM", "shadow", ConsoleFlags::Runtime, &manager);
		ConsoleVariableRef<int> lodVariable("r.clusterlod", lod, "Cluster LOD", "render", ConsoleFlags::Runtime, &manager,
			[](const int& value, std::string& error) {
				if (value >= 0 && value <= 3) return true;
				error = "r.clusterlod must be in 0..3";
				return false;
			});
		ConsoleVariableRef<int> startupVariable("r.renderthread", startup, "Render thread", "render",
			ConsoleFlags::StartupReadOnly, &manager);
		ConsoleCommand command("dump memory", "", "Dump memory", "dump",
			[](const std::vector<std::string>&) { return ConsoleResult::Success(); }, ConsoleFlags::Runtime, &manager);

		std::vector<std::string> warnings;
		ConfigLayers layers(manager);
		layers.SetWarningHandler([&warnings](const std::string& text) { warnings.push_back(text); });
		layers.SetLayer(ConfigLayerId::BaseEngine, { { "r.csm", "1" } });
		layers.SetLayer(ConfigLayerId::DefaultEngine, { { "r.csm", "0" }, { "r.clusterlod", "2" } });

		// The default file overrides the base file.
		layers.Rebuild(nullptr, "");
		CHECK(csm == 0);
		CHECK(manager.Find("r.csm")->LastSetBy() == ConsoleSetBy::Default);
		CHECK(lod == 2);

		// Any sequence of scenes yields each scene's values.
		const ConfigVariables sceneA = { { "r.clusterlod", "1" } };
		const ConfigVariables sceneB = { { "r.clusterlod", "0" } };
		layers.Rebuild(&sceneA, "A");
		CHECK(lod == 1);
		CHECK(manager.Find("r.clusterlod")->LastSetBy() == ConsoleSetBy::Scene);
		layers.Rebuild(&sceneB, "B");
		CHECK(lod == 0);
		layers.Rebuild(&sceneA, "A");
		CHECK(lod == 1);

		// A console edit does not leak into the next scene.
		CHECK(manager.Set("r.csm", "1", ConsoleSetBy::Console).status == ConsoleStatus::Success);
		CHECK(csm == 1);
		layers.Rebuild(&sceneB, "B");
		CHECK(csm == 0);
		CHECK(manager.Find("r.csm")->LastSetBy() == ConsoleSetBy::Default);

		// A per-launch default override survives scene loads and loses to
		// the scene config.
		layers.Rebuild(nullptr, "");
		CHECK(layers.Remember("r.clusterlod", "3", ConsoleSetBy::LuaStartup));
		layers.Rebuild(&sceneB, "B");
		CHECK(lod == 0);
		const ConfigVariables silent;
		layers.Rebuild(&silent, "silent");
		CHECK(lod == 3);
		CHECK(manager.Find("r.clusterlod")->LastSetBy() == ConsoleSetBy::LuaStartup);
		CHECK(layers.LayerDefault("r.clusterlod") == "3");
		CHECK(layers.LayerDefault("r.csm") == "0");
		layers.Rebuild(&sceneA, "A");
		CHECK(lod == 1);
		CHECK(manager.Find("r.clusterlod")->LastSetBy() == ConsoleSetBy::Scene);

		// Environment outranks the scene and names the skipped entry.
		warnings.clear();
		CHECK(layers.Remember("r.csm", "1", ConsoleSetBy::Environment));
		const ConfigVariables csmScene = { { "r.csm", "0" } };
		layers.Rebuild(&csmScene, "env-scene");
		CHECK(csm == 1);
		CHECK(manager.Find("r.csm")->LastSetBy() == ConsoleSetBy::Environment);
		CHECK(Contains(warnings, "env-scene"));
		CHECK(Contains(warnings, "r.csm"));

		// Editor layers apply after the scene, to the names their files
		// contain, and only in the editor.
		layers.SetLayer(ConfigLayerId::Environment, {});
		layers.SetLayer(ConfigLayerId::BaseEditor, { { "r.clusterlod", "0" } });
		layers.SetLayer(ConfigLayerId::DefaultEditor, { { "r.csm", "1" } });
		layers.SetLayer(ConfigLayerId::EditorValues, { { "r.csm", "0" } });
		const ConfigVariables editorScene = { { "r.csm", "1" }, { "r.clusterlod", "1" } };
		layers.Rebuild(&editorScene, "editor-scene");
		CHECK(csm == 1);
		CHECK(lod == 1);
		layers.SetEditor(true);
		layers.Rebuild(&editorScene, "editor-scene");
		CHECK(csm == 0);
		CHECK(manager.Find("r.csm")->LastSetBy() == ConsoleSetBy::Editor);
		CHECK(lod == 0);
		CHECK(layers.IsEditorLayerName("r.csm"));
		CHECK(layers.IsEditorLayerName("r.clusterlod"));
		CHECK(!layers.IsEditorLayerName("r.renderthread"));
		layers.SetEditor(false);

		// Bad entries warn and are not applied.
		warnings.clear();
		layers.SetLayer(ConfigLayerId::DefaultEngine, {
			{ "r.csm", "0" }, { "r.clusterlod", "2" }, { "r.future.setting", "42" },
			{ "dump memory", "1" }, { "r.clusterlod.bad", "1" }
		});
		ConfigVariables bad = { { "r.csm", "banana" }, { "r.clusterlod", "9" }, { "r.missing", "1" } };
		layers.Rebuild(&bad, "bad-scene");
		CHECK(csm == 0);
		CHECK(lod == 3);
		CHECK(Contains(warnings, "r.future.setting"));
		CHECK(Contains(warnings, "dump memory"));
		CHECK(Contains(warnings, "r.clusterlod.bad"));
		CHECK(Contains(warnings, "bad-scene"));
		CHECK(Contains(warnings, "r.csm"));
		CHECK(Contains(warnings, "r.missing"));
		layers.SetLayer(ConfigLayerId::DefaultEngine, { { "r.csm", "0" }, { "r.clusterlod", "2" } });

		// A stored scene entry applies live over a console or code value,
		// but not over an editor, environment or command-line value.
		layers.Rebuild(&sceneA, "A");
		CHECK(manager.Set("r.csm", "1", ConsoleSetBy::Console).status == ConsoleStatus::Success);
		std::string error;
		CHECK(layers.ApplyStored("r.csm", "0", error));
		CHECK(csm == 0);
		CHECK(manager.Find("r.csm")->LastSetBy() == ConsoleSetBy::Console);
		layers.Rebuild(nullptr, "");
		CHECK(layers.Remember("r.csm", "1", ConsoleSetBy::CommandLine));
		CHECK(!layers.ApplyStored("r.csm", "0", error));
		CHECK(csm == 1);

		// Startup-read-only entries apply while the startup window is
		// open; afterwards a differing entry warns and a matching one is
		// reported with the scene source.
		const ConfigVariables startupScene = { { "r.renderthread", "0" } };
		layers.Rebuild(&startupScene, "startup-scene");
		CHECK(startup == 0);
		CHECK(manager.Find("r.renderthread")->LastSetBy() == ConsoleSetBy::Scene);
		manager.CloseStartupWindow();
		warnings.clear();
		layers.Rebuild(&startupScene, "startup-scene");
		CHECK(startup == 0);
		CHECK(manager.Find("r.renderthread")->LastSetBy() == ConsoleSetBy::Scene);
		const ConfigVariables otherStartup = { { "r.renderthread", "1" } };
		layers.Rebuild(&otherStartup, "other-startup");
		CHECK(startup == 0);
		CHECK(manager.Find("r.renderthread")->LastSetBy() == ConsoleSetBy::Scene);
		CHECK(Contains(warnings, "r.renderthread"));
		CHECK(Contains(warnings, "other-startup"));
	}

	void TestGenerator(const std::filesystem::path& root)
	{
		ConsoleManager manager;
		ConsoleVariable<bool> hdr("r.hdr", false, "HDR", "render", ConsoleFlags::Runtime, &manager);
		ConsoleVariable<int> split("r.csm.split", 4, "Splits", "shadow", ConsoleFlags::Runtime, &manager);
		ConsoleVariable<bool> bounds("r.debug.meshbounds", false, "Bounds", "debug", ConsoleFlags::Runtime, &manager);
		ConsoleVariable<std::string> filter("log.filter", "all", "Filter", "log", ConsoleFlags::Runtime, &manager);
		ConsoleCommand effect("r.effect", "<name>", "Effect", "postprocess",
			[](const std::vector<std::string>&) { return ConsoleResult::Success(); }, ConsoleFlags::Runtime, &manager);

		const std::filesystem::path mapping = root / "layers.json";
		WriteText(mapping, "{\"version\": 1, \"engine\": [\"render\", \"shadow\"], \"editor\": [\"debug\", \"log\"]}");
		ConfigLayers layers(manager);
		std::string error;
		CHECK(layers.GenerateBaseFiles(mapping.string(), root.string(), error));

		const ConfigVariables engine = ParseFile(root / "BaseEngine.json");
		CHECK(engine.size() == 2);
		CHECK(engine.count("r.hdr") == 1 && engine.at("r.hdr") == "0");
		CHECK(engine.count("r.csm.split") == 1 && engine.at("r.csm.split") == "4");
		const ConfigVariables editor = ParseFile(root / "BaseEditor.json");
		CHECK(editor.size() == 2);
		CHECK(editor.count("r.debug.meshbounds") == 1 && editor.at("r.debug.meshbounds") == "0");
		CHECK(editor.count("log.filter") == 1 && editor.at("log.filter") == "all");

		// Regeneration is byte-identical for an unchanged registry.
		const std::string engineText = ReadText(root / "BaseEngine.json");
		const std::string editorText = ReadText(root / "BaseEditor.json");
		CHECK(layers.GenerateBaseFiles(mapping.string(), root.string(), error));
		CHECK(ReadText(root / "BaseEngine.json") == engineText);
		CHECK(ReadText(root / "BaseEditor.json") == editorText);

		// A changed default shows up in the generated file.
		ConsoleVariable<int> mapSize("r.csm.mapsize", 4096, "Map size", "shadow", ConsoleFlags::Runtime, &manager);
		CHECK(layers.GenerateBaseFiles(mapping.string(), root.string(), error));
		CHECK(ParseFile(root / "BaseEngine.json").at("r.csm.mapsize") == "4096");

		WriteText(mapping, "{\"version\": 2, \"engine\": [\"render\"]}");
		CHECK(!layers.GenerateBaseFiles(mapping.string(), root.string(), error));
		CHECK(!layers.GenerateBaseFiles((root / "absent.json").string(), root.string(), error));
	}

	void TestDocuments()
	{
		ConfigVariables variables;
		std::vector<std::string> warnings;
		std::string error;
		CHECK(ConfigLayers::ParseDocument("{\"version\": 1, \"variables\": {\"R.CSM\": \"1\", \"r.clusterlod\": 2}}",
			variables, warnings, error));
		CHECK(variables.size() == 1);
		CHECK(variables["r.csm"] == "1");
		CHECK(Contains(warnings, "r.clusterlod"));

		CHECK(!ConfigLayers::ParseDocument("{\"variables\": {}}", variables, warnings, error));
		CHECK(!ConfigLayers::ParseDocument("{\"version\": 1, \"variables\": []}", variables, warnings, error));
		CHECK(!ConfigLayers::ParseDocument("{", variables, warnings, error));

		const ConfigVariables source = { { "r.csm", "1" }, { "r.clusterlod", "0" } };
		const std::string text = ConfigLayers::WriteDocument(source);
		ConfigVariables parsed;
		CHECK(ConfigLayers::ParseDocument(text, parsed, warnings, error));
		CHECK(parsed == source);
		CHECK(ConfigLayers::WriteDocument(parsed) == text);
	}

	// A scene's sibling config is read from the loose file first and from
	// a mounted pak second.
	void TestLooseFirstPackedSecond(const std::filesystem::path& root)
	{
		std::error_code filesystemError;
		const std::filesystem::path previous = std::filesystem::current_path(filesystemError);
		std::filesystem::current_path(root, filesystemError);

		const std::string packed = "{\"version\": 1, \"variables\": {\"r.csm\": \"1\"}}";
		auto writer = PakWriter::Create("data.pak");
		CHECK(writer != nullptr);
		if (writer)
		{
			CHECK(writer->AddEntry("scene.config.json", std::vector<unsigned char>(packed.begin(), packed.end()), true));
			std::string error;
			CHECK(writer->Finish(error));
		}
		std::string error;
		CHECK(AssetBackend::MountPak("data.pak", error));

		std::vector<std::string> warnings;
		ConfigVariables variables = ConfigLayers::ReadLooseOrPacked("scene.config.json", warnings);
		CHECK(variables.size() == 1);
		CHECK(variables["r.csm"] == "1");

		WriteText("scene.config.json", "{\"version\": 1, \"variables\": {\"r.csm\": \"0\"}}");
		variables = ConfigLayers::ReadLooseOrPacked("scene.config.json", warnings);
		CHECK(variables.size() == 1);
		CHECK(variables["r.csm"] == "0");

		WriteText("scene.config.json", "not json");
		warnings.clear();
		variables = ConfigLayers::ReadLooseOrPacked("scene.config.json", warnings);
		CHECK(variables["r.csm"] == "1");
		CHECK(!warnings.empty());

		CHECK(ConfigLayers::ReadLooseOrPacked("absent.config.json", warnings).empty());

		AssetBackend::UnmountAll();
		std::filesystem::current_path(previous, filesystemError);
	}
}

int main()
{
	const std::filesystem::path root = std::filesystem::temp_directory_path() / "fury_config_layers_tests";
	std::error_code error;
	std::filesystem::remove_all(root, error);
	std::filesystem::create_directories(root, error);

	TestRebuild();
	TestGenerator(root);
	TestDocuments();
	TestLooseFirstPackedSecond(root);

	std::filesystem::remove_all(root, error);
	if (failures != 0)
	{
		std::cerr << failures << " config layer checks failed" << std::endl;
		return 1;
	}
	std::cout << "Config layer tests passed" << std::endl;
	return 0;
}
