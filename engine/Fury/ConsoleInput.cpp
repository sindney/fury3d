#include "Fury/ConsoleInput.h"

#include "Fury/Console.h"

#include "ImGui/imgui.h"
#include "ImGui/imgui_internal.h"

#include <algorithm>
#include <cstdio>

namespace fury
{
	namespace
	{
		// Whitespace runs collapse to one space so "stat " keeps matching "stat rendering".
		std::string CommandQuery(const char* buffer)
		{
			std::string query;
			bool pendingSpace = false;
			for (const char* c = buffer; *c != '\0'; ++c)
			{
				if (*c == ' ' || *c == '\t')
				{
					pendingSpace = !query.empty();
					continue;
				}
				if (pendingSpace)
				{
					query += ' ';
					pendingSpace = false;
				}
				query += *c;
			}
			return query;
		}

		void RefreshSuggestions(ConsoleInputState& state, const char* buffer)
		{
			std::string query = CommandQuery(buffer);
			if (!state.suggestionsDirty && query == state.suggestionQuery) return;
			state.suggestionQuery = query;
			state.suggestions = Console::Complete(query);
			state.selectedSuggestion = 0;
			state.suggestionsDirty = false;
		}

		void ReplaceBuffer(char* buffer, std::size_t bufferSize, const std::string& value)
		{
			std::snprintf(buffer, bufferSize, "%s", value.c_str());
		}

		// A command without arguments completes as-is; everything else keeps the separating space.
		bool IsRunnable(const ConsoleDescriptor& descriptor)
		{
			return descriptor.kind == ConsoleKind::Command && descriptor.argument_pattern.empty();
		}

		std::string CompletionText(const ConsoleDescriptor& descriptor)
		{
			return IsRunnable(descriptor) ? descriptor.name : descriptor.name + " ";
		}

		void AcceptSuggestion(ConsoleInputState& state, char* buffer, std::size_t bufferSize)
		{
			if (state.suggestions.empty()) return;
			const int index = std::clamp(state.selectedSuggestion, 0, static_cast<int>(state.suggestions.size()) - 1);
			ReplaceBuffer(buffer, bufferSize, CompletionText(state.suggestions[index]));
			state.suggestions.clear();
			state.suggestionQuery.clear();
			state.suggestionsDirty = true;
			state.focusRequested = true;
		}

		void ReplaceCallbackText(ImGuiInputTextCallbackData* data, const std::string& value)
		{
			data->DeleteChars(0, data->BufTextLen);
			data->InsertChars(0, value.c_str());
		}

		int ConsoleInputCallback(ImGuiInputTextCallbackData* data)
		{
			ConsoleInputState& state = *static_cast<ConsoleInputState*>(data->UserData);
			if (data->EventFlag == ImGuiInputTextFlags_CallbackEdit)
			{
				state.suggestionsDirty = true;
				return 0;
			}
			if (data->EventFlag == ImGuiInputTextFlags_CallbackCompletion)
			{
				RefreshSuggestions(state, data->Buf);
				if (!state.suggestions.empty())
				{
					const int index = std::clamp(state.selectedSuggestion, 0, static_cast<int>(state.suggestions.size()) - 1);
					ReplaceCallbackText(data, CompletionText(state.suggestions[index]));
					state.suggestions.clear();
					state.suggestionsDirty = true;
				}
				return 0;
			}
			if (data->EventFlag != ImGuiInputTextFlags_CallbackHistory) return 0;

			RefreshSuggestions(state, data->Buf);
			if (!state.suggestions.empty())
			{
				const int count = static_cast<int>(state.suggestions.size());
				const int direction = data->EventKey == ImGuiKey_UpArrow ? -1 : 1;
				state.selectedSuggestion = (state.selectedSuggestion + direction + count) % count;
				state.scrollToSelection = true;
				return 0;
			}
			if (state.history.empty()) return 0;

			state.historyIndex = std::min(state.historyIndex, state.history.size());
			if (state.historyIndex == state.history.size()) state.historyDraft = data->Buf;
			if (data->EventKey == ImGuiKey_UpArrow && state.historyIndex > 0)
				--state.historyIndex;
			else if (data->EventKey == ImGuiKey_DownArrow && state.historyIndex < state.history.size())
				++state.historyIndex;
			const std::string value = state.historyIndex == state.history.size() ?
				state.historyDraft : state.history[state.historyIndex];
			ReplaceCallbackText(data, value);
			state.suggestionsDirty = true;
			return 0;
		}
	}

