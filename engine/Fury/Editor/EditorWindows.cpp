#if WITH_EDITOR

#include <cstring>
#include <map>

#include "Fury/BufferManager.h"
#include "Fury/AnimationClip.h"
#include "Fury/Editor/EditorParticleWindow.h"
#include "Fury/ParticleRenderer.h"
#include "Fury/ParticleSystem.h"
#include "Fury/Camera.h"
#include "Fury/AdaptiveProbeVolume.h"
#include "Fury/ClusterRenderer.h"
#include "Fury/ConfigLayers.h"
#include "Fury/Console.h"
#include "Fury/ConsoleFeatures.h"
#include "Fury/ConsoleManager.h"
#include "Fury/ConsoleInput.h"
#include "Fury/DeferredPipeline.h"
#include "Fury/Editor/Editor.h"
#include "Fury/Editor/EditorRenderJobs.h"
#include "Fury/Editor/EditorAssetPicker.h"
#include "Fury/Editor/EditorAssetWindows.h"
#include "Fury/Editor/EditorAnimationWindow.h"
#include "Fury/Editor/EditorConfirmDialog.h"
#include "Fury/Editor/EditorFolderTree.h"
#include "Fury/Editor/EditorIcons.h"
#include "Fury/Editor/EditorLog.h"
#include "Fury/Editor/EditorThemes.h"
#include "Fury/Editor/EditorUiRow.h"
#include "Fury/EntityManager.h"
#include "Fury/Heightmap.h"
#include "Fury/Light.h"
#include "Fury/EntityUtil.h"
#include "Fury/Engine.h"
#include "Fury/FileUtil.h"
#include "Fury/GpuCapture.h"
#include "Fury/Gui.h"
#include "Fury/Log.h"
#include "Fury/Material.h"
#include "Fury/MathUtil.h"
#include "Fury/Matrix4.h"
#include "Fury/Mesh.h"
#include "Fury/MeshRender.h"
#include "Fury/MeshUtil.h"
#include "Fury/OceanComponent.h"
#include "Fury/OceanWaves.h"
#include "Fury/OcTree.h"
#include "Fury/Pass.h"
#include "Fury/Pipeline.h"
#include "Fury/PostProcessEffect.h"
#include "Fury/PostProcessRegistry.h"
#include "Fury/ProbeVolumeAsset.h"
#include "Fury/RenderSettings.h"
#include "Fury/SceneManager.h"
#include "Fury/RenderTarget.h"
#include "Fury/RenderUtil.h"
#include "Fury/RenderThread.h"
#include "Fury/RHI/RHIBackend.h"
#include "Fury/RHI/RHIDevice.h"
#include "Fury/Scene.h"
#include "Fury/SceneNode.h"
#include "Fury/SkyAtmosphere.h"
#include "Fury/InstancedMeshRender.h"
#include "Fury/Shader.h"
#include "Fury/Texture.h"
#include "Fury/Uniform.h"
#include "Fury/Vector4.h"

// imgui.h manages its own pragma push/pop (lines 135/4506) -- don't wrap,
// an outer pop would consume the inner push and trigger C4193.
#include "ImGui/imgui.h"
#include "ImGui/imgui_internal.h"
#include "ImGuizmo.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace fury {
namespace Editor {
extern SceneIO g_SceneIO;
extern SceneTreeProvider g_TreeProvider;
extern CommandHandler g_CommandHandler;
extern std::vector<CameraControl> g_CameraControls;
extern std::unordered_map<std::string, bool> g_ImportFlags;
extern SceneNode* g_SelectedSceneNode;
extern bool g_ShowViewport;
extern ImVec2 g_ViewportContentMin;
extern ImVec2 g_ViewportContentSize;
extern bool g_ViewportHovered;
extern bool g_ViewportVisible;

// Defined in EditorGizmo.cpp.
void RenderGizmo(const ImVec2& central_rect_min, const ImVec2& central_rect_size);
void RenderLodBucketOverlay(const ImVec2& origin, const ImVec2& size);

// Gizmo state lives in EditorGizmo.cpp; the viewport toolbar
// edits it directly (moved out of the Node Properties window).
extern ImGuizmo::OPERATION g_GizmoOp;
extern ImGuizmo::MODE g_GizmoSpace;
extern bool g_SnapEnabled;
extern float g_SnapTranslate;
extern float g_SnapRotate;
extern float g_SnapScale;

bool g_FocusConsoleInput = false;
int g_SelectedShadowLightIndex = 0;

// Content Browser view/sort state. Persisted via the FuryEditor Settings
// handler in Editor.cpp. Defined at namespace scope (not the anonymous
// namespace below) so the Editor.cpp externs resolve.
int g_DisplayMode = 1; // 0 = List, 1 = Thumbnail
int g_CBSortKey = 0;   // 0 = Name, 1 = Type
int g_CBSortDir = 0;   // 0 = Asc, 1 = Desc

// Chain index whose per-effect settings dialog ("EffectSettings"
// modal) is open; -1 = closed. Set by the chain editor's Edit
// buttons in the Settings window.
static int g_EditChainIndex = -1;

// ----------------------------------------------------------------
// Settings window
// ----------------------------------------------------------------
static constexpr float kSettingsSidebarMin = 60.0f;
static float s_SettingsSidebarWidth = 150.0f;

namespace {
	enum class SettingsPage { Render, Engine, Misc, EditorRender };

	// Startup-read-only names whose scene config value differs from the
	// live value; a restart applies them.
	std::vector<std::pair<std::string, std::string>> PendingRestartEntries()
	{
		std::vector<std::pair<std::string, std::string>> pending;
		auto scene = Scene::Active;
		if (!scene) return pending;
		for (const auto& pair : scene->GetConfig())
		{
			auto entry = ConsoleManager::Instance().Find(pair.first);
			if (!entry || !HasConsoleFlag(entry->Descriptor().flags, ConsoleFlags::StartupReadOnly)) continue;
			std::string canonical;
			std::string live;
			std::string error;
			if (!entry->ValidateValue(pair.second, canonical, error)) continue;
			if (entry->GetValue(live, error) && live == canonical) continue;
			pending.emplace_back(pair.first, canonical);
		}
		return pending;
	}

	bool IsPendingRestart(const std::string& name)
	{
		const std::string canonical = ConsoleManager::CanonicalName(name);
		for (const auto& pair : PendingRestartEntries())
			if (pair.first == canonical) return true;
		return false;
	}

	const char* const kRestartHint = "The scene's value differs from the running editor; restart to apply it.";

	std::string SceneConfigValue(const Scene& scene, const std::string& name)
	{
		std::string value;
		if (scene.GetConfig(name, value)) {
			auto entry = ConsoleManager::Instance().Find(name);
			std::string canonical;
			std::string error;
			if (entry && entry->ValidateValue(value, canonical, error)) return canonical;
		}
		return ConfigLayers::Instance().LayerDefault(name);
	}

	bool WriteSceneConfig(Scene& scene, const std::string& name, const std::string& value)
	{
		std::string error;
		const bool ok = scene.SetConfig(name, value, error);
		if (ok) {
			Editor::MarkSceneDirty();
		} else {
			FURYW << "Settings: " << error;
		}
		return ok;
	}

	struct PendingRestartScope
	{
		explicit PendingRestartScope(bool pending) : m_Pending(pending)
		{
			if (m_Pending) ImGui::BeginDisabled();
		}

		~PendingRestartScope()
		{
			if (m_Pending) ImGui::EndDisabled();
		}

		bool m_Pending;
	};

	bool ConfigCheckboxRow(Scene& scene, const char* name, const char* label, const char* hint = nullptr)
	{
		const bool pending = IsPendingRestart(name);
		bool value = SceneConfigValue(scene, name) == "1";
		PendingRestartScope scope(pending);
		if (!EditorUi::CheckboxRow(label, &value, pending ? kRestartHint : hint)) return false;
		return WriteSceneConfig(scene, name, value ? "1" : "0");
	}

	bool ConfigFloatRow(Scene& scene, const char* name, const char* label,
		float speed, float vmin, float vmax, const char* format = "%.3f", const char* hint = nullptr)
	{
		const bool pending = IsPendingRestart(name);
		float value = 0.0f;
		ConsoleTypeTraits<float>::FromString(SceneConfigValue(scene, name), value);
		PendingRestartScope scope(pending);
		if (!EditorUi::DragFloatRow(label, &value, speed, vmin, vmax, format, pending ? kRestartHint : hint)) return false;
		return WriteSceneConfig(scene, name, ConsoleTypeTraits<float>::ToString(value));
	}

	bool ConfigSliderRow(Scene& scene, const char* name, const char* label,
		float vmin, float vmax, const char* format)
	{
		const bool pending = IsPendingRestart(name);
		float value = 0.0f;
		ConsoleTypeTraits<float>::FromString(SceneConfigValue(scene, name), value);
		PendingRestartScope scope(pending);
		if (!EditorUi::SliderFloatRow(label, &value, vmin, vmax, format)) return false;
		return WriteSceneConfig(scene, name, ConsoleTypeTraits<float>::ToString(value));
	}

	bool ConfigIntRow(Scene& scene, const char* name, const char* label, int vmin, int vmax)
	{
		const bool pending = IsPendingRestart(name);
		int value = 0;
		ConsoleTypeTraits<int>::FromString(SceneConfigValue(scene, name), value);
		PendingRestartScope scope(pending);
		if (!EditorUi::DragIntRow(label, &value, 1.0f, vmin, vmax, "%d")) return false;
		return WriteSceneConfig(scene, name, std::to_string(value));
	}

