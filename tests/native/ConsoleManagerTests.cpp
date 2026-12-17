#include "Fury/ConsoleManager.h"

#include <iostream>
#include <string>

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

	bool Contains(const ConsoleResult& result, const std::string& text)
	{
		return result.text.find(text) != std::string::npos;
	}

	void TestRegistrationAndLifetime()
	{
		ConsoleManager manager;
		bool enabled = false;
		{
			ConsoleVariableRef<bool> variable("Feature.Enabled", enabled, "Enable the feature", "debug", ConsoleFlags::Runtime, &manager);
			CHECK(variable.IsRegistered());
			CHECK(manager.Execute("feature.enabled 1").status == ConsoleStatus::Success);
			CHECK(enabled);
			CHECK(Contains(manager.Execute("FEATURE.ENABLED"), "feature.enabled = 1"));
			ConsoleVariable<int> duplicate("feature.enabled", 2, "Duplicate", "debug", ConsoleFlags::Runtime, &manager);
			CHECK(!duplicate.IsRegistered());
			CHECK(manager.Find("feature.enabled")->Descriptor().value_type == ConsoleValueType::Bool);
		}
		CHECK(!manager.Find("feature.enabled"));

		std::shared_ptr<ConsoleEntry> retained;
		{
			bool transient = false;
			ConsoleVariableRef<bool> variable("transient", transient, "Transient reference", "test", ConsoleFlags::Runtime, &manager);
			retained = manager.Find("transient");
		}
		std::string value;
		std::string error;
		CHECK(!retained->GetValue(value, error));
		CHECK(error.find("no longer registered") != std::string::npos);

		{
			ConsoleVariable<int> owned("answer", 42, "Owned integer", "test", ConsoleFlags::Runtime, &manager);
			CHECK(Contains(manager.Execute("answer"), "42"));
			auto snapshot = manager.Enumerate();
		}
		CHECK(!manager.Find("answer"));

		ConsoleCommand moved("before", "", "Before move", "test", [](const std::vector<std::string>&) {
			return ConsoleResult::Success();
		}, ConsoleFlags::Runtime, &manager);
		moved = ConsoleCommand("after", "[value]", "After move", "test", [](const std::vector<std::string>& args) {
			return ConsoleResult::Success(args.empty() ? "empty" : args[0]);
		}, ConsoleFlags::Runtime, &manager);
		CHECK(!manager.Find("before"));
		CHECK(Contains(manager.Execute("after ok"), "ok"));
	}

	void TestParsingAndValidation()
	{
		ConsoleManager manager;
		int cascades = 4;
		float scale = 1.0f;
		std::string label = "initial";
		ConsoleVariableRef<int> split("r.csm.split", cascades, "Active cascades", "shadow", ConsoleFlags::Runtime, &manager,
			[](const int& value, std::string& error) {
				if (value >= 1 && value <= 4) return true;
				error = "r.csm.split must be in 1..4";
				return false;
			});
		ConsoleVariableRef<float> floating("scale", scale, "Scale", "test", ConsoleFlags::Runtime, &manager);
		ConsoleVariableRef<std::string> string("label", label, "Label", "test", ConsoleFlags::Runtime, &manager);

		CHECK(manager.Execute("r.csm.split banana").status == ConsoleStatus::Error);
		CHECK(manager.Execute("r.csm.split 9").status == ConsoleStatus::Error);
		CHECK(manager.Execute("r.csm.split 3").status == ConsoleStatus::Success);
		CHECK(cascades == 3);
		CHECK(manager.Execute("r.csm.split 2147483648").status == ConsoleStatus::Error);
		CHECK(cascades == 3);
		CHECK(manager.Execute("scale nan").status == ConsoleStatus::Error);
		CHECK(manager.Execute("scale 1.25 trailing").status == ConsoleStatus::Error);
		CHECK(scale == 1.0f);
		CHECK(manager.Execute("scale 1.25").status == ConsoleStatus::Success);
		CHECK(scale == 1.25f);
		CHECK(manager.Execute("label \"two words\"").status == ConsoleStatus::Success);
		CHECK(label == "two words");
		CHECK(manager.Execute("label \"unterminated").status == ConsoleStatus::Error);
		CHECK(label == "two words");
		CHECK(manager.Execute("missing").status == ConsoleStatus::Unhandled);
		CHECK(Contains(manager.Execute("r.csm.split ?"), "type: int"));
		CHECK(Contains(manager.Execute("help r.csm.split"), "default: 4"));
		CHECK(Contains(manager.Execute("help r.csm.split"), "current: 3"));
	}

	void TestPrioritiesAndFlags()
	{
		ConsoleManager manager;
		int value = 1;
		ConsoleVariableRef<int> variable("priority", value, "Priority", "test", ConsoleFlags::Runtime, &manager);
		CHECK(manager.Set("priority", "2", ConsoleSetBy::Console).status == ConsoleStatus::Success);
		CHECK(manager.Set("priority", "3", ConsoleSetBy::Environment).status == ConsoleStatus::Error);
		CHECK(value == 2);
		CHECK(manager.SetWithCurrentPriority("priority", "4").status == ConsoleStatus::Success);
		CHECK(value == 4);
		CHECK(Contains(manager.Execute("priority"), "set by console"));

		int startup = 1;
		int readonly = 5;
		ConsoleVariableRef<int> startup_variable("startup", startup, "Startup", "test", ConsoleFlags::StartupOnly, &manager);
		ConsoleVariableRef<int> readonly_variable("readonly", readonly, "Read only", "test",
			ConsoleFlags::Runtime | ConsoleFlags::ReadOnly, &manager);
		CHECK(manager.Set("startup", "2", ConsoleSetBy::CommandLine).status == ConsoleStatus::Success);
		CHECK(manager.Set("startup", "3", ConsoleSetBy::Console).status == ConsoleStatus::Error);
		CHECK(startup == 2);
		CHECK(manager.Set("readonly", "6", ConsoleSetBy::Console).status == ConsoleStatus::Error);
		CHECK(readonly == 5);

		int layered = 0;
		ConsoleVariableRef<int> layered_variable("layered", layered, "Layered priority", "test", ConsoleFlags::Runtime, &manager);
		CHECK(manager.Set("layered", "1", ConsoleSetBy::Base).status == ConsoleStatus::Success);
		CHECK(manager.Set("layered", "2", ConsoleSetBy::Default).status == ConsoleStatus::Success);
		CHECK(manager.Set("layered", "3", ConsoleSetBy::Base).status == ConsoleStatus::Error);
		CHECK(manager.Set("layered", "3", ConsoleSetBy::LuaStartup).status == ConsoleStatus::Success);
		CHECK(manager.Set("layered", "4", ConsoleSetBy::Default).status == ConsoleStatus::Error);
		CHECK(manager.Set("layered", "4", ConsoleSetBy::Scene).status == ConsoleStatus::Success);
		CHECK(manager.Set("layered", "5", ConsoleSetBy::LuaStartup).status == ConsoleStatus::Error);
		CHECK(manager.Set("layered", "5", ConsoleSetBy::Editor).status == ConsoleStatus::Success);
		CHECK(manager.Set("layered", "6", ConsoleSetBy::Scene).status == ConsoleStatus::Error);
		CHECK(manager.Set("layered", "6", ConsoleSetBy::Environment).status == ConsoleStatus::Success);
		CHECK(manager.Set("layered", "7", ConsoleSetBy::Editor).status == ConsoleStatus::Error);
		CHECK(manager.Set("layered", "7", ConsoleSetBy::CommandLine).status == ConsoleStatus::Success);
		CHECK(manager.Set("layered", "8", ConsoleSetBy::Environment).status == ConsoleStatus::Error);
		CHECK(manager.Set("layered", "8", ConsoleSetBy::Code).status == ConsoleStatus::Success);
		CHECK(manager.Set("layered", "9", ConsoleSetBy::CommandLine).status == ConsoleStatus::Error);
		CHECK(manager.Set("layered", "9", ConsoleSetBy::Console).status == ConsoleStatus::Success);
		CHECK(layered == 9);
		CHECK(std::string(ConsoleSetByName(ConsoleSetBy::Base)) == "base");
		CHECK(std::string(ConsoleSetByName(ConsoleSetBy::Default)) == "default");
		CHECK(std::string(ConsoleSetByName(ConsoleSetBy::LuaStartup)) == "lua");
		CHECK(std::string(ConsoleSetByName(ConsoleSetBy::Scene)) == "scene");
		CHECK(std::string(ConsoleSetByName(ConsoleSetBy::Editor)) == "editor");

		ConsoleStartupReadOnlyVariable<int> launch("launch", 0, "Launch option", "test", &manager);
		CHECK(manager.Set("launch", "1", ConsoleSetBy::Base).status == ConsoleStatus::Success);
		CHECK(manager.Set("launch", "2", ConsoleSetBy::LuaStartup).status == ConsoleStatus::Success);
		CHECK(manager.Set("launch", "3", ConsoleSetBy::Scene).status == ConsoleStatus::Success);
		CHECK(manager.Set("launch", "4", ConsoleSetBy::Code).status == ConsoleStatus::Error);
		CHECK(manager.Set("launch", "4", ConsoleSetBy::Console).status == ConsoleStatus::Error);
		CHECK(manager.Set("launch", "4", ConsoleSetBy::Environment).status == ConsoleStatus::Success);
		CHECK(Contains(manager.Execute("launch ?"), "read-only,startup-only"));
		manager.CloseStartupWindow();
		CHECK(!manager.StartupWindowOpen());
		CHECK(manager.Set("launch", "5", ConsoleSetBy::CommandLine).status == ConsoleStatus::Error);
		std::string current;
		std::string get_error;
		CHECK(manager.Find("launch")->GetValue(current, get_error));
		CHECK(current == "4");
		ConsoleStartupReadOnlyVariable<int> late("late", 0, "Late option", "test", &manager);
		CHECK(manager.Set("late", "1", ConsoleSetBy::Base).status == ConsoleStatus::Error);
		CHECK(manager.Set("readonly", "6", ConsoleSetBy::Base).status == ConsoleStatus::Error);
	}

	void TestResetToDefaults()
	{
		ConsoleManager manager;
		int value = 1;
		int startup = 1;
		ConsoleVariableRef<int> variable("value", value, "Value", "test", ConsoleFlags::Runtime, &manager);
		ConsoleVariableRef<int> launch("launch", startup, "Launch option", "test",
			ConsoleFlags::StartupReadOnly, &manager);
		CHECK(manager.Set("value", "5", ConsoleSetBy::Console).status == ConsoleStatus::Success);
		CHECK(manager.Set("launch", "7", ConsoleSetBy::CommandLine).status == ConsoleStatus::Success);

		manager.ResetToDefaults();
		CHECK(value == 1);
		CHECK(manager.Find("value")->LastSetBy() == ConsoleSetBy::Constructor);
		CHECK(startup == 7);
		CHECK(manager.Find("launch")->LastSetBy() == ConsoleSetBy::CommandLine);
		CHECK(manager.Set("value", "2", ConsoleSetBy::Base).status == ConsoleStatus::Success);
	}

	void TestAccessorsAndCommands()
	{
		ConsoleManager manager;
		bool available = false;
		int stored = 7;
		int calls = 0;
		ConsoleVariableAccessor<int> accessor("scene.value",
			[&](int& value, std::string& error) {
				if (!available) { error = "scene.value requires an active scene"; return false; }
				value = stored;
				return true;
			},
			[&](const int& value, std::string& error) {
				if (!available) { error = "scene.value requires an active scene"; return false; }
				stored = value;
				return true;
			}, 7, "Scene value", "render", ConsoleFlags::Runtime, &manager);
		CHECK(manager.Execute("scene.value").status == ConsoleStatus::Error);
		CHECK(Contains(manager.Execute("scene.value"), "active scene"));
		CHECK(manager.Execute("scene.value 8").status == ConsoleStatus::Error);
		available = true;
		CHECK(manager.Execute("scene.value 8").status == ConsoleStatus::Success);
		CHECK(stored == 8);

		ConsoleCommand command("test.action", "<a> [b]", "Run test action", "test",
			[&](const std::vector<std::string>& args) {
				++calls;
				if (args.empty()) return ConsoleResult::Error("usage: test.action <a> [b]");
				return ConsoleResult::Success(args[0]);
			}, ConsoleFlags::Runtime, &manager);
		CHECK(Contains(manager.Execute("test.action hello"), "hello"));
		CHECK(manager.Execute("test.action").status == ConsoleStatus::Error);
		CHECK(calls == 2);

		int statCalls = 0;
		ConsoleCommand stat("stat", "", "Stat root", "stat",
			[](const std::vector<std::string>&) { return ConsoleResult::Success("root"); }, ConsoleFlags::Runtime, &manager);
		ConsoleCommand streaming("stat streaming", "", "Show streaming metrics", "stat",
			[&](const std::vector<std::string>& args) {
				++statCalls;
				return ConsoleResult::Success(args.empty() ? "streaming" : args[0]);
			}, ConsoleFlags::Runtime, &manager);
		ConsoleCommand memory("dump memory", "", "Dump memory", "dump",
			[](const std::vector<std::string>&) { return ConsoleResult::Success("memory"); }, ConsoleFlags::Runtime, &manager);
		CHECK(Contains(manager.Execute("stat"), "root"));
		CHECK(Contains(manager.Execute("stat streaming"), "streaming"));
		CHECK(Contains(manager.Execute("stat streaming detail"), "detail"));
		CHECK(statCalls == 2);
		CHECK(Contains(manager.Execute("stat streaming ?"), "Show streaming metrics"));
		CHECK(Contains(manager.Execute("help stat streaming"), "stat streaming"));
		CHECK(Contains(manager.Execute("dump memory"), "memory"));
		auto statMatches = manager.Complete("stat");
		CHECK(statMatches.size() >= 2);
		CHECK(statMatches[0].name == "stat");
		CHECK(statMatches[1].name == "stat streaming");
		CHECK(Contains(manager.Execute("console.list stat stat"), "stat streaming"));
	}

	void TestDeterministicList()
	{
		ConsoleManager manager;
		ConsoleVariable<bool> zed("zed", false, "Zed help", "shadow", ConsoleFlags::Runtime, &manager);
		ConsoleVariable<bool> alpha("alpha", true, "Alpha help", "shadow", ConsoleFlags::Runtime, &manager);
		ConsoleVariable<bool> csm("r.csm", true, "CSM help", "shadow", ConsoleFlags::Runtime, &manager);
		ConsoleVariable<bool> other("a.other", false, "Other help", "render", ConsoleFlags::Runtime, &manager);
		std::string first = manager.Execute("console.list").text;
		std::string second = manager.Execute("console.list").text;
		CHECK(first == second);
		CHECK(first.find("[render]") < first.find("[shadow]"));
		CHECK(first.find("alpha (variable:bool)") < first.find("r.csm (variable:bool)"));
		ConsoleResult filtered = manager.Execute("console.list csm shadow");
		CHECK(Contains(filtered, "r.csm"));
		CHECK(!Contains(filtered, "alpha"));
		CHECK(!Contains(filtered, "[render]"));
		CHECK(Contains(filtered, "CSM help"));
		CHECK(manager.Execute("console.list a b c").status == ConsoleStatus::Error);
	}

	void TestFuzzyCompletion()
	{
		ConsoleManager manager;
		ConsoleVariable<bool> csm("r.csm", true, "CSM", "shadow", ConsoleFlags::Runtime, &manager);
		ConsoleVariable<int> split("r.csm.split", 4, "Split count", "shadow", ConsoleFlags::Runtime, &manager);
		ConsoleVariable<float> blend("r.csm.splitBlend", 0.5f, "Split blend", "shadow", ConsoleFlags::Runtime, &manager);
		ConsoleCommand capture("gpucapture", "", "Capture", "gpu", [](const std::vector<std::string>&) {
			return ConsoleResult::Success();
		}, ConsoleFlags::Runtime, &manager);
		ConsoleCommand captureStatus("gpucapture.status", "", "Capture status", "gpu", [](const std::vector<std::string>&) {
			return ConsoleResult::Success();
		}, ConsoleFlags::Runtime, &manager);

		auto matches = manager.Complete("CSM");
		CHECK(matches.size() == 3);
		CHECK(matches[0].name == "r.csm");
		CHECK(matches[1].name == "r.csm.split");
		CHECK(matches[2].name == "r.csm.splitblend");
		matches = manager.Complete("csb");
		CHECK(matches.size() == 1);
		CHECK(matches[0].name == "r.csm.splitblend");
		matches = manager.Complete("gpu", 1);
		CHECK(matches.size() == 1);
		CHECK(matches[0].name == "gpucapture");
		CHECK(manager.Complete("does-not-match").empty());
		CHECK(manager.Complete("").empty());
		CHECK(manager.Complete("csm", 0).empty());
	}
}

int main()
{
	TestRegistrationAndLifetime();
	TestParsingAndValidation();
	TestPrioritiesAndFlags();
	TestResetToDefaults();
	TestAccessorsAndCommands();
	TestDeterministicList();
	TestFuzzyCompletion();
	if (failures != 0)
	{
		std::cerr << failures << " console checks failed" << std::endl;
		return 1;
	}
	std::cout << "Console manager tests passed" << std::endl;
	return 0;
}
