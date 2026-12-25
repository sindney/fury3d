#ifndef _FURY_EDITOR_UI_ROW_H_
#define _FURY_EDITOR_UI_ROW_H_

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <utility>

#include <imgui.h>

// Row-layout helpers for the inspector (Node Properties + friends).
//
// The rule these enforce: a row never draws past the panel's content width.
// - A row is [widget][label]. The label gets its full width as long as the
//   widget keeps a usable size; the widget takes what is left of the row,
//   up to a preferred width.
// - Long labels are elided to the column width ("Some th...") instead of
//   wrapping, so a row always stays on one line.
// - Hints never render as a second text run on the row (that was the
//   overflow source) -- they ride the label as a hover tooltip.
//
// Two ways to draw one:
//
// 1. The widget draws its own trailing label (ImGui's inline-label style):
//      EditorUi::Row row = EditorUi::RowFor("Water Level");
//      if (ImGui::DragFloat(row.label(), &v, 1.0f)) { /* apply */ }
//    RowFor elides the visible text and hands the widget a label whose
//    "###<id>" suffix keeps the widget's ImGui ID tied to the original
//    label, so eliding the text never changes the ID.
//
// 2. The widget carries a hidden id and the row draws the label:
//      EditorUi::FieldRow("Water Level", [&](float w) {
//          ImGui::SetNextItemWidth(w);
//          if (ImGui::DragFloat("##wl", &v, 1.0f)) { /* apply */ }
//      }, "units: cm, world-space surface height");

namespace EditorUi
{
	// Narrowest a row's widget may get.
	inline constexpr float kMinFieldWidth = 72.0f;
	// Widest a row's widget may get before the row stops growing.
	inline constexpr float kPreferredFieldWidth = 220.0f;