	bool ConfigTextRow(Scene& scene, const char* name, const char* label, const char* hint = nullptr)
	{
		const bool pending = IsPendingRestart(name);
		char value[256] = {};
		std::strncpy(value, SceneConfigValue(scene, name).c_str(), sizeof(value) - 1);
		PendingRestartScope scope(pending);
		if (!EditorUi::InputTextRow(label, value, sizeof(value), pending ? kRestartHint : hint)) return false;
		return WriteSceneConfig(scene, name, value);
	}
}

// Modal for startup-read-only scene values the running editor cannot
// apply. Runs from the editor tick so it shows with the Settings window
// closed.
void RenderRestartModal() {
	static std::weak_ptr<Scene> s_LastScene;
	static std::string s_LastScenePath;
	static uint64_t s_LastConfigRevision = 0;
	static std::string s_LastPending;

	const auto pending = PendingRestartEntries();
	const auto scene = Scene::Active;
	const std::string scenePath = scene ? scene->GetFilePath() : std::string();
	const uint64_t revision = scene ? scene->GetConfigRevision() : 0;
	const bool sceneChanged = scene != s_LastScene.lock() || scenePath != s_LastScenePath || revision != s_LastConfigRevision;
	std::string pendingKey;
	for (const auto& pair : pending) pendingKey += pair.first + "=" + pair.second + "\n";
	const bool pendingChanged = pendingKey != s_LastPending;
	s_LastScene = scene;
	s_LastScenePath = scenePath;
	s_LastConfigRevision = revision;
	s_LastPending = pendingKey;

	if (!pending.empty() && (sceneChanged || pendingChanged) && !ImGui::IsPopupOpen("RestartRequired"))
		ImGui::OpenPopup("RestartRequired");
	if (!ImGui::BeginPopupModal("RestartRequired", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;

	ImGui::TextUnformatted("The scene's startup settings differ from the running editor:");
	ImGui::Spacing();
	for (const auto& pair : pending) {
		std::string live;
		std::string error;
		if (auto entry = ConsoleManager::Instance().Find(pair.first)) entry->GetValue(live, error);
		ImGui::BulletText("%s: scene '%s', running '%s'", pair.first.c_str(), pair.second.c_str(), live.c_str());
	}
	ImGui::Spacing();

	const bool canRestart = !scenePath.empty();
	ImGui::BeginDisabled(!canRestart);
	if (ImGui::Button("Restart") && RestartWithScene(scenePath)) ImGui::CloseCurrentPopup();
	ImGui::EndDisabled();
	if (!canRestart && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		ImGui::SetTooltip("The scene has no file path; save it first.");
	ImGui::SameLine();
	if (ImGui::Button("Ignore")) ImGui::CloseCurrentPopup();
	ImGui::EndPopup();
}

void RenderSettingsWindow(bool* open) {
	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
	ImGui::SetNextWindowSize(ImVec2(640, 460), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin(Icons::Title("Settings", EIcon::Settings), open)) {
		ImGui::End();
		return;
	}

	static SettingsPage page = SettingsPage::Render;
	bool resetScroll = false;
	const float sidebar_max = std::max(kSettingsSidebarMin, ImGui::GetContentRegionAvail().x * 0.5f);
	s_SettingsSidebarWidth = std::clamp(s_SettingsSidebarWidth, kSettingsSidebarMin, sidebar_max);

	ImGui::BeginChild("##settings_sidebar", ImVec2(s_SettingsSidebarWidth, 0.0f), ImGuiChildFlags_Borders);
	auto selectPage = [&](const char* name, SettingsPage candidate) {
		const std::string label = EditorUi::WidgetLabel(name, ImGui::GetContentRegionAvail().x);
		if (ImGui::Selectable(label.c_str(), page == candidate)) {
			page = candidate;
			resetScroll = true;
		}
	};
	if (ImGui::TreeNodeEx("Project", ImGuiTreeNodeFlags_DefaultOpen)) {
		selectPage("Render", SettingsPage::Render);
		selectPage("Engine", SettingsPage::Engine);
		ImGui::TreePop();
	}
	if (ImGui::TreeNodeEx("Editor", ImGuiTreeNodeFlags_DefaultOpen)) {
		selectPage("Render", SettingsPage::EditorRender);
		selectPage("Misc", SettingsPage::Misc);
		ImGui::TreePop();
	}
	ImGui::EndChild();

	EditorUi::VerticalSplitter("##settings_split", &s_SettingsSidebarWidth, kSettingsSidebarMin, sidebar_max);

	if (resetScroll) ImGui::SetNextWindowScroll(ImVec2(0, 0));
	ImGui::BeginChild("##settings_detail", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding);
	ImGui::Spacing();

	auto scene = Scene::Active;
	auto settings = scene ? scene->GetRenderSettings() : nullptr;
	constexpr ImGuiTreeNodeFlags sectionFlags = ImGuiTreeNodeFlags_DefaultOpen;
	if (page != SettingsPage::Misc && page != SettingsPage::EditorRender && !scene) {
		ImGui::TextDisabled("(no active scene)");
	} else switch (page) {
		case SettingsPage::Render: {
			if (ImGui::CollapsingHeader("Lighting", sectionFlags)) {
				ConfigCheckboxRow(*scene, "r.hdr", "HDR", "RGBA16F with ACES tonemapping");

				const bool clusteredRequested = SceneConfigValue(*scene, "r.clustered") == "1";
				const bool clusteredEffective = Pipeline::Active && Pipeline::Active->IsClusteredLightingEffective();
				std::string clusteredHint = std::string("requested: ") + (clusteredRequested ? "on" : "off")
					+ "; effective: " + (clusteredEffective ? "on" : "off");
				const char *clusteredDiagnostic = Pipeline::Active ? Pipeline::Active->GetClusteredLightingDiagnostic() : "";
				if (clusteredRequested && !clusteredEffective && clusteredDiagnostic[0] != '\0')
					clusteredHint += std::string("\nUnavailable: ") + clusteredDiagnostic;
				ConfigCheckboxRow(*scene, "r.clustered", "Clustered Lighting", clusteredHint.c_str());
				ConfigCheckboxRow(*scene, "r.gi", "Adaptive Probe GI");
				ConfigCheckboxRow(*scene, "r.gi.skyOcclusion", "Probe Sky Occlusion");
			}
			ImGui::Spacing();
			if (ImGui::CollapsingHeader("Geometry", sectionFlags)) {
				ConfigCheckboxRow(*scene, "r.clusterLod", "Cluster LOD");
				ConfigFloatRow(*scene, "r.clusterLod.error", "Cluster Screen Error", 0.05f, 0.0001f, 64.0f, "%.4f");
				ConfigCheckboxRow(*scene, "r.visibility", "Visibility Buffer");
				ConfigFloatRow(*scene, "r.visibility.threshold", "Visibility Software Pixels", 1.0f, 1.0f, 1024.0f, "%.0f");
			}
			ImGui::Spacing();
			if (ImGui::CollapsingHeader("Shadows", sectionFlags)) {
				ConfigCheckboxRow(*scene, "r.csm", "Cascaded Shadow Map (CSM)");

				static const char* kSizes[] = { "512", "1024", "2048", "4096" };
				static const int kValues[] = { 512, 1024, 2048, 4096 };
				const int mapSize = std::atoi(SceneConfigValue(*scene, "r.csm.mapSize").c_str());
				int current = 1;
				for (int i = 0; i < 4; i++)
					if (kValues[i] == mapSize) current = i;
				if (EditorUi::ComboRow("CSM Map Size", &current, kSizes, 4))
					WriteSceneConfig(*scene, "r.csm.mapSize", std::to_string(kValues[current]));

				ConfigFloatRow(*scene, "r.csm.far", "Shadow Far (0 = camera far)", 100.0f, 0.0f, 500000.0f);
				ConfigSliderRow(*scene, "r.csm.splitBlend", "CSM Split Blend", 0.0f, 1.0f, "%.2f (lin/log)");

				ConfigIntRow(*scene, "r.shadow.maxPoint", "Point Shadow Budget", 0, 16);
				ConfigIntRow(*scene, "r.shadow.maxSpot", "Spot Shadow Budget", 0, 16);
				ConfigTextRow(*scene, "r.shadow.dominantLight", "Dominant Light",
					"Node name of the directional light that casts shadows; empty selects by intensity");
				ConfigCheckboxRow(*scene, "r.shadow.mega", "Shadow Atlas");

				static const char* kAtlasSizes[] = { "1024", "2048", "4096" };
				static const int kAtlasValues[] = { 1024, 2048, 4096 };
				const int atlasSize = std::atoi(SceneConfigValue(*scene, "r.shadow.atlasSize").c_str());
				int atlasCurrent = 2;
				for (int i = 0; i < 3; i++)
					if (kAtlasValues[i] == atlasSize) atlasCurrent = i;
				if (EditorUi::ComboRow("Shadow Atlas Size", &atlasCurrent, kAtlasSizes, 3))
					WriteSceneConfig(*scene, "r.shadow.atlasSize", std::to_string(kAtlasValues[atlasCurrent]));

				ConfigIntRow(*scene, "r.shadow.updateInterval", "Tile Refresh Interval (frames)", 0, 64);
			}
			ImGui::Spacing();
			if (!ImGui::CollapsingHeader("Postprocess", sectionFlags)) break;

			auto &chain = settings->GetChainMutable();
			auto findEntry = [&](const std::string &name) -> int {
				for (size_t i = 0; i < chain.size(); ++i)
					if (chain[i].effectName == name) return static_cast<int>(i);
				return -1;
			};
			// An effect's name takes whatever its row's controls leave over.
			auto elideName = [](const char *name, float controlsW) {
				return EditorUi::Elide(name, std::max(0.0f, ImGui::GetContentRegionAvail().x - controlsW));
			};
			const float enabledW = ImGui::GetFrameHeight() + EditorUi::LabelGap() + ImGui::CalcTextSize("Enabled").x;
			const float editW = ImGui::CalcTextSize("Edit").x + ImGui::GetStyle().FramePadding.x * 2.0f;
			const float effectControlsW = enabledW + editW + ImGui::GetStyle().ItemSpacing.x * 2.0f;
			const float removeW = ImGui::CalcTextSize("Remove").x + ImGui::GetStyle().FramePadding.x * 2.0f;
			const float unresolvedControlsW = ImGui::CalcTextSize("(unresolved)").x + removeW
				+ ImGui::GetStyle().ItemSpacing.x * 2.0f;

			fury::PostProcessStage lastStage = fury::PostProcessStage::POST_TONEMAP;
			bool firstRow = true;
			for (auto &effect : fury::PostProcessRegistry::GetSortedAll()) {
				if (!effect) continue;
				const auto stage = effect->GetStage();
				const bool isTonemap = (stage == fury::PostProcessStage::TONEMAP);

				if (firstRow || stage != lastStage) {
					if (!firstRow) ImGui::Spacing();
					switch (stage) {
					case fury::PostProcessStage::PRE_TONEMAP:
						ImGui::TextDisabled("Pre-tonemap (linear HDR)"); break;
					case fury::PostProcessStage::TONEMAP:
						ImGui::TextDisabled("Tonemap"); break;
					default:
						ImGui::TextDisabled("Post-tonemap (LDR)"); break;
					}
					lastStage = stage;
					firstRow = false;
				}

				ImGui::PushID(effect->GetName().c_str());
				const int idx = findEntry(effect->GetName());
				bool enabled = isTonemap
					? settings->IsHDR()
					: (idx >= 0 && chain[idx].enabled);

				ImGui::AlignTextToFramePadding();
				const std::string name = elideName(effect->GetName().c_str(), effectControlsW);
				ImGui::TextUnformatted(name.c_str());
				if (ImGui::IsItemHovered()) {
					if (!effect->GetDescription().empty())
						ImGui::SetTooltip("%s", effect->GetDescription().c_str());
					else if (name != effect->GetName())
						ImGui::SetTooltip("%s", effect->GetName().c_str());
				}

				ImGui::SameLine();
				if (isTonemap) {
					ImGui::BeginDisabled();
					ImGui::Checkbox("Enabled", &enabled);
					ImGui::EndDisabled();
					if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
						ImGui::SetTooltip("Tonemapping is automatic: on when HDR is enabled.");
				} else if (ImGui::Checkbox("Enabled", &enabled)) {
					if (idx >= 0)
						settings->SetEffectEnabled(static_cast<unsigned int>(idx), enabled);
					else
						settings->AddEffect(effect->GetName(), enabled);
					Editor::MarkSceneDirty();
				}

				ImGui::SameLine();
				if (ImGui::Button("Edit")) {
					int editIdx = idx;
					if (editIdx < 0) {
						settings->AddEffect(effect->GetName(), isTonemap ? settings->IsHDR() : false);
						editIdx = static_cast<int>(chain.size()) - 1;
						Editor::MarkSceneDirty();
					}
					g_EditChainIndex = editIdx;
				}
				ImGui::PopID();
			}

			for (size_t i = 0; i < chain.size(); ++i) {
				if (fury::PostProcessRegistry::Get(chain[i].effectName)) continue;
				ImGui::PushID(static_cast<int>(i));
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
				ImGui::AlignTextToFramePadding();
				const std::string name = elideName(chain[i].effectName.c_str(), unresolvedControlsW);
				ImGui::TextUnformatted(name.c_str());
				if (name != chain[i].effectName && ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", chain[i].effectName.c_str());
				ImGui::PopStyleColor();
				ImGui::SameLine();
				ImGui::TextDisabled("(unresolved)");
				ImGui::SameLine();
				if (ImGui::SmallButton("Remove")) {
					settings->RemoveEffect(chain[i].effectName);
					Editor::MarkSceneDirty();
					ImGui::PopID();
					break;
				}
				ImGui::PopID();
			}

			if (g_EditChainIndex >= 0 && !ImGui::IsPopupOpen("EffectSettings"))
				ImGui::OpenPopup("EffectSettings");

			if (g_EditChainIndex >= 0 &&
				ImGui::BeginPopupModal("EffectSettings", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
				auto &chainRef = settings->GetChainMutable();
				if (g_EditChainIndex >= static_cast<int>(chainRef.size())) {
					g_EditChainIndex = -1;
					ImGui::CloseCurrentPopup();
				} else {
					auto &editEntry = chainRef[g_EditChainIndex];
					auto editEffect = fury::PostProcessRegistry::Get(editEntry.effectName);
					if (!editEffect) {
						g_EditChainIndex = -1;
						ImGui::CloseCurrentPopup();
					} else {
						ImGui::Text("%s uniforms", editEffect->GetName().c_str());
						if (editEffect->GetStage() == fury::PostProcessStage::TONEMAP)
							ImGui::TextDisabled("(runs automatically while HDR is on)");
						ImGui::Separator();

						std::vector<std::string> names;
						for (const auto &kv : editEffect->GetUniforms())
							names.push_back(kv.first);
						std::sort(names.begin(), names.end());

						for (const auto &uname : names) {
							auto declared = editEffect->GetUniforms().at(uname);
							auto it = editEntry.uniformOverrides.find(uname);
							auto current = (it != editEntry.uniformOverrides.end() && it->second)
								? it->second : declared;

							float v[4] = {0, 0, 0, 0};
							int arity = 0;
							if (auto p1 = std::dynamic_pointer_cast<Uniform1f>(current)) { v[0] = p1->GetDataAt(0); arity = 1; }
							else if (auto p2 = std::dynamic_pointer_cast<Uniform2f>(current)) { v[0] = p2->GetDataAt(0); v[1] = p2->GetDataAt(1); arity = 2; }
							else if (auto p3 = std::dynamic_pointer_cast<Uniform3f>(current)) { v[0] = p3->GetDataAt(0); v[1] = p3->GetDataAt(1); v[2] = p3->GetDataAt(2); arity = 3; }
							else if (auto p4 = std::dynamic_pointer_cast<Uniform4f>(current)) { v[0] = p4->GetDataAt(0); v[1] = p4->GetDataAt(1); v[2] = p4->GetDataAt(2); v[3] = p4->GetDataAt(3); arity = 4; }
							if (arity == 0) continue;

							auto meta = editEffect->GetUniformMeta(uname);

							ImGui::PushID(uname.c_str());
							bool changed = false;
							bool isColor = uname.find("color") != std::string::npos;
							if (arity == 1) changed = ImGui::DragFloat(uname.c_str(), v, 0.01f);
							else if (arity == 2) changed = ImGui::DragFloat2(uname.c_str(), v, 0.01f);
							else if (arity == 3 && isColor) changed = ImGui::ColorEdit3(uname.c_str(), v);
							else if (arity == 3) changed = ImGui::DragFloat3(uname.c_str(), v, 0.01f);
							else changed = ImGui::DragFloat4(uname.c_str(), v, 0.01f);
							if (meta && (!meta->tip.empty() || meta->hasRange) && ImGui::IsItemHovered()) {
								std::string tip = meta->tip;
								if (meta->hasRange) {
									char range[64];
									std::snprintf(range, sizeof(range), "%sRange: %g - %g",
												  tip.empty() ? "" : "\n", meta->min, meta->max);
									tip += range;
								}
								ImGui::SetTooltip("%s", tip.c_str());
							}
							if (changed && meta && meta->hasRange) {
								for (int c = 0; c < arity; ++c)
									v[c] = std::min(std::max(v[c], meta->min), meta->max);
							}
							if (changed) {
								switch (arity) {
								case 1: editEntry.uniformOverrides[uname] = Uniform1f::Create({v[0]}); break;
								case 2: editEntry.uniformOverrides[uname] = Uniform2f::Create({v[0], v[1]}); break;
								case 3: editEntry.uniformOverrides[uname] = Uniform3f::Create({v[0], v[1], v[2]}); break;
								default: editEntry.uniformOverrides[uname] = Uniform4f::Create({v[0], v[1], v[2], v[3]}); break;
								}
								Editor::MarkSceneDirty();
							}
							ImGui::PopID();
						}

						ImGui::Separator();
						if (ImGui::Button("Reset to defaults")) {
							editEntry.uniformOverrides.clear();
							Editor::MarkSceneDirty();
						}
						ImGui::SameLine();
						if (ImGui::Button("Close")) {
							g_EditChainIndex = -1;
							ImGui::CloseCurrentPopup();
						}
					}
				}
				ImGui::EndPopup();
			}
			break;
		}
		case SettingsPage::Engine: {
			if (ImGui::CollapsingHeader("Streaming", sectionFlags)) {
				ConfigCheckboxRow(*scene, "r.streaming", "Enable Streaming");
				ConfigCheckboxRow(*scene, "r.streaming.separatePools", "Separate Texture and Mesh Pools");
				ConfigIntRow(*scene, "r.streaming.poolMiB", "Shared Pool (MiB)", 1, 65536);
				ConfigIntRow(*scene, "r.streaming.texturePoolMiB", "Texture Pool (MiB)", 1, 65536);
				ConfigIntRow(*scene, "r.streaming.meshPoolMiB", "Mesh Pool (MiB)", 1, 65536);
			}
			ImGui::Spacing();
			if (ImGui::CollapsingHeader("Runtime", sectionFlags)) {
				const bool pending = IsPendingRestart("r.rhi");
				std::vector<std::string> names = RHI::GetSupportedBackendNames();
				const std::string value = SceneConfigValue(*scene, "r.rhi");
				int current = 0;
				bool found = false;
				for (size_t i = 0; i < names.size(); ++i)
					if (names[i] == value) { current = static_cast<int>(i); found = true; }
				if (!found && !value.empty()) {
					names.insert(names.begin(), value);
					current = 0;
				}
				const bool runtimeOnly = value == "webgpu" && !found;
				const EditorUi::Row rhiRow = EditorUi::RowFor("RHI Backend");
				ImGui::BeginDisabled(pending || runtimeOnly);
				if (ImGui::BeginCombo(rhiRow.label(), names.empty() ? "" : names[current].c_str())) {
					for (size_t i = 0; i < names.size(); ++i) {
						const bool selected = (static_cast<int>(i) == current);
						if (ImGui::Selectable(names[i].c_str(), selected))
							WriteSceneConfig(*scene, "r.rhi", names[i]);
						if (selected) ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}
				ImGui::EndDisabled();
				const std::string hint = std::string("Render backend; applies at next launch (active: ")
					+ (GRHIDevice != nullptr ? RHI::BackendToString(GRHIDevice->GetBackend()) : "none") + ").";
				if (runtimeOnly)
					EditorUi::HintTooltip("WebGPU is runtime-only and cannot be selected for the editor.");
				else
					EditorUi::HintTooltip(pending ? kRestartHint : hint.c_str());

				ConfigCheckboxRow(*scene, "r.renderThread", "Render Thread",
					"Rendering on a dedicated thread; applies at next launch.");
				ConfigCheckboxRow(*scene, "r.tracy", "Tracy Profiler",
					"Armed on-demand; connect tracy-profiler to capture.");
			}
			break;
		}
		case SettingsPage::EditorRender: {
			if (ImGui::CollapsingHeader("Debugging", sectionFlags)) {
				bool capture = GetGpuCaptureEnabled();
				if (EditorUi::CheckboxRow("GPU Capture (gfxrecon)", &capture,
						"Shows the GPU button next to Play; captures open in gfxrecon-gui.")) {
					SetGpuCaptureEnabled(capture);
					if (capture && !GpuCapture::Client()) RequestCaptureRelaunch();
				}
			}
			break;
		}
		case SettingsPage::Misc: {
			if (ImGui::CollapsingHeader("Appearance", sectionFlags)) {
				int current = GetCurrentThemeIndex();
				const EditorUi::Row themeRow = EditorUi::RowFor("Theme");
				if (ImGui::BeginCombo(themeRow.label(), kThemes[current].display_name)) {
					for (std::size_t i = 0; i < kThemesCount; ++i) {
						bool is_selected = (current == (int)i);
						if (ImGui::Selectable(kThemes[i].display_name, is_selected)) {
							ApplyTheme(static_cast<ETheme>(i));
							ImGui::MarkIniSettingsDirty();
						}
						if (is_selected) ImGui::SetItemDefaultFocus();
					}
					ImGui::EndCombo();
				}
			}
			ImGui::Spacing();
			if (ImGui::CollapsingHeader("Import", sectionFlags)) {
				bool af = GetImportFlag("auto_focus", true);
				if (EditorUi::CheckboxRow("Auto-Focus on Open", &af)) {
					SetImportFlag("auto_focus", af);
				}

				bool v = GetImportFlag("auto_default_sun", true);
				if (EditorUi::CheckboxRow("Auto-Add Default Sun", &v)) {
					SetImportFlag("auto_default_sun", v);
				}
				bool a = GetImportFlag("auto_scale_detect", true);
				if (EditorUi::CheckboxRow("Auto-Scale Detection", &a)) {
					SetImportFlag("auto_scale_detect", a);
				}
				// Normal generation for NORMAL-less primitives (GltfImporter).
				int ng = GetImportFlag("normals_smooth", true) ? 0 : 1;
				if (EditorUi::ComboRow("Normal Gen", &ng, "Smooth (default)\0Flat\0")) {
					SetImportFlag("normals_smooth", ng == 0);
				}
				// Weld/dedup coincident vertices on import (MeshUtil::OptimizeMesh).
				bool om = GetImportFlag("optimize_mesh", true);
				if (EditorUi::CheckboxRow("Optimize Mesh (Weld)", &om)) {
					SetImportFlag("optimize_mesh", om);
				}
			}
			ImGui::Spacing();
			if (ImGui::CollapsingHeader("Camera and Snap", sectionFlags)) {
				if (EditorUi::CheckboxRow("Snap Enabled", &g_SnapEnabled)) {
					ImGui::MarkIniSettingsDirty();
				}

				bool snapChanged = EditorUi::DragFloatRow("Translate Step", &g_SnapTranslate, 0.1f, 0.001f, 1000.0f, "%.3f");
				snapChanged |= EditorUi::DragFloatRow("Rotate Step", &g_SnapRotate, 0.5f, 0.1f, 180.0f, "%.1f deg");
				snapChanged |= EditorUi::DragFloatRow("Scale Step", &g_SnapScale, 0.01f, 0.001f, 1000.0f, "%.3f");
				if (snapChanged) ImGui::MarkIniSettingsDirty();

				ImGui::Spacing();
				if (g_CameraControls.empty()) {
					ImGui::TextDisabled("(no camera settings registered)");
				} else {
					for (auto& c : g_CameraControls) {
						if (c.kind == "checkbox") {
							bool value = c.get_b ? c.get_b() : false;
							if (EditorUi::CheckboxRow(c.label.c_str(), &value)) {
								if (c.set_b) try {
										c.set_b(value);
									} catch (...) {}
							}
						} else {
							float value = c.get_f ? c.get_f() : 0.0f;
							if (EditorUi::SliderFloatRow(c.label.c_str(), &value, c.vmin, c.vmax)) {
								if (c.set_f) try {
										c.set_f(value);
									} catch (...) {}
							}
						}
					}
				}
			}
			break;
		}
	}

	ImGui::EndChild();
	ImGui::End();
}

// ----------------------------------------------------------------
// Profiler window (Perf / GBuffer tabs)
// ----------------------------------------------------------------
namespace {
// GBuffer shadow light-selector index, preserved across Profiler visibility and tab switches.

// Recursive helper: collect every SceneNode whose Light casts shadows.
void CollectShadowCasters(const std::shared_ptr<SceneNode> &node,
	std::vector<std::shared_ptr<SceneNode>> &out)
{
	if (!node) return;
	if (auto light = node->GetComponent<Light>()) {
		if (light->GetCastShadows())
			out.push_back(node);
	}
	for (unsigned int i = 0; i < node->GetChildCount(); ++i)
		CollectShadowCasters(node->GetChildAt(i), out);
}

// Recursive helper: collect every SceneNode with an OceanComponent
// (viewport debug droplist drives all of them at once).
void CollectOceanNodes(const std::shared_ptr<SceneNode> &node,
	std::vector<std::shared_ptr<SceneNode>> &out)
{
	if (!node) return;
	if (node->GetComponent<OceanComponent>())
		out.push_back(node);
	for (unsigned int i = 0; i < node->GetChildCount(); ++i)
		CollectOceanNodes(node->GetChildAt(i), out);
}

// Stable sort: directional first, then point, then spot.
static int LightTypeRank(LightType type) {
	switch (type) {
	case LightType::DIRECTIONAL: return 0;
	case LightType::POINT: return 1;
	case LightType::SPOT: return 2;
	}
	return 3;
}

const char* ShadowLightTypeName(LightType type) {
	switch (type) {
	case LightType::DIRECTIONAL: return "DIRECTIONAL";
	case LightType::POINT: return "POINT";
	case LightType::SPOT: return "SPOT";
	}
	return "UNKNOWN";
}
double g_CopiedTooltipUntil = 0.0;

static std::string EllipsizeName(const std::string& name, float width);

void CopyableRow(const char* name, const std::string& value) {
	ImGui::PushID(name);
	ImGui::TableNextRow();
	ImGui::TableSetColumnIndex(0);
	// A SpanAllColumns label is not clipped to its cell, so a long one would run under the value.
	const std::string label = EllipsizeName(name, ImGui::GetColumnWidth() - ImGui::GetStyle().CellPadding.x * 2.0f);
	if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
		std::string copied = std::string(name) + ": " + value;
		ImGui::SetClipboardText(copied.c_str());
		g_CopiedTooltipUntil = ImGui::GetTime() + 1.0;
	}
	if (ImGui::IsItemHovered() && ImGui::GetTime() < g_CopiedTooltipUntil) ImGui::SetTooltip("Copied");
	ImGui::TableSetColumnIndex(1);
	ImGui::TextUnformatted(value.c_str());
	ImGui::PopID();
}

std::string UIntText(uint64_t value) { return std::to_string(static_cast<unsigned long long>(value)); }

void RenderProfilerPerfTab() {
	static float upper_bound = 100.0f;
	const float curFps = ImGui::GetIO().Framerate;
	while (curFps > upper_bound) upper_bound += 50;
	while (upper_bound - 50 > curFps) upper_bound -= 50;
	static float values[120] = {};
	static int values_offset = 0;
	values[values_offset] = curFps;
	values_offset = (values_offset + 1) % IM_ARRAYSIZE(values);
	char overlay[64];
	std::snprintf(overlay, sizeof(overlay), "FPS %d", (int)curFps);
	ImGui::PlotLines("##fps", values, IM_ARRAYSIZE(values), values_offset,
		overlay, 1.0f, upper_bound, ImVec2(-FLT_MIN, 60));
	if (ImGui::BeginTable("PerfMetrics", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV)) {
		ImGui::TableSetupColumn("Metric");
		ImGui::TableSetupColumn("Value");
		ImGui::TableHeadersRow();
		CopyableRow("CPU Mem", UIntText(BufferManager::Instance()->GetMemoryInMegaByte(false)) + " mb");
		CopyableRow("GPU Mem", UIntText(BufferManager::Instance()->GetMemoryInMegaByte(true)) + " mb");
		CopyableRow("DrawCall", UIntText(RenderUtil::Instance()->GetDrawCall()));
		CopyableRow("Triangles", UIntText(RenderUtil::Instance()->GetTriangleCount()));
		CopyableRow("Mesh", UIntText(RenderUtil::Instance()->GetMeshCount()));
		CopyableRow("SkinnedMesh", UIntText(RenderUtil::Instance()->GetSkinnedMeshCount()));
		CopyableRow("Light", UIntText(RenderUtil::Instance()->GetLightCount()));
		if (Pipeline::Active && Pipeline::Active->GetCurrentCamera()) {
			auto camNode = Pipeline::Active->GetCurrentCamera();
			auto wp = camNode->GetWorldPosition();
			Vector4 eRad = MathUtil::QuatToEulerRad(camNode->GetWorldRoattion());
			char position[96], rotation[96];
			std::snprintf(position, sizeof(position), "%.2f, %.2f, %.2f", wp.x, wp.y, wp.z);
			std::snprintf(rotation, sizeof(rotation), "%.1f, %.1f, %.1f",
				eRad.x * MathUtil::RadToDeg, eRad.y * MathUtil::RadToDeg, eRad.z * MathUtil::RadToDeg);
			CopyableRow("Camera Position", position);
			CopyableRow("Camera Rotation", rotation);
		}
		if (Scene::Active) {
			if (auto octree = std::dynamic_pointer_cast<OcTree>(Scene::Active->GetSceneManager())) {
				CopyableRow("OcTree Scene Nodes", UIntText(octree->GetTotalSceneNodeCount()));
				CopyableRow("OcTree Occupied Nodes", UIntText(octree->GetOccupiedNodeCount()));
				CopyableRow("OcTree Max Depth", UIntText(octree->GetMaxOccupiedDepth()));
			}
			std::map<unsigned int, size_t> lodCounts;
			std::function<void(const SceneNode::Ptr&)> walk = [&](const SceneNode::Ptr& node) {
				if (!node) return;
				if (auto render = node->GetComponent<MeshRender>()) ++lodCounts[render->GetActiveLod()];
				if (auto instances = node->GetComponent<InstancedMeshRender>())
					for (const auto& batch : instances->GetBatches()) lodCounts[batch.LodTier] += batch.WorldMatrices.size();
				for (unsigned int i = 0; i < node->GetChildCount(); ++i) walk(node->GetChildAt(i));
			};
			walk(Scene::Active->GetRootNode());
			for (const auto& [lod, count] : lodCounts)
				CopyableRow(("LOD " + std::to_string(lod)).c_str(), UIntText(count));
		}
		ImGui::EndTable();
	}
}


void RenderProfilerShadowSection();

void RenderProfilerGBufferTab() {
	if (!Pipeline::Active) {
		ImGui::TextDisabled("(no active pipeline)");
		return;
	}

	// Preview blitter: gbuffer alpha is near-zero under PBR (metallic/roughness
	// pack) and depth samples as (d,0,0,1), so each preview blits to an opaque
	// rgba8 surface on the frame executor before ImGui::Image sees it.
	const float content_w = ImGui::GetContentRegionAvail().x;
	float img_w = content_w > 0.0f ? content_w : 256.0f;
	if (img_w > 320.0f) img_w = 320.0f;

	auto show = [&](const char* label, const char* tex_name, bool is_depth, bool decode_normal = false) {
		ImGui::Text("%s", label);
		auto t = Pipeline::Active->GetTextureByName(tex_name);
		if (!t) {
			ImGui::TextDisabled("(not in active pipeline)");
			return;
		}
		const float tex_w = (float)t->GetWidth();
		const float tex_h = (float)t->GetHeight();
		const float aspect = (tex_w > 0.0f && tex_h > 0.0f)
								 ? tex_h / tex_w
								 : 0.5625f;

		const int pw = 320;
		const int ph = (int)(pw * aspect);
		const std::string key = std::string("GBufferPreview:") + tex_name;
		ImGui::PushID(key.c_str());
		Editor::QueueOverlayJob([key, t, is_depth, decode_normal, pw, ph]() {
			auto &surface = AcquireSurface(key, pw, ph);
			if (surface.targetSet == nullptr)
				return;
			static RHIShaderModuleRef blitModule;
			if (!blitModule && GRHIDevice != nullptr)
			{
				auto shader = Shader::Create("GBufferPreviewBlitShader", ShaderType::OTHER);
				if (!shader->LoadAndCompile(FileUtil::GetAbsPath("Resource/Shader/GBufferPreview.glsl")))
					FURYE << "GBufferPreviewBlitShader: compilation failed";
				blitModule = shader->GetRHIModule();
				if (blitModule == nullptr)
					FURYE << "GBufferPreviewBlitShader: module creation failed";
			}
			const int depthFlag = is_depth ? 1 : 0;
			const int normalFlag = decode_normal ? 1 : 0;
			RenderUtil::Instance()->Blit(t, surface.color, blitModule,
				[depthFlag, normalFlag](RHICommandList *cmd) {
					cmd->SetUniformInt("u_depth", depthFlag);
					cmd->SetUniformInt("u_normal", normalFlag);
				});
			PublishSurface(key, surface.color);
		});
		ImGui::Image((ImTextureID)(intptr_t)DisplayTextureId(key),
					 ImVec2(img_w, img_w * aspect),
					 ImVec2(0, 1), ImVec2(1, 0));
		ImGui::PopID();
	};

	// LDR/HDR auto-switch: the HDR pipeline (DeferredLightingPBR)
	// names its lighting targets hdr_light / hdr_composite (rgba16f)
	// and has no gbuffer_light at all -- key the list off what the
	// active pipeline declares rather than the LDR layout, so the
	// light buffer keeps updating after a pipeline switch. HDR
	// float sources clamp to white where >1 ("hot" -- acceptable
	// for debug).
	show("Depth Buffer:", "gbuffer_depth", true);
	show("Normal Buffer:", "gbuffer_normal", false, true);
	show("Diffuse Buffer:", "gbuffer_diffuse", false);
	if (Pipeline::Active->GetTextureByName("hdr_light")) {
		show("Light Buffer (HDR rgba16f):", "hdr_light", false);
		show("Composite (pre-tonemap HDR):", "hdr_composite", false);
	} else {
		show("Light Buffer:", "gbuffer_light", false);
	}
	// Buffer debug view (viewport Debug droplist, PostProcess submenu) --
	// shown here too when the pipeline produced one this frame.
	if (Pipeline::Active->GetDebugViewTexture()) {
		show("Debug View (SSAO/SSR):", "debug_view", false);
	}
	RenderProfilerShadowSection();
}

void RenderProfilerShadowSection() {
	if (!Pipeline::Active) {
		ImGui::TextDisabled("(no active pipeline)");
		return;
	}
	if (!Scene::Active) {
		ImGui::TextDisabled("(no active scene)");
		return;
	}

	if (auto deferred = std::dynamic_pointer_cast<DeferredPipeline>(Pipeline::Active)) {
		const auto &budget = deferred->GetShadowBudgetState();
		ImGui::Text("Shadow budget: %d point, %d spot; %d not budgeted",
			budget.budgetedPoint, budget.budgetedSpot, budget.unbudgeted);
		if (budget.atlasMode) {
			ImGui::Text("Atlas: %d refreshed, %d dropped", budget.tilesRefreshed, budget.tilesDropped);
			if (!budget.lights.empty() && ImGui::BeginTable("ShadowAtlasBudget", 4, ImGuiTableFlags_RowBg)) {
				ImGui::TableSetupColumn("Light");
				ImGui::TableSetupColumn("Tier");
				ImGui::TableSetupColumn("Age");
				ImGui::TableSetupColumn("Refresh");
				ImGui::TableHeadersRow();
				for (const auto &entry : budget.lights) {
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					ImGui::Text("%s %s", ShadowLightTypeName(static_cast<LightType>(entry.type)), entry.name.c_str());
					ImGui::TableSetColumnIndex(1);
					ImGui::Text("%d", entry.tier);
					ImGui::TableSetColumnIndex(2);
					ImGui::Text("%llu", static_cast<unsigned long long>(entry.age));
					ImGui::TableSetColumnIndex(3);
					ImGui::TextUnformatted(entry.refreshed ? "yes" : "no");
				}
				ImGui::EndTable();
			}
		}
	}

	ImGui::Separator();
	//    We walk SceneNode directly (instead of RenderQuery::lightNodes)
	//    because RenderQuery is frustum-culled; off-screen lights that
	//    are still candidates should appear in the dropdown.
	std::vector<std::shared_ptr<SceneNode>> shadowLightNodes;
	CollectShadowCasters(Scene::Active->GetRootNode(), shadowLightNodes);

	std::sort(shadowLightNodes.begin(), shadowLightNodes.end(),
		[](const std::shared_ptr<SceneNode> &a, const std::shared_ptr<SceneNode> &b) {
			auto la = a->GetComponent<Light>();
			auto lb = b->GetComponent<Light>();
			int ra = la ? LightTypeRank(la->GetType()) : 99;
			int rb = lb ? LightTypeRank(lb->GetType()) : 99;
			if (ra != rb) return ra < rb;
			return a->GetName() < b->GetName();
		});

	if (shadowLightNodes.empty()) {
		ImGui::TextDisabled("(no shadow-casting lights)");
		return;
	}

	// Clamp selection into the current list (scene reload may shrink it).
	if (g_SelectedShadowLightIndex < 0 ||
		g_SelectedShadowLightIndex >= (int)shadowLightNodes.size()) {
		g_SelectedShadowLightIndex = 0;
	}

	// 2. Light-selector combo. Hidden when only one light (no point
	//    showing a picker). The dropdown lists individual lights only;
	//    there is no "All lights" entry -- each shadow map is large
	//    enough that stacking them is not useful.
	if (shadowLightNodes.size() > 1) {
		auto selNode = shadowLightNodes[g_SelectedShadowLightIndex];
		auto selLight = selNode->GetComponent<Light>();
		static thread_local std::string previewBuf;
		previewBuf = ShadowLightTypeName(selLight->GetType());
		previewBuf += " - ";
		previewBuf += selNode->GetName();

		ImGui::Text("Light:");
		ImGui::SameLine();
		if (ImGui::BeginCombo("##shadow_light_picker", previewBuf.c_str())) {
			for (int i = 0; i < (int)shadowLightNodes.size(); ++i) {
				auto n = shadowLightNodes[i];
				auto l = n->GetComponent<Light>();
				std::string entry = ShadowLightTypeName(l->GetType());
				entry += " - ";
				entry += n->GetName();
				bool sel = (g_SelectedShadowLightIndex == i);
				if (ImGui::Selectable(entry.c_str(), sel))
					g_SelectedShadowLightIndex = i;
				if (sel) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
	}

	// 3. Render the selected light's shadow section.
	const float scale = 1.0f;

	auto renderOneSection = [&](const std::shared_ptr<SceneNode> &lightNode) {
		auto light = lightNode->GetComponent<Light>();
		if (!light) return;

		const std::string typeName = ShadowLightTypeName(light->GetType());
		std::string header = "Shadow - ";
		header += typeName;
		header += " ";
		header += lightNode->GetName();
		ImGui::Text("%s", header.c_str());

		auto shadowTex = Pipeline::Active->GetLastShadowTexture(*lightNode);
		if (!shadowTex) {
			ImGui::TextDisabled("(no shadow map this frame)");
			ImGui::Separator();
			return;
		}

		const ShadowTileState tile = Pipeline::Active->GetLastShadowTileState(*lightNode);
		if (tile.rect.Valid() && light->GetType() != LightType::DIRECTIONAL) {
			static bool wholeAtlas = false;
			ImGui::Checkbox("Whole Atlas", &wholeAtlas);
			Editor::QueueOverlayJob([shadowTex]() {});
			const float atlasW = static_cast<float>(shadowTex->GetWidth());
			const float atlasH = static_cast<float>(shadowTex->GetHeight());
			if (wholeAtlas) {
				ImGui::Image((ImTextureID)(intptr_t)shadowTex->GetID(), ImVec2(256, 256),
					ImVec2(0, 1), ImVec2(1, 0));
			} else {
				const float x0 = tile.rect.x / atlasW;
				const float y0 = tile.rect.y / atlasH;
				const float x1 = (tile.rect.x + tile.rect.width) / atlasW;
				const float y1 = (tile.rect.y + tile.rect.height) / atlasH;
				const ImVec2 size = light->GetType() == LightType::POINT
					? ImVec2(384, 256) : ImVec2(256, 256);
				ImGui::Image((ImTextureID)(intptr_t)shadowTex->GetID(), size,
					ImVec2(x0, y1), ImVec2(x1, y0));
			}
			ImGui::Separator();
			return;
		}

		switch (light->GetType()) {
		case LightType::DIRECTIONAL:
			if (Pipeline::Active->IsSwitchOn(PipelineSwitch::CASCADED_SHADOW_MAP)) {
				// Blit each cascade slice to a displayable RGBA8 on the
				// GL thread (GetTemporary + Blit are GL-thread-only).
				const std::string baseKey = "ShadowCsm:" +
					std::to_string(static_cast<unsigned long long>(
						reinterpret_cast<uintptr_t>(lightNode.get()))) + ":";
				const int cascadeCount = Scene::Active->GetRenderSettings()->GetCsmSplitCount();
				for (int i = 0; i < cascadeCount; ++i)
				{
					const std::string key = baseKey + std::to_string(i);
					Editor::QueueOverlayJob([key, shadowTex, i]() {
						auto &surface = AcquireSurface(key, 128, 128);
						if (surface.targetSet == nullptr)
							return;
						static RHIShaderModuleRef blitModule;
						if (!blitModule && GRHIDevice != nullptr)
						{
							const char* blit_vs =
								"in vec3 vertex_position;"
								"out vec2 out_uv;"
								"void main()"
								"{"
								"	out_uv = vertex_position.xy * 0.5 + 0.5;"
								"	gl_Position = vec4(vertex_position.xy, 0.0, 1.0);"
								"}";
							const char* blit_fs =
								"uniform sampler2DArray src;"
								"uniform float index;"
								"in vec2 out_uv;"
								"out vec4 fragment_output;"
								"void main()"
								"{"
								"	fragment_output = texture(src, vec3(out_uv, index));"
								"}";
							blitModule = GRHIDevice->CreateShaderModule("EditorBlitArrayShader",
								RenderUtil::MakeSourceBlob(blit_vs), RenderUtil::MakeSourceBlob(blit_fs), RHIShaderBlob());
							if (blitModule == nullptr)
								FURYE << "EditorBlitArrayShader: module creation failed";
						}
						const float slice = (float)i;
						RenderUtil::Instance()->Blit(shadowTex, surface.color, blitModule,
							[slice](RHICommandList *cmd) { cmd->SetUniformFloat("index", slice); });
						PublishSurface(key, surface.color);
					});
				}

				ImGui::BeginGroup();
				for (int i = 0; i < cascadeCount; ++i) {
				if ((i % 2) == 1) ImGui::SameLine(140);
				ImGui::PushID(i);
				ImGui::Image((ImTextureID)(intptr_t)DisplayTextureId(baseKey + std::to_string(i)),
					ImVec2(128, 128), ImVec2(0, 1), ImVec2(1, 0));
				ImGui::PopID();
			}
			ImGui::EndGroup();
			} else {
				// ImGui stores a raw texture ID. Keep its Texture alive in the
				// packet too, so the pool cannot reuse it before GUI submission.
				Editor::QueueOverlayJob([shadowTex]() {});
				ImGui::Image((ImTextureID)(intptr_t)shadowTex->GetID(),
							 ImVec2(256 * scale, 256 * scale), ImVec2(0, 1), ImVec2(1, 0));
			}
			break;

		case LightType::SPOT:
			Editor::QueueOverlayJob([shadowTex]() {});
			ImGui::Image((ImTextureID)(intptr_t)shadowTex->GetID(),
						 ImVec2(256 * scale, 256 * scale), ImVec2(0, 1), ImVec2(1, 0));
			break;

		case LightType::POINT: {
			// Blit each cube face to a displayable RGBA8 on the GL thread.
			Vector4 lightPos(
				lightNode->GetWorldPosition().x,
				lightNode->GetWorldPosition().y,
				lightNode->GetWorldPosition().z,
				1.0f);
			std::array<Matrix4, 6> dirMatrices;
			dirMatrices[0].LookAt(lightPos, lightPos + Vector4(1.0f, 0.0f, 0.0f), Vector4(0.0f, -1.0f, 0.0f));
			dirMatrices[1].LookAt(lightPos, lightPos + Vector4(-1.0f, 0.0f, 0.0f), Vector4(0.0f, -1.0f, 0.0f));
			dirMatrices[2].LookAt(lightPos, lightPos + Vector4(0.0f, 1.0f, 0.0f), Vector4(0.0f, 0.0f, 1.0f));
			dirMatrices[3].LookAt(lightPos, lightPos + Vector4(0.0f, -1.0f, 0.0f), Vector4(0.0f, 0.0f, -1.0f));
			dirMatrices[4].LookAt(lightPos, lightPos + Vector4(0.0f, 0.0f, 1.0f), Vector4(0.0f, -1.0f, 0.0f));
			dirMatrices[5].LookAt(lightPos, lightPos + Vector4(0.0f, 0.0f, -1.0f), Vector4(0.0f, -1.0f, 0.0f));

			const std::string baseKey = "ShadowCube:" +
				std::to_string(static_cast<unsigned long long>(
					reinterpret_cast<uintptr_t>(lightNode.get()))) + ":";
			for (int i = 0; i < 6; ++i)
			{
				const std::string key = baseKey + std::to_string(i);
				const Matrix4 matrix = dirMatrices[i];
				Editor::QueueOverlayJob([key, shadowTex, matrix]() {
					auto &surface = AcquireSurface(key, 128, 128);
					if (surface.targetSet == nullptr)
						return;
					static RHIShaderModuleRef blitModule;
					if (!blitModule && GRHIDevice != nullptr)
					{
						const char* blit_vs =
							"in vec3 vertex_position;"
							"out vec2 out_uv;"
							"void main()"
							"{"
							"	out_uv = vertex_position.xy * 0.5 + 0.5;"
							"	gl_Position = vec4(vertex_position.xy, 0.0, 1.0);"
							"}";
						const char* blit_fs =
							"uniform samplerCube src;"
							"uniform mat4 matrix;"
							"in vec2 out_uv;"
							"out vec4 fragment_output;"
							"void main()"
							"{"
							"   vec4 dir = matrix * vec4(out_uv.x, 1.0 - out_uv.y, 1.0, 1.0);"
							"	fragment_output = texture(src, dir.xyz);"
							"}";
						blitModule = GRHIDevice->CreateShaderModule("EditorBlitCubeShader",
							RenderUtil::MakeSourceBlob(blit_vs), RenderUtil::MakeSourceBlob(blit_fs), RHIShaderBlob());
						if (blitModule == nullptr)
							FURYE << "EditorBlitCubeShader: module creation failed";
					}
					const Matrix4 faceMatrix = matrix;
					RenderUtil::Instance()->Blit(shadowTex, surface.color, blitModule,
						[faceMatrix](RHICommandList *cmd) { cmd->SetUniformMatrix("matrix", faceMatrix); });
					PublishSurface(key, surface.color);
				});
			}

			ImGui::BeginGroup();
			for (int row = 0; row < 3; ++row) {
				// PushID per Image so each cube face has a unique
				// ImGui item ID; the 6-Image grid (3x2 cube faces)
				// would otherwise collide on the empty-label ID.
				ImGui::PushID(row * 2);
				ImGui::Image((ImTextureID)(intptr_t)DisplayTextureId(baseKey + std::to_string(row * 2)),
							 ImVec2(128, 128), ImVec2(0, 1), ImVec2(1, 0));
				ImGui::PopID();
				ImGui::SameLine(140);
				ImGui::PushID(row * 2 + 1);
				ImGui::Image((ImTextureID)(intptr_t)DisplayTextureId(baseKey + std::to_string(row * 2 + 1)),
							 ImVec2(128, 128), ImVec2(0, 1), ImVec2(1, 0));
				ImGui::PopID();
			}
			ImGui::EndGroup();
			break;

			break;
		}
		}

		ImGui::Separator();
	};

	if (g_SelectedShadowLightIndex >= 0 &&
		g_SelectedShadowLightIndex < (int)shadowLightNodes.size()) {
		renderOneSection(shadowLightNodes[g_SelectedShadowLightIndex]);
	}
}
} // namespace

void RenderProfilerWindow(bool* open) {
	ImGui::SetNextWindowSize(ImVec2(420, 480), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin(Icons::Title("Profiler", EIcon::StatsReport), open)) {
		ImGui::End();
		return;
	}

	if (ImGui::BeginTabBar("ProfilerTabs")) {
		if (ImGui::BeginTabItem("Perf###prof:perf")) {
			RenderProfilerPerfTab();
			ImGui::EndTabItem();
		}
		if (ImGui::BeginTabItem("GBuffer###prof:gbuffer")) {
			RenderProfilerGBufferTab();
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}
	ImGui::End();
}

// ----------------------------------------------------------------
// Scene Inspector
// ----------------------------------------------------------------
namespace {
// Per-row rename state.
struct RenameState {
	bool active = false;
	bool needsFocus = false;
	char buffer[256] = {};
	SceneNode* target = nullptr;
};
static std::unordered_map<SceneNode*, RenameState> g_RenameStates;

// Hover dwell times for collapsed rows during a drag.
static std::unordered_map<SceneNode*, double> g_HoverExpandStart;
static constexpr double kHoverExpandDelay = 0.5;

// Deferred drag/drop reparenting. Mutations run at the end of the frame so ImGui's tree state stays balanced.
struct PendingReparent {
	SceneNode* source;
	SceneNode* target;
};
static std::vector<PendingReparent> g_PendingReparents;

// Deferred add/delete, same reasoning as the reparent queue.
struct PendingAdd {
	SceneNode::Ptr parent;
	SceneNode::Ptr child;
};
struct PendingDelete {
	SceneNode* target;
};
static std::vector<PendingAdd> g_PendingAdds;
static std::vector<PendingDelete> g_PendingDeletes;

// ImGui drag-drop payload key. Pointer-sized payloads are safe
// because both source and target live in the same process.
static constexpr const char* kSceneNodeDragPayload = "FURY_SCENE_NODE";

// True iff target is reachable from ancestor.
bool IsDescendantOf(SceneNode* ancestor, SceneNode* target) {
	if (!ancestor || !target) return false;
	for (unsigned int i = 0; i < ancestor->GetChildCount(); ++i) {
		auto child = ancestor->GetChildAt(i);
		if (child.get() == target) return true;
		if (IsDescendantOf(child.get(), target)) return true;
	}
	return false;
}

// Adjust node's local TRS so the world transform stays the same after reparenting. Call BEFORE RemoveChild/AddChild.
void PreserveWorldTransformOnReparent(SceneNode* node, SceneNode* newParent) {
	if (!node || !newParent) return;
	// newLocal = newParentWorld^-1 x nodeWorld, decomposed. Piecewise
	// GetWorldRoattion / GetWorldScale reads are NOT safe here: under
	// scaled ancestors (the outdoor scene's x100 RootNode) they return
	// scale-polluted non-unit quaternions and translation-contaminated
	// scales, and writing them back as local TRS compounds the error on
	// every reparent -- the emitter node ballooned x10^4 on the first move
	// ("particles gone"), and acos(w>1) NaN'd its world matrix on the
	// second (OcTree GrowRootToContain nodeCenter=nan).
	Matrix4 newLocal =
		newParent->GetWorldMatrix().Inverse() * node->GetWorldMatrix();
	Vector4 newLocalPos, newLocalScl;
	Quaternion newLocalRot;
	if (!MathUtil::Decompose(newLocal, newLocalPos, newLocalRot, newLocalScl))
		return; // singular basis -- leave the transform untouched
	node->SetLocalPosition(newLocalPos);
	node->SetLocalRoattion(newLocalRot);
	node->SetLocalScale(newLocalScl);
}

// Pick a sibling-unique name under `parent`. "Node", "Node (1)",
// "Node (2)", ... Mirrors the engine's lack of unique-name enforcement
// (siblings may legitimately share a name) -- we just want
// inspector-generated names to never collide. Delegates to the
// engine-level `UniqueName` helper (EntityUtil.h) so asset
// rename/duplicate and node rename share the same suffix scheme.
std::string UniqueChildName(SceneNode* parent, const std::string& base) {
	if (!parent) return base;
	return UniqueName(base, [&](const std::string& n) {
		return parent->FindChild(n) != nullptr;
	});
}

// Action: create a fresh child under `target` and select it.
void DoAddChild(SceneNode* target) {
	if (!target) return;
	auto name = UniqueChildName(target, "Node");
	auto child = SceneNode::Create(name);

	g_PendingAdds.push_back({target->shared_from_this(), child});
	SetSelectedSceneNode(child.get());
	Editor::MarkSceneDirty();
}

// Action: deep-clone `target` (including descendants) under the
// same parent, with a "(copy)" / "(copy N)" suffix. The clone
// becomes the new selection. The root node is not duplicable.
void DoDuplicate(SceneNode* target) {
	if (!target) return;
	auto parent = target->GetParent();
	if (!parent) return; // root -- caller filters the menu
	std::string baseName = target->GetName();
	if (baseName.empty()) baseName = "Node";
	std::string copyName = baseName + " (copy)";
	if (parent->FindChild(copyName)) {
		for (int i = 1; i < 100000; ++i) {
			copyName = baseName + " (copy " + std::to_string(i) + ")";
			if (!parent->FindChild(copyName)) break;
		}
	}
	auto clone = target->CloneTree(copyName);
	// Defer parent attachment + SceneManager re-registration.
	g_PendingAdds.push_back({parent, clone});
	SetSelectedSceneNode(clone.get());
	Editor::MarkSceneDirty();
}

// Action: detach `target` from its parent. If the editor's
// selection pointed at the deleted node, clear it.
void DoDelete(SceneNode* target) {
	if (!target) return;
	if (!target->GetParent()) return; // root -- caller filters the menu
	if (g_SelectedSceneNode == target)
		SetSelectedSceneNode(nullptr);
	g_RenameStates.erase(target);
	g_PendingDeletes.push_back({target});
	Editor::MarkSceneDirty();
}

// Action: start in-place rename of `target`. Cancels any other
// in-flight rename so only one field is active at a time.
void DoRenameActivate(SceneNode* target) {
	if (!target) return;
	for (auto& pair : g_RenameStates) pair.second.active = false;
	auto& state = g_RenameStates[target];
	state.active = true;
	state.needsFocus = true;
	state.target = target;
	std::string name = target->GetName();
	std::strncpy(state.buffer, name.c_str(), sizeof(state.buffer) - 1);
	state.buffer[sizeof(state.buffer) - 1] = '\0';
	Editor::MarkSceneDirty();
}

// Per-row input handling that does NOT depend on the row's tree
// structure: the right-click context menu and drag-drop. The
// actual TreeNodeEx lives in the caller so it can also recurse
// into children when the node is open.
void HandleRowInteractions(SceneNode* node, int depth, bool isOpen) {
	if (!node) return;
	const bool isRoot = (depth == 0);
	const std::string popupId = "NodeMenu##" + std::to_string(reinterpret_cast<uintptr_t>(node));

	// --- Right-click context menu ------------------------------
	// Wrapped in BeginPopupContextItem so the selection-promotion
	// logic inside the block only fires when this row's popup is
	// actually open (i.e. a real right-click happened on this row).
	// Putting the promotion outside the block re-anchors the last
	// row every frame the inspector renders -- see the project's
	// popup-scope bug memory.
	if (ImGui::BeginPopupContextItem(popupId.c_str())) {
		// Selection promotion. If the right-clicked row is not
		// already in the current selection, replace the selection
		// with {clicked} so the anchor matches the menu target.
		// If it IS in the selection, leave the set alone -- the
		// menu operates on the existing anchor / members.
		const auto &cur = Editor::GetSelectionSet();
		bool rowInSelection = false;
		for (auto *m : cur.members) {
			if (m == node) { rowInSelection = true; break; }
		}
		if (!rowInSelection) {
			Editor::SetSelectedSceneNode(node);
		}

		// Selection-size gate. With >1 selected, the per-node
		// actions (Add Child / Duplicate / Rename) are disabled
		// and tooltipped; Delete stays enabled and operates on
		// every member. The root row's spec is unchanged: it
		// offers only Add Child regardless of selection size.
		const bool multi = (Editor::GetSelectionSet().members.size() > 1);

		if (Icons::MenuItem(EIcon::PlusCircle, "Add Child", nullptr, false, !multi)) {
			DoAddChild(node);
		} else if (multi) {
			if (ImGui::IsItemHovered()) ImGui::SetTooltip("Requires a single selection");
		}
		if (!isRoot) {
			ImGui::Separator();
			if (Icons::MenuItem(EIcon::Copy, "Duplicate", nullptr, false, !multi)) {
				DoDuplicate(node);
			} else if (multi) {
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("Requires a single selection");
			}
			if (Icons::MenuItem(EIcon::EditPencil, "Rename", nullptr, false, !multi)) {
				DoRenameActivate(node);
			} else if (multi) {
				if (ImGui::IsItemHovered()) ImGui::SetTooltip("Requires a single selection");
			}
			// Delete iterates the full selection set (the
			// selection has been promoted to {node} above when
			// the row wasn't already in the set, so the loop
			// covers the intended targets either way).
			if (Icons::MenuItem(EIcon::XmarkCircle, "Delete")) {
				const auto &after = Editor::GetSelectionSet();
				std::vector<SceneNode*> toDelete;
				toDelete.reserve(after.members.size());
				for (auto *m : after.members) {
					if (m && m->GetParent()) toDelete.push_back(m);
				}
				for (auto *m : toDelete) DoDelete(m);
				Editor::ClearSelection();
			}
		}
		ImGui::EndPopup();
	}

	// --- Drag source --------------------------------------------
	if (!isRoot && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
		SceneNode* payload = node;
		ImGui::SetDragDropPayload(kSceneNodeDragPayload, &payload, sizeof(payload));
		ImGui::Text("%s", node->GetName().empty() ? "(unnamed)" : node->GetName().c_str());
		ImGui::EndDragDropSource();
	}

	// --- Drop target --------------------------------------------
	if (ImGui::BeginDragDropTarget()) {
		if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kSceneNodeDragPayload)) {
			IM_ASSERT(payload->DataSize == sizeof(SceneNode*));
			SceneNode* dragged = *(SceneNode**)payload->Data;
			if (dragged && dragged != node && !IsDescendantOf(dragged, node)) {
				g_PendingReparents.push_back({dragged, node});
			}
		}
		ImGui::EndDragDropTarget();
	}

	// --- Hover-to-expand during drag ---------------------------
	if (ImGui::IsDragDropActive() && ImGui::IsItemHovered() && !isOpen && node->GetChildCount() > 0) {
		double now = ImGui::GetTime();
		auto it = g_HoverExpandStart.find(node);
		if (it == g_HoverExpandStart.end())
			g_HoverExpandStart[node] = now;
		else if (now - it->second > kHoverExpandDelay) {
			Editor::SetNodeOpen(node, true);
			g_HoverExpandStart.erase(it);
		}
	} else {
		g_HoverExpandStart.erase(node);
	}
}

// Shared row renderer used by both the Scene::Active path and the
// Lua-provided TreeNode path. `node` may be nullptr for synthetic
// rows supplied by Lua (read-only display only -- interactions
// are skipped when node is null).
namespace {
// True if `node` is currently in the multi-node selection set.
bool IsNodeInSelection(SceneNode* node) {
	if (!node) return false;
	const auto &set = Editor::GetSelectionSet();
	for (auto *m : set.members) if (m == node) return true;
	return false;
}

// Walk the active scene's tree depth-first, emitting children only
// when the parent is open in g_OpenedNodes. Used by shift-click to
// resolve the range on demand (mid-render click handling).
void CollectVisibleRows(const std::shared_ptr<SceneNode>& node, std::vector<SceneNode*>& out) {
	if (!node) return;
	out.push_back(node.get());
	if (!Editor::IsNodeOpen(node.get())) return;
	for (unsigned int i = 0; i < node->GetChildCount(); ++i)
		CollectVisibleRows(node->GetChildAt(i), out);
}

size_t FindRowIndex(const std::vector<SceneNode*>& rows, SceneNode* node) {
	if (!node) return SIZE_MAX;
	for (size_t i = 0; i < rows.size(); ++i) if (rows[i] == node) return i;
	return SIZE_MAX;
}

// Name-path hierarchy IDs use UUIDs to distinguish same-named siblings.
std::string NodeAutomationId(const SceneNode* node) {
	const std::string name = node->GetName().empty() ? "(unnamed)" : node->GetName();
	if (auto parent = node->GetParent()) {
		bool duplicate = false;
		bool uuidClash = false;
		for (unsigned int i = 0; i < parent->GetChildCount(); ++i) {
			auto sibling = parent->GetChildAt(i);
			if (sibling.get() == node || sibling->GetName() != node->GetName()) continue;
			duplicate = true;
			if (sibling->GetUUID() == node->GetUUID()) uuidClash = true;
		}
		if (duplicate) {
			// Scene files carry node UUIDs, so two imports of one file share them.
			std::string id = "hier:" + name + "[" + node->GetUUID() + "]";
			if (uuidClash)
				id += "[" + std::to_string(reinterpret_cast<uintptr_t>(node)) + "]";
			return id;
		}
	}
	return "hier:" + name;
}
}

// Multi-select click rule: plain resets selection; Ctrl toggles (anchor=clicked);
// Shift selects the contiguous visible range from anchor to clicked.
void ApplyRowSelectionClick(SceneNode* node, bool ctrl, bool shift) {
	if (!node) return;
	const Editor::SceneNodeSet current = Editor::GetSelectionSet();
	if (shift) {
		// The click handler fires mid-render, so a render-time cache would
		// only see rows above this one -- walk the tree on demand.
		const std::shared_ptr<SceneNode> root =
			(Scene::Active && Scene::Active->GetRootNode()) ? Scene::Active->GetRootNode() : nullptr;
		if (!root) return;
		std::vector<SceneNode*> rows;
		CollectVisibleRows(root, rows);
		SceneNode* a = current.anchor ? current.anchor : node;
		size_t ai = FindRowIndex(rows, a);
		size_t bi = FindRowIndex(rows, node);
		if (ai == SIZE_MAX || bi == SIZE_MAX) return;
		if (ai > bi) std::swap(ai, bi);
		Editor::SceneNodeSet ns;
		ns.anchor = a;
		for (size_t i = ai; i <= bi; ++i)
			ns.members.push_back(rows[i]);
		Editor::SetSelectionSet(ns);
		return;
	}
	if (ctrl) {
		// Toggle. Anchor becomes the clicked node.
		Editor::SceneNodeSet ns;
		bool wasIn = false;
		for (auto *m : current.members) if (m == node) { wasIn = true; break; }
		for (auto *m : current.members)
			if (m != node) ns.members.push_back(m);
		if (!wasIn) ns.members.push_back(node);
		ns.anchor = node;
		Editor::SetSelectionSet(ns);
		return;
	}
	if (current.members.size() == 1 && current.anchor == node) return;
	Editor::SetSelectedSceneNode(node);
}

void RenderNodeRow(SceneNode* node, const std::string& displayName, int depth, bool* outOpen) {
	const bool isRoot = (depth == 0);
	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
							   ImGuiTreeNodeFlags_SpanFullWidth;
	if (isRoot) flags |= ImGuiTreeNodeFlags_DefaultOpen;
	if (node && IsNodeInSelection(node))
		flags |= ImGuiTreeNodeFlags_Selected;
	bool isLeaf = true;
	if (node)
		isLeaf = (node->GetChildCount() == 0);
	else
		isLeaf = false; // unknown child count for synthetic rows
	if (isLeaf) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;

	if (node) {
		const bool open_in_set = Editor::IsNodeOpen(node);
		ImGui::SetNextItemOpen(open_in_set, ImGuiCond_Always);
	}

	bool open = false;
	auto rit = node ? g_RenameStates.find(node) : g_RenameStates.end();
	if (rit != g_RenameStates.end() && rit->second.active) {
		// Inline rename: tree node renders empty + InputText next to it.
		// Leaf + NoTreePushOnOpen prevent ID stack / TreePop mismatches.
		flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
		ImGui::TreeNodeEx((void*)node, flags, "");
		open = false;
		ImGui::SameLine();
		ImGui::PushItemWidth(200);
		bool committed = ImGui::InputText("##rename", rit->second.buffer,
										  sizeof(rit->second.buffer),
										  ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
		if (rit->second.needsFocus) {
			ImGui::SetKeyboardFocusHere(-1);
			rit->second.needsFocus = false;
		}
		bool cancelled = ImGui::IsKeyPressed(ImGuiKey_Escape);
		bool deactivated = ImGui::IsItemDeactivated();
		if (committed || (deactivated && !cancelled)) {
			if (node->GetName() != rit->second.buffer) {
				node->SetName(rit->second.buffer);
				Editor::MarkSceneDirty();
			}
			rit->second.active = false;
		} else if (cancelled) {
			rit->second.active = false;
		}
		ImGui::PopItemWidth();
	} else {
		if (node) {
			// Keep the visible display name independent of the stable automation ID.
			const std::string autoId = NodeAutomationId(node);
			open = ImGui::TreeNodeEx(autoId.c_str(), flags, "%s",
									 displayName.empty() ? "(unnamed)" : displayName.c_str());
		} else {
			open = ImGui::TreeNodeEx((void*)node, flags, "%s",
									 displayName.empty() ? "(unnamed)" : displayName.c_str());
		}
	}

	// Mirror resolved open state back into Editor::g_OpenedNodes so
	// the SetNextItemOpen seed above is consistent next frame.
	if (node && !(rit != g_RenameStates.end() && rit->second.active))
		Editor::SetNodeOpen(node, open);

	// Plain click: apply multi-select rule (skip when arrow toggled).
	const bool wasToggled = ImGui::IsItemToggledOpen();
	if (ImGui::IsItemClicked() && !wasToggled && node) {
		ApplyRowSelectionClick(node,
			ImGui::GetIO().KeyCtrl,
			ImGui::GetIO().KeyShift);
	}

	// Double-click: toggle open/closed (always). Camera-frame is
	// skipped for the root -- framing the whole scene does nothing
	// useful. Flip storage directly because OpenOnDoubleClick is
	// unreliable (its press detection races with our own click check).
	if (node && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
		if (!isRoot) Editor::FrameSelection(node);
		Editor::SetNodeOpen(node, !Editor::IsNodeOpen(node));
	}

	if (node) HandleRowInteractions(node, depth, open);

	if (outOpen) *outOpen = open;
}

void RenderSceneNodeRecursive(const std::shared_ptr<SceneNode>& node, int depth) {
	if (!node) return;
	bool open = false;
	RenderNodeRow(node.get(), node->GetName(), depth, &open);
	if (open && node->GetChildCount() > 0) {
		for (unsigned int i = 0; i < node->GetChildCount(); ++i)
			RenderSceneNodeRecursive(node->GetChildAt(i), depth + 1);
		ImGui::TreePop();
	}
}

void RenderTreeFromProvider(const TreeNode& tn, int depth) {
	bool open = false;
	RenderNodeRow(tn.node, tn.name, depth, &open);
	if (open && !tn.children.empty()) {
		for (auto& c : tn.children)
			RenderTreeFromProvider(c, depth + 1);
		ImGui::TreePop();
	}
}
} // namespace

void RenderSceneInspectorWindow(bool* open) {
	ImGui::SetNextWindowSize(ImVec2(280, 480), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin(Icons::Title("Scene Inspector", EIcon::Network), open)) {
		ImGui::End();
		return;
	}

	// F2 activates rename on the currently selected node. We only
	// trigger if the inspector window itself has focus -- otherwise
	// F2 in the viewport or another panel could surprise the user.
	if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_F2) && g_SelectedSceneNode && g_SelectedSceneNode->GetParent() != nullptr) {
		DoRenameActivate(g_SelectedSceneNode);
	}

	// Clear hover-expand bookkeeping whenever no drag is in flight
	// so a fresh drag doesn't inherit stale timers.
	if (!ImGui::IsDragDropActive())
		g_HoverExpandStart.clear();

	if (g_TreeProvider) {
		try {
			TreeNode tree = g_TreeProvider();
			RenderTreeFromProvider(tree, 0);
		} catch (...) {}
	} else if (Scene::Active) {
		auto root = Scene::Active->GetRootNode();
		RenderSceneNodeRecursive(root, 0);
	} else {
		ImGui::TextDisabled("(no active scene)");
	}

	// Empty-space drop target: dropping on the trailing blank area
	// reparents the dragged node to the root. A drop on the title
	// bar / window chrome is ignored because that area isn't part of
	// the inspector's draw list.
	SceneNode* root = Scene::Active ? Scene::Active->GetRootNode().get() : nullptr;
	ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x, 24.0f));
	if (ImGui::BeginDragDropTarget()) {
		if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kSceneNodeDragPayload)) {
			IM_ASSERT(payload->DataSize == sizeof(SceneNode*));
			SceneNode* dragged = *(SceneNode**)payload->Data;
			if (dragged && root && dragged != root && !IsDescendantOf(dragged, root)) {
				g_PendingReparents.push_back({dragged, root});
			}
		}
		ImGui::EndDragDropTarget();
	}

	// Apply deferred mutations. Re-register with SceneManager so the
	// renderer sees the new state.
	for (auto& pr : g_PendingReparents) {
		if (!pr.source || !pr.target) continue;
		PreserveWorldTransformOnReparent(pr.source, pr.target);
		auto sp = pr.source->shared_from_this();
		auto srcParent = pr.source->GetParent();
		if (srcParent) srcParent->RemoveChild(sp);
		pr.target->AddChild(sp);
		if (Scene::Active) {
			// SetParent's Recompose refreshes already-registered nodes
			// (UpdateSceneNode), and AddSceneNodeRecursively does NOT
			// dedupe -- together they double-register (a stale entry stays
			// in the old tree node forever). Remove first so the re-add
			// is idempotent for both registered and fresh subtrees.
			sp->RemoveFromOcTree(true);
			Scene::Active->GetSceneManager()->AddSceneNodeRecursively(sp);
		}
	}
	for (auto& pa : g_PendingAdds) {
		if (!pa.parent || !pa.child) continue;
		pa.parent->AddChild(pa.child);
		if (Scene::Active) {
			Scene::Active->GetSceneManager()->AddSceneNodeRecursively(pa.child);
		}
	}
	for (auto& pd : g_PendingDeletes) {
		if (!pd.target) continue;
		auto sp = pd.target->shared_from_this();
		if (Scene::Active) {
			Scene::Active->GetSceneManager()->RemoveSceneNode(sp);
		}
		pd.target->RemoveFromParent();
	}
	if (!g_PendingReparents.empty() ||
		!g_PendingAdds.empty() ||
		!g_PendingDeletes.empty()) {
		Editor::MarkSceneDirty();
	}
	g_PendingReparents.clear();
	g_PendingAdds.clear();
	g_PendingDeletes.clear();

	ImGui::End();
}
// ----------------------------------------------------------------
// Console
// ----------------------------------------------------------------
namespace {
ImVec4 ColorForLevel(LogLevel l) {
	switch (l) {
	case LogLevel::Debug:
		return ImVec4(0.7f, 0.7f, 0.7f, 1.0f);
	case LogLevel::Info:
		return ImVec4(0.5f, 0.85f, 1.0f, 1.0f);
	case LogLevel::Warn:
		return ImVec4(1.0f, 0.7f, 0.2f, 1.0f);
	case LogLevel::Error:
		return ImVec4(1.0f, 0.4f, 0.4f, 1.0f);
	case LogLevel::Critical:
		return ImVec4(0.8f, 0.1f, 0.1f, 1.0f);
	}
	return ImVec4(1, 1, 1, 1);
}
// Editor severity -> engine LogLevel index used by the log.filter CVar.
int EngineLevelIndex(LogLevel l) {
	switch (l) {
	case LogLevel::Debug:
		return 3;
	case LogLevel::Info:
		return 2;
	case LogLevel::Warn:
		return 1;
	default:
		return 0;
	}
}
} // namespace

void RenderConsoleWindow(bool* open) {
	ImGui::SetNextWindowSize(ImVec2(640, 320), ImGuiCond_FirstUseEver);
	if (g_FocusConsoleInput) ImGui::SetNextWindowFocus();
	if (!ImGui::Begin(Icons::Title("Console", EIcon::Journal), open)) {
		ImGui::End();
		return;
	}

	if (ImGui::Button("Clear")) GlobalLogBuffer().Clear();

	ImGui::SameLine();
	ImGui::TextUnformatted("Filter:");
	ImGui::SameLine();
	const int filterMask = ConsoleFeatures::LogFilterMask();
	{
		const char *levels[] = { "EROR", "WARN", "INFO", "DBUG" };
		const std::string summary = ConsoleFeatures::LogFilterText(filterMask);
		const char *preview = summary == "all" ? "ALL" : summary.c_str();
		if (ImGui::BeginCombo("##LogFilter", preview, ImGuiComboFlags_WidthFitPreview)) {
			for (int i = 0; i < 4; ++i) {
				const bool selected = (filterMask & (1 << i)) != 0;
				if (ImGui::Selectable(levels[i], selected, ImGuiSelectableFlags_DontClosePopups))
					SetEditorCVarValue("log.filter", ConsoleFeatures::LogFilterText(filterMask ^ (1 << i)));
			}
			ImGui::EndCombo();
		}
	}

	const float footer_h = ImGui::GetFrameHeightWithSpacing();
	ImGui::BeginChild("##log", ImVec2(0, -footer_h), true,
					  ImGuiWindowFlags_HorizontalScrollbar);

	auto entries = GlobalLogBuffer().Snapshot();
	for (const auto& e : entries) {
		if ((filterMask & (1 << EngineLevelIndex(e.level))) == 0) continue;
		ImGui::PushStyleColor(ImGuiCol_Text, ColorForLevel(e.level));
		ImGui::TextUnformatted(e.text.c_str());
		ImGui::PopStyleColor();
	}

	// Auto-scroll only when the user is already at the bottom -- this
	// preserves manual scrollback behavior.
	if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f)
		ImGui::SetScrollHereY(1.0f);

	ImGui::EndChild();

	static char buf[512] = {};
	static ConsoleInputState inputState;
	ImGui::PushItemWidth(-FLT_MIN);
	if (g_FocusConsoleInput) {
		ImGui::SetKeyboardFocusHere();
		g_FocusConsoleInput = false;
	}
	std::string submitted;
	if (ConsoleInputText("##cmd", buf, sizeof(buf), inputState, submitted)) {
		ConsoleResult nativeResult = Console::ExecuteInteractive(submitted);
		if (nativeResult.status == ConsoleStatus::Unhandled && g_CommandHandler) {
			try {
				g_CommandHandler(submitted);
			} catch (...) {}
		}
	}
	ImGui::PopItemWidth();

	ImGui::End();
}

// ----------------------------------------------------------------
// Content Browser
// ----------------------------------------------------------------
// Renders the in-scene assets (every Mesh and Material in the
// active Scene's EntityManager) as an icon grid, Unity/UE4-style.
// Replaces the legacy flat file-listing (directory_iterator over
// Resource/Scene/). File open / import / save stay in the File
// menu and the Open/Import/Save-As modals.

// (type_index, name) of the currently-selected tile. Replaces the
// legacy std::string g_SelectedFile. type_index lets the inspector's
// jump-to-asset disambiguate Mesh vs Material of the same name.
// External linkage so Editor::SelectAssetInBrowser (Editor.cpp)
// can set it; the grid renders + reads it every frame.
std::optional<std::pair<std::type_index, std::string>> g_SelectedAsset;
std::optional<std::string> g_PendingScrollToAsset;

// Content Browser layout + folder state. Persisted to imgui.ini via
// the FuryEditor Settings handler (Editor.cpp owns the read/write).
// Keys: ContentBrowser.TreeWidth, ContentBrowser.SelectedFolder,
// ContentBrowser.TreeExpanded.<virtual folder path>.
float g_CBTreeWidth = 220.0f;
std::string g_CBSelectedFolder;
std::unordered_map<std::string, bool> g_CBTreeExpanded;

namespace {
// Inline-rename state. When g_RenamingAsset is set, the
// matching tile's label row is replaced with an InputText.
static std::optional<std::pair<std::type_index, std::string>> g_RenamingAsset;
static char g_RenameBuffer[256];

// Right-click -> Refresh sets this. No-op since we re-enumerate
// every frame, but the menu item exists per spec.
static bool g_NeedsRefresh = false;

// Display mode for the Content Browser grid. Persisted to imgui.ini
// via the FuryEditor Settings handler (Editor.cpp). Stored as int so the
// ini handler can read/write without knowing the enum.
constexpr int kDisplayList = 0;
constexpr int kDisplayThumbnail = 1;
constexpr const char* kDisplayModeNames[] = { "List", "Thumbnail" };

// Tile geometry. The thumbnail is 96px (larger than the
// original 64px so the tile occupies a usable size), and the
// tile pitch is 112px (96 + 16 padding/label gutter).
constexpr float kTileThumbnail = 96.0f;
constexpr float kTilePitch = 112.0f;
// Fixed height of the label row below the thumbnail.
constexpr float kTileLabelH = 18.0f;

struct TileEntry {
	std::type_index type;
	std::string path;  // asset identity (GetPath()); unique by construction
	std::string label; // basename for display
	std::shared_ptr<void> ptr;
};

// Content-browser filter state (window-local). g_FilterType indexes
// kFilterTypeNames; g_FilterText is a case-insensitive fuzzy
// (subsequence) match against asset names.
static int g_FilterType = 0;
static char g_FilterText[128] = "";
constexpr const char* kFilterTypeNames[] = {
	"All", "Mesh", "Material", "Texture", "AnimationClip", "ParticleSystem", "Heightmap",
	"OceanWaves", "ProbeVolume"};

// Content-browser sort (Windows-Explorer style): primary key combo
// (Name / Type) plus direction combo (Asc / Desc). Each is single-select,
// so Name vs Type and Asc vs Desc are mutually exclusive by construction.
// The int state is defined at file scope (above) for extern access.
constexpr const char* kSortKeyNames[] = { "Name", "Type" };
constexpr const char* kSortDirNames[] = { "Asc", "Desc" };

// Case-insensitive subsequence: every char of `pattern` appears in
// `text` in order ("spz" matches "Sponza").
bool FuzzyMatch(const char* pattern, const char* text) {
	if (!pattern || !text) return false;
	auto lower = [](char c) {
		return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
	};
	for (; *text && *pattern; ++text)
		if (lower(*text) == lower(*pattern)) ++pattern;
	return *pattern == '\0';
}

// True when `tile` passes the active type + text filters.
bool TilePassesFilter(const TileEntry& tile) {
	if (g_FilterType != 0) {
		const std::type_info* want = nullptr;
		switch (g_FilterType) {
		case 1: want = &typeid(Mesh); break;
		case 2: want = &typeid(Material); break;
		case 3: want = &typeid(Texture); break;
		case 4: want = &typeid(AnimationClip); break;
		case 5: want = &typeid(ParticleSystem); break;
		case 6: want = &typeid(Heightmap); break;
		case 7: want = &typeid(OceanWaves); break;
		case 8: want = &typeid(ProbeVolumeAsset); break;
		}
		if (want && tile.type != *want) return false;
	}
	if (g_FilterText[0] != '\0' &&
		!FuzzyMatch(g_FilterText, tile.label.c_str()) &&
		!FuzzyMatch(g_FilterText, tile.path.c_str()))
		return false;
	return true;
}

// Lazily load + cache the bake's swell height preview PNG for an
// OceanWaves tile (editor-only: a GL context always exists here).
// Lives next to the wave json as <dir>/swell_height_preview.png.
uintptr_t GetOceanWavesPreviewTex(const std::shared_ptr<OceanWaves>& waves) {
	static std::unordered_map<std::string, Texture::Ptr> cache;
	static std::unordered_set<std::string> missing;
	if (!waves) return 0;
	const std::string& path = waves->GetFilePath();
	if (missing.count(path)) return 0;
	auto it = cache.find(path);
	if (it != cache.end()) return it->second->GetID();
	std::string dir;
	auto slash = path.find_last_of("/\\");
	if (slash != std::string::npos) dir = path.substr(0, slash + 1);
	const std::string rel = dir + "swell_height_preview.png";
	if (!FileUtil::FileExist(Scene::ResolveAsset(rel))) {
		missing.insert(path);
		return 0;
	}
	auto tex = Texture::Create("oceanwaves_preview");
	tex->CreateFromImage(rel, false, false);
	if (tex->GetID() == 0) {
		missing.insert(path);
		return 0;
	}
	cache[path] = tex;
	return tex->GetID();
}

// Tile label: basename of the asset path, falling back to the entity
// name for pathless (memory-backed) assets.
static std::string TileLabel(const std::string& path, const std::string& name) {
	if (!path.empty()) return PathBasename(path);
	return name;
}

// Human-readable kind name for the list-mode "Kind" column.
EIcon AssetTypeIcon(const std::type_index& type) {
	if (type == typeid(Mesh)) return EIcon::Box3dPoint;
	if (type == typeid(Material)) return EIcon::Palette;
	if (type == typeid(AnimationClip)) return EIcon::Keyframes;
	if (type == typeid(ParticleSystem)) return EIcon::Sparks;
	if (type == typeid(Heightmap)) return EIcon::Table;
	if (type == typeid(OceanWaves)) return EIcon::SeaWaves;
	if (type == typeid(ProbeVolumeAsset)) return EIcon::SunLight;
	return EIcon::MediaImage;
}

const char* TypeKindName(const std::type_index& type) {
	if (type == typeid(Mesh)) return "Mesh";
	if (type == typeid(Material)) return "Material";
	if (type == typeid(Texture)) return "Texture";
	if (type == typeid(AnimationClip)) return "Animation";
	if (type == typeid(ParticleSystem)) return "Particle System";
	if (type == typeid(Heightmap)) return "Heightmap";
	if (type == typeid(OceanWaves)) return "Ocean Waves";
	if (type == typeid(ProbeVolumeAsset)) return "Probe Volume";
	return "Asset";
}

void CollectTiles(std::vector<TileEntry>& tiles) {	if (!Scene::Active) return;
	auto em = Scene::Active->GetEntityManager();
	if (!em) return;
	em->ForEach<Mesh>([&](const std::shared_ptr<Mesh>& m) {
		tiles.push_back({typeid(Mesh), m->GetPath(), TileLabel(m->GetPath(), m->GetName()),
						 std::static_pointer_cast<void>(m)});
		return true;
	});
	em->ForEach<Material>([&](const std::shared_ptr<Material>& m) {
		tiles.push_back({typeid(Material), m->GetPath(), TileLabel(m->GetPath(), m->GetName()),
						 std::static_pointer_cast<void>(m)});
		return true;
	});
	em->ForEach<Texture>([&](const std::shared_ptr<Texture>& t) {
		tiles.push_back({typeid(Texture), t->GetPath(), TileLabel(t->GetPath(), t->GetName()),
						 std::static_pointer_cast<void>(t)});
		return true;
	});
	em->ForEach<AnimationClip>([&](const std::shared_ptr<AnimationClip>& c) {
		tiles.push_back({typeid(AnimationClip), c->GetPath(), TileLabel(c->GetPath(), c->GetName()),
						 std::static_pointer_cast<void>(c)});
		return true;
	});
	em->ForEach<ParticleSystem>([&](const ParticleSystem::Ptr& p) {
		tiles.push_back({typeid(ParticleSystem), p->GetPath(), TileLabel(p->GetPath(), p->GetName()),
						 std::static_pointer_cast<void>(p)});
		return true;
	});
	em->ForEach<Heightmap>([&](const std::shared_ptr<Heightmap>& h) {
		tiles.push_back({typeid(Heightmap), h->GetPath(), TileLabel(h->GetPath(), h->GetName()),
						 std::static_pointer_cast<void>(h)});
		return true;
	});
	em->ForEach<OceanWaves>([&](const std::shared_ptr<OceanWaves>& w) {
		tiles.push_back({typeid(OceanWaves), w->GetPath(), TileLabel(w->GetPath(), w->GetName()),
						 std::static_pointer_cast<void>(w)});
		return true;
	});
	em->ForEach<ProbeVolumeAsset>([&](const std::shared_ptr<ProbeVolumeAsset>& asset) {
		tiles.push_back({typeid(ProbeVolumeAsset), asset->GetPath(), TileLabel(asset->GetPath(), asset->GetName()),
						 std::static_pointer_cast<void>(asset)});
		return true;
	});
}

bool IsTileSelected(const TileEntry& tile) {
	return g_SelectedAsset &&
		   g_SelectedAsset->first == tile.type &&
		   g_SelectedAsset->second == tile.path;
}

// Material thumbnail per task 4.5. Returns true if a
// thumbnail was drawn (caller skips the default placeholder).
void RenderMaterialThumbnail(const std::shared_ptr<Material>& mat,
							 const ImVec2& thumb_min) {
	auto diffuse = mat->GetTexture(Material::DIFFUSE_TEXTURE);
	if (diffuse) {
		// Flip Y to match the engine's texture convention
		// (EditorNodeProperties.cpp:304 pattern).
		ImGui::SetCursorScreenPos(thumb_min);
		ImGui::Image((ImTextureID)(intptr_t)diffuse->GetID(),
					 ImVec2(kTileThumbnail, kTileThumbnail),
					 ImVec2(0, 1), ImVec2(1, 0));
		return;
	}

	auto u = mat->GetUniform(Material::DIFFUSE_COLOR);
	if (u) {
		auto col4 = std::dynamic_pointer_cast<Uniform4f>(u);
		if (col4) {
			ImVec4 c(col4->GetDataAt(0), col4->GetDataAt(1),
					 col4->GetDataAt(2), col4->GetDataAt(3));
			ImGui::GetWindowDrawList()->AddRectFilled(thumb_min,
													  ImVec2(thumb_min.x + kTileThumbnail,
															 thumb_min.y + kTileThumbnail),
													  ImGui::GetColorU32(c));
			return;
		}
	}

	// Checkerboard placeholder.
	ImVec2 p_max(thumb_min.x + kTileThumbnail,
				 thumb_min.y + kTileThumbnail);
	ImGui::GetWindowDrawList()->AddRectFilled(thumb_min, p_max,
											  ImGui::GetColorU32(ImVec4(0.3f, 0.3f, 0.3f, 1.0f)));
	ImGui::GetWindowDrawList()->AddRectFilled(
		ImVec2(thumb_min.x, thumb_min.y),
		ImVec2(thumb_min.x + kTileThumbnail / 2,
			   thumb_min.y + kTileThumbnail / 2),
		ImGui::GetColorU32(ImVec4(0.5f, 0.5f, 0.5f, 1.0f)));
	ImGui::GetWindowDrawList()->AddRectFilled(
		ImVec2(thumb_min.x + kTileThumbnail / 2,
			   thumb_min.y + kTileThumbnail / 2),
		p_max,
		ImGui::GetColorU32(ImVec4(0.5f, 0.5f, 0.5f, 1.0f)));
}

// Counts how many MeshRender components across the scene
// graph reference the asset (mesh.lock() == target for a
// mesh delete, materials[i].lock() == target for a material
// delete). Used by the Delete action's in-use guard (D10).
unsigned int CountAssetReferences(std::type_index type,
								  const std::shared_ptr<void>& target) {
	unsigned int count = 0;
	if (!Scene::Active) return count;
	auto root = Scene::Active->GetRootNode();
	if (!root) return count;

	std::function<void(const SceneNode::Ptr&)> walk =
		[&](const SceneNode::Ptr& node) {
			if (!node) return;
			auto mr = node->GetComponent<MeshRender>();
			if (mr) {
				if (type == typeid(Mesh)) {
					auto m = std::static_pointer_cast<Mesh>(target);
					if (auto bound = mr->GetMesh())
						if (bound == m) ++count;
				} else if (type == typeid(Material)) {
					auto mat = std::static_pointer_cast<Material>(target);
					for (unsigned int i = 0; i < mr->GetMaterialCount(); ++i)
						if (mr->GetMaterial(i) == mat) ++count;
				}
			}
			// ParticleRenderers reference their system BY NAME -- count
			// name matches, not pointer identity.
			if (type == typeid(ParticleSystem)) {
				if (auto pr = node->GetComponent<ParticleRenderer>()) {
					auto ps = std::static_pointer_cast<ParticleSystem>(target);
					if (ps && pr->GetSystemName() == ps->GetName()) ++count;
				}
			}
			for (unsigned int i = 0; i < node->GetChildCount(); ++i)
				walk(node->GetChildAt(i));
		};
	walk(root);
	return count;
}

// Retarget every ParticleRenderer in the scene that references
// `oldName` to `newName` -- renderers reference their system by name,
// so a rename must rewrite the name strings or the next resolve
// (fresh node, scene reload) silently loses the binding.
void RetargetParticleRenderers(const std::string& oldName,
							   const std::string& newName) {
	if (!Scene::Active) return;
	auto root = Scene::Active->GetRootNode();
	if (!root) return;
	std::function<void(const SceneNode::Ptr&)> walk =
		[&](const SceneNode::Ptr& node) {
			if (!node) return;
			if (auto pr = node->GetComponent<ParticleRenderer>())
				if (pr->GetSystemName() == oldName)
					pr->SetSystemName(newName);
			for (unsigned int i = 0; i < node->GetChildCount(); ++i)
				walk(node->GetChildAt(i));
		};
	walk(root);
}

// Commit an inline tile rename: the typed basename joins the asset's
// existing directory and EntityManager::Repath moves the path-keyed
// entry atomically. ParticleSystem renames also retarget name-based
// ParticleRenderer references (RetargetParticleRenderers).
void CommitAssetRename(const TileEntry& tile, std::string newBase) {
	if (!Scene::Active) return;
	auto em = Scene::Active->GetEntityManager();
	if (!em) return;
	const std::string dir = PathDirname(tile.path);
	auto exists = [&](const std::string& p) {
		if (tile.type == typeid(Mesh))
			return em->Get<Mesh>(p) != nullptr;
		if (tile.type == typeid(Material))
			return em->Get<Material>(p) != nullptr;
		if (tile.type == typeid(Texture))
			return em->Get<Texture>(p) != nullptr;
		if (tile.type == typeid(AnimationClip))
			return em->Get<AnimationClip>(p) != nullptr;
		if (tile.type == typeid(ParticleSystem))
			return em->Get<ParticleSystem>(p) != nullptr;
		if (tile.type == typeid(Heightmap))
			return em->Get<Heightmap>(p) != nullptr;
		if (tile.type == typeid(OceanWaves))
			return em->Get<OceanWaves>(p) != nullptr;
		return false;
	};
	std::string newPath = dir + newBase;
	if (exists(newPath)) {
		newBase = UniqueName(newBase, [&](const std::string& b) { return exists(dir + b); });
		newPath = dir + newBase;
	}
	bool moved = false;
	if (tile.type == typeid(Mesh))
		moved = em->Repath<Mesh>(tile.path, newPath);
	else if (tile.type == typeid(Material))
		moved = em->Repath<Material>(tile.path, newPath);
	else if (tile.type == typeid(Texture))
		moved = em->Repath<Texture>(tile.path, newPath);
	else if (tile.type == typeid(AnimationClip))
		moved = em->Repath<AnimationClip>(tile.path, newPath);
	else if (tile.type == typeid(ParticleSystem))
		moved = em->Repath<ParticleSystem>(tile.path, newPath);
	else if (tile.type == typeid(Heightmap))
		moved = em->Repath<Heightmap>(tile.path, newPath);
	else if (tile.type == typeid(OceanWaves))
		moved = em->Repath<OceanWaves>(tile.path, newPath);
	if (!moved) return;
	if (tile.type == typeid(ParticleSystem))
		RetargetParticleRenderers(tile.path, newPath);
	g_SelectedAsset = {tile.type, newPath};
	Editor::MarkSceneDirty();
}

// Helper: ellipsize `name` to fit `width` pixels, appending "...".
static std::string EllipsizeName(const std::string& name, float width) {
	ImVec2 ts = ImGui::CalcTextSize(name.c_str());
	if (ts.x <= width)
		return name;
	float ellW = ImGui::CalcTextSize("...").x;
	float budget = width - ellW;
	if (budget <= 0)
		return "...";
	size_t lo = 0, hi = name.size(), best = 0;
	while (lo <= hi) {
		size_t mid = (lo + hi) / 2;
		std::string sub = name.substr(0, mid);
		if (ImGui::CalcTextSize(sub.c_str()).x <= budget) {
			best = mid;
			lo = mid + 1;
		} else
			hi = mid - 1;
	}
	return name.substr(0, best) + "...";
}

// Render a single asset tile. The whole tile (thumbnail + label)
// is one Selectable, so the user can click anywhere on the tile
// to select it -- not just on the label text. In Thumbnail mode
// the tile shows a 96x96 thumbnail + basename; in List mode it shows
// just the basename as a row. The full path is on hover.
void RenderAssetTile(const TileEntry& tile, bool& anyTileScrolled) {
	(void)anyTileScrolled;
	const std::string& path = tile.path;
	const std::string& label = tile.label;
	// Path-keyed tile IDs use stable kind names rather than typeid mangling.
	const std::string tileId = std::string("cb:") + TypeKindName(tile.type) + ":" + path;
	ImGui::PushID(tileId.c_str());

	// Capture the tile's top-left for drawing the type badge.
	ImVec2 tile_min = ImGui::GetCursorScreenPos();

	bool renamingThisTile = g_RenamingAsset &&
							g_RenamingAsset->first == tile.type &&
							g_RenamingAsset->second == path;

	// --- Thumbnail mode: thumbnail + label below ---
	// We render the thumbnail as a non-interactive image, then the
	// label as a Selectable. To make the WHOLE tile clickable (not
	// just the label), we also render an InvisibleButton covering
	// the thumbnail area and forward its click to the Selectable.
	// Both share the same PushID namespace so their hovered/active
	// state is unified.
	if (g_DisplayMode == kDisplayThumbnail) {
		ImGui::BeginGroup();

		ImVec2 thumb_min = ImGui::GetCursorScreenPos();

	// Thumbnail (non-interactive image).
	if (tile.type == typeid(Material)) {
		auto mat = std::static_pointer_cast<Material>(tile.ptr);
		RenderMaterialThumbnail(mat, thumb_min);
	} else if (tile.type == typeid(Texture)) {
		// Texture tile -- render the texture's own GL image as the
		// thumbnail. Textures are first-class assets now, registered
		// in the EntityManager by Scene::Load and GltfImporter.
		// GetID()==0 while the upload is queued (render thread) or
		// after a failed load: sample black, so draw the placeholder.
		auto tex = std::static_pointer_cast<Texture>(tile.ptr);
		if (tex->GetID() != 0) {
			ImGui::SetCursorScreenPos(thumb_min);
			ImGui::Image((ImTextureID)(intptr_t)tex->GetID(),
						 ImVec2(kTileThumbnail, kTileThumbnail),
						 ImVec2(0, 1), ImVec2(1, 0));
		} else {
			ImGui::Dummy(ImVec2(kTileThumbnail, kTileThumbnail));
			ImVec2 p0 = ImGui::GetItemRectMin();
			ImVec2 p1 = ImGui::GetItemRectMax();
			ImGui::GetWindowDrawList()->AddRectFilled(p0, p1,
													  ImGui::GetColorU32(ImVec4(0.25f, 0.25f, 0.28f, 1.0f)));
		}
	} else if (tile.type == typeid(AnimationClip)) {
		// AnimationClip tile -- no GPU thumbnail; render a flat
		// placeholder rect. The top-left badge (added below) already
		// labels the tile type, so the rect itself has no text.
		ImGui::Dummy(ImVec2(kTileThumbnail, kTileThumbnail));
		ImVec2 p0 = ImGui::GetItemRectMin();
		ImVec2 p1 = ImGui::GetItemRectMax();
		ImGui::GetWindowDrawList()->AddRectFilled(p0, p1,
												  ImGui::GetColorU32(ImVec4(0.20f, 0.30f, 0.22f, 1.0f)));
	} else if (tile.type == typeid(ParticleSystem)) {
		// ParticleSystem tile -- same placeholder-rect treatment as
		// AnimationClip (no GPU thumbnail). MUST be an explicit branch:
		// the fallthrough `else` below casts tile.ptr to Mesh, which
		// reinterprets the ParticleSystem and crashes (SIGBUS).
		ImGui::Dummy(ImVec2(kTileThumbnail, kTileThumbnail));
		ImVec2 p0 = ImGui::GetItemRectMin();
		ImVec2 p1 = ImGui::GetItemRectMax();
		ImGui::GetWindowDrawList()->AddRectFilled(p0, p1,
												  ImGui::GetColorU32(ImVec4(0.42f, 0.26f, 0.13f, 1.0f)));
	} else if (tile.type == typeid(Heightmap)) {
		// Heightmap tile -- placeholder rect (same SIGBUS reason as
		// ParticleSystem: the fallthrough casts to Mesh).
		ImGui::Dummy(ImVec2(kTileThumbnail, kTileThumbnail));
		ImVec2 p0 = ImGui::GetItemRectMin();
		ImVec2 p1 = ImGui::GetItemRectMax();
		ImGui::GetWindowDrawList()->AddRectFilled(p0, p1,
												  ImGui::GetColorU32(ImVec4(0.23f, 0.32f, 0.42f, 1.0f)));
	} else if (tile.type == typeid(OceanWaves)) {
		// OceanWaves tile -- the bake's swell height preview PNG when it
		// exists (lazily loaded + cached per asset path; editor always has
		// GL), else a flat placeholder rect (same SIGBUS reason as
		// ParticleSystem: the fallthrough casts to Mesh).
		auto waves = std::static_pointer_cast<OceanWaves>(tile.ptr);
		uintptr_t texId = waves ? GetOceanWavesPreviewTex(waves) : 0;
		if (texId) {
			ImGui::SetCursorScreenPos(thumb_min);
			ImGui::Image((ImTextureID)(intptr_t)texId,
						 ImVec2(kTileThumbnail, kTileThumbnail),
						 ImVec2(0, 1), ImVec2(1, 0));
		} else {
			ImGui::Dummy(ImVec2(kTileThumbnail, kTileThumbnail));
			ImVec2 p0 = ImGui::GetItemRectMin();
			ImVec2 p1 = ImGui::GetItemRectMax();
			ImGui::GetWindowDrawList()->AddRectFilled(p0, p1,
													  ImGui::GetColorU32(ImVec4(0.10f, 0.35f, 0.40f, 1.0f)));
		}
	} else if (tile.type == typeid(ProbeVolumeAsset)) {
		// ProbeVolumeAsset tile -- no GPU thumbnail; flat placeholder rect.
		// MUST be an explicit branch: the fallthrough below casts tile.ptr
		// to Mesh, which reinterprets the asset and crashes.
		ImGui::Dummy(ImVec2(kTileThumbnail, kTileThumbnail));
		ImVec2 p0 = ImGui::GetItemRectMin();
		ImVec2 p1 = ImGui::GetItemRectMax();
		ImGui::GetWindowDrawList()->AddRectFilled(p0, p1,
												  ImGui::GetColorU32(ImVec4(0.30f, 0.22f, 0.38f, 1.0f)));
	} else // Mesh
	{
			auto mesh = std::static_pointer_cast<Mesh>(tile.ptr);
			uintptr_t texId = GetMeshThumbnail(mesh);
			if (texId) {
				ImGui::SetCursorScreenPos(thumb_min);
				ImGui::Image((ImTextureID)(intptr_t)texId,
							 ImVec2(kTileThumbnail, kTileThumbnail),
							 ImVec2(0, 1), ImVec2(1, 0));
			} else {
				ImGui::Dummy(ImVec2(kTileThumbnail, kTileThumbnail));
				ImVec2 p0 = ImGui::GetItemRectMin();
				ImVec2 p1 = ImGui::GetItemRectMax();
				ImGui::GetWindowDrawList()->AddRectFilled(p0, p1,
														  ImGui::GetColorU32(ImVec4(0.25f, 0.25f, 0.28f, 1.0f)));
			}
		}

	// Type icon on a backdrop chip in the top-left corner, so it stays
	// readable over any thumbnail.
	constexpr float kBadgePad = 3.0f;
	const float badge = Icons::Size();
	const ImVec2 badge_min(thumb_min.x + kBadgePad, thumb_min.y + kBadgePad);
	const ImVec2 badge_max(badge_min.x + badge + kBadgePad * 2.0f, badge_min.y + badge + kBadgePad * 2.0f);
	ImGui::GetWindowDrawList()->AddRectFilled(badge_min, badge_max,
											  ImGui::GetColorU32(ImGuiCol_WindowBg, 0.78f), 3.0f);
	Icons::Draw(ImGui::GetWindowDrawList(), AssetTypeIcon(tile.type),
				ImVec2(badge_min.x + kBadgePad, badge_min.y + kBadgePad), badge, Icons::Color());

		// Invisible button over the thumbnail area so the whole
		// tile is clickable. We use SetCursorScreenPos to place
		// it exactly over the thumbnail rect.
		ImGui::SetCursorScreenPos(thumb_min);
		ImGui::InvisibleButton("##cb_thumb", ImVec2(kTileThumbnail, kTileThumbnail));
		bool thumbClicked = ImGui::IsItemClicked(0);
		bool thumbDblClicked = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0);

	// Label below: plain text with small horizontal margins so the
	// name isn't flush against the tile edges.
	constexpr float kLabelMargin = 4.0f;
	std::string display = EllipsizeName(label, kTilePitch - 2 * kLabelMargin - 8.0f);
	ImGui::SetCursorScreenPos(
		ImVec2(thumb_min.x + kLabelMargin, thumb_min.y + kTileThumbnail + 2));
	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + kTilePitch - 2 * kLabelMargin);
		if (renamingThisTile) {
			ImGui::SetNextItemWidth(kTilePitch);
			bool committed = ImGui::InputText("##rename", g_RenameBuffer,
											  sizeof(g_RenameBuffer),
											  ImGuiInputTextFlags_EnterReturnsTrue |
												  ImGuiInputTextFlags_AutoSelectAll);
			bool cancelled = ImGui::IsKeyPressed(ImGuiKey_Escape);
			if (committed) {
				std::string newBase(g_RenameBuffer);
				if (!newBase.empty() && newBase != label)
					CommitAssetRename(tile, newBase);
				g_RenamingAsset.reset();
			} else if (cancelled) {
				g_RenamingAsset.reset();
			}
			if (g_RenamingAsset)
				ImGui::SetKeyboardFocusHere(-1);
		} else {
			// Plain text label -- no Selectable, no hover background.
			// Click handling is done by the InvisibleButton over the
			// thumbnail (##thumb_hit) and the whole-tile InvisibleButton
			// added below.
			ImGui::TextUnformatted(display.c_str());
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", path.c_str());
			if (thumbClicked && !ImGui::IsMouseDoubleClicked(0))
				g_SelectedAsset = std::make_pair(tile.type, path);
			if (thumbDblClicked) {
				if (tile.type == typeid(Mesh))
					OpenMeshEditor(std::static_pointer_cast<Mesh>(tile.ptr));
				else if (tile.type == typeid(AnimationClip))
					Editor::SetWindowVisible("Animation", true);
				else if (tile.type == typeid(ParticleSystem))
					Editor::OpenParticleEditor(std::static_pointer_cast<ParticleSystem>(tile.ptr));
				else if (tile.type == typeid(Heightmap) || tile.type == typeid(Texture) ||
						 tile.type == typeid(OceanWaves) || tile.type == typeid(ProbeVolumeAsset)) {
					// no per-asset editor for these (double-click no-op)
				} else
					OpenMaterialEditor(std::static_pointer_cast<Material>(tile.ptr));
			}
		}
		ImGui::PopTextWrapPos();

