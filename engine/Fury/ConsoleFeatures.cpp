#include "ConsoleFeatures.h"

#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

#include "ConsoleManager.h"
#include "ConfigLayers.h"
#include "AssetStreamingRuntime.h"
#include "Engine.h"
#include "FileUtil.h"
#include "GpuCapture.h"
#include "PostProcessRegistry.h"
#include "RenderSettings.h"
#include "RHI/RHIBackend.h"
#include "RuntimeDiagnostics.h"
#include "Scene.h"
#include "Uniform.h"

namespace fury
{
	namespace ConsoleFeatures
	{
		namespace
		{
			std::array<bool, static_cast<size_t>(PipelineSwitch::LENGTH)> s_DebugSwitches = {};
			const bool s_FeatureBootstrapAssigned = [] {
				ConsoleManager::SetFeatureBootstrap(ConsoleFeatures::EnsureRegistered);
				return true;
			}();
			bool s_EditorGrid = true;
			bool s_JointDebug = false;
			bool s_GIEnabled = true;
			bool s_GISkyOcclusion = true;
			bool s_GISkyOcclusionActive = false;
			int s_GIDebugMode = 0;
			bool s_GIDebugModeActive = false;

			int DebugIndex(PipelineSwitch key)
			{
				switch (key)
				{
				case PipelineSwitch::LIGHT_BOUNDS: return 0;
				case PipelineSwitch::MESH_BOUNDS: return 1;
				case PipelineSwitch::CUSTOM_BOUNDS: return 2;
				case PipelineSwitch::OCTREE_BOUNDS: return 3;
				case PipelineSwitch::LOD_DEBUG_COLORS: return 4;
				case PipelineSwitch::BUOYANCY_DEBUG: return 5;
				case PipelineSwitch::DEBUG_XRAY: return 6;
				case PipelineSwitch::CSM_DEBUG_COLORS: return 7;
				default: return -1;
				}
			}

			std::atomic<int> s_BatchDepth{ 0 };

			// Scene render state: the active scene's, or a process-wide
			// fallback while no scene is active.
			std::shared_ptr<RenderSettings> Settings()
			{
				if (Scene::Active) return Scene::Active->GetRenderSettings();
				static std::shared_ptr<RenderSettings> fallback = std::make_shared<RenderSettings>();
				return fallback;
			}

			bool PushToPipeline()
			{
				return Pipeline::Active != nullptr && s_BatchDepth.load() == 0;
			}

			template<typename T>
			using Accessor = ConsoleVariableAccessor<T>;

			template<typename T>
			void AddAccessor(std::vector<std::unique_ptr<ConsoleRegistration>>& entries, const std::string& name,
				typename Accessor<T>::Getter getter, typename Accessor<T>::Setter setter, const T& default_value,
				const std::string& help, const std::string& group, typename Accessor<T>::Validator validator = {})
			{
				entries.push_back(std::make_unique<Accessor<T>>(name, std::move(getter), std::move(setter),
					default_value, help, group, ConsoleFlags::Runtime, nullptr, std::move(validator)));
			}

