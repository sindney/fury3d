#include "RuntimeDiagnostics.h"

#include <functional>
#include <iomanip>
#include <locale>
#include <sstream>

#include "AssetBackend.h"
#include "AssetLoader.h"
#include "AssetStreamingRuntime.h"
#include "BufferManager.h"
#include "Camera.h"
#include "InstancedMeshRender.h"
#include "Light.h"
#include "MeshRender.h"
#include "PakFile.h"
#include "ParticleRenderer.h"
#include "RenderMetrics.h"
#include "RenderThread.h"
#include "RenderUtil.h"
#include "Scene.h"
#include "SceneCompare.h"
#include "SceneNode.h"
#include "Terrain.h"

namespace fury
{
	namespace Diagnostics
	{
		namespace
		{
			std::string OnOff(bool value) { return value ? "on" : "off"; }

			std::string Rate(double seconds)
			{
				if (seconds <= 0.0) return "N/A";
				std::ostringstream stream;
				stream.imbue(std::locale::classic());
				stream << std::fixed << std::setprecision(1) << (1.0 / seconds) << " FPS";
				return stream.str();
			}

			void AddPoolRows(StatRows& rows, const std::string& prefix, const AssetStreamPoolStats& pool)
			{
				rows.push_back({prefix + " configured", StatValue::Bytes(pool.configuredBytes)});
				rows.push_back({prefix + " resident", StatValue::Bytes(pool.residentBytes)});
				rows.push_back({prefix + " resident CPU", StatValue::Bytes(pool.residentCpuBytes)});
				rows.push_back({prefix + " resident RHI", StatValue::Bytes(pool.residentRhiBytes)});
				rows.push_back({prefix + " base", StatValue::Bytes(pool.baseBytes)});
				rows.push_back({prefix + " in-flight", StatValue::Bytes(pool.reservedBytes)});
				rows.push_back({prefix + " peak", StatValue::Bytes(pool.peakBytes)});
				rows.push_back({prefix + " over budget", StatValue::Text(OnOff(pool.overBudget))});
			}

			void AddUnavailable(StatRows& rows, const std::string& label)
			{
				rows.push_back({label, StatValue::Unavailable()});
			}
		}

		void StatRendering(StatRows& rows)
		{
			const auto metrics = RenderMetrics::GetSnapshot();
			rows.push_back({"FPS", StatValue::Text(Rate(metrics.gameFrameSeconds))});
			rows.push_back({"Game frame", StatValue::Duration(metrics.gameFrameSeconds)});
			rows.push_back({"Render CPU", StatValue::Duration(metrics.renderCpuMilliseconds / 1000.0)});
			rows.push_back({"GPU frame", StatValue::Unavailable()});
			rows.push_back({"Draw calls", StatValue::Integer(metrics.drawCalls)});
			if (metrics.primitivesComplete) rows.push_back({"Primitives", StatValue::Integer(metrics.primitives)});
			else rows.push_back({"Primitives", StatValue::Text(metrics.primitives == 0 ? "N/A (partial)" : std::to_string(metrics.primitives) + " (partial)")});
			rows.push_back({"Executed passes", StatValue::Integer(metrics.passes)});
			rows.push_back({"Meshes", StatValue::Integer(RenderUtil::Instance()->GetMeshCount())});
			rows.push_back({"Skinned meshes", StatValue::Integer(RenderUtil::Instance()->GetSkinnedMeshCount())});
			rows.push_back({"Lights", StatValue::Integer(RenderUtil::Instance()->GetLightCount())});
			rows.push_back({"Render thread", StatValue::Text(OnOff(RenderThread::Get().IsRunning()))});
		}

		void StatStreaming(StatRows& rows)
		{
			const auto config = AssetStreamingRuntime::Configuration();
			auto manager = AssetStreamingRuntime::Manager();
			rows.push_back({"Enabled", StatValue::Text(OnOff(AssetStreamingRuntime::Enabled()))});
			rows.push_back({"Paused", StatValue::Text(manager ? OnOff(manager->Paused()) : "N/A")});
			rows.push_back({"Force full detail", StatValue::Text(manager ? OnOff(manager->FullDetailForced()) : "N/A")});
			rows.push_back({"Pool mode", StatValue::Text(config.separate_pools ? "separate" : "shared")});
			if (!manager)
			{
				AddUnavailable(rows, "Pool resident");
				return;
			}

			const auto texture = manager->PoolStats(AssetStreamKind::Texture);
			if (config.separate_pools)
			{
				AddPoolRows(rows, "Texture pool", texture);
				AddPoolRows(rows, "Mesh pool", manager->PoolStats(AssetStreamKind::Mesh));
			}
			else
			{
				AddPoolRows(rows, "Pool", texture);
			}
			rows.push_back({"Queued reads", StatValue::Integer(texture.queuedReads)});
			rows.push_back({"Queued read bytes", StatValue::Bytes(texture.queuedReadBytes)});
			rows.push_back({"Queued uploads", StatValue::Integer(texture.queuedUploads)});
			rows.push_back({"Queued upload bytes", StatValue::Bytes(texture.queuedUploadBytes)});
			rows.push_back({"Deferred releases", StatValue::Integer(texture.deferredReleases)});
			const auto counters = manager->Counters();
			rows.push_back({"Requests", StatValue::Integer(counters.requests)});
			rows.push_back({"Completions", StatValue::Integer(counters.completions)});
			rows.push_back({"Promotions", StatValue::Integer(counters.promotions)});
			rows.push_back({"Evictions", StatValue::Integer(counters.evictions)});
			rows.push_back({"Cancellations", StatValue::Integer(counters.cancellations)});
			rows.push_back({"Failures", StatValue::Integer(counters.failures)});
			rows.push_back({"Upload failures", StatValue::Integer(counters.uploadFailures)});
			rows.push_back({"Stale results", StatValue::Integer(counters.staleResults)});
			rows.push_back({"Release counter", StatValue::Integer(counters.deferredReleases)});
		}