		// Whole-tile InvisibleButton so clicking anywhere on the
		// tile (not just the thumbnail) selects the asset.
		ImGui::SetCursorScreenPos(tile_min);
		ImGui::InvisibleButton("##cb_tile",
			ImVec2(kTilePitch, kTileThumbnail + kTileLabelH + 4));
		if (ImGui::IsItemClicked(0))
			g_SelectedAsset = std::make_pair(tile.type, path);
		if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
			if (tile.type == typeid(Mesh))
				OpenMeshEditor(std::static_pointer_cast<Mesh>(tile.ptr));
			else if (tile.type == typeid(ParticleSystem))
				Editor::OpenParticleEditor(std::static_pointer_cast<ParticleSystem>(tile.ptr));
			else if (tile.type == typeid(Heightmap) || tile.type == typeid(Texture) ||
					 tile.type == typeid(OceanWaves) || tile.type == typeid(AnimationClip) ||
					 tile.type == typeid(ProbeVolumeAsset)) {
				// no per-asset editor for these (double-click no-op)
			} else
				OpenMaterialEditor(std::static_pointer_cast<Material>(tile.ptr));
		}

		ImGui::EndGroup();
	} else // List mode: name + kind columns, full-row click target.
	{
		ImGui::BeginGroup();

		if (renamingThisTile) {
			ImGui::SetNextItemWidth(ImGui::GetColumnWidth());
			bool committed = ImGui::InputText("##rename", g_RenameBuffer,
											  sizeof(g_RenameBuffer),
											  ImGuiInputTextFlags_EnterReturnsTrue |
												  ImGuiInputTextFlags_AutoSelectAll);
			bool cancelled = ImGui::IsKeyPressed(ImGuiKey_Escape);
			if (committed) {
				std::string newBase(g_RenameBuffer);
				if (!newBase.empty() && newBase != label)
					CommitAssetRename(tile, newBase);
				g_RenamingAsset.reset();
			} else if (cancelled) {
				g_RenamingAsset.reset();
			}
			if (g_RenamingAsset)
				ImGui::SetKeyboardFocusHere(-1);
		} else {
			ImGui::TextUnformatted(label.c_str());
		}
		ImGui::NextColumn();
		if (!renamingThisTile) {
			ImGui::TextDisabled("%s", TypeKindName(tile.type));
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", path.c_str());
		}
		ImGui::NextColumn();

		ImGui::EndGroup();
	}

	// List-mode: full-row click target overlays both columns.
	if (g_DisplayMode == kDisplayList && !renamingThisTile) {
		ImGui::SetCursorScreenPos(tile_min);
		ImGui::InvisibleButton("##list_hit",
			ImVec2(ImGui::GetContentRegionAvail().x, ImGui::GetTextLineHeight()));
		if (ImGui::IsItemClicked(0))
			g_SelectedAsset = std::make_pair(tile.type, path);
		if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
			if (tile.type == typeid(Mesh))
				OpenMeshEditor(std::static_pointer_cast<Mesh>(tile.ptr));
			else if (tile.type == typeid(ParticleSystem))
				Editor::OpenParticleEditor(std::static_pointer_cast<ParticleSystem>(tile.ptr));
			else if (tile.type == typeid(Heightmap) || tile.type == typeid(Texture) ||
					 tile.type == typeid(OceanWaves) || tile.type == typeid(AnimationClip) ||
					 tile.type == typeid(ProbeVolumeAsset)) {
				// no per-asset editor for these (double-click no-op)
			} else
				OpenMaterialEditor(std::static_pointer_cast<Material>(tile.ptr));
		}
	}

	// Selection highlight: border around the whole tile group.
	ImVec2 grp_min = ImGui::GetItemRectMin();
	ImVec2 grp_max = ImGui::GetItemRectMax();
	bool selected = IsTileSelected(tile);
	if (selected) {
		ImGui::GetWindowDrawList()->AddRect(
			grp_min, grp_max,
			ImGui::GetColorU32(ImGuiCol_HeaderActive),
			0.0f, 0, 2.0f);
	}

	// Right-click context menu (on the whole tile group).
	std::string ctx_id = "ctx_" + path;
	if (ImGui::BeginPopupContextItem(ctx_id.c_str())) {
		// Duplicate supports Mesh + Material + ParticleSystem -- the
		// remaining asset types (Texture, AnimationClip) have no typed
		// clone path here and stay hidden instead of mis-serializing.
		if ((tile.type == typeid(Mesh) || tile.type == typeid(Material) ||
			 tile.type == typeid(ParticleSystem)) &&
			Icons::MenuItem(EIcon::Copy, "Duplicate")) {
			std::string baseName = path + " (copy)";
			auto pred = [&](const std::string& n) {
				auto em = Scene::Active->GetEntityManager();
				if (!em) return false;
				if (tile.type == typeid(Mesh))
					return em->Get<Mesh>(n) != nullptr;
				if (tile.type == typeid(ParticleSystem))
					return em->Get<ParticleSystem>(n) != nullptr;
				return em->Get<Material>(n) != nullptr;
			};
			std::string newName = UniqueName(baseName, pred);

			if (tile.type == typeid(Mesh)) {
				auto orig = std::static_pointer_cast<Mesh>(tile.ptr);
				auto copy = Mesh::Create("");
				FileUtil::DeserializeFromString(copy,
												FileUtil::SerializeToString(orig));
				copy->RegenerateUUID();
				copy->SetPath(newName);
				Scene::Active->GetEntityManager()->Add<Mesh>(copy);
				g_SelectedAsset = {typeid(Mesh), newName};
				Editor::MarkSceneDirty();
			} else if (tile.type == typeid(ParticleSystem)) {
				// Clone() copies every module; the new system starts
				// with an empty pool (live particles are runtime state,
				// not authoring data). Renderers keep referencing the
				// ORIGINAL system name -- correct.
				auto orig = std::static_pointer_cast<ParticleSystem>(tile.ptr);
				auto copy = orig->Clone();
				copy->SetPath(newName);
				Scene::Active->GetEntityManager()->Add<ParticleSystem>(copy);
				g_SelectedAsset = {typeid(ParticleSystem), newName};
				Editor::MarkSceneDirty();
			} else {
				auto orig = std::static_pointer_cast<Material>(tile.ptr);
				auto copy = Material::Create("");
				FileUtil::DeserializeFromString(copy,
												FileUtil::SerializeToString(orig));
				copy->RegenerateUUID();
				copy->SetPath(newName);
				Scene::Active->GetEntityManager()->Add<Material>(copy);
				g_SelectedAsset = {typeid(Material), newName};
				Editor::MarkSceneDirty();
			}
		}
		if (Icons::MenuItem(EIcon::EditPencil, "Rename")) {
			g_RenamingAsset = std::make_pair(tile.type, path);
			std::snprintf(g_RenameBuffer, sizeof(g_RenameBuffer),
						  "%s", label.c_str());
		}
		if (Icons::MenuItem(EIcon::XmarkCircle, "Delete")) {
			unsigned int refs = CountAssetReferences(tile.type, tile.ptr);
			auto em = Scene::Active->GetEntityManager();
			// Consumer noun for the confirm dialog: Mesh/Material feed
			// MeshRenders, a ParticleSystem feeds ParticleRenderers.
			const char* consumer =
				(tile.type == typeid(ParticleSystem)) ? "ParticleRenderer(s)"
													  : "MeshRender(s)";
			if (refs > 0) {
				char msg[256];
				std::snprintf(msg, sizeof(msg),
							  "%s is in use by %u %s. Delete anyway?",
							  label.c_str(), refs, consumer);
				auto type = tile.type;
				auto aname = path;
				RequestConfirmDialog("Delete Asset", msg,
									 [type, aname, em](bool yes) {
										 if (!yes) return;
										 if (type == typeid(Mesh))
											 em->Remove<Mesh>(aname);
										 else if (type == typeid(Material))
											 em->Remove<Material>(aname);
										 else if (type == typeid(ParticleSystem))
											 em->Remove<ParticleSystem>(aname);
										 g_SelectedAsset.reset();
										 Editor::MarkSceneDirty();
									 });
			} else {
				if (tile.type == typeid(Mesh))
					em->Remove<Mesh>(path);
				else if (tile.type == typeid(Material))
					em->Remove<Material>(path);
				else if (tile.type == typeid(ParticleSystem))
					em->Remove<ParticleSystem>(path);
				g_SelectedAsset.reset();
				Editor::MarkSceneDirty();
			}
		}
		// Refresh (Mesh only) -- invalidate the cached thumbnail
		// so the next periodic poll re-hashes and re-renders.
		// Wired to the disk-cache spec's "right-click -> Refresh"
		// path. Materials are not thumbnails, so no Refresh item
		// for them.
		if (tile.type == typeid(Mesh)) {
			if (Icons::MenuItem(EIcon::RefreshDouble, "Refresh")) {
				auto mesh = std::static_pointer_cast<Mesh>(tile.ptr);
				Editor::RefreshMeshThumbnailNow(mesh);
			}
		}
		ImGui::EndPopup();
	}

	// F2 on a selected tile enters inline rename mode.
	if (IsTileSelected(tile) && !g_RenamingAsset &&
		ImGui::IsKeyPressed(ImGuiKey_F2)) {
		g_RenamingAsset = std::make_pair(tile.type, path);
		std::snprintf(g_RenameBuffer, sizeof(g_RenameBuffer),
					  "%s", label.c_str());
	}

	ImGui::PopID();
}