			void AddRenderVariables(std::vector<std::unique_ptr<ConsoleRegistration>>& entries)
			{
				entries.push_back(std::make_unique<ConsoleStartupReadOnlyVariable<std::string>>("r.rhi", "opengl",
					"RHI backend for startup; restart required", "render", nullptr,
					[](const std::string& value, std::string& error) {
						RHIBackend backend;
						if (RHI::BackendFromString(value, backend) && RHI::IsBackendSupported(backend) &&
							RHI::BackendToString(backend) == ConsoleManager::CanonicalName(value)) return true;
						error = "r.rhi must name a supported backend: opengl, vulkan, metal, or webgpu where available";
						return false;
					}));
				entries.push_back(std::make_unique<ConsoleStartupReadOnlyVariable<bool>>("r.renderThread", true,
					"Enable the render thread for startup; restart required", "render", nullptr));

				AddAccessor<bool>(entries, "r.csm",
					[](bool& value, std::string&) { value = Settings()->IsCascadedShadowMap(); return true; },
					[](const bool& value, std::string& error) { return SetCascadedShadowMap(value, error); }, true,
					"Enable cascaded shadow maps", "shadow");
				AddAccessor<int>(entries, "r.csm.split",
					[](int& value, std::string&) { value = Settings()->GetCsmSplitCount(); return true; },
					[](const int& value, std::string&) { Settings()->SetCsmSplitCount(value); return true; }, 4,
					"Active cascade count", "shadow", [](const int& value, std::string& error) {
						if (value >= 1 && value <= 4) return true; error = "r.csm.split must be in 1..4"; return false;
					});
				AddAccessor<float>(entries, "r.csm.splitBlend",
					[](float& value, std::string&) { value = Settings()->GetCsmSplitBlend(); return true; },
					[](const float& value, std::string&) { Settings()->SetCsmSplitBlend(value); return true; }, 0.7f,
					"Blend linear and logarithmic cascade splits", "shadow", [](const float& value, std::string& error) {
						if (value >= 0.0f && value <= 1.0f) return true; error = "r.csm.splitBlend must be in 0..1"; return false;
					});
				AddAccessor<int>(entries, "r.csm.mapSize",
					[](int& value, std::string&) { value = Settings()->GetCsmMapSize(); return true; },
					[](const int& value, std::string&) { Settings()->SetCsmMapSize(value); return true; }, 2048,
					"Cascade depth map resolution", "shadow", [](const int& value, std::string& error) {
						if (value == 512 || value == 1024 || value == 2048 || value == 4096) return true;
						error = "r.csm.mapSize must be 512, 1024, 2048, or 4096"; return false;
					});
				AddAccessor<float>(entries, "r.csm.far",
					[](float& value, std::string&) { value = Settings()->GetShadowFar(); return true; },
					[](const float& value, std::string&) { Settings()->SetShadowFar(value); return true; }, 20000.0f,
					"Shadow distance in cm; zero uses the camera far plane", "shadow", [](const float& value, std::string& error) {
						if (value >= 0.0f) return true; error = "r.csm.far must be non-negative"; return false;
					});
				AddAccessor<int>(entries, "r.shadow.maxPoint",
					[](int& value, std::string&) { value = Settings()->GetShadowMaxPoint(); return true; },
					[](const int& value, std::string&) { Settings()->SetShadowMaxPoint(value); return true; }, 4,
					"Shadow-casting point lights per frame", "shadow", [](const int& value, std::string& error) {
						if (value >= 0 && value <= 16) return true; error = "r.shadow.maxPoint must be in 0..16"; return false;
					});
				AddAccessor<int>(entries, "r.shadow.maxSpot",
					[](int& value, std::string&) { value = Settings()->GetShadowMaxSpot(); return true; },
					[](const int& value, std::string&) { Settings()->SetShadowMaxSpot(value); return true; }, 4,
					"Shadow-casting spot lights per frame", "shadow", [](const int& value, std::string& error) {
						if (value >= 0 && value <= 16) return true; error = "r.shadow.maxSpot must be in 0..16"; return false;
					});
				AddAccessor<std::string>(entries, "r.shadow.dominantLight",
					[](std::string& value, std::string&) { value = Settings()->GetShadowDominantLight(); return true; },
					[](const std::string& value, std::string&) { Settings()->SetShadowDominantLight(value); return true; }, "",
					"Node name of the directional light that casts shadows; empty selects by intensity", "shadow");
				AddAccessor<bool>(entries, "r.shadow.mega",
					[](bool& value, std::string&) { value = Settings()->IsShadowMega(); return true; },
					[](const bool& value, std::string&) { Settings()->SetShadowMega(value); return true; }, true,
					"Render local-light shadows into one atlas", "shadow");
				AddAccessor<int>(entries, "r.shadow.atlasSize",
					[](int& value, std::string&) { value = Settings()->GetShadowAtlasSize(); return true; },
					[](const int& value, std::string&) { Settings()->SetShadowAtlasSize(value); return true; }, 4096,
					"Shadow atlas edge in texels", "shadow", [](const int& value, std::string& error) {
						if (value == 1024 || value == 2048 || value == 4096) return true;
						error = "r.shadow.atlasSize must be 1024, 2048, or 4096"; return false;
					});
				AddAccessor<int>(entries, "r.shadow.updateInterval",
					[](int& value, std::string&) { value = Settings()->GetShadowUpdateInterval(); return true; },
					[](const int& value, std::string&) { Settings()->SetShadowUpdateInterval(value); return true; }, 8,
					"Frames between scheduled shadow tile refreshes; 0 refreshes every frame", "shadow",
					[](const int& value, std::string& error) {
						if (value >= 0 && value <= 64) return true; error = "r.shadow.updateInterval must be in 0..64"; return false;
					});
				AddAccessor<bool>(entries, "r.hdr",
					[](bool& value, std::string&) { value = Settings()->IsHDR(); return true; },
					[](const bool& value, std::string& error) { return SetHDR(value, error); }, false,
					"Enable HDR targets and ACES tonemapping", "render");
				AddAccessor<bool>(entries, "r.clustered",
					[](bool& value, std::string&) { value = Settings()->IsClusteredLighting(); return true; },
					[](const bool& value, std::string&) {
						Settings()->SetClusteredLighting(value);
						if (PushToPipeline()) Pipeline::Active->SetSwitch(PipelineSwitch::CLUSTERED_LIGHTING, value);
						return true;
					}, false, "Enable clustered lighting", "render");
				AddAccessor<bool>(entries, "r.clusterLod",
					[](bool& value, std::string&) { value = Settings()->IsClusterLodEnabled(); return true; },
					[](const bool& value, std::string&) { Settings()->SetClusterLodEnabled(value); return true; }, false,
					"Enable GPU cluster LOD rendering", "render");
				AddAccessor<float>(entries, "r.clusterLod.error",
					[](float& value, std::string&) { value = Settings()->GetClusterLodScreenError(); return true; },
					[](const float& value, std::string&) { Settings()->SetClusterLodScreenError(value); return true; }, 1.0f,
					"Cluster LOD screen-space error threshold", "render", [](const float& value, std::string& error) {
						if (value >= 0.0001f && value <= 64.0f) return true; error = "r.clusterLod.error must be in 0.0001..64"; return false;
					});
				AddAccessor<bool>(entries, "r.visibility",
					[](bool& value, std::string&) { value = Settings()->IsVisibilityBufferEnabled(); return true; },
					[](const bool& value, std::string&) { Settings()->SetVisibilityBufferEnabled(value); return true; }, false,
					"Enable visibility-buffer rendering", "render");
				AddAccessor<float>(entries, "r.visibility.threshold",
					[](float& value, std::string&) { value = Settings()->GetVisibilitySoftwareThreshold(); return true; },
					[](const float& value, std::string&) { Settings()->SetVisibilitySoftwareThreshold(value); return true; }, 64.0f,
					"Software visibility small-triangle threshold in pixels", "render", [](const float& value, std::string& error) {
						if (value >= 1.0f) return true; error = "r.visibility.threshold must be at least 1"; return false;
					});
				AddAccessor<bool>(entries, "r.vegetation.prez",
					[](bool& value, std::string&) { value = Settings()->IsVegetationPreZ(); return true; },
					[](const bool& value, std::string&) {
						Settings()->SetVegetationPreZ(value);
						if (PushToPipeline()) Pipeline::Active->SetSwitch(PipelineSwitch::VEGETATION_PREZ, value);
						return true;
					}, true, "Enable the vegetation depth pre-pass", "render");
				AddAccessor<bool>(entries, "r.tracy",
					[](bool& value, std::string&) { value = Engine::IsTracyEnabled(); return true; },
					[](const bool& value, std::string&) { Engine::SetTracyEnabled(value); return true; }, true,
					"Enable Tracy profiler collection", "render");
			}

