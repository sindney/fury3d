#ifndef _FURY_EDITOR_ICONS_H_
#define _FURY_EDITOR_ICONS_H_

#if WITH_EDITOR

#include "ImGui/imgui.h"

#include "Fury/Editor/EditorIconData.h"

namespace fury
{
	namespace Editor
	{
		// Iconoir icons rasterized into one atlas on first use. The atlas is
		// white with coverage in alpha, so every icon is tinted at draw time
		// with the active theme's icon color (EditorThemes).
		namespace Icons
		{
			// Edge length of an icon sitting next to text, in pixels.
			float Size();

			// Theme icon color with the current style alpha applied, so
			// icons dim with their disabled widgets.
			ImU32 Color();

			void Draw(ImDrawList* draw_list, EIcon icon, ImVec2 pos, float size, ImU32 color);

			// Menu item with a leading icon; otherwise ImGui::MenuItem.
			bool MenuItem(EIcon icon, const char* label, const char* shortcut = nullptr,
						  bool selected = false, bool enabled = true);
			bool MenuItem(EIcon icon, const char* label, const char* shortcut, bool* selected,
						  bool enabled = true);

			// Icon + label button without vertical frame padding, to fit a
			// menu bar.
			bool SmallButton(EIcon icon, const char* label);

			// Width SmallButton occupies for `label`.
			float ButtonWidth(const char* label);

			// Square icon-only button. `id` only supplies the id; the
			// optional tooltip names the action on hover.
			bool IconButton(EIcon icon, const char* id, const char* tooltip = nullptr);

			// Width IconButton occupies.
			float IconButtonWidth();

			// Square icon-only button drawn larger than IconButton, for
			// toolbars. Stays highlighted while `active`.
			bool ToolbarButton(EIcon icon, const char* id, const char* tooltip = nullptr, bool active = false);

			// Edge length ToolbarButton occupies.
			float ToolbarButtonHeight();

			// Icon-only button that stays highlighted while `active`.
			bool IconToggleButton(EIcon icon, const char* id, bool active, const char* tooltip = nullptr);

			// Window title with room reserved for `icon` on its left. The
			// window id stays `title`; DrawTitles paints the icon.
			const char* Title(const char* title, EIcon icon);

			// Paints the icon of every window opened through Title. Call once
			// per frame, after all windows were submitted.
			void DrawTitles();

			void Shutdown();
		}
	}
}

#endif // WITH_EDITOR

#endif // _FURY_EDITOR_ICONS_H_