// Folder tile for the content browser right pane. Double-click descends.
// Warm-yellow placeholder so folder vs file is unambiguous at a glance.
void RenderFolderTile(const std::string& folderPath, bool& anyScrolled) {
	(void)anyScrolled;
	ImGui::PushID(folderPath.c_str());
	ImGui::BeginGroup();

	ImVec2 tile_min = ImGui::GetCursorScreenPos();
	ImVec2 thumb_min = tile_min;

	ImGui::Dummy(ImVec2(kTileThumbnail, kTileThumbnail));
	ImVec2 p0 = ImGui::GetItemRectMin();
	ImVec2 p1 = ImGui::GetItemRectMax();
	ImGui::GetWindowDrawList()->AddRectFilled(
		p0, p1, ImGui::GetColorU32(ImVec4(0.55f, 0.45f, 0.20f, 1.0f)));
	const float folder = kTileThumbnail * 0.5f;
	Icons::Draw(ImGui::GetWindowDrawList(), EIcon::Folder,
				ImVec2(thumb_min.x + (kTileThumbnail - folder) * 0.5f,
					   thumb_min.y + (kTileThumbnail - folder) * 0.5f),
				folder, Icons::Color());

	ImGui::SetCursorScreenPos(tile_min);
	ImGui::InvisibleButton("##folder_hit",
		ImVec2(kTilePitch, kTileThumbnail + kTileLabelH));
	if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0))
		g_CBSelectedFolder = folderPath;
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("%s", folderPath.c_str());

	constexpr float kLabelMargin = 4.0f;
	std::string display = EllipsizeName(PathBasename(folderPath),
		kTilePitch - 2 * kLabelMargin - 8.0f);
	ImGui::SetCursorScreenPos(
		ImVec2(thumb_min.x + kLabelMargin, thumb_min.y + kTileThumbnail + 2));
	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + kTilePitch - 2 * kLabelMargin);
	ImGui::TextUnformatted(display.c_str());
	ImGui::PopTextWrapPos();

	ImGui::EndGroup();
	ImGui::PopID();
}