			void AddDebugVariables(std::vector<std::unique_ptr<ConsoleRegistration>>& entries)
			{
				struct Item { const char* name; PipelineSwitch key; const char* help; };
				const Item items[] = {
					{ "r.debug.lightBounds", PipelineSwitch::LIGHT_BOUNDS, "Draw light bounds" },
					{ "r.debug.meshBounds", PipelineSwitch::MESH_BOUNDS, "Draw mesh bounds" },
					{ "r.debug.customBounds", PipelineSwitch::CUSTOM_BOUNDS, "Draw custom bounds" },
					{ "r.debug.octreeBounds", PipelineSwitch::OCTREE_BOUNDS, "Draw octree bounds" },
					{ "r.debug.lodColors", PipelineSwitch::LOD_DEBUG_COLORS, "Tint meshes by LOD" },
					{ "r.debug.buoyancy", PipelineSwitch::BUOYANCY_DEBUG, "Draw buoyancy float points" },
					{ "r.debug.xray", PipelineSwitch::DEBUG_XRAY, "Draw debug overlays through geometry" },
					{ "r.debug.csmColors", PipelineSwitch::CSM_DEBUG_COLORS, "Color CSM cascades" }
				};
				for (const Item& item : items)
					AddAccessor<bool>(entries, item.name,
						[item](bool& value, std::string&) { value = GetDebugSwitch(item.key); return true; },
						[item](const bool& value, std::string& error) { if (!SetDebugSwitch(item.key, value)) { error = "debug switch is unavailable"; return false; } return true; },
						false, item.help, "debug");
				AddAccessor<bool>(entries, "r.debug.grid",
					[](bool& value, std::string&) { value = GetEditorGrid(); return true; },
					[](const bool& value, std::string&) { SetEditorGrid(value); return true; }, true,
					"Show the editor reference grid", "debug");
				AddAccessor<bool>(entries, "r.debug.joints",
					[](bool& value, std::string&) { value = GetJointDebug(); return true; },
					[](const bool& value, std::string&) { SetJointDebug(value); return true; }, false,
					"Draw joint skeletons of skinned meshes in the editor viewport", "debug");
			}