	bool ConsoleInputText(const char* label, char* buffer, std::size_t bufferSize,
		ConsoleInputState& state, std::string& submitted)
	{
		submitted.clear();
		if (bufferSize == 0) return false;
		state.historyIndex = std::min(state.historyIndex, state.history.size());
		ImGuiWindow* inputWindow = ImGui::GetCurrentWindow();
		const ImGuiID inputId = ImGui::GetID(label);
		RefreshSuggestions(state, buffer);
		bool entered = ImGui::InputText(label, buffer, bufferSize,
			ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackCompletion |
			ImGuiInputTextFlags_CallbackHistory | ImGuiInputTextFlags_CallbackEdit,
			ConsoleInputCallback, &state);
		const bool reclaimFocus = entered;
		RefreshSuggestions(state, buffer);
		if (entered && !state.suggestions.empty())
		{
			const int index = std::clamp(state.selectedSuggestion, 0, static_cast<int>(state.suggestions.size()) - 1);
			if (ConsoleManager::CanonicalName(CommandQuery(buffer)) != state.suggestions[index].name)
			{
				AcceptSuggestion(state, buffer, bufferSize);
				entered = false;
			}
		}
		if (entered && buffer[0] != '\0')
		{
			submitted = buffer;
			state.history.push_back(submitted);
			if (state.history.size() > 100) state.history.erase(state.history.begin());
			state.historyIndex = state.history.size();
			state.historyDraft.clear();
			buffer[0] = '\0';
			state.suggestionsDirty = true;
			RefreshSuggestions(state, buffer);
		}
		if (reclaimFocus) state.focusRequested = true;

		// Apply external completion edits without going through key activation.
		auto restoreFocus = [&]()
		{
			if (!state.focusRequested) return;
			ImGui::SetActiveID(inputId, inputWindow);
			ImGui::SetFocusID(inputId, inputWindow);
			if (ImGuiInputTextState* inputState = ImGui::GetInputTextState(inputId))
				inputState->ReloadUserBufAndMoveToEnd();
			state.focusRequested = false;
		};
		restoreFocus();

		const ImVec2 inputMin = ImGui::GetItemRectMin();
		const ImVec2 inputMax = ImGui::GetItemRectMax();
		ImGuiWindow* suggestionWindow = ImGui::FindWindowByName("Console Suggestions");
		const bool suggestionHovered = suggestionWindow != nullptr && ImGui::GetCurrentContext()->HoveredWindow == suggestionWindow;
		if ((!ImGui::IsItemActive() && !suggestionHovered) || state.suggestions.empty()) return !submitted.empty();

		const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
		const float height = rowHeight * state.suggestions.size() + ImGui::GetStyle().WindowPadding.y * 2.0f;
		ImGui::SetNextWindowPos(ImVec2(inputMin.x, inputMin.y), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
		ImGui::SetNextWindowSize(ImVec2(inputMax.x - inputMin.x, height));
		if (ImGui::Begin("Console Suggestions", nullptr,
			ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
			ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNavFocus))
		{
			ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
			for (int i = 0; i < static_cast<int>(state.suggestions.size()); ++i)
			{
				const ConsoleDescriptor& descriptor = state.suggestions[i];
				ImGui::PushItemFlag(ImGuiItemFlags_NoNav | ImGuiItemFlags_NoNavDefaultFocus, true);
				const bool activated = ImGui::Selectable(descriptor.name.c_str(), i == state.selectedSuggestion);
				ImGui::PopItemFlag();
				if (activated)
				{
					state.selectedSuggestion = i;
					AcceptSuggestion(state, buffer, bufferSize);
					break;
				}
				if (state.scrollToSelection && i == state.selectedSuggestion) ImGui::SetScrollHereY(0.5f);
				if (ImGui::IsItemHovered() && !descriptor.help.empty())
				{
					const std::string help = descriptor.argument_pattern.empty() ? descriptor.help :
						descriptor.argument_pattern + "\n" + descriptor.help;
					ImGui::SetTooltip("%s", help.c_str());
				}
			}
			state.scrollToSelection = false;
		}
		ImGui::End();
		restoreFocus();
		return !submitted.empty();
	}
}