// Folder row for list mode. Double-click descends.
// Folder row for list mode. Double-click descends.
void RenderFolderRow(const std::string& folderPath) {
	ImGui::PushID(folderPath.c_str());

	ImGui::TextUnformatted(PathBasename(folderPath).c_str());
	ImGui::NextColumn();
	ImGui::TextDisabled("Folder");
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("%s", folderPath.c_str());
	ImGui::NextColumn();

	ImGui::PopID();
}

// List-mode header row: "Name | Kind" labels (not clickable -- the
// sort-by dropdown in the toolbar is the single source of truth).
void RenderListHeader() {
	ImGui::Columns(2, "##cb_list", false);
	// Reserve the right column for Kind.
	ImGui::SetColumnWidth(1, 140.0f);
	ImGui::TextDisabled("Name");
	ImGui::NextColumn();
	ImGui::TextDisabled("Kind");
	ImGui::NextColumn();
	ImGui::Separator();
}
} // namespace

// Combo sized to its current item; ImGui::Combo has no width-fit flag.
static void FilterCombo(const char* id, int* current, const char* const* names, int count) {
	const ImGuiStyle& style = ImGui::GetStyle();
	ImGui::SetNextItemWidth(ImGui::CalcTextSize(names[*current]).x + style.FramePadding.x * 2.0f + ImGui::GetFrameHeight());
	ImGui::Combo(id, current, names, count);
}

