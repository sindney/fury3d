#include "Console.h"

#include "ConsoleSettings.h"
#include "GpuCapture.h"
#include "Log.h"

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
			std::size_t s_DroppedOutput = 0;
			bool s_LogSinkRegistered = false;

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
			if (Log<0>::Instance()) InitializeLogSink();
			ConsoleResult result = ConsoleManager::Instance().Execute(line);
			ConsoleSettings::Instance().CaptureInteractive(line, result);
			return result;
		}

		ConsoleResult ExecuteInteractive(const std::string& line)
		{
			FURYI << "> " << line;
			ConsoleResult result = Execute(line);
			if (result.status != ConsoleStatus::Unhandled && !result.text.empty())
			{
				if (result.status == ConsoleStatus::Error) { FURYE << result.text; }
				else { FURYI << result.text; }
			}
			return result;
		}

		void InitializeLogSink()
		{
			if (s_LogSinkRegistered) return;
			{
				std::lock_guard<std::mutex> lock(s_Mutex);
				s_Output.clear();
				s_DroppedOutput = 0;
			}
			if (auto log = Log<0>::Instance())
			{
				log->AddSink("game-console", [](const Record& record) { AppendOutput(record.stream.str()); });
				s_LogSinkRegistered = true;
			}
		}

		void ShutdownLogSink()
		{
			if (auto log = Log<0>::Instance()) log->RemoveSink("game-console");
			s_LogSinkRegistered = false;
		}

		std::vector<ConsoleDescriptor> Complete(const std::string& query, std::size_t maxResults)
		{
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
				ConsoleResult result = ExecuteInteractive(line);
				if (result.status == ConsoleStatus::Unhandled)
				{
					result = ConsoleResult::Error(result.text);
					if (!result.text.empty()) FURYE << result.text;
				}
				results.push_back(std::move(result));
			}
			return results;
		}

		void AppendOutput(const std::string& text)
		{
			std::lock_guard<std::mutex> lock(s_Mutex);
			if (s_Output.size() >= 4096)
			{
				s_Output.pop_front();
				++s_DroppedOutput;
			}
			s_Output.push_back(text);
		}

		void ClearOutput()
		{
			std::lock_guard<std::mutex> lock(s_Mutex);
			s_Output.clear();
			s_DroppedOutput = 0;
		}

		std::deque<std::string> RecentOutput()
		{
			std::lock_guard<std::mutex> lock(s_Mutex);
			auto output = s_Output;
			if (s_DroppedOutput > 0)
				output.push_front("[" + std::to_string(s_DroppedOutput) + " earlier log lines dropped]");
			return output;
		}

		bool WriteDocumentation(const std::string& path, std::string& error)
		{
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
