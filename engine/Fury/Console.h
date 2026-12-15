#ifndef _FURY_CONSOLE_H_
#define _FURY_CONSOLE_H_

#include <deque>
#include <string>
#include <vector>

#include "ConsoleManager.h"

namespace fury
{
	namespace Console
	{
		FURY_API ConsoleResult Execute(const std::string& line);
		FURY_API ConsoleResult ExecuteInteractive(const std::string& line);
		FURY_API void InitializeLogSink();
		FURY_API void ShutdownLogSink();
		FURY_API std::vector<ConsoleDescriptor> Complete(const std::string& query, std::size_t maxResults = 8);
		FURY_API void Submit(const std::string& line);
		FURY_API std::vector<ConsoleResult> Drain();
		FURY_API void AppendOutput(const std::string& text);
		FURY_API void ClearOutput();
		FURY_API std::deque<std::string> RecentOutput();
		FURY_API bool WriteDocumentation(const std::string& path, std::string& error);
	}
}

#endif // _FURY_CONSOLE_H_
