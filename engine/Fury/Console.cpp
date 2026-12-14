#include "Console.h"

#include "ConsoleFeatures.h"
#include "GpuCapture.h"

#include <filesystem>
#include <fstream>
#include <mutex>

namespace fury
{
	namespace Console
	{
		namespace
		{
			std::mutex s_Mutex;
			std::vector<std::string> s_Pending;
			std::deque<std::string> s_Output;

			std::string EscapeCell(std::string value)
			{
				std::string escaped;
				for (char c : value)
				{
					if (c == '|') escaped += "\\|";
					else if (c == '\n' || c == '\r') escaped += ' ';
					else escaped += c;
				}
				return escaped;
			}
		}

		ConsoleResult Execute(const std::string& line)
		{
			ConsoleFeatures::EnsureRegistered();
			return ConsoleManager::Instance().Execute(line);
		}

		std::vector<ConsoleDescriptor> Complete(const std::string& query, std::size_t maxResults)
		{
			ConsoleFeatures::EnsureRegistered();
			return ConsoleManager::Instance().Complete(query, maxResults);
		}

		void Submit(const std::string& line)
		{
			if (line.empty()) return;
			std::lock_guard<std::mutex> lock(s_Mutex);
			s_Pending.push_back(line);
		}

		std::vector<ConsoleResult> Drain()
		{
			GpuCapture::Poll();
			std::vector<std::string> pending;
			{
				std::lock_guard<std::mutex> lock(s_Mutex);
				pending.swap(s_Pending);
			}
			std::vector<ConsoleResult> results;
			results.reserve(pending.size());
			for (const std::string& line : pending)
			{
				AppendOutput("> " + line);
				ConsoleResult result = Execute(line);
				if (result.status == ConsoleStatus::Unhandled)
					result = ConsoleResult::Error(result.text);
				if (!result.text.empty()) AppendOutput(result.text);
				results.push_back(std::move(result));
			}
			return results;
		}

		void AppendOutput(const std::string& text)
		{
			std::lock_guard<std::mutex> lock(s_Mutex);
			s_Output.push_back(text);
			while (s_Output.size() > 100) s_Output.pop_front();
		}

		std::deque<std::string> RecentOutput()
		{
			std::lock_guard<std::mutex> lock(s_Mutex);
			return s_Output;
		}

		bool WriteDocumentation(const std::string& path, std::string& error)
		{
			ConsoleFeatures::EnsureRegistered();
			error.clear();
			std::filesystem::path output_path(path);
			std::error_code filesystem_error;
			if (output_path.has_parent_path())
				std::filesystem::create_directories(output_path.parent_path(), filesystem_error);
			if (filesystem_error)
			{
				error = "cannot create documentation directory: " + filesystem_error.message();
				return false;
			}
			std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
			if (!output)
			{
				error = "cannot open '" + path + "' for writing";
				return false;
			}
			output << "# Console API\n\n"
				"Generated from the native console registry. Do not edit manually.\n\n"
				"Use `name` to get a variable, `name value` to set it, and `name ?` or "
				"`help name` for help. `console.list [filter] [group]` lists entries.\n\n"
				"| Name | Kind | Group | Type | Default | Arguments | Flags | Help |\n"
				"| --- | --- | --- | --- | --- | --- | --- | --- |\n";
			for (const ConsoleDescriptor& descriptor : ConsoleManager::Instance().Enumerate())
			{
				output << "| `" << EscapeCell(descriptor.name) << "` | "
					<< (descriptor.kind == ConsoleKind::Variable ? "variable" : "command") << " | "
					<< EscapeCell(descriptor.group) << " | "
					<< ConsoleValueTypeName(descriptor.value_type) << " | "
					<< EscapeCell(descriptor.default_text) << " | `"
					<< EscapeCell(descriptor.argument_pattern) << "` | "
					<< EscapeCell(ConsoleFlagsText(descriptor.flags)) << " | "
					<< EscapeCell(descriptor.help) << " |\n";
			}
			output.close();
			if (!output)
			{
				error = "failed while writing '" + path + "'";
				return false;
			}
			return true;
		}
	}
}