		void StatPak(StatRows& rows)
		{
			const auto mounts = AssetBackend::MountedPaks();
			std::uint64_t entries = 0;
			std::uint64_t bytes = 0;
			std::uint64_t bootEntries = 0;
			for (const auto& pak : mounts)
			{
				if (!pak) continue;
				if (!pak->BootEntry().empty()) ++bootEntries;
				for (const auto& key : pak->ListKeys())
				{
					++entries;
					std::uint64_t size = 0;
					if (pak->EntrySize(key, size)) bytes += size;
				}
			}
			rows.push_back({"Mounted paks", StatValue::Integer(mounts.size())});
			rows.push_back({"Entries", StatValue::Integer(entries)});
			rows.push_back({"Uncompressed bytes", StatValue::Bytes(bytes)});
			rows.push_back({"Boot entries", StatValue::Integer(bootEntries)});
		}

		void StatEngine(StatRows& rows)
		{
			std::uint64_t nodes = 0;
			std::uint64_t components = 0;
			std::uint64_t instanced = 0;
			std::uint64_t lights = 0;
			std::uint64_t cameras = 0;
			std::uint64_t terrains = 0;
			if (Scene::Active && Scene::Active->GetRootNode())
			{
				std::function<void(const SceneNode::Ptr&)> visit = [&](const SceneNode::Ptr& node)
				{
					++nodes;
					components += node->GetComponentCount();
					instanced += node->GetComponent<InstancedMeshRender>() ? 1 : 0;
					lights += node->GetComponent<Light>() ? 1 : 0;
					cameras += node->GetComponent<Camera>() ? 1 : 0;
					terrains += node->GetComponent<Terrain>() ? 1 : 0;
					for (unsigned int i = 0; i < node->GetChildCount(); ++i) visit(node->GetChildAt(i));
				};
				visit(Scene::Active->GetRootNode());
			}
			const auto counts = SceneCompare::Counts(Scene::Active);
			rows.push_back({"Scene nodes", StatValue::Integer(nodes)});
			rows.push_back({"Components", StatValue::Integer(components)});
			rows.push_back({"Static meshes", StatValue::Integer(counts.meshes_static)});
			rows.push_back({"Skinned meshes", StatValue::Integer(counts.meshes_skinned)});
			rows.push_back({"Instanced meshes", StatValue::Integer(instanced)});
			rows.push_back({"Lights", StatValue::Integer(lights)});
			rows.push_back({"Cameras", StatValue::Integer(cameras)});
			rows.push_back({"Particle systems", StatValue::Integer(counts.particle_systems)});
			rows.push_back({"Terrain components", StatValue::Integer(terrains)});
		}

		void StatMemory(StatRows& rows)
		{
			rows.push_back({"Tracked texture CPU", StatValue::Bytes(BufferManager::Instance()->GetMemoryInBytes(false))});
			rows.push_back({"Tracked texture RHI", StatValue::Bytes(BufferManager::Instance()->GetMemoryInBytes(true))});
			std::uint64_t resident = 0;
			std::uint64_t base = 0;
			std::uint64_t inflight = 0;
			if (auto manager = AssetStreamingRuntime::Manager())
			{
				const auto texture = manager->PoolStats(AssetStreamKind::Texture);
				resident = texture.residentBytes;
				base = texture.baseBytes;
				inflight = texture.reservedBytes;
				if (AssetStreamingRuntime::Configuration().separate_pools)
				{
					const auto mesh = manager->PoolStats(AssetStreamKind::Mesh);
					resident += mesh.residentBytes;
					base += mesh.baseBytes;
					inflight += mesh.reservedBytes;
				}
			}
			rows.push_back({"Streaming resident", StatValue::Bytes(resident)});
			rows.push_back({"Streaming base", StatValue::Bytes(base)});
			rows.push_back({"Streaming in-flight", StatValue::Bytes(inflight)});
			const auto loader = AssetLoader::Get().GetStats();
			rows.push_back({"Loader pending", StatValue::Bytes(loader.pendingBytes)});
			rows.push_back({"Loader cache", StatValue::Bytes(loader.cachedBytes)});
			const auto counts = SceneCompare::Counts(Scene::Active);
			rows.push_back({"Scene meshes", StatValue::Integer(counts.meshes_total)});
			rows.push_back({"Scene textures", StatValue::Integer(counts.textures)});
			rows.push_back({"Scene materials", StatValue::Integer(counts.materials)});
			rows.push_back({"Scene animations", StatValue::Integer(counts.animations)});
			rows.push_back({"Scene particle systems", StatValue::Integer(counts.particle_systems)});
		}
	}
}
