#include "RuntimeDiagnostics.h"

#include <algorithm>
#include <memory>

#include "Log.h"

namespace fury
{
	namespace Diagnostics
	{
		void StatRendering(StatRows& rows);
		void StatStreaming(StatRows& rows);
		void StatPak(StatRows& rows);
		void StatEngine(StatRows& rows);
		void StatMemory(StatRows& rows);

		namespace
		{
			struct StatDescriptor
			{
				std::string name;
				std::string title;
				float width;
				float height;
				void (*provider)(StatRows&);
				bool open = false;
				std::uint64_t order = 0;
			};

			std::vector<StatDescriptor> s_Stats = {
				{"stat rendering", "Rendering", 380.0f, 270.0f, StatRendering},
				{"stat streaming", "Streaming", 380.0f, 610.0f, StatStreaming},
				{"stat pak", "Pak", 380.0f, 145.0f, StatPak},
				{"stat engine", "Engine", 380.0f, 255.0f, StatEngine},
				{"stat memory", "Memory", 380.0f, 285.0f, StatMemory}
			};
			bool s_GuiAvailable = false;
			std::uint64_t s_NextOrder = 0;

			struct Registration
			{
				std::vector<std::unique_ptr<ConsoleRegistration>> entries;

				Registration()
				{
					for (const auto& stat : s_Stats)
					{
						const std::string name = stat.name;
						entries.push_back(std::make_unique<ConsoleCommand>(name, "", stat.title + " live metrics",
							"stat", [name](const std::vector<std::string>& args) {
								if (!args.empty()) return ConsoleResult::Error("usage: " + name);
								return ToggleStat(name);
							}));
					}
					auto addDump = [&](const std::string& name, const std::string& help, ConsoleResult (*handler)()) {
						entries.push_back(std::make_unique<ConsoleCommand>(name, "", help, "dump",
							[name, handler](const std::vector<std::string>& args) {
								if (!args.empty()) return ConsoleResult::Error("usage: " + name);
								return handler();
							}));
					};
					addDump("dump memory", "Log a deterministic asset memory snapshot", DumpMemory);
					addDump("dump streaming", "Log streaming pools and per-asset residency", DumpStreaming);
					addDump("dump pak", "Log mounted pak summaries", DumpPak);
					addDump("dump cluster", "Log the GPU cluster rendering and LOD snapshot", DumpCluster);
				}
			};
		}

		void EnsureRegistered()
		{
			static Registration registration;
			(void)registration;
		}

		ConsoleResult ToggleStat(const std::string& name)
		{
			if (!s_GuiAvailable) return ConsoleResult::Error(name + " requires GUI support");
			for (auto& stat : s_Stats)
			{
				if (stat.name != name) continue;
				stat.open = !stat.open;
				stat.order = stat.open ? ++s_NextOrder : 0;
				FURYI << name << (stat.open ? " opened" : " closed");
				return ConsoleResult::Success();
			}
			return ConsoleResult::Unhandled("Unknown stat command '" + name + "'");
		}

		bool IsStatOpen(const std::string& name)
		{
			for (const auto& stat : s_Stats)
				if (stat.name == name) return stat.open;
			return false;
		}

		std::vector<StatPanelSnapshot> SnapshotStats()
		{
			std::vector<StatPanelSnapshot> panels;
			if (!s_GuiAvailable) return panels;
			std::vector<StatDescriptor*> open;
			for (auto& stat : s_Stats)
				if (stat.open) open.push_back(&stat);
			std::sort(open.begin(), open.end(), [](const StatDescriptor* left, const StatDescriptor* right) {
				return left->order < right->order;
			});
			for (StatDescriptor* stat : open)
			{
				StatPanelSnapshot panel;
				panel.name = stat->name;
				panel.title = stat->title;
				panel.width = stat->width;
				panel.height = stat->height;
				stat->provider(panel.rows);
				panels.push_back(std::move(panel));
			}
			return panels;
		}

		void SetGuiAvailable(bool available)
		{
			s_GuiAvailable = available;
		}

		bool GuiAvailable()
		{
			return s_GuiAvailable;
		}
	}
}