void RenderContentBrowserWindow(bool* open) {
	ImGui::SetNextWindowSize(ImVec2(640, 400), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin(Icons::Title("Content Browser", EIcon::MediaImageFolder), open)) {
		ImGui::End();
		return;
	}

	if (!Scene::Active || !Scene::Active->GetEntityManager()) {
		ImGui::TextDisabled("(no assets in active scene)");
		ImGui::End();
		return;
	}

	// Filter toolbar: type + display + sort key + sort dir + fuzzy search.
	FilterCombo("##cb_type", &g_FilterType, kFilterTypeNames, IM_ARRAYSIZE(kFilterTypeNames));
	ImGui::SameLine();
	FilterCombo("##cb_display", &g_DisplayMode, kDisplayModeNames, IM_ARRAYSIZE(kDisplayModeNames));
	ImGui::SameLine();
	FilterCombo("##cb_sort_key", &g_CBSortKey, kSortKeyNames, IM_ARRAYSIZE(kSortKeyNames));
	ImGui::SameLine();
	FilterCombo("##cb_sort_dir", &g_CBSortDir, kSortDirNames, IM_ARRAYSIZE(kSortDirNames));
	ImGui::SameLine();
	ImGui::SetNextItemWidth(-FLT_MIN);
	ImGui::InputTextWithHint("##cb_search", "Search...", g_FilterText,
							 IM_ARRAYSIZE(g_FilterText));
	ImGui::Separator();

	// Path label: single ellipsized TextUnformatted so it never wraps.
	// Navigation goes via the Up button + left tree + double-click folder tile.
	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
	ImGui::TextDisabled("%s", g_CBSelectedFolder.c_str());
	ImGui::PopTextWrapPos();
	ImGui::Separator();

	// Two-pane layout: folder tree left, folder-scoped tile grid right,
	// with a drag splitter between them.
	const float avail_x = ImGui::GetContentRegionAvail().x;
	const float tree_w_max = std::max(160.0f, avail_x * 0.6f);
	g_CBTreeWidth = std::clamp(g_CBTreeWidth, 120.0f, tree_w_max);

	ImGui::BeginChild("##cb_tree", ImVec2(g_CBTreeWidth, 0), ImGuiChildFlags_Borders);
	Editor::RenderAssetFolderTree(g_CBSelectedFolder, g_CBTreeExpanded);
	ImGui::EndChild();

	EditorUi::VerticalSplitter("##cb_split", &g_CBTreeWidth, 120.0f, tree_w_max);

	ImGui::BeginChild("##cb_tiles", ImVec2(0, 0), ImGuiChildFlags_None);

	// Reveal-on-pick jumps to the asset's folder before scrolling.
	if (g_PendingScrollToAsset)
		g_CBSelectedFolder = Editor::VirtualFolderOf(*g_PendingScrollToAsset);

	std::vector<TileEntry> tiles;
	CollectTiles(tiles);
	// Folder scope first, then the type + text filters.
	tiles.erase(std::remove_if(tiles.begin(), tiles.end(),
							   [](const TileEntry& t) {
								   return !Editor::AssetPathInFolder(t.path, g_CBSelectedFolder);
							   }),
				tiles.end());
	tiles.erase(std::remove_if(tiles.begin(), tiles.end(),
							   [](const TileEntry& t) { return !TilePassesFilter(t); }),
				tiles.end());

	// Build the set of live BufferIds from ALL collected tiles, then
	// evict stale mesh-thumbnail cache entries (task 7.3). Uses the
	// UNFILTERED set -- filtering the grid must never evict thumbnails
	// of hidden tiles.
	std::unordered_set<size_t> liveBufferIds;
	{
		std::vector<TileEntry> all;
		CollectTiles(all);
		for (const auto& tile : all) {
			if (tile.type == typeid(Mesh)) {
				auto mesh = std::static_pointer_cast<Mesh>(tile.ptr);
				liveBufferIds.insert(mesh->GetBufferId());
			}
		}
	}
	EvictStaleMeshThumbnails(liveBufferIds);

	// Subfolders render alongside file tiles (file-explorer behavior).
	struct GridItem {
		bool isFolder;
		std::string label;
		std::string path; // folder path, or tile.path
		const TileEntry* tile; // valid when !isFolder
		const char* typeName; // mangled typeid name; for type-grouped sort
	};
	std::vector<std::string> subfolders;
	Editor::CollectImmediateSubfolders(g_CBSelectedFolder, subfolders);

	std::vector<GridItem> grid;
	for (const auto& f : subfolders)
		grid.push_back({true, PathBasename(f), f, nullptr, nullptr});

	// Folders always render first. Files sort by chosen key + direction.
	// Name is the secondary key for Type sort.
	const bool typeKey = (g_CBSortKey == 1);
	const bool desc = (g_CBSortDir == 1);
	auto fileCmp = [typeKey, desc](const GridItem& a, const GridItem& b) {
		int primary;
		if (typeKey) {
			int c = std::strcmp(a.typeName, b.typeName);
			primary = (c != 0) ? c : a.label.compare(b.label);
		} else {
			primary = a.label.compare(b.label);
		}
		return desc ? primary > 0 : primary < 0;
	};
	std::vector<GridItem> fileItems;
	fileItems.reserve(tiles.size());
	for (const auto& t : tiles)
		fileItems.push_back({false, t.label, t.path, &t, t.type.name()});
	std::sort(fileItems.begin(), fileItems.end(), fileCmp);
	for (auto& fi : fileItems) grid.push_back(std::move(fi));

	if (grid.empty()) {
		ImGui::TextDisabled("(no assets in this folder)");
		ImGui::EndChild();
		ImGui::End();
		return;
	}

	// Evict the Refresh flag (no-op -- we re-enumerate every
	// frame -- but the menu item exists per spec).
	g_NeedsRefresh = false;

	// List-mode header: column labels above the rows.
	if (g_DisplayMode == kDisplayList)
		RenderListHeader();

	// Wrapping grid. panel_right_x is the screen-space right
	// edge of the content region, captured once before any tile.
	const float spacing = ImGui::GetStyle().ItemSpacing.x;
	const float panel_right_x =
		ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;

	bool anyScrolled = false;
	for (const auto& item : grid) {
		if (item.isFolder) {
			if (g_DisplayMode == kDisplayList)
				RenderFolderRow(item.path);
			else
				RenderFolderTile(item.path, anyScrolled);
		} else {
			RenderAssetTile(*item.tile, anyScrolled);

			// If a scroll-to is pending and this tile matches, scroll
			// it into view (task 4.12).
			if (g_PendingScrollToAsset && *g_PendingScrollToAsset == item.path) {
				float top = ImGui::GetItemRectMin().y;
				float bot = ImGui::GetItemRectMax().y;
				float sy = ImGui::GetScrollY();
				float vis_top = sy;
				float vis_bot = sy + ImGui::GetWindowHeight();
				if (top < vis_top || bot > vis_bot)
					ImGui::SetScrollHereY();
				g_PendingScrollToAsset.reset();
			}
		}

		// Wrap: if the next tile fits on this line, SameLine. List mode
		// lays one row per line; only thumbnail mode wraps horizontally.
		if (g_DisplayMode != kDisplayList) {
			float tile_right_x = ImGui::GetItemRectMax().x;
			if (tile_right_x + spacing + kTilePitch <= panel_right_x)
				ImGui::SameLine();
		}
	}

	// Exit list-mode column state so the empty-grid button + future
	// draws render in single-column layout.
	if (g_DisplayMode == kDisplayList)
		ImGui::Columns(1);

	// Right-click on empty grid space -> Refresh.
	ImGui::InvisibleButton("##empty_grid", ImGui::GetContentRegionAvail());
	if (ImGui::BeginPopupContextItem("ctx_empty")) {
		if (Icons::MenuItem(EIcon::RefreshDouble, "Refresh"))
			g_NeedsRefresh = true;
		ImGui::EndPopup();
	}

	ImGui::EndChild();
	ImGui::End();
}