			bool SetStreamingValue(const std::string& option, const std::string& value, std::string& error)
			{
				AssetStreamingConfig config = AssetStreamingRuntime::Configuration();
				if (!SetAssetStreamingOption(config, option, value, error)) return false;
				return AssetStreamingRuntime::ApplyConfiguration(config, error);
			}

			void AddStreamingVariables(std::vector<std::unique_ptr<ConsoleRegistration>>& entries)
			{
				AddAccessor<bool>(entries, "r.streaming",
					[](bool& value, std::string&) { value = AssetStreamingRuntime::Configuration().enabled; return true; },
					[](const bool& value, std::string& error) { return SetStreamingValue("streaming", value ? "1" : "0", error); }, true,
					"Enable asynchronous texture and mesh streaming", "streaming");
				AddAccessor<bool>(entries, "r.streaming.pause",
					[](bool& value, std::string&) { auto manager = AssetStreamingRuntime::Manager(); value = manager && manager->Paused(); return true; },
					[](const bool& value, std::string& error) {
						auto manager = AssetStreamingRuntime::Manager();
						if (manager) { if (value) manager->Pause(); else manager->Resume(); }
						else if (value) { error = "streaming manager is unavailable"; return false; }
						return true;
					}, false,
					"Pause streaming promotion and eviction", "streaming");
				AddAccessor<bool>(entries, "r.streaming.forceFullDetail",
					[](bool& value, std::string&) { auto manager = AssetStreamingRuntime::Manager(); value = manager && manager->FullDetailForced(); return true; },
					[](const bool& value, std::string& error) {
						if (auto manager = AssetStreamingRuntime::Manager()) manager->ForceFullDetail(value);
						else if (value) { error = "streaming manager is unavailable"; return false; }
						return true;
					}, false,
					"Force the finest streaming detail", "streaming");
				AddAccessor<bool>(entries, "r.streaming.separatePools",
					[](bool& value, std::string&) { value = AssetStreamingRuntime::Configuration().separate_pools; return true; },
					[](const bool& value, std::string& error) { return SetStreamingValue("streaming_separate_pools", value ? "1" : "0", error); }, false,
					"Use separate texture and mesh pool budgets", "streaming");
				AddAccessor<int>(entries, "r.streaming.poolMiB",
					[](int& value, std::string&) { value = static_cast<int>(AssetStreamingRuntime::Configuration().pool_mib); return true; },
					[](const int& value, std::string& error) { return SetStreamingValue("streaming_pool_mib", std::to_string(value), error); }, 512,
					"Shared streaming pool size in MiB", "streaming", [](const int& value, std::string& error) {
						if (value > 0) return true; error = "r.streaming.poolMiB must be positive"; return false;
					});
				AddAccessor<int>(entries, "r.streaming.texturePoolMiB",
					[](int& value, std::string&) { value = static_cast<int>(AssetStreamingRuntime::Configuration().texture_pool_mib); return true; },
					[](const int& value, std::string& error) { return SetStreamingValue("streaming_texture_pool_mib", std::to_string(value), error); }, 256,
					"Texture streaming pool size in MiB", "streaming", [](const int& value, std::string& error) {
						if (value > 0) return true; error = "r.streaming.texturePoolMiB must be positive"; return false;
					});
				AddAccessor<int>(entries, "r.streaming.meshPoolMiB",
					[](int& value, std::string&) { value = static_cast<int>(AssetStreamingRuntime::Configuration().mesh_pool_mib); return true; },
					[](const int& value, std::string& error) { return SetStreamingValue("streaming_mesh_pool_mib", std::to_string(value), error); }, 256,
					"Mesh streaming pool size in MiB", "streaming", [](const int& value, std::string& error) {
						if (value > 0) return true; error = "r.streaming.meshPoolMiB must be positive"; return false;
					});
				AddAccessor<float>(entries, "r.streaming.promote",
					[](float& value, std::string&) { value = AssetStreamingRuntime::Configuration().promote_threshold; return true; },
					[](const float& value, std::string& error) { return SetStreamingValue("streaming_promote_threshold", ConsoleTypeTraits<float>::ToString(value), error); }, 0.65f,
					"Streaming promotion demand threshold", "streaming", [](const float& value, std::string& error) {
						if (value >= 0.0f && value <= 1.0f) return true; error = "r.streaming.promote must be in 0..1"; return false;
					});
				AddAccessor<float>(entries, "r.streaming.evict",
					[](float& value, std::string&) { value = AssetStreamingRuntime::Configuration().evict_threshold; return true; },
					[](const float& value, std::string& error) { return SetStreamingValue("streaming_evict_threshold", ConsoleTypeTraits<float>::ToString(value), error); }, 0.2f,
					"Streaming eviction demand threshold", "streaming", [](const float& value, std::string& error) {
						if (value >= 0.0f && value <= 1.0f) return true; error = "r.streaming.evict must be in 0..1"; return false;
					});
				AddAccessor<float>(entries, "r.streaming.dwell",
					[](float& value, std::string&) { value = AssetStreamingRuntime::Configuration().dwell_seconds; return true; },
					[](const float& value, std::string& error) { return SetStreamingValue("streaming_dwell_seconds", ConsoleTypeTraits<float>::ToString(value), error); }, 2.0f,
					"Streaming promotion dwell in seconds", "streaming", [](const float& value, std::string& error) {
						if (value >= 0.0f) return true; error = "r.streaming.dwell must be non-negative"; return false;
					});
				AddAccessor<float>(entries, "r.streaming.hiddenGrace",
					[](float& value, std::string&) { value = AssetStreamingRuntime::Configuration().hidden_grace_seconds; return true; },
					[](const float& value, std::string& error) { return SetStreamingValue("streaming_hidden_grace_seconds", ConsoleTypeTraits<float>::ToString(value), error); }, 10.0f,
					"Hidden asset eviction grace in seconds", "streaming", [](const float& value, std::string& error) {
						if (value >= 0.0f) return true; error = "r.streaming.hiddenGrace must be non-negative"; return false;
					});
			}