	// Hover tooltip for a hint on the last emitted item.
	inline void HintTooltip(const char* hint)
	{
		if (hint && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", hint);
	}

	// Gap between a widget and its trailing label.
	inline float LabelGap()
	{
		return ImGui::GetStyle().ItemInnerSpacing.x;
	}

	// Elide `text` to `width` pixels, appending "...".
	inline std::string Elide(const char* text, float width)
	{
		if (!text || !*text)
			return std::string();
		if (ImGui::CalcTextSize(text).x <= width)
			return std::string(text);
		const float ellipsisWidth = ImGui::CalcTextSize("...").x;
		if (width <= ellipsisWidth)
			return std::string("...");
		const float budget = width - ellipsisWidth;
		const int len = static_cast<int>(std::strlen(text));
		int lo = 0, hi = len, best = 0;
		while (lo <= hi)
		{
			const int mid = (lo + hi) / 2;
			if (ImGui::CalcTextSize(text, text + mid).x <= budget)
			{
				best = mid;
				lo = mid + 1;
			}
			else
			{
				hi = mid - 1;
			}
		}
		return std::string(text, best) + "...";
	}

	// Width of the trailing label column for `label`: its natural width,
	// never so wide that the row's widget would drop below a usable size.
	inline float LabelColumnWidth(const char* label)
	{
		if (!label || !*label)
			return 0.0f;
		const float avail = ImGui::GetContentRegionAvail().x;
		const float maxByFit = std::max(0.0f, avail - LabelGap() - kMinFieldWidth);
		return std::min(ImGui::CalcTextSize(label).x, maxByFit);
	}

	// Width a widget gets on a row carrying `label`.
	inline float FieldWidth(const char* label, float preferred = kPreferredFieldWidth)
	{
		const float avail = ImGui::GetContentRegionAvail().x;
		const float left = avail - LabelGap() - LabelColumnWidth(label);
		return std::max(std::min(preferred, left),
						std::min(kMinFieldWidth, std::max(0.0f, avail - LabelGap())));
	}

	// Label for a widget that draws its own trailing label. The visible text
	// is elided to `maxWidth`; the "###<id>" suffix keeps the widget's ImGui
	// ID tied to the original label, so eliding never changes the ID.
	// `label` must be plain -- no "##" id of its own.
	inline std::string WidgetLabel(const char* label, float maxWidth)
	{
		if (!label || !*label)
			return std::string();
		return Elide(label, maxWidth) + "###" + label;
	}

	// A row's geometry, ready to hand to a widget.
	struct Row
	{
		Row(float width, std::string label)
			: width(width), m_label(std::move(label)) {}

		float width;  // width for the widget

		// The widget's label: the elided text plus the "###<id>" suffix.
		const char* label() const { return m_label.c_str(); }

	private:
		std::string m_label;
	};

	// Prepare a row for `label` and reserve the widget width.
	inline Row RowFor(const char* label, float preferred = kPreferredFieldWidth)
	{
		const Row row(FieldWidth(label, preferred),
					  WidgetLabel(label, LabelColumnWidth(label)));
		ImGui::SetNextItemWidth(row.width);
		return row;
	}

	// One field + label. `fieldWidth` is the preferred widget width; the
	// label is elided to the column it leaves over.
	template <typename F>
	void FieldRow(const char* label, float fieldWidth, F&& draw, const char* hint = nullptr)
	{
		const float labelW = LabelColumnWidth(label);
		draw(FieldWidth(label, fieldWidth));
		if (label)
		{
			ImGui::SameLine(0.0f, LabelGap());
			ImGui::TextUnformatted(Elide(label, labelW).c_str());
			HintTooltip(hint);
		}
	}

	// N equal fields sharing one row with one label (vec3-style groups like
	// "Half Extent"). The label gives up width until every field is usable.
	template <typename F>
	void FieldRowN(const char* label, int count, F&& draw, const char* hint = nullptr)
	{
		const float avail = ImGui::GetContentRegionAvail().x;
		const float gap = LabelGap();
		const float spacing = ImGui::GetStyle().ItemSpacing.x * (count - 1);
		const float natural = label ? ImGui::CalcTextSize(label).x : 0.0f;
		const float maxByFit = std::max(0.0f, avail - gap - spacing - count * kMinFieldWidth);
		const float labelW = std::min(natural, maxByFit);
		const float each = std::min(kPreferredFieldWidth,
									 std::max(1.0f, (avail - gap - labelW - spacing) / count));
		draw(each);
		if (label)
		{
			ImGui::SameLine(0.0f, gap);
			ImGui::TextUnformatted(Elide(label, labelW).c_str());
			HintTooltip(hint);
		}
	}

	// One field + trailing button + label, sharing a row. `fieldWidth` is the
	// preferred widget width; it is shrunk so [field + button + label] fits
	// the row. `onBtnClick` is the popup-open callback the caller closes over.
	template <typename F>
	void FieldRowWithButton(const char* label, float fieldWidth,
							const char* btnLabel,
							std::function<void()> onBtnClick,
							F&& draw, const char* hint = nullptr)
	{
		const float avail = ImGui::GetContentRegionAvail().x;
		const float gap = LabelGap();
		const float btnW = ImGui::CalcTextSize(btnLabel).x + ImGui::GetStyle().FramePadding.x * 2.0f;
		const float natural = label ? ImGui::CalcTextSize(label).x : 0.0f;
		const float maxByFit = std::max(0.0f, avail - gap - btnW - kMinFieldWidth);
		const float labelW = std::min(natural, maxByFit);
		const float w = std::max(std::min(fieldWidth, avail - gap - labelW - btnW),
								 std::min(kMinFieldWidth, std::max(0.0f, avail - gap - btnW)));
		draw(w);
		ImGui::SameLine();
		if (ImGui::Button(btnLabel))
			if (onBtnClick) onBtnClick();
		if (label)
		{
			ImGui::SameLine(0.0f, gap);
			ImGui::TextUnformatted(Elide(label, labelW).c_str());
			HintTooltip(hint);
		}
	}

	// A checkbox row. The box is a fixed width, so the label takes what is
	// left of the row; it is elided rather than allowed to run past the edge.
	inline bool CheckboxRow(const char* label, bool* value, const char* hint = nullptr)
	{
		const float avail = ImGui::GetContentRegionAvail().x;
		const float gap = LabelGap();
		const float boxW = ImGui::GetFrameHeight();
		const float natural = label ? ImGui::CalcTextSize(label).x : 0.0f;
		const float maxByFit = std::max(0.0f, avail - gap - boxW);
		const float labelW = std::min(natural, maxByFit);
		const bool changed = ImGui::Checkbox(WidgetLabel(label, labelW).c_str(), value);
		HintTooltip(hint);
		return changed;
	}

	// A button whose label is elided to the width the row has left.
	inline bool FitButton(const char* label, const char* hint = nullptr)
	{
		const float avail = ImGui::GetContentRegionAvail().x;
		const float budget = std::max(0.0f, avail - ImGui::GetStyle().FramePadding.x * 2.0f);
		const bool hit = ImGui::Button(WidgetLabel(label, budget).c_str());
		HintTooltip(hint);
		return hit;
	}

	// Scalar widgets that carry a trailing label. Each one draws the label
	// inside the row, elided so the row never runs past the panel edge.
	inline bool DragFloatRow(const char* label, float* v, float speed = 1.0f,
							 float v_min = 0.0f, float v_max = 0.0f,
							 const char* format = "%.3f", const char* hint = nullptr)
	{
		const Row row = RowFor(label);
		const bool changed = ImGui::DragFloat(row.label(), v, speed, v_min, v_max, format);
		HintTooltip(hint);
		return changed;
	}

	inline bool DragIntRow(const char* label, int* v, float speed = 1.0f,
							int v_min = 0, int v_max = 0,
							const char* format = "%d", const char* hint = nullptr)
	{
		const Row row = RowFor(label);
		const bool changed = ImGui::DragInt(row.label(), v, speed, v_min, v_max, format);
		HintTooltip(hint);
		return changed;
	}

	inline bool InputIntRow(const char* label, int* v, int step = 1,
							 int step_fast = 100, const char* hint = nullptr)
	{
		const Row row = RowFor(label);
		const bool changed = ImGui::InputInt(row.label(), v, step, step_fast);
		HintTooltip(hint);
		return changed;
	}

	inline bool SliderFloatRow(const char* label, float* v, float v_min, float v_max,
								const char* format = "%.3f", const char* hint = nullptr)
	{
		const Row row = RowFor(label);
		const bool changed = ImGui::SliderFloat(row.label(), v, v_min, v_max, format);
		HintTooltip(hint);
		return changed;
	}

	inline bool DragFloat3Row(const char* label, float v[3], float speed = 0.01f,
							   float v_min = 0.0f, float v_max = 0.0f,
							   const char* format = "%.3f", const char* hint = nullptr)
	{
		const Row row = RowFor(label);
		const bool changed = ImGui::DragFloat3(row.label(), v, speed, v_min, v_max, format);
		HintTooltip(hint);
		return changed;
	}

	inline bool DragFloat4Row(const char* label, float v[4], float speed = 0.01f,
							   float v_min = 0.0f, float v_max = 0.0f,
							   const char* format = "%.3f", const char* hint = nullptr)
	{
		const Row row = RowFor(label);
		const bool changed = ImGui::DragFloat4(row.label(), v, speed, v_min, v_max, format);
		HintTooltip(hint);
		return changed;
	}

	inline bool ColorEdit4Row(const char* label, float v[4],
							   ImGuiColorEditFlags flags = 0, const char* hint = nullptr)
	{
		const Row row = RowFor(label);
		const bool changed = ImGui::ColorEdit4(row.label(), v, flags);
		HintTooltip(hint);
		return changed;
	}

	inline bool ComboRow(const char* label, int* current, const char* const items[],
						 int count, const char* hint = nullptr)
	{
		const Row row = RowFor(label);
		const bool changed = ImGui::Combo(row.label(), current, items, count);
		HintTooltip(hint);
		return changed;
	}

	inline bool InputTextRow(const char* label, char* buffer, size_t bufferSize, const char* hint = nullptr)
	{
		const Row row = RowFor(label);
		const bool changed = ImGui::InputText(row.label(), buffer, bufferSize);
		HintTooltip(hint);
		return changed;
	}

	inline bool ComboRow(const char* label, int* current, const char* items,
						 const char* hint = nullptr)
	{
		const Row row = RowFor(label);
		const bool changed = ImGui::Combo(row.label(), current, items);
		HintTooltip(hint);
		return changed;
	}

	// A full-width button row (fits by construction).
	inline bool ButtonRow(const char* label, const char* hint = nullptr)
	{
		bool hit = ImGui::Button(label, ImVec2(ImGui::GetContentRegionAvail().x, 0.0f));
		HintTooltip(hint);
		return hit;
	}

	// N fields on one row, each carrying its own inline label of
	// `labelWidth` pixels. The fields share whatever the row has left.
	template <typename F>
	void FieldRowInline(int count, float labelWidth, F&& draw)
	{
		const float avail = ImGui::GetContentRegionAvail().x;
		const float gap = LabelGap();
		const float itemSpacing = ImGui::GetStyle().ItemSpacing.x;
		const float overhead = labelWidth + gap;
		const float each = std::max(16.0f, (avail - itemSpacing * (count - 1) - overhead * count) / count);
		draw(each);
	}

	// A text run elided to the width the row has left. The full text goes
	// into a tooltip when it did not fit.
	inline void TextFitted(const std::string& text, const char* hint = nullptr, bool disabled = false)
	{
		const std::string fitted = Elide(text.c_str(), ImGui::GetContentRegionAvail().x);
		if (disabled)
			ImGui::TextDisabled("%s", fitted.c_str());
		else
			ImGui::TextUnformatted(fitted.c_str());
		if (fitted != text)
		{
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", text.c_str());
		}
		else
		{
			HintTooltip(hint);
		}
	}

	// Drag handle between two side-by-side panes; call between them on the
	// same line. `width` is the left pane's width, dragged within the range.
	inline void VerticalSplitter(const char* id, float* width, float minWidth, float maxWidth)
	{
		ImGui::SameLine(0.0f, 0.0f);
		ImGui::InvisibleButton(id, ImVec2(6.0f, -1.0f));
		if (ImGui::IsItemActive())
			*width = std::clamp(*width + ImGui::GetIO().MouseDelta.x, minWidth, maxWidth);
		if (ImGui::IsItemHovered())
			ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
		ImGui::SameLine();
	}
}

#endif // _FURY_EDITOR_UI_ROW_H_
