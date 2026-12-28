#include "Fury/Editor/EditorThemes.h"

#include "Fury/Gui.h"
#include "ImGui/imgui.h"

namespace fury
{
	namespace Editor
	{
		namespace
		{
			// The 12 theme bodies are copied verbatim from
			// /Users/sindney/Documents/git/furyengine/imgui_styles/themes-by-TheAncientOwl.md
			// into EditorThemes_inline.cpp.inc.
			#include "Fury/Editor/EditorThemes_inline.cpp.inc"
		}

		// icon_color: light on the dark themes, dark on the light one.
		const ThemeEntry kThemes[] = {
			{"Programmer",       &SetupImGuiProgrammerStyle,       ImVec4(0.85f, 0.86f, 0.87f, 1.00f)},
			{"Forest Green",     &SetupForestGreenStyle,           ImVec4(0.85f, 0.90f, 0.85f, 1.00f)},
			{"Amethyst",         &SetupImGuiAmethystStyle,         ImVec4(0.92f, 0.90f, 0.95f, 1.00f)},
			{"Sapphire",         &SetupImGuiSapphireStyle,         ImVec4(0.90f, 0.93f, 0.97f, 1.00f)},
			{"Amber Yellow",     &SetupImGuiAmberYellowStyle,      ImVec4(1.00f, 0.95f, 0.80f, 1.00f)},
			{"Dracula",          &SetupImGuiDraculaStyle,          ImVec4(0.97f, 0.97f, 0.95f, 1.00f)},
			{"Catppuccin Mocha", &SetupImGuiCatppuccinMochaStyle,  ImVec4(0.80f, 0.84f, 0.96f, 1.00f)},
			{"Gruvbox Hard",     &SetupImGuiGruvboxHardStyle,      ImVec4(0.92f, 0.86f, 0.70f, 1.00f)},
			{"Crimson Vesuvius", &SetupImGuiCrimsonVesuviusStyle,  ImVec4(1.00f, 0.90f, 0.90f, 1.00f)},
			{"Rose Quartz",      &SetupImGuiRoseQuartzStyle,       ImVec4(0.95f, 0.90f, 0.95f, 1.00f)},
			{"Cyberpunk",        &SetupImGuiCyberpunkStyle,        ImVec4(0.00f, 1.00f, 0.62f, 1.00f)},
			{"Paper And Ink",    &SetupImGuiPaperAndInkStyle,      ImVec4(0.12f, 0.12f, 0.12f, 1.00f)},
			{"Dark",             &SetupImGuiDarkStyle,             ImVec4(1.00f, 1.00f, 1.00f, 1.00f)},
		};

		const std::size_t kThemesCount = sizeof(kThemes) / sizeof(kThemes[0]);

		static int s_CurrentThemeIndex = 0;

		void ApplyTheme(ETheme theme)
		{
			int idx = static_cast<int>(theme);
			if (idx < 0 || idx >= (int)kThemesCount) idx = 0;
			s_CurrentThemeIndex = idx;

			// Theme bodies set absolute sizes, so they start from a clean default style; the font scales are kept.
			ImGuiStyle& style = ImGui::GetStyle();
			const float font_scale = style.FontScaleMain;
			const float font_size_base = style.FontSizeBase;
			style = ImGuiStyle();
			ImGui::StyleColorsDark(&style);
			style.FontScaleMain = font_scale;
			style.FontSizeBase = font_size_base;
			kThemes[idx].apply();
			style.ScaleAllSizes(Gui::GetScale());
		}

		ImVec4 GetThemeIconColor()
		{
			return kThemes[s_CurrentThemeIndex].icon_color;
		}

		void ApplyPersistedTheme()
		{
			ApplyTheme(static_cast<ETheme>(s_CurrentThemeIndex));
		}

		int GetCurrentThemeIndex() { return s_CurrentThemeIndex; }

		void SetCurrentThemeIndex(int idx)
		{
			if (idx < 0 || idx >= (int)kThemesCount) idx = 0;
			s_CurrentThemeIndex = idx;
		}
	}
}