			ConsoleResult StreamingFlushCommand(const std::vector<std::string>& args)
			{
				if (args.size() > 1) return ConsoleResult::Error("usage: r.streaming.flush [0|1]");
				bool fullDetail = false;
				if (!args.empty() && !ConsoleTypeTraits<bool>::FromString(args[0], fullDetail))
					return ConsoleResult::Error("r.streaming.flush expects 0 or 1");
				if (!AssetStreamingRuntime::Manager()) return ConsoleResult::Error("streaming manager is unavailable");
				AssetStreamingRuntime::Flush(fullDetail);
				return ConsoleResult::Success("streaming flush complete");
			}

			void AddGIVariables(std::vector<std::unique_ptr<ConsoleRegistration>>& entries)
			{
				AddAccessor<bool>(entries, "r.gi",
					[](bool& value, std::string&) { value = GIEnabled(); return true; },
					[](const bool& value, std::string&) { SetGIEnabled(value); return true; }, true,
					"Enable adaptive-probe GI without changing scene data", "gi");
				AddAccessor<bool>(entries, "r.gi.skyOcclusion",
					[](bool& value, std::string&) { value = GISkyOcclusion(); return true; },
					[](const bool& value, std::string&) { SetGISkyOcclusion(value); return true; }, true,
					"Override probe sky occlusion without changing scene data", "gi");
				AddAccessor<int>(entries, "r.gi.debug",
					[](int& value, std::string&) { value = GIDebugMode(); return true; },
					[](const int& value, std::string&) { SetGIDebugMode(value); return true; }, 0,
					"Override probe debug mode; zero disables debug display", "gi", [](const int& value, std::string& error) {
						if (value >= 0 && value <= 9) return true; error = "r.gi.debug must be in 0..9"; return false;
					});
			}

			// Engine log levels in LogLevel order (EROR, WARN, INFO, DBUG).
			const char *const kLogLevelNames[] = { "EROR", "WARN", "INFO", "DBUG" };
			const char *const kLogLevelKeys[] = { "eror", "warn", "info", "dbug" };
			constexpr int kLogLevelCount = 4;
			constexpr int kLogFilterAll = (1 << kLogLevelCount) - 1;
			int s_LogFilterMask = kLogFilterAll;

