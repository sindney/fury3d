#include "RuntimeDiagnostics.h"

#include "ImGui/imgui.h"

namespace fury
{
	namespace Diagnostics
	{
		void RenderStats(float originX, float originY, float scale)
		{
			const float padding = 8.0f * scale;
			float y = originY + padding;
			for (const auto& panel : SnapshotStats())
			{
				ImGui::SetNextWindowPos(ImVec2(originX + padding, y), ImGuiCond_Always);
				ImGui::SetNextWindowSize(ImVec2(panel.width * scale, panel.height * scale), ImGuiCond_Always);
				ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.035f, 0.045f, 0.06f, 0.68f));
				const std::string windowName = "##" + panel.name;
				const bool visible = ImGui::Begin(windowName.c_str(), nullptr,
					ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
					ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
					ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoInputs |
					ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
				if (visible)
				{
					ImGui::TextUnformatted(panel.title.c_str());
					ImGui::Separator();
					if (ImGui::BeginTable((panel.name + " rows").c_str(), 2, ImGuiTableFlags_None))
					{
						ImGui::TableSetupColumn("Metric", ImGuiTableColumnFlags_WidthStretch);
						ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed, 145.0f * scale);
						for (const auto& row : panel.rows)
						{
							ImGui::TableNextRow();
							ImGui::TableSetColumnIndex(0);
							ImGui::TextUnformatted(row.label.c_str());
							ImGui::TableSetColumnIndex(1);
							const std::string value = FormatStatValue(row.value);
							ImGui::TextUnformatted(value.c_str());
						}
						ImGui::EndTable();
					}
				}
				ImGui::End();
				ImGui::PopStyleColor();
				y += panel.height * scale + padding;
			}
		}
	}
}