// ----------------------------------------------------------------
// Viewport window -- docks the 3D scene into the editor dockspace.
// The scene renders to an offscreen RenderTarget (sized to the
// window's content rect) and is presented via ImGui::Image. The
// captured content rect (g_ViewportContentMin/Size) is what the
// gizmo and picking use for viewport-space coordinates.
// ----------------------------------------------------------------
// Viewport toolbar: gizmo mode buttons flush-left, the debug views
// combo flush-right on the same line.
void RenderDebugViewsCombo();

void RenderViewportToolbar() {
	// (Snap toggle lives in Settings -> Editor next to the snap step
	// sizes; the toolbar stays minimal.)
	bool changed = false;
	if (Icons::IconToggleButton(EIcon::Drag, "Translate", g_GizmoOp == ImGuizmo::TRANSLATE, "Translate")) {
		g_GizmoOp = ImGuizmo::TRANSLATE;
		changed = true;
	}
	ImGui::SameLine();
	if (Icons::IconToggleButton(EIcon::RefreshDouble, "Rotate", g_GizmoOp == ImGuizmo::ROTATE, "Rotate")) {
		g_GizmoOp = ImGuizmo::ROTATE;
		changed = true;
	}
	ImGui::SameLine();
	if (Icons::IconToggleButton(EIcon::ScaleFrameReduce, "Scale", g_GizmoOp == ImGuizmo::SCALE, "Scale")) {
		g_GizmoOp = ImGuizmo::SCALE;
		changed = true;
	}
	if (changed) ImGui::MarkIniSettingsDirty();

	RenderDebugViewsCombo();
}