			bool ParseLogFilter(const std::string& text, int& mask, std::string& error)
			{
				mask = 0;
				const std::string lower = ConsoleManager::CanonicalName(text);
				if (lower == "all") { mask = kLogFilterAll; return true; }
				if (lower == "none") return true;
				size_t start = 0;
				while (start <= lower.size())
				{
					const size_t end = lower.find(',', start);
					const std::string part = lower.substr(start, end == std::string::npos ? std::string::npos : end - start);
					const size_t first = part.find_first_not_of(" \t");
					const size_t last = part.find_last_not_of(" \t");
					const std::string name = first == std::string::npos ? std::string() : part.substr(first, last - first + 1);
					int index = -1;
					for (int i = 0; i < kLogLevelCount; ++i)
						if (name == kLogLevelKeys[i]) index = i;
					if (index < 0)
					{
						error = "log.filter must be all, none, or a comma-separated subset of EROR,WARN,INFO,DBUG";
						return false;
					}
					mask |= 1 << index;
					if (end == std::string::npos) break;
					start = end + 1;
				}
				return true;
			}

			std::string FormatLogFilter(int mask)
			{
				if (mask == kLogFilterAll) return "all";
				if (mask == 0) return "none";
				std::string text;
				for (int i = 0; i < kLogLevelCount; ++i)
				{
					if ((mask & (1 << i)) == 0) continue;
					if (!text.empty()) text += ',';
					text += kLogLevelNames[i];
				}
				return text;
			}

			void AddLogVariables(std::vector<std::unique_ptr<ConsoleRegistration>>& entries)
			{
				AddAccessor<std::string>(entries, "log.filter",
					[](std::string& value, std::string&) { value = FormatLogFilter(s_LogFilterMask); return true; },
					[](const std::string& value, std::string& error) {
						int mask = 0;
						if (!ParseLogFilter(value, mask, error)) return false;
						s_LogFilterMask = mask;
						return true;
					},
					"all", "Log levels to show: all, none, or a comma-separated subset of EROR,WARN,INFO,DBUG", "log");
			}

			RenderChainEntry* FindEffect(const std::string& name, std::string& error)
			{
				auto settings = Settings();
				if (!PostProcessRegistry::Get(name))
				{
					error = "postprocess effect '" + name + "' is not registered";
					return nullptr;
				}
				for (RenderChainEntry& entry : settings->GetChainMutable())
					if (entry.effectName == name) return &entry;
				error = "postprocess effect '" + name + "' is not in the active scene chain";
				return nullptr;
			}

			ConsoleResult EffectCommand(const std::vector<std::string>& args)
			{
				if (args.empty() || args.size() > 2) return ConsoleResult::Error("usage: r.effect <name> [0|1]");
				std::string error;
				RenderChainEntry* entry = FindEffect(args[0], error);
				if (!entry) return ConsoleResult::Error(error);
				if (args.size() == 2)
				{
					bool enabled = false;
					if (!ConsoleTypeTraits<bool>::FromString(args[1], enabled))
						return ConsoleResult::Error("r.effect expects 0, 1, false, or true");
					entry->enabled = enabled;
				}
				return ConsoleResult::Success(args[0] + " = " + (entry->enabled ? "1" : "0"));
			}

			bool ParseFloatList(const std::string& text, std::vector<float>& values, std::string& error)
			{
				values.clear();
				size_t start = 0;
				while (start <= text.size())
				{
					size_t end = text.find(',', start);
					std::string part = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
					float value = 0.0f;
					if (!ConsoleTypeTraits<float>::FromString(part, value))
					{
						error = "uniform value must be one to four finite comma-separated floats";
						return false;
					}
					values.push_back(value);
					if (end == std::string::npos) break;
					start = end + 1;
				}
				return !values.empty() && values.size() <= 4;
			}

			ConsoleResult EffectParamCommand(const std::vector<std::string>& args)
			{
				if (args.size() != 3) return ConsoleResult::Error("usage: r.effect.param <name> <uniform> <value>");
				std::string error;
				RenderChainEntry* entry = FindEffect(args[0], error);
				if (!entry) return ConsoleResult::Error(error);
				auto effect = PostProcessRegistry::Get(args[0]);
				UniformBase::Ptr declared = effect->GetUniform(args[1]);
				if (!declared) return ConsoleResult::Error("uniform '" + args[1] + "' is not registered for effect '" + args[0] + "'");
				std::vector<float> values;
				if (!ParseFloatList(args[2], values, error) || values.size() != declared->GetSize())
					return ConsoleResult::Error(error.empty() ? "uniform '" + args[1] + "' expects " + std::to_string(declared->GetSize()) + " float values" : error);
				switch (values.size())
				{
				case 1: entry->uniformOverrides[args[1]] = Uniform1f::Create({ values[0] }); break;
				case 2: entry->uniformOverrides[args[1]] = Uniform2f::Create({ values[0], values[1] }); break;
				case 3: entry->uniformOverrides[args[1]] = Uniform3f::Create({ values[0], values[1], values[2] }); break;
				case 4: entry->uniformOverrides[args[1]] = Uniform4f::Create({ values[0], values[1], values[2], values[3] }); break;
				}
				return ConsoleResult::Success(args[0] + "." + args[1] + " = " + args[2]);
			}

#if PLATFORM_EMSCRIPTEN
			ConsoleResult CaptureCommand(const std::vector<std::string>&) { return ConsoleResult::Error("GPU capture is host-only"); }
			ConsoleResult CaptureStatusCommand(const std::vector<std::string>&) { return ConsoleResult::Error("GPU capture is host-only"); }
			ConsoleResult CaptureStopCommand(const std::vector<std::string>&) { return ConsoleResult::Error("GPU capture is host-only"); }
			ConsoleResult CaptureOpenCommand(const std::vector<std::string>&) { return ConsoleResult::Error("GPU capture is host-only"); }
#else
			ConsoleResult CaptureCommand(const std::vector<std::string>& args)
			{
				if (args.size() > 1) return ConsoleResult::Error("usage: gpucapture [request-id]");
				auto* client = GpuCapture::Client();
				if (!client) return ConsoleResult::Error(GpuCaptureClient::LaunchGuidance());
				std::string error;
				if (!client->RequestCapture(args.empty() ? "" : args[0], error)) return ConsoleResult::Error(error);
				return ConsoleResult::Success("capture request '" + client->ActiveRequest() + "' published");
			}

