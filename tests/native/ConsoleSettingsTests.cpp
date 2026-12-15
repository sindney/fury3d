#include "Fury/ConsoleSettings.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace
{
	using namespace fury;

	int failures = 0;
	unsigned int tempCounter = 0;

	void Check(bool condition, const char* expression)
	{
		if (condition) return;
		std::cerr << "FAILED: " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression)

	struct TempDirectory
	{
		std::filesystem::path path;

		TempDirectory()
		{
			const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
			path = std::filesystem::temp_directory_path() /
				("fury_console_settings_" + std::to_string(stamp) + "_" + std::to_string(++tempCounter));
			std::filesystem::create_directories(path);
		}

		~TempDirectory()
		{
			std::error_code error;
			std::filesystem::remove_all(path, error);
		}
	};

	void Write(const std::filesystem::path& path, const std::string& text)
	{
		if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
		std::ofstream output(path, std::ios::binary | std::ios::trunc);
		output << text;
	}

	std::string Read(const std::filesystem::path& path)
	{
		std::ifstream input(path, std::ios::binary);
		return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
	}

	ConsoleResult ExecuteAndCapture(ConsoleManager& manager, ConsoleSettings& settings, const std::string& line)
	{
		ConsoleResult result = manager.Execute(line);
		settings.CaptureInteractive(line, result);
		return result;
	}

	void TestRoundTripAndReset()
	{
		TempDirectory temp;
		const auto file = temp.path / "Config" / "Console.json";
		Write(file, R"({
  "version": 1,
  "variables": {
    "future.setting": "42",
    "r.csm.split": "3",
    "r.rhi": "metal"
  }
})");

		ConsoleManager manager;
		int split = 4;
		ConsoleVariableRef<int> cascades("r.csm.split", split, "Cascades", "shadow", ConsoleFlags::Runtime, &manager,
			[](const int& value, std::string& error) {
				if (value >= 1 && value <= 4) return true;
				error = "out of range";
				return false;
			});
		ConsoleStartupReadOnlyVariable<std::string> rhi("r.rhi", "opengl", "RHI", "render", &manager,
			[](const std::string& value, std::string& error) {
				if (value == "opengl" || value == "metal" || value == "vulkan") return true;
				error = "unsupported backend";
				return false;
			});
		ConsoleStartupReadOnlyVariable<bool> renderThread("r.renderThread", true, "Render thread", "render", &manager);
		ConsoleSettings settings(manager);
		settings.SetPath(file);
		std::string error;
		CHECK(settings.Load(error));
		CHECK(error.empty());
		settings.ApplyStartup();
		CHECK(split == 3);
		CHECK(settings.HasOverride("FUTURE.SETTING"));
		CHECK(settings.OverrideValue("future.setting") == "42");
		CHECK(manager.Find("r.rhi")->LastSetBy() == ConsoleSetBy::Settings);
		settings.ApplyDeferred();
		CHECK(!manager.StartupWindowOpen());
		CHECK(manager.Set("r.rhi", "vulkan", ConsoleSetBy::CommandLine).status == ConsoleStatus::Error);

		ConsoleResult result = settings.SetStartup("r.rhi", "vulkan");
		CHECK(result.status == ConsoleStatus::Success);
		CHECK(settings.OverrideValue("r.rhi") == "vulkan");
		std::string current;
		CHECK(manager.Find("r.rhi")->GetValue(current, error));
		CHECK(current == "metal");
		CHECK(settings.SetStartup("r.rhi", "dx12").status == ConsoleStatus::Error);
		CHECK(settings.SetStartup("r.renderThread", "false").status == ConsoleStatus::Success);
		CHECK(settings.OverrideValue("r.renderthread") == "0");
		CHECK(settings.Flush(error));
		CHECK(!settings.Dirty());
		const std::string saved = Read(file);
		CHECK(saved.find("future.setting") != std::string::npos);
		CHECK(saved.find("\"r.rhi\": \"vulkan\"") != std::string::npos);
		CHECK(saved.find("\"r.renderthread\": \"0\"") != std::string::npos);

		result = ExecuteAndCapture(manager, settings, "r.csm.split 2");
		CHECK(result.status == ConsoleStatus::Success);
		CHECK(settings.Dirty());
		CHECK(settings.OverrideValue("r.csm.split") == "2");
		CHECK(settings.Flush(error));
		CHECK(settings.Reset("r.csm.split").status == ConsoleStatus::Success);
		CHECK(split == 4);
		CHECK(!settings.HasOverride("r.csm.split"));
		CHECK(settings.Reset("r.rhi").status == ConsoleStatus::Success);
		CHECK(!settings.HasOverride("r.rhi"));
		CHECK(manager.Find("r.rhi")->GetValue(current, error));
		CHECK(current == "metal");
		CHECK(settings.Flush(error));

		int codeValue = 0;
		ConsoleVariableRef<int> code("code.value", codeValue, "Code value", "test", ConsoleFlags::Runtime, &manager);
		const bool dirtyBeforeCode = settings.Dirty();
		result = manager.Set("code.value", "7", ConsoleSetBy::Code);
		settings.CaptureInteractive("code.value 7", result);
		CHECK(codeValue == 7);
		CHECK(settings.Dirty() == dirtyBeforeCode);
		CHECK(!settings.HasOverride("code.value"));
	}

	void TestLoadFailuresAndInvalidValues()
	{
		TempDirectory temp;
		const auto file = temp.path / "Console.json";
		Write(file, "{not json");
		ConsoleManager manager;
		ConsoleStartupReadOnlyVariable<std::string> rhi("r.rhi", "opengl", "RHI", "render", &manager);
		ConsoleSettings settings(manager);
		settings.SetPath(file);
		std::string error;
		CHECK(!settings.Load(error));
		CHECK(!error.empty());
		CHECK(settings.SetStartup("r.rhi", "metal").status == ConsoleStatus::Success);
		CHECK(!settings.Flush(error));
		CHECK(Read(file) == "{not json");

		Write(file, R"({"version":99,"variables":{}})");
		CHECK(!settings.Load(error));
		Write(file, R"({"version":1,"variables":{"r.rhi":1}})");
		CHECK(!settings.Load(error));

		int split = 4;
		ConsoleVariableRef<int> cascades("r.csm.split", split, "Cascades", "shadow", ConsoleFlags::Runtime, &manager);
		std::vector<std::string> warnings;
		settings.SetWarningHandler([&](const std::string& text) { warnings.push_back(text); });
		Write(file, R"({"version":1,"variables":{"r.csm.split":"banana","unknown.value":"7"}})");
		CHECK(settings.Load(error));
		settings.ApplyStartup();
		settings.ApplyDeferred();
		CHECK(split == 4);
		CHECK(!warnings.empty());
		CHECK(settings.HasOverride("unknown.value"));
	}

	void TestReloadAndSaveFailure()
	{
		TempDirectory temp;
		const auto file = temp.path / "Console.json";
		Write(file, R"({"version":1,"variables":{"value":"2","r.rhi":"metal"}})");
		ConsoleManager manager;
		int value = 0;
		ConsoleVariableRef<int> variable("value", value, "Value", "test", ConsoleFlags::Runtime, &manager);
		ConsoleStartupReadOnlyVariable<std::string> rhi("r.rhi", "opengl", "RHI", "render", &manager);
		ConsoleSettings settings(manager);
		settings.SetPath(file);
		std::string error;
		CHECK(settings.Load(error));
		settings.ApplyStartup();
		settings.ApplyDeferred();
		CHECK(value == 2);

		Write(file, R"({"version":1,"variables":{"value":"5","r.rhi":"vulkan"}})");
		ConsoleResult result = settings.Reload();
		CHECK(result.status == ConsoleStatus::Success);
		CHECK(value == 5);
		CHECK(manager.Find("value")->LastSetBy() == ConsoleSetBy::Settings);
		std::string current;
		CHECK(manager.Find("r.rhi")->GetValue(current, error));
		CHECK(current == "metal");
		CHECK(settings.OverrideValue("r.rhi") == "vulkan");

		ConsoleSettings disabled(manager);
		disabled.SetPath({}, false);
		CHECK(disabled.Load(error));
		CHECK(disabled.SetStartup("r.rhi", "metal").status == ConsoleStatus::Error);

		const auto blocked = temp.path / "blocked";
		Write(blocked, "file");
		ConsoleSettings unwritable(manager);
		unwritable.SetPath(blocked / "Console.json");
		CHECK(unwritable.Load(error));
		result = ExecuteAndCapture(manager, unwritable, "value 6");
		CHECK(result.status == ConsoleStatus::Success);
		CHECK(unwritable.Dirty());
		CHECK(!unwritable.Flush(error));
		CHECK(unwritable.Dirty());
		CHECK(!error.empty());
	}
}

int main()
{
	TestRoundTripAndReset();
	TestLoadFailuresAndInvalidValues();
	TestReloadAndSaveFailure();
	if (failures != 0)
	{
		std::cerr << failures << " console settings checks failed" << std::endl;
		return 1;
	}
	std::cout << "Console settings tests passed" << std::endl;
	return 0;
}