// Debug views combo, flush-right on the viewport toolbar's line.
void RenderDebugViewsCombo() {
	// One Debug droplist hosts every debug view.
	// Overlay rows are multi-select. The Ocean + PostProcess submenus
	// are single-select debug views: Ocean drives every OceanComponent's
	// debugView in the scene; PostProcess replaces the viewport image
	// with a buffer view (pipeline DrawEffectDebugView).
	static int postfx_view = 0; // 0=none, 1=SSAO, 2=SSR
	static int cluster_view = 0; // 0=none, 1=grid, 2=light count
	static int geometry_cluster_view = 0; // 0=none, 1=LOD, 2=cluster ID
	bool overlay_draw_light_bounds = ConsoleFeatures::GetDebugSwitch(PipelineSwitch::LIGHT_BOUNDS);
	bool overlay_draw_mesh_bounds = ConsoleFeatures::GetDebugSwitch(PipelineSwitch::MESH_BOUNDS);
	bool overlay_draw_custom_bounds = ConsoleFeatures::GetDebugSwitch(PipelineSwitch::CUSTOM_BOUNDS);
	bool overlay_draw_octree_bounds = ConsoleFeatures::GetDebugSwitch(PipelineSwitch::OCTREE_BOUNDS);
	bool overlay_lod_debug_colors = ConsoleFeatures::GetDebugSwitch(PipelineSwitch::LOD_DEBUG_COLORS);
	bool overlay_buoyancy_float_points = ConsoleFeatures::GetDebugSwitch(PipelineSwitch::BUOYANCY_DEBUG);
	bool overlay_csm_colors = ConsoleFeatures::GetDebugSwitch(PipelineSwitch::CSM_DEBUG_COLORS);
	bool debug_xray = ConsoleFeatures::GetDebugSwitch(PipelineSwitch::DEBUG_XRAY);

	// Mirror the active sky's cloud debug view (the inspector changes
	// it too); a submenu click writes every SkyAtmosphere in the scene.
	std::vector<std::shared_ptr<SceneNode>> skyNodes;
	if (Scene::Active && Scene::Active->GetRootNode())
	{
		std::function<void(const std::shared_ptr<SceneNode> &)> walk =
			[&](const std::shared_ptr<SceneNode> &node)
		{
			if (!node) return;
			if (node->GetComponent<SkyAtmosphere>()) skyNodes.push_back(node);
			for (unsigned int i = 0; i < node->GetChildCount(); i++)
				walk(node->GetChildAt(i));
		};
		walk(Scene::Active->GetRootNode());
	}
	int sky_debug = 0;
	if (!skyNodes.empty())
		if (auto sky = skyNodes.front()->GetComponent<SkyAtmosphere>())
			sky_debug = std::clamp(sky->GetCloudDebugMode(), 0, 2);

	// Mirror the first ocean's debugView (the inspector can change it
	// too); a submenu click writes every ocean in the scene.
	std::vector<std::shared_ptr<SceneNode>> oceanNodes;
	if (Scene::Active && Scene::Active->GetRootNode())
		CollectOceanNodes(Scene::Active->GetRootNode(), oceanNodes);
	int ocean_debug = 0;
	if (!oceanNodes.empty())
		if (auto ocean = oceanNodes.front()->GetComponent<OceanComponent>())
			ocean_debug = std::clamp((int)ocean->GetDebugView(), 0, 3);

	std::vector<std::shared_ptr<SceneNode>> giNodes;
	if (Scene::Active && Scene::Active->GetRootNode())
	{
		std::function<void(const std::shared_ptr<SceneNode> &)> walk =
			[&](const std::shared_ptr<SceneNode> &node)
		{
			if (!node) return;
			if (node->GetComponent<AdaptiveProbeVolume>()) giNodes.push_back(node);
			for (unsigned int i = 0; i < node->GetChildCount(); i++)
				walk(node->GetChildAt(i));
		};
		walk(Scene::Active->GetRootNode());
	}
	int gi_debug = 0;
	if (!ConsoleFeatures::GIDebugModeOverride(gi_debug) && !giNodes.empty())
		if (auto volume = giNodes.front()->GetComponent<AdaptiveProbeVolume>())
			gi_debug = std::clamp(static_cast<int>(volume->GetDebugMode()), 0, 9);

	// Right-align the droplist on the SAME line as the toolbar buttons.
	const float combo_w = 200.0f;
	ImGui::SameLine();
	const float remaining = ImGui::GetContentRegionAvail().x;
	if (remaining > combo_w)
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + remaining - combo_w);

	bool overlay_show_grid = ConsoleFeatures::GetEditorGrid();
	bool overlay_show_joints = ConsoleFeatures::GetJointDebug();
	bool overlayState[] = {
		overlay_show_grid,
		overlay_draw_light_bounds,
		overlay_draw_mesh_bounds,
		overlay_draw_custom_bounds,
		overlay_draw_octree_bounds,
		overlay_lod_debug_colors,
		overlay_buoyancy_float_points,
		overlay_show_joints,
		overlay_csm_colors
	};
	const char* overlayItems[] = {
		"Show Grid",
		"Draw Light Bounds",
		"Draw Mesh Bounds",
		"Draw Custom Bounds",
		"Draw OcTree Bounds",
		"LOD Debug Colors",
		"Buoyancy Float Points",
		"Show Joints",
		"CSM Cascade Colors"
	};
	static const char* kOceanViews[] = {
		"Off", "Foam Mask", "Displacement Heatmap", "Ring Wireframe"
	};
	static const char* kPostFxViews[] = { "Off", "SSAO View", "SSR View" };
	static const char* kClusterViews[] = { "Off", "Cluster Grid", "Cluster Light Count" };
	static const char* kGeometryClusterViews[] = { "Off", "Cluster LOD", "Cluster ID" };
	static const char* kSkyViews[] = { "Off", "Cloud Step Count", "Cloud Transmittance" };
	static const char* kGIViews[] = { "Off", "Level", "Validity", "Retries", "Weights", "Bricks",
		"Probe SH", "Original Validity", "Dilated Validity", "Sky Visibility" };

	// Preview: the active pieces joined, or "(none)".
	std::string preview;
	constexpr int kOverlayRows = static_cast<int>(sizeof(overlayItems) / sizeof(overlayItems[0]));
	static_assert(kOverlayRows == sizeof(overlayState) / sizeof(overlayState[0]),
		"overlayState/overlayItems must stay in sync");
	{
		int overlayCount = 0;
		int firstOverlay = -1;
		for (int i = 0; i < kOverlayRows; ++i) {
			if (overlayState[i]) {
				++overlayCount;
				if (firstOverlay < 0) firstOverlay = i;
			}
		}
		std::vector<std::string> parts;
		if (overlayCount == 1) parts.push_back(overlayItems[firstOverlay]);
		else if (overlayCount > 1)
			parts.push_back(std::to_string(overlayCount) + " overlays");
		if (ocean_debug > 0 && !oceanNodes.empty())
			parts.push_back(std::string("Ocean: ") + kOceanViews[ocean_debug]);
		if (gi_debug > 0 && !giNodes.empty())
			parts.push_back(std::string("GI: ") + kGIViews[gi_debug]);
		if (postfx_view != 0)
			parts.push_back(kPostFxViews[postfx_view]);
		if (cluster_view != 0)
			parts.push_back(kClusterViews[cluster_view]);
		if (geometry_cluster_view != 0)
			parts.push_back(kGeometryClusterViews[geometry_cluster_view]);
		if (debug_xray && !parts.empty())
			parts.push_back("X-Ray");
		if (parts.empty()) preview = "(none)";
		for (size_t i = 0; i < parts.size(); ++i) {
			if (i > 0) preview += " + ";
			preview += parts[i];
		}
	}

	// HeightLargest: the popup fits all rows (no scrollbar when there is
	// room); every row uses DontClosePopups so the droplist only closes on
	// an outside click - debug sessions toggle several views at a time.
	ImGui::SetNextItemWidth(combo_w);
	if (ImGui::BeginCombo("##debug_views", preview.c_str(), ImGuiComboFlags_HeightLargest)) {
		for (int i = 0; i < kOverlayRows; ++i) {
			if (ImGui::Selectable(overlayItems[i], overlayState[i],
								  ImGuiSelectableFlags_DontClosePopups)) {
				overlayState[i] = !overlayState[i];
			}
		}
		if (ImGui::Selectable("X-Ray", debug_xray, ImGuiSelectableFlags_DontClosePopups))
			debug_xray = !debug_xray;
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Show 3D debug overlays through scene geometry.");
		ImGui::Separator();
		if (ImGui::BeginMenu("Ocean", !oceanNodes.empty())) {
			for (int i = 0; i < 4; ++i) {
				if (ImGui::Selectable(kOceanViews[i], ocean_debug == i,
									  ImGuiSelectableFlags_DontClosePopups)) {
					for (auto &n : oceanNodes)
						if (auto ocean = n->GetComponent<OceanComponent>())
							ocean->SetDebugView((unsigned int)i);
					ocean_debug = i;
				}
			}
			ImGui::EndMenu();
		}
		if (ImGui::BeginMenu("GI", !giNodes.empty())) {
			for (int i = 0; i < 10; ++i) {
				if (ImGui::Selectable(kGIViews[i], gi_debug == i,
									  ImGuiSelectableFlags_DontClosePopups)) {
					ConsoleFeatures::SetGIDebugMode(i);
					gi_debug = i;
				}
			}
			ImGui::EndMenu();
		}
		if (ImGui::BeginMenu("PostProcess")) {
			for (int i = 0; i < 3; ++i) {
				if (ImGui::Selectable(kPostFxViews[i], postfx_view == i,
									  ImGuiSelectableFlags_DontClosePopups))
					postfx_view = i;
			}
			ImGui::EndMenu();
		}
		if (ImGui::BeginMenu("Clusters")) {
			for (int i = 0; i < 3; ++i) {
				if (ImGui::Selectable(kClusterViews[i], cluster_view == i,
									  ImGuiSelectableFlags_DontClosePopups)) {
					// A backend without clustered support cannot show the
					// view; say so in the log instead of in the viewport.
					if (i != 0 && cluster_view != i && Pipeline::Active) {
						const char *diagnostic = Pipeline::Active->GetClusteredLightingDiagnostic();
						if (diagnostic[0] != '\0')
							FURYE << "Cluster debug view unavailable: " << diagnostic;
					}
					cluster_view = i;
				}
			}
			ImGui::EndMenu();
		}
		if (ImGui::BeginMenu("Geometry Clusters")) {
			for (int i = 0; i < 3; ++i) {
				if (ImGui::Selectable(kGeometryClusterViews[i], geometry_cluster_view == i,
									  ImGuiSelectableFlags_DontClosePopups)) {
					if (i != 0 && geometry_cluster_view != i) {
						auto settings = Scene::Active ? Scene::Active->GetRenderSettings() : nullptr;
						if (!settings || !settings->IsClusterLodEnabled()) {
							FURYW << "Cluster debug view unavailable: cluster rendering is disabled";
						} else if (GRHIDevice && (!GRHIDevice->GetCapabilities().SupportsCompute
							|| !GRHIDevice->GetCapabilities().SupportsSSBO)) {
							FURYW << "Cluster debug view unavailable: compute or storage buffers are unsupported";
						} else if (GRHIDevice && (!GRHIDevice->GetCapabilities().SupportsMultiDrawIndirect
							|| !GRHIDevice->GetCapabilities().SupportsIndirectFirstInstance
							|| !GRHIDevice->GetCapabilities().SupportsIndirectCount)) {
							FURYW << "Cluster debug view unavailable: indirect execution or per-draw IDs are unsupported";
						}
					}
					geometry_cluster_view = i;
				}
			}
			ImGui::EndMenu();
		}
		if (ImGui::BeginMenu("Sky", !skyNodes.empty())) {
			for (int i = 0; i < 3; ++i) {
				if (ImGui::Selectable(kSkyViews[i], sky_debug == i,
									  ImGuiSelectableFlags_DontClosePopups)) {
					for (auto &n : skyNodes) {
						if (auto sky = n->GetComponent<SkyAtmosphere>()) {
							sky->SetCloudDebugMode(i);
							Editor::MarkSceneDirty();
						}
					}
				}
			}
			ImGui::EndMenu();
		}
		ImGui::EndCombo();
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Debug views: overlay rows are toggles; Ocean and\n"
						  "PostProcess submenus are single-select views.");

	if (overlayState[0] != overlay_show_grid)
		SetEditorCVarValue("r.debug.grid", overlayState[0] ? "1" : "0");
	ConsoleFeatures::SetDebugSwitch(PipelineSwitch::LIGHT_BOUNDS, overlayState[1]);
	ConsoleFeatures::SetDebugSwitch(PipelineSwitch::MESH_BOUNDS, overlayState[2]);
	ConsoleFeatures::SetDebugSwitch(PipelineSwitch::CUSTOM_BOUNDS, overlayState[3]);
	ConsoleFeatures::SetDebugSwitch(PipelineSwitch::OCTREE_BOUNDS, overlayState[4]);
	ConsoleFeatures::SetDebugSwitch(PipelineSwitch::LOD_DEBUG_COLORS, overlayState[5]);
	ConsoleFeatures::SetDebugSwitch(PipelineSwitch::BUOYANCY_DEBUG, overlayState[6]);
	ConsoleFeatures::SetDebugSwitch(PipelineSwitch::DEBUG_XRAY, debug_xray);
	ConsoleFeatures::SetJointDebug(overlayState[7]);
	ConsoleFeatures::SetDebugSwitch(PipelineSwitch::CSM_DEBUG_COLORS, overlayState[8]);

	if (Pipeline::Active) {
		Pipeline::Active->SetSwitch(PipelineSwitch::EDITOR_GRID, ConsoleFeatures::GetEditorGrid());
		Pipeline::Active->SetSwitch(PipelineSwitch::DEBUG_XRAY, ConsoleFeatures::GetDebugSwitch(PipelineSwitch::DEBUG_XRAY));
		Pipeline::Active->SetSwitch(PipelineSwitch::LIGHT_BOUNDS, ConsoleFeatures::GetDebugSwitch(PipelineSwitch::LIGHT_BOUNDS));
		Pipeline::Active->SetSwitch(PipelineSwitch::MESH_BOUNDS, ConsoleFeatures::GetDebugSwitch(PipelineSwitch::MESH_BOUNDS));
		Pipeline::Active->SetSwitch(PipelineSwitch::CUSTOM_BOUNDS, ConsoleFeatures::GetDebugSwitch(PipelineSwitch::CUSTOM_BOUNDS));
		Pipeline::Active->SetSwitch(PipelineSwitch::OCTREE_BOUNDS, ConsoleFeatures::GetDebugSwitch(PipelineSwitch::OCTREE_BOUNDS));
		Pipeline::Active->SetSwitch(PipelineSwitch::LOD_DEBUG_COLORS, ConsoleFeatures::GetDebugSwitch(PipelineSwitch::LOD_DEBUG_COLORS));
		Pipeline::Active->SetSwitch(PipelineSwitch::BUOYANCY_DEBUG, ConsoleFeatures::GetDebugSwitch(PipelineSwitch::BUOYANCY_DEBUG));
		Pipeline::Active->SetSwitch(PipelineSwitch::CSM_DEBUG_COLORS, ConsoleFeatures::GetDebugSwitch(PipelineSwitch::CSM_DEBUG_COLORS));
		Pipeline::Active->SetSwitch(PipelineSwitch::SSAO_VIEW, postfx_view == 1);
		Pipeline::Active->SetSwitch(PipelineSwitch::SSR_VIEW, postfx_view == 2);
		Pipeline::Active->SetSwitch(PipelineSwitch::CLUSTER_GRID_VIEW, cluster_view == 1);
		Pipeline::Active->SetSwitch(PipelineSwitch::CLUSTER_LIGHT_COUNT_VIEW, cluster_view == 2);
		Pipeline::Active->SetSwitch(PipelineSwitch::CLUSTER_LOD_VIEW, geometry_cluster_view == 1);
		Pipeline::Active->SetSwitch(PipelineSwitch::CLUSTER_ID_VIEW, geometry_cluster_view == 2);
		if (cluster_view == 2 && Pipeline::Active->GetClusteredLightingDiagnostic()[0] == '\0') {
			ImGui::TextDisabled("Max lights/cluster: %d; overflow: %d",
				Pipeline::Active->GetClusterMaxLightCount(), Pipeline::Active->GetClusterOverflowCount());
		}
	}
}

// Persists across frames and is resized as the window resizes.
static RenderTarget::Ptr g_ViewportRenderTarget;

void ReleaseViewportRenderTarget() {
	g_ViewportRenderTarget.reset();
}

void RenderViewportWindow(bool* open) {
	if (!g_ViewportRenderTarget) g_ViewportRenderTarget = RenderTarget::Create("EditorViewport");

	ImGui::SetNextWindowSize(ImVec2(800, 600), ImGuiCond_FirstUseEver);
	// NoNavFocus: clicking the viewport must NOT steal keyboard focus,
	// otherwise WantCaptureKeyboard goes true and the WASD camera-move
	// (gated on `not WantCaptureKeyboard` in Editor.lua) stops working
	// while the user drag-rotates over the viewport.
	if (!ImGui::Begin(Icons::Title("Viewport", EIcon::Eye), open,
					  ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNavFocus)) {
		// Collapsed: no content rect. Mark not visible so gizmo +
		// picking no-op, and clear the pipeline RT so the scene
		// doesn't render into a stale target.
		g_ViewportVisible = false;
		g_ViewportContentSize = ImVec2(0, 0);
		if (Pipeline::Active)
			Pipeline::Active->SetRenderTarget(nullptr);
		ImGui::End();
		return;
	}

	// Top toolbar (gizmo + debug overlays) -- consumes one line, so
	// the scene rect captured below already excludes the bar.
	RenderViewportToolbar();

	const ImVec2 avail = ImGui::GetContentRegionAvail();
	const ImVec2 pos = ImGui::GetCursorScreenPos();

	// Capture the content rect for the gizmo + picking regardless
	// of whether we have a usable size this frame.
	g_ViewportContentMin = pos;
	g_ViewportContentSize = avail;
	g_ViewportHovered = ImGui::IsWindowHovered();

	if (avail.x > 0.0f && avail.y > 0.0f && Pipeline::Active) {
		const int w = static_cast<int>(avail.x);
		const int h = static_cast<int>(avail.y);

		// Resize the RT to the content rect (no-op if unchanged).
		// If the RT fails to allocate (e.g. FBO incomplete), skip
		// the image this frame rather than crash on a null texture.
		if (!g_ViewportRenderTarget->Resize(w, h)) {
			g_ViewportVisible = false;
			if (Pipeline::Active)
				Pipeline::Active->SetRenderTarget(nullptr);
			ImGui::End();
			return;
		}

		// Hand the RT to the pipeline so the next Execute renders
		// the 3D scene into it (see Pass::Bind's RT override).
		Pipeline::Active->SetRenderTarget(g_ViewportRenderTarget.get());

		// Re-derive the camera aspect from the content rect so the
		// scene isn't stretched when the window is resized. FOV /
		// near / far are preserved. SetAspect (unlike PerspectiveFov)
		// preserves the frustum's world transform so culling keeps
		// working -- the camera node owns that transform.
		if (auto camNode = Pipeline::Active->GetCurrentCamera()) {
			if (auto cam = camNode->GetComponent<Camera>()) {
				const float aspect = static_cast<float>(w) / static_cast<float>(h);
				cam->SetAspect(aspect);
			}
		}

		g_ViewportVisible = true;

		// Present the RT's color texture -- or the buffer debug view
		// (SSAO/SSR) while one is active. The texture is sampled
		// during Gui::Render (after Pipeline::Execute has written
		// this frame's scene into it), so there's no one-frame lag.
		ImTextureID tex = (ImTextureID)(intptr_t)g_ViewportRenderTarget->GetColorTexture()->GetID();
		Gui::RetainTextureForNextSnapshot(g_ViewportRenderTarget->GetColorTexture());
		if (auto dbg = Pipeline::Active->GetDebugViewTexture()) {
			Gui::RetainTextureForNextSnapshot(dbg);
			tex = (ImTextureID)(intptr_t)dbg->GetID();
		}
		ImGui::Image(tex, avail, ImVec2(0, 1), ImVec2(1, 0));

		// Render the TRS gizmo into the Viewport window's own draw
		// list, on top of the image. RenderGizmo uses
		// ImGui::GetWindowDrawList() (this window) so the gizmo
		// composites over the viewport rather than being hidden
		// behind the docked window.
		RenderGizmo(pos, avail);

		// Joint-skeleton debug overlay (toggled from the debug menu).
		// Projects each joint's world position through the active
		// camera and draws a line/marker on top of the viewport
		// image so we can see how the skeleton is posed.
		RenderJointDebugOverlay(pos, avail);

		// LOD tier bucket counts, while the LOD debug view is on.
		RenderLodBucketOverlay(pos, avail);
	} else {
		g_ViewportVisible = false;
		if (Pipeline::Active)
			Pipeline::Active->SetRenderTarget(nullptr);
	}

	ImGui::End();
}

#if WITH_DBG_OVERLAY
// LOD tier bucket readout for the LOD_DEBUG_COLORS view: per-tier
// instance counts summed across every InstancedMeshRender in the scene
// (the tint shows WHERE each tier is; this shows HOW MANY). Batches are
// last frame's HISM buckets, rebuilt per frame by the pipeline.
void RenderLodBucketOverlay(const ImVec2& origin, const ImVec2& size)
{
	if (!Pipeline::Active ||
		!Pipeline::Active->IsSwitchOn(PipelineSwitch::LOD_DEBUG_COLORS))
		return;
	if (!Scene::Active) return;

	std::map<unsigned int, size_t> tierCounts; // tier -> visible instances
	std::map<unsigned int, bool> tierBillboard;	size_t total = 0;
	std::function<void(const SceneNode::Ptr&)> walk =
		[&](const SceneNode::Ptr& node) {
			if (!node) return;
			if (auto imr = node->GetComponent<InstancedMeshRender>()) {
				for (const auto& batch : imr->GetBatches()) {
					tierCounts[batch.LodTier] += batch.WorldMatrices.size();
					tierBillboard[batch.LodTier] = batch.Billboard;
					total += batch.WorldMatrices.size();
				}
			}
			for (unsigned int i = 0; i < node->GetChildCount(); ++i)
				walk(node->GetChildAt(i));
		};
	walk(Scene::Active->GetRootNode());
	if (tierCounts.empty()) return;

	ImDrawList* drawList = ImGui::GetWindowDrawList();
	const float lineH = ImGui::GetTextLineHeight();
	const float w = 190.0f;
	const float h = lineH * (tierCounts.size() + 1) + 12.0f;
	ImVec2 base(origin.x + 8.0f, origin.y + 8.0f);
	drawList->AddRectFilled(base, ImVec2(base.x + w, base.y + h), IM_COL32(0, 0, 0, 140), 4.0f);
	ImVec2 tp(base.x + 8.0f, base.y + 6.0f);
	char line[64];
	std::snprintf(line, sizeof(line), "instances: %zu", total);
	drawList->AddText(tp, IM_COL32(220, 220, 220, 255), line);
	tp.y += lineH;
	for (const auto& kv : tierCounts) {
		Color c = GetLodDebugColor(kv.first);
		std::snprintf(line, sizeof(line), "LOD %u%s: %zu",
			kv.first, tierBillboard[kv.first] ? " (billboard)" : "", kv.second);
		drawList->AddText(tp, IM_COL32((int)(c.r * 255), (int)(c.g * 255), (int)(c.b * 255), 255), line);
		tp.y += lineH;
	}
}
#else
void RenderLodBucketOverlay(const ImVec2&, const ImVec2&) {}
#endif

// Public wrappers for the Edit menu (called from Editor.cpp).

void DeleteSelectedSceneNode() {
	if (g_SelectedSceneNode) DoDelete(g_SelectedSceneNode);
}

void DuplicateSelectedSceneNode() {
	if (g_SelectedSceneNode) DoDuplicate(g_SelectedSceneNode);
}

void AddChildToSelectedSceneNode() {
	if (g_SelectedSceneNode) DoAddChild(g_SelectedSceneNode);
}
} // namespace Editor
} // namespace fury

#endif // WITH_EDITOR