			ConsoleResult CaptureStatusCommand(const std::vector<std::string>& args)
			{
				if (!args.empty()) return ConsoleResult::Error("usage: gpucapture.status");
				auto* client = GpuCapture::Client();
				if (!client) return ConsoleResult::Success("capture unavailable; " + GpuCaptureClient::LaunchGuidance());
				client->Poll();
				return ConsoleResult::Success(client->StatusText());
			}

			ConsoleResult CaptureStopCommand(const std::vector<std::string>& args)
			{
				if (!args.empty()) return ConsoleResult::Error("usage: gpucapture.stop");
				auto* client = GpuCapture::Client();
				if (!client) return ConsoleResult::Error(GpuCaptureClient::LaunchGuidance());
				std::string error;
				if (!client->Stop(error)) return ConsoleResult::Error(error);
				return ConsoleResult::Success("capture controller stop requested; Fury remains running");
			}

			ConsoleResult CaptureOpenCommand(const std::vector<std::string>& args)
			{
				if (args.size() > 1) return ConsoleResult::Error("usage: gpucapture.open [path]");
				auto* client = GpuCapture::Client();
				if (!client) return ConsoleResult::Error(GpuCaptureClient::LaunchGuidance());
				std::string error;
				if (!client->OpenCapture(args.empty() ? "" : args[0], error)) return ConsoleResult::Error(error);
				return ConsoleResult::Success("capture opened in gfxrecon-gui");
			}
#endif

			struct Registration
			{
				std::vector<std::unique_ptr<ConsoleRegistration>> entries;

				Registration()
				{
					AddRenderVariables(entries);
					AddDebugVariables(entries);
					AddStreamingVariables(entries);
					AddGIVariables(entries);
					AddLogVariables(entries);
					entries.push_back(std::make_unique<ConsoleCommand>("r.effect", "<name> [0|1]",
						"Get or toggle a registered postprocess chain effect", "postprocess", EffectCommand));
					entries.push_back(std::make_unique<ConsoleCommand>("r.effect.param", "<name> <uniform> <value>",
						"Override a registered postprocess uniform with one to four comma-separated floats", "postprocess", EffectParamCommand));
					entries.push_back(std::make_unique<ConsoleCommand>("r.streaming.flush", "[0|1]",
						"Flush pending streaming work; one forces full detail", "streaming", StreamingFlushCommand));
					entries.push_back(std::make_unique<ConsoleCommand>("gpucapture", "[request-id]",
						"Request a bounded capture in an armed gfxrecon session", "capture", CaptureCommand));
					entries.push_back(std::make_unique<ConsoleCommand>("gpucapture.status", "",
						"Show capture session state, artifact, and errors", "capture", CaptureStatusCommand));
					entries.push_back(std::make_unique<ConsoleCommand>("gpucapture.stop", "",
						"Stop the capture controller without closing Fury", "capture", CaptureStopCommand));
					entries.push_back(std::make_unique<ConsoleCommand>("gpucapture.open", "[path]",
						"Open a completed capture in gfxrecon-gui", "capture", CaptureOpenCommand));
				}
			};
		}

		void EnsureRegistered()
		{
			static Registration registration;
			(void)registration;
			Diagnostics::EnsureRegistered();
		}

