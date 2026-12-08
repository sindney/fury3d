#include "Fury/Editor/EditorAssetPicker.h"

#include <algorithm>

#include "Fury/Editor/EditorFolderTree.h"
#include "Fury/AnimationClip.h"
#include "Fury/EntityManager.h"
#include "Fury/Heightmap.h"
#include "Fury/Material.h"
#include "Fury/Mesh.h"
#include "Fury/OceanWaves.h"
#include "Fury/ParticleSystem.h"
#include "Fury/PostProcessEffect.h"
#include "Fury/PostProcessRegistry.h"
#include "Fury/ProbeVolumeAsset.h"
#include "Fury/Scene.h"
#include "Fury/Texture.h"
#include "ImGui/imgui.h"

#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <vector>

namespace fury {
namespace Editor {
namespace {
// Expansion state shared by every picker's folder tree (persisted
// implicitly by being window-static; not written to imgui.ini).
std::unordered_map<std::string, bool> g_PickerTreeExpanded;

struct PickerEntry {
	std::string label;
	std::string path; // asset identity (GetPath()); "" for non-EM entries
	std::shared_ptr<void> ptr;
};

// Per-popup-id selection state so multiple pickers can be
// open simultaneously without aliasing. -1 means "nothing
// selected".
int& SelectedIndexFor(const char* popup_id) {
	static std::unordered_map<std::string, int> state;
	auto it = state.find(popup_id);
	if (it == state.end())
		it = state.emplace(popup_id, -1).first;
	return it->second;
}

std::string& SelectedFolderFor(const char* popup_id) {
	static std::unordered_map<std::string, std::string> state;
	return state[popup_id];
}

void CollectMeshes(std::vector<PickerEntry>& out) {
	if (!Scene::Active) return;
	auto em = Scene::Active->GetEntityManager();
	if (!em) return;
	em->ForEach<Mesh>([&](const std::shared_ptr<Mesh>& m) {
		unsigned int totalVerts =
			static_cast<unsigned int>(m->Positions.Data.size() / 3);
		unsigned int totalIndices = 0;
		for (unsigned int i = 0; i < m->GetSubMeshCount(); ++i) {
			auto sm = m->GetSubMeshAt(i);
			if (sm) totalIndices +=
					static_cast<unsigned int>(sm->Indices.Data.size());
		}
		char buf[300];
		std::snprintf(buf, sizeof(buf), "%s    %u v  *  %u t",
					  m->GetPath().c_str(), totalVerts, totalIndices / 3);
		out.push_back({buf, m->GetPath(), std::static_pointer_cast<void>(m)});
		return true;
	});
}

void CollectMaterials(std::vector<PickerEntry>& out) {
	if (!Scene::Active) return;
	auto em = Scene::Active->GetEntityManager();
	if (!em) return;
	em->ForEach<Material>([&](const std::shared_ptr<Material>& m) {
		out.push_back({m->GetPath(), m->GetPath(),
					   std::static_pointer_cast<void>(m)});
		return true;
	});
}

void CollectTextures(std::vector<PickerEntry>& out) {
	// Textures are now first-class assets registered in the
	// EntityManager (added by Scene::Load and GltfImporter). So we
	// just iterate em->ForEach<Texture>.
	if (!Scene::Active) return;
	auto em = Scene::Active->GetEntityManager();
	if (!em) return;
	em->ForEach<Texture>([&](const std::shared_ptr<Texture>& tex) {
		out.push_back({tex->GetPath(), tex->GetPath(), std::static_pointer_cast<void>(tex)});
		return true;
	});
}

void CollectHeightmaps(std::vector<PickerEntry>& out) {
	if (!Scene::Active) return;
	auto em = Scene::Active->GetEntityManager();
	if (!em) return;
	em->ForEach<Heightmap>([&](const std::shared_ptr<Heightmap>& hm) {
		char buf[300];
		std::snprintf(buf, sizeof(buf), "%s    %d x %d  %.0f x %.0f cm",
					  hm->GetPath().c_str(), hm->GetResolution(), hm->GetResolution(),
					  hm->GetWorldSizeX(), hm->GetWorldSizeZ());
		out.push_back({buf, hm->GetPath(), std::static_pointer_cast<void>(hm)});
		return true;
	});
}

// OceanWaves are file-backed (ocean.json sidecar) and load on demand, so
// usually nothing is loaded to list - the inspector's text path row is the
// primary editor. This lists what IS loaded (e.g. the active scene's ocean).
void CollectOceanWaves(std::vector<PickerEntry>& out) {
	if (!Scene::Active) return;
	auto em = Scene::Active->GetEntityManager();
	if (!em) return;
	em->ForEach<OceanWaves>([&](const std::shared_ptr<OceanWaves>& waves) {
		char buf[300];
		std::snprintf(buf, sizeof(buf), "%s    %d bands x %d frames",
					  waves->GetFilePath().c_str(), waves->GetBandCount(), waves->GetFrameCount());
		out.push_back({buf, waves->GetPath(), std::static_pointer_cast<void>(waves)});
		return true;
	});
}

void CollectProbeVolumes(std::vector<PickerEntry>& out) {
	if (!Scene::Active) return;
	auto em = Scene::Active->GetEntityManager();
	if (!em) return;
	em->ForEach<ProbeVolumeAsset>([&](const std::shared_ptr<ProbeVolumeAsset>& asset) {
		char buf[300];
		if (asset->IsValid()) {
			const auto &data = asset->GetData();
			std::snprintf(buf, sizeof(buf), "%s    %zu bricks x %zu probes", asset->GetPath().c_str(),
				data.Placement.Bricks.size(), data.Placement.UniqueProbes.size());
		} else {
			std::snprintf(buf, sizeof(buf), "%s    (invalid)", asset->GetPath().c_str());
		}
		out.push_back({buf, asset->GetPath(), std::static_pointer_cast<void>(asset)});
		return true;
	});
}

void CollectAnimationClipsIntoEntries(std::vector<PickerEntry>& out) {
	for (const auto& c : CollectAnimationClips()) {
		// Show duration in seconds alongside the name so clips with
		// cryptic FBX-exported names (e.g. "James|Walk") are easier
		// to tell apart.
		char buf[300];
		std::snprintf(buf, sizeof(buf), "%s    %.2fs",
					  c->GetPath().c_str(),
					  c->GetDuration() / c->GetTicksPerSecond());
		out.push_back({buf, c->GetPath(), std::static_pointer_cast<void>(c)});
	}
}

// Postprocess effects live in the process-global registry (not the
// active scene's EntityManager -- see PostProcessRegistry::LoadFromDirectory),
// so the picker can't reuse the em->ForEach path. Iterate the registry
// directly and surface them through the same std::shared_ptr<void> shape
// the picker expects.
void CollectPostProcessEffects(std::vector<PickerEntry>& out) {
	for (auto &effect : PostProcessRegistry::GetAll()) {
		if (!effect) continue;
		out.push_back({effect->GetName(), "",
					   std::static_pointer_cast<void>(effect)});
	}
}

void CollectParticleSystems(std::vector<PickerEntry>& out) {
	if (!Scene::Active) return;
	auto em = Scene::Active->GetEntityManager();
	if (!em) return;
	em->ForEach<ParticleSystem>([&](const std::shared_ptr<ParticleSystem>& p) {
		char buf[300];
		std::snprintf(buf, sizeof(buf), "%s    %u/%u live",
					  p->GetPath().c_str(), p->GetAliveCount(), p->GetMaxParticles());
		out.push_back({buf, p->GetPath(), std::static_pointer_cast<void>(p)});
		return true;
	});
}

void CollectByType(std::type_index type,
				   std::vector<PickerEntry>& out) {
	if (type == typeid(Mesh))
		CollectMeshes(out);
	else if (type == typeid(Material))
		CollectMaterials(out);
	else if (type == typeid(Texture))
		CollectTextures(out);
	else if (type == typeid(Heightmap))
		CollectHeightmaps(out);
	else if (type == typeid(AnimationClip))
		CollectAnimationClipsIntoEntries(out);
	else if (type == typeid(ParticleSystem))
		CollectParticleSystems(out);
	else if (type == typeid(OceanWaves))
		CollectOceanWaves(out);
	else if (type == typeid(ProbeVolumeAsset))
		CollectProbeVolumes(out);
	else if (type == typeid(PostProcessEffect))
		CollectPostProcessEffects(out);
	// Unknown type: leave out empty -- the OK button stays
	// disabled and the user can only Cancel.
}
} // namespace

void RenderLinkedTextureRow(const char* label, const char* pickerId,
							const std::string& currentPath,
							const std::shared_ptr<Texture>& current,
							std::function<void(std::shared_ptr<Texture>)> onPick) {
	ImGui::PushID(pickerId);
	ImVec2 thumb_min = ImGui::GetCursorScreenPos();
	// the picker nulls the component's texture; CreateFromImage's GL
	// upload is queued to the render thread, so the new texture's ID is
	// 0 until that runs -- show the fallback box instead of a black quad
	if (current && current->GetID() != 0) {
		ImGui::Image((ImTextureID)(intptr_t)current->GetID(),
					 ImVec2(48, 48), ImVec2(0, 1), ImVec2(1, 0));
	} else {
		ImGui::GetWindowDrawList()->AddRectFilled(thumb_min,
			ImVec2(thumb_min.x + 48, thumb_min.y + 48),
			ImGui::GetColorU32(ImVec4(0, 0, 0, 1)));
		ImGui::Dummy(ImVec2(48, 48));
	}
	ImGui::SetCursorScreenPos(thumb_min);
	std::string popup = std::string("LinkedTexPicker_") + pickerId;
	ImGui::InvisibleButton((std::string("##hit_") + pickerId).c_str(), ImVec2(48, 48));
	if (ImGui::IsItemClicked(0))
		ImGui::OpenPopup(popup.c_str());
	ImGui::SameLine();
	ImGui::BeginGroup();
	ImGui::Text("%s", label);
	if (currentPath.empty())
		ImGui::TextDisabled("(none)");
	else
		ImGui::TextDisabled("%s", currentPath.c_str());
	ImGui::EndGroup();
	RenderAssetPickerModal(popup.c_str(), label, typeid(Texture),
		[onPick](std::shared_ptr<void> p) {
			onPick(std::static_pointer_cast<Texture>(p));
		});
	ImGui::PopID();
}

std::vector<std::shared_ptr<AnimationClip>> CollectAnimationClips() {
	std::vector<std::shared_ptr<AnimationClip>> out;
	if (!Scene::Active) return out;
	auto em = Scene::Active->GetEntityManager();
	if (!em) return out;
	em->ForEach<AnimationClip>([&](const std::shared_ptr<AnimationClip>& c) {
		if (c) out.push_back(c);
		return true;
	});
	return out;
}

void RenderAssetPickerModal(const char* popup_id, const char* title,
							std::type_index type,
							std::function<void(std::shared_ptr<void>)> onPick) {
	int& selectedIndex = SelectedIndexFor(popup_id);

	ImGui::SetNextWindowSize(ImVec2(600, 340), ImGuiCond_FirstUseEver);
	if (ImGui::BeginPopupModal(popup_id, nullptr)) {
		// Clamp the popup size: users can drag the corner smaller than the
		// tree + entries panes can render meaningfully, so refuse to go below
		// (min_w, min_h). Calling SetWindowSize from inside Begin is the
		// ImGui-blessed way to enforce a minimum while staying resizable.
		const ImVec2 min_size(380.0f, 240.0f);
		const ImVec2 cur = ImGui::GetWindowSize();
		if (cur.x < min_size.x || cur.y < min_size.y)
			ImGui::SetWindowSize(ImVec2(std::max(cur.x, min_size.x),
										std::max(cur.y, min_size.y)),
								 ImGuiCond_Always);

		ImGui::TextUnformatted(title);
		ImGui::Separator();

		// "Set to None" button -- calls onPick(nullptr) so the caller
		// can clear the slot. Visible for all types.
		if (ImGui::Button("Set to None")) {
			if (onPick)
				try {
					onPick(nullptr);
				} catch (...) {}
			ImGui::CloseCurrentPopup();
		}
		ImGui::Separator();

		std::vector<PickerEntry> entries;
		CollectByType(type, entries);

		// Two-pane layout: folder tree left, folder-scoped entries right.
		// Both panes stretch with the dialog; OK/Cancel below stay at a
		// fixed frame height so the dialog auto-fits without an extra
		// scrollbar wrapping the center.
		const float footer_reserve = ImGui::GetFrameHeightWithSpacing()
								   + ImGui::GetStyle().ItemSpacing.y * 2.0f
								   + ImGui::GetTextLineHeightWithSpacing();
		const float pane_h = std::max(140.0f, ImGui::GetContentRegionAvail().y - footer_reserve);

		std::string& folder = SelectedFolderFor(popup_id);
		ImGui::BeginChild(("##picktree_" + std::string(popup_id)).c_str(),
						  ImVec2(180, pane_h), true);
		RenderAssetFolderTree(folder, g_PickerTreeExpanded);
		ImGui::EndChild();
		ImGui::SameLine();

		if (!folder.empty())
			entries.erase(std::remove_if(entries.begin(), entries.end(),
										 [&](const PickerEntry& e) {
											 return !e.path.empty() &&
												 !AssetPathInFolder(e.path, folder);
										 }),
						  entries.end());

		// Width 0 = fill the rest of the row.
		ImGui::BeginChild(("##picker_" + std::string(popup_id)).c_str(),
						  ImVec2(0, pane_h), true);
		for (int i = 0; i < (int)entries.size(); ++i) {
			ImGui::PushID(i);

			// Capture row top-left for hit rect + highlight.
			ImVec2 row_min = ImGui::GetCursorScreenPos();
			float row_w = ImGui::GetContentRegionAvail().x;
			float row_h = ImGui::GetTextLineHeightWithSpacing();
			if (type == typeid(Texture))
				row_h = std::max(row_h, 48.0f);

			bool selected = (selectedIndex == i);

			// Selection fill (behind content).
			if (selected) {
				ImGui::GetWindowDrawList()->AddRectFilled(
					row_min, ImVec2(row_min.x + row_w, row_min.y + row_h),
					ImGui::GetColorU32(ImGuiCol_Header));
			}

			// Render content: thumbnail (Texture only) + label.
			if (type == typeid(Texture)) {
				auto tex = std::static_pointer_cast<Texture>(entries[i].ptr);
				if (tex) {
					ImGui::Image((ImTextureID)(intptr_t)tex->GetID(),
								 ImVec2(48, 48), ImVec2(0, 1), ImVec2(1, 0));
					ImGui::SameLine();
				}
			}
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(entries[i].label.c_str());

			// Full-row InvisibleButton for click handling.
			ImGui::SetCursorScreenPos(row_min);
			ImGui::InvisibleButton("##row_hit", ImVec2(row_w, row_h));
			if (ImGui::IsItemClicked(0))
				selectedIndex = i;
			if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
				if (onPick)
					try {
						onPick(entries[i].ptr);
					} catch (...) {}
				ImGui::CloseCurrentPopup();
			}

			// Selection border (on top).
			if (selected) {
				ImGui::GetWindowDrawList()->AddRect(
					row_min, ImVec2(row_min.x + row_w, row_min.y + row_h),
					ImGui::GetColorU32(ImGuiCol_HeaderActive),
					0.0f, 0, 2.0f);
			}

			// Advance cursor past the row.
			ImGui::SetCursorScreenPos(ImVec2(row_min.x, row_min.y + row_h));
			ImGui::PopID();
		}
		ImGui::EndChild();

		ImGui::Separator();
		const bool can_confirm =
			(selectedIndex >= 0 && selectedIndex < (int)entries.size());

		if (!can_confirm) ImGui::BeginDisabled();
		if (ImGui::Button("OK", ImVec2(120, 0))) {
			if (can_confirm && onPick) {
				try {
					onPick(entries[selectedIndex].ptr);
				} catch (...) {}
			}
			ImGui::CloseCurrentPopup();
		}
		if (!can_confirm) ImGui::EndDisabled();

		ImGui::SameLine();
		if (ImGui::Button("Cancel", ImVec2(120, 0))) {
			ImGui::CloseCurrentPopup();
		}

		ImGui::EndPopup();
	}
}
} // namespace Editor
} // namespace fury
