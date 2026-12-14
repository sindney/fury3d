#ifndef _FURY_CONSOLE_INPUT_H_
#define _FURY_CONSOLE_INPUT_H_

#include <cstddef>
#include <string>
#include <vector>

#include "Fury/ConsoleManager.h"

namespace fury
{
	struct FURY_API ConsoleInputState
	{
		std::vector<std::string> history;
		std::size_t historyIndex = 0;
		std::string historyDraft;
		std::vector<ConsoleDescriptor> suggestions;
		std::string suggestionQuery;
		int selectedSuggestion = 0;
		bool suggestionsDirty = true;
		bool scrollToSelection = false;
		bool focusRequested = false;
	};

	FURY_API bool ConsoleInputText(const char* label, char* buffer, std::size_t bufferSize,
		ConsoleInputState& state, std::string& submitted);
}

#endif // _FURY_CONSOLE_INPUT_H_