		void BeginRenderStateBatch()
		{
			s_BatchDepth.fetch_add(1);
		}

		void EndRenderStateBatch()
		{
			if (s_BatchDepth.fetch_sub(1) != 1) return;
			auto& console = ConsoleManager::Instance();
			if (s_GISkyOcclusion && console.Find("r.gi.skyOcclusion")->LastSetBy() <= ConsoleSetBy::Base)
				s_GISkyOcclusionActive = false;
			if (s_GIDebugMode == 0 && console.Find("r.gi.debug")->LastSetBy() <= ConsoleSetBy::Base)
				s_GIDebugModeActive = false;
			if (!Pipeline::Active) return;
			auto settings = Settings();
			Pipeline::Active->SetHDRMode(settings->IsHDR());
			Pipeline::Active->SetSwitch(PipelineSwitch::CLUSTERED_LIGHTING, settings->IsClusteredLighting());
			Pipeline::Active->SetSwitch(PipelineSwitch::CASCADED_SHADOW_MAP, settings->IsCascadedShadowMap());
			Pipeline::Active->SetSwitch(PipelineSwitch::VEGETATION_PREZ, settings->IsVegetationPreZ());
		}

		bool SetCascadedShadowMap(bool value, std::string&)
		{
			Settings()->SetCascadedShadowMap(value);
			if (PushToPipeline()) Pipeline::Active->SetSwitch(PipelineSwitch::CASCADED_SHADOW_MAP, value);
			return true;
		}

		bool SetHDR(bool value, std::string&)
		{
			Settings()->SetHDR(value);
			if (PushToPipeline()) Pipeline::Active->SetHDRMode(value);
			return true;
		}

		void MarkStreamingOptionSource(const std::string& name, ConsoleSetBy source)
		{
			static const std::pair<const char*, const char*> options[] = {
				{"streaming", "r.streaming"},
				{"streaming_separate_pools", "r.streaming.separatePools"},
				{"streaming_pool_mib", "r.streaming.poolMiB"},
				{"streaming_texture_pool_mib", "r.streaming.texturePoolMiB"},
				{"streaming_mesh_pool_mib", "r.streaming.meshPoolMiB"},
				{"streaming_promote_threshold", "r.streaming.promote"},
				{"streaming_evict_threshold", "r.streaming.evict"},
				{"streaming_dwell_seconds", "r.streaming.dwell"},
				{"streaming_hidden_grace_seconds", "r.streaming.hiddenGrace"}
			};
			for (const auto& option : options)
			{
				if (name != option.first) continue;
				auto entry = ConsoleManager::Instance().Find(option.second);
				if (!entry) return;
				std::string value;
				std::string error;
				if (entry->GetValue(value, error)) ConfigLayers::Instance().Remember(option.second, value, source);
				return;
			}
		}

		bool SetDebugSwitch(PipelineSwitch key, bool value)
		{
			int index = DebugIndex(key);
			if (index < 0) return false;
			s_DebugSwitches[static_cast<size_t>(index)] = value;
			if (Pipeline::Active) Pipeline::Active->SetSwitch(key, value);
			return true;
		}

		bool GetDebugSwitch(PipelineSwitch key)
		{
			int index = DebugIndex(key);
			return index < 0 ? false : s_DebugSwitches[static_cast<size_t>(index)];
		}

		void SetEditorGrid(bool value)
		{
			s_EditorGrid = value;
			if (Pipeline::Active) Pipeline::Active->SetSwitch(PipelineSwitch::EDITOR_GRID, value);
		}

		bool GetEditorGrid() { return s_EditorGrid; }
		void SetJointDebug(bool value) { s_JointDebug = value; }
		bool GetJointDebug() { return s_JointDebug; }
		int LogFilterMask() { return s_LogFilterMask; }
		std::string LogFilterText(int mask) { return FormatLogFilter(mask & kLogFilterAll); }
		bool GIEnabled() { return s_GIEnabled; }
		void SetGIEnabled(bool value) { s_GIEnabled = value; }
		bool GISkyOcclusion() { return s_GISkyOcclusion; }
		void SetGISkyOcclusion(bool value) { s_GISkyOcclusion = value; s_GISkyOcclusionActive = true; }
		bool GISkyOcclusionOverride(bool& value) { value = s_GISkyOcclusion; return s_GISkyOcclusionActive; }
		int GIDebugMode() { return s_GIDebugMode; }
		void SetGIDebugMode(int value) { s_GIDebugMode = value; s_GIDebugModeActive = true; }
		bool GIDebugModeOverride(int& value) { value = s_GIDebugMode; return s_GIDebugModeActive; }
	}
}
