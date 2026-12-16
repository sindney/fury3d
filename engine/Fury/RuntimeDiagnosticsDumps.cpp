#include "RuntimeDiagnostics.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <future>
#include <locale>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "Fury/AnimationClip.h"
#include "Fury/AssetBackend.h"
#include "Fury/AssetLoader.h"
#include "Fury/AssetStreamingConfig.h"
#include "Fury/AssetStreamingRuntime.h"
#include "Fury/ClusterRenderer.h"
#include "Fury/DeferredPipeline.h"
#include "Fury/EntityManager.h"
#include "Fury/EnumUtil.h"
#include "Fury/Heightmap.h"
#include "Fury/InstancedMeshRender.h"
#include "Fury/Log.h"
#include "Fury/Material.h"
#include "Fury/Mesh.h"
#include "Fury/MeshRender.h"
#include "Fury/OceanWaves.h"
#include "Fury/PakFile.h"
#include "Fury/ParticleRenderer.h"
#include "Fury/ParticleSystem.h"
#include "Fury/ProbeVolumeAsset.h"
#include "Fury/RHI/RHIResources.h"
#include "Fury/RenderSettings.h"
#include "Fury/RenderThread.h"
#include "Fury/Scene.h"
#include "Fury/SceneNode.h"
#include "Fury/StreamedRHIResources.h"
#include "Fury/Texture.h"

namespace fury
{
	namespace Diagnostics
	{
		namespace
		{
			using ByteCount = std::optional<std::uint64_t>;

			struct MemoryAssetRow
			{
				std::string identity;
				std::string label;
				std::string detail;
				ByteCount cpu;
				ByteCount rhi;
			};

			struct MemoryGroup
			{
				const char* title;
				std::vector<MemoryAssetRow> rows;
			};

			struct StreamingAssetRow
			{
				AssetStreamKind kind = AssetStreamKind::Texture;
				std::string key;
				std::string label;
				std::string detail;
				ByteCount cpu;
				ByteCount rhi;
				bool failed = false;
				std::string error;
			};

			struct PakDumpRow
			{
				std::string path;
				std::string boot;
				std::size_t entries = 0;
				ByteCount uncompressed;
			};

			std::string FormatByteCount(const ByteCount& bytes)
			{
				return bytes ? FormatBytes(*bytes) : "N/A";
			}

			std::string AssetIdentity(const Entity& asset)
			{
				const std::string path = asset.GetPath();
				return path.empty() ? "uuid:" + asset.GetUUID() : "path:" + path;
			}

			std::string AssetLabel(const Entity& asset)
			{
				const std::string path = asset.GetPath();
				if (path.empty())
					return "name=" + asset.GetName() + " uuid=" + asset.GetUUID();
				if (path == asset.GetName())
					return "path=" + path;
				return "name=" + asset.GetName() + " path=" + path;
			}

			template<typename Row>
			void SortRows(std::vector<Row>& rows)
			{
				std::sort(rows.begin(), rows.end(), [](const Row& left, const Row& right) {
					if (left.identity != right.identity) return left.identity < right.identity;
					if (left.label != right.label) return left.label < right.label;
					if (left.detail != right.detail) return left.detail < right.detail;
					if (left.cpu != right.cpu) return left.cpu < right.cpu;
					return left.rhi < right.rhi;
				});
			}

			std::uint64_t RhiTextureBytes(const RHITextureRef& texture)
			{
				return texture ? EstimateStreamedTextureBytes(texture->GetDesc()) : 0;
			}

			void AccumulateMeshMemory(const Mesh& mesh, std::set<const RHIBuffer*>& rhiBuffers,
				std::uint64_t& cpuBytes, std::uint64_t& rhiBytes)
			{
				auto addArray = [&](const auto& array) {
					cpuBytes += static_cast<std::uint64_t>(array.Data.size()) * sizeof(*array.Data.data());
					if (array.GetRHIBuffer() && rhiBuffers.insert(array.GetRHIBuffer().get()).second)
						rhiBytes += static_cast<std::uint64_t>(array.GetRHIBuffer()->GetDesc().Size);
				};
				addArray(mesh.Positions);
				addArray(mesh.Normals);
				addArray(mesh.Tangents);
				addArray(mesh.UVs);
				addArray(mesh.Colors);
				addArray(mesh.Weights);
				addArray(mesh.IDs);
				addArray(mesh.Indices);
				for (unsigned int i = 0; i < mesh.GetSubMeshCount(); ++i)
				{
					if (auto sub = mesh.GetSubMeshAt(i))
						addArray(sub->Indices);
				}
				if (auto cluster = mesh.GetClusterLodAsset())
				{
					cpuBytes += (cluster->merged_indices ? cluster->merged_indices->size() : 0) * sizeof(std::uint32_t);
					cpuBytes += cluster->clusters.size() * sizeof(ClusterLodCluster);
					cpuBytes += cluster->groups.size() * sizeof(ClusterLodGroup);
					cpuBytes += cluster->group_input_clusters.size() * sizeof(std::uint32_t);
					cpuBytes += cluster->group_children.size() * sizeof(std::uint32_t);
					cpuBytes += cluster->gpu_clusters.size() * sizeof(ClusterLodGpuCluster);
					cpuBytes += cluster->gpu_groups.size() * sizeof(ClusterLodGpuGroup);
				}
			}

			std::string ResidentLevelsText(const std::vector<bool>& levels)
			{
				std::string out;
				for (std::size_t i = 0; i < levels.size(); ++i)
				{
					if (!levels[i]) continue;
					if (!out.empty()) out += ",";
					out += std::to_string(i);
				}
				return out.empty() ? "none" : out;
			}

			const char* ResidencyStateName(AssetResidencyState state)
			{
				switch (state)
				{
				case AssetResidencyState::Empty: return "Empty";
				case AssetResidencyState::LoadingBase: return "LoadingBase";
				case AssetResidencyState::BaseReady: return "BaseReady";
				case AssetResidencyState::LoadingDetail: return "LoadingDetail";
				case AssetResidencyState::Ready: return "Ready";
				case AssetResidencyState::Evicted: return "Evicted";
				case AssetResidencyState::Failed: return "Failed";
				}
				return "Unknown";
			}

			void AppendPoolSummary(std::vector<std::string>& lines, const char* label,
				const AssetStreamPoolStats& stats)
			{
				lines.push_back(std::string("[dump streaming] ") + label +
					" budget=" + FormatBytes(stats.configuredBytes) +
					" resident=" + FormatBytes(stats.residentBytes) +
					" base=" + FormatBytes(stats.baseBytes) +
					" reserved=" + FormatBytes(stats.reservedBytes) +
					" peak=" + FormatBytes(stats.peakBytes) +
					" over_budget=" + (stats.overBudget ? "1" : "0"));
			}

			void AppendPoolWork(std::vector<std::string>& lines, const char* label,
				const AssetStreamPoolStats& stats)
			{
				lines.push_back(std::string("[dump streaming] ") + label +
					" resident_cpu=" + FormatBytes(stats.residentCpuBytes) +
					" resident_rhi=" + FormatBytes(stats.residentRhiBytes) +
					" queued_reads=" + std::to_string(stats.queuedReads) +
					" (" + FormatBytes(stats.queuedReadBytes) + ")" +
					" queued_uploads=" + std::to_string(stats.queuedUploads) +
					" (" + FormatBytes(stats.queuedUploadBytes) + ")" +
					" deferred_releases=" + std::to_string(stats.deferredReleases));
			}
		}

		ConsoleResult DumpMemory()
		{
			MemoryGroup groups[] = {
				{"Textures", {}},
				{"Static Meshes", {}},
				{"Skeletal Meshes", {}},
				{"Materials", {}},
				{"Animation Clips", {}},
				{"Particle Assets", {}},
				{"Heightmaps / Terrain", {}},
				{"Ocean Assets", {}},
				{"Probe Volumes", {}}
			};
			std::set<std::string> seen[9];
			auto scene = Scene::Active;
			auto entities = scene ? scene->GetEntityManager() : nullptr;
			AssetStreamingManager* streaming = AssetStreamingRuntime::Manager();

			auto addTexture = [&](const Texture::Ptr& texture) {
				if (!texture || !seen[0].insert(AssetIdentity(*texture)).second) return;
				ByteCount cpu;
				ByteCount rhi;
				if (texture->IsStreamed())
				{
					const auto residency = streaming ? streaming->Residency(texture->GetStreamRegistration().key)
													 : AssetResidency{};
					cpu = residency.committedCpuBytes;
					rhi = residency.committedRhiBytes;
				}
				else
				{
					cpu = static_cast<std::uint64_t>(texture->GetEncodedBytes().size());
					if (texture->GetRHITexture())
						rhi = RhiTextureBytes(texture->GetRHITexture());
				}
				std::ostringstream detail;
				detail.imbue(std::locale::classic());
				detail << texture->GetWidth() << "x" << texture->GetHeight() << "x" << texture->GetDepth()
					   << " format=" << EnumUtil::TextureFormatToString(texture->GetFormat())
					   << " mips=" << (texture->GetMipmap() ? 1 : 0)
					   << " streamed=" << (texture->IsStreamed() ? 1 : 0);
				groups[0].rows.push_back({AssetIdentity(*texture), AssetLabel(*texture), detail.str(), cpu, rhi});
			};
			auto addMesh = [&](const Mesh::Ptr& mesh) {
				if (!mesh) return;
				const bool skinned = mesh->IsSkinnedMesh();
				const std::size_t index = skinned ? 2 : 1;
				if (!seen[index].insert(AssetIdentity(*mesh)).second) return;
				std::uint64_t cpu = 0;
				std::uint64_t rhi = 0;
				std::set<const RHIBuffer*> rhiBuffers;
				for (unsigned int lod = 0; lod < mesh->GetLodCount(); ++lod)
					if (auto tier = mesh->GetLodMesh(lod))
						AccumulateMeshMemory(*tier, rhiBuffers, cpu, rhi);
				std::ostringstream detail;
				detail << "vertices=" << mesh->Positions.Data.size() / 3
					   << " indices=" << mesh->GetIndexCount()
					   << " submeshes=" << mesh->GetSubMeshCount()
					   << " joints=" << mesh->GetJointCount()
					   << " lods=" << mesh->GetLodCount()
					   << " streamed=" << (mesh->IsStreamed() ? 1 : 0);
				groups[index].rows.push_back({AssetIdentity(*mesh), AssetLabel(*mesh), detail.str(), cpu, rhi});
			};
			auto addMaterial = [&](const Material::Ptr& material) {
				if (!material || !seen[3].insert(AssetIdentity(*material)).second) return;
				std::ostringstream detail;
				detail << "render_id=" << material->GetID()
					   << " textures=" << material->GetTextureCount()
					   << " uniforms=" << material->GetUniformCount()
					   << " opaque=" << (material->GetOpaque() ? 1 : 0);
				groups[3].rows.push_back({AssetIdentity(*material), AssetLabel(*material), detail.str(), {}, {}});
			};
			auto addClip = [&](const AnimationClip::Ptr& clip) {
				if (!clip || !seen[4].insert(AssetIdentity(*clip)).second) return;
				std::uint64_t cpu = 0;
				for (int i = 0; i < clip->GetChannelCount(); ++i)
				{
					auto channel = clip->GetChannelAt(i);
					if (!channel) continue;
					cpu += (channel->rotations.size() + channel->positions.size() + channel->scalings.size()) *
						sizeof(KeyFrame);
				}
				std::ostringstream detail;
				detail.imbue(std::locale::classic());
				detail << "channels=" << clip->GetChannelCount()
					   << " duration=" << FormatDuration(clip->GetDuration());
				groups[4].rows.push_back({AssetIdentity(*clip), AssetLabel(*clip), detail.str(), cpu, {}});
			};
			auto addParticles = [&](const ParticleSystem::Ptr& particles) {
				if (!particles || !seen[5].insert(AssetIdentity(*particles)).second) return;
				const std::uint64_t cpu = static_cast<std::uint64_t>(particles->GetParticles().capacity()) * sizeof(Particle);
				std::ostringstream detail;
				detail << "alive=" << particles->GetAliveCount()
					   << " max=" << particles->GetMaxParticles();
				groups[5].rows.push_back({AssetIdentity(*particles), AssetLabel(*particles), detail.str(), cpu, {}});
			};
			auto addHeightmap = [&](const Heightmap::Ptr& heightmap) {
				if (!heightmap || !seen[6].insert(AssetIdentity(*heightmap)).second) return;
				const std::uint64_t cpu = static_cast<std::uint64_t>(heightmap->GetHeights().size()) * sizeof(float);
				std::ostringstream detail;
				detail << "resolution=" << heightmap->GetResolution()
					   << " loaded=" << (heightmap->HasHeights() ? 1 : 0);
				groups[6].rows.push_back({AssetIdentity(*heightmap), AssetLabel(*heightmap), detail.str(), cpu, {}});
			};
			auto addOcean = [&](const OceanWaves::Ptr& waves) {
				if (!waves || !seen[7].insert(AssetIdentity(*waves)).second) return;
				std::uint64_t cpu = 0;
				std::uint64_t rhi = 0;
				std::set<const RHITexture*> rhiTextures;
				for (int i = 0; i < waves->GetBandCount(); ++i)
				{
					const auto& band = waves->GetBand(i);
					cpu += static_cast<std::uint64_t>(band.Disp.size()) * sizeof(float);
					for (const Texture::Ptr* texture : {&band.DispTexture, &band.NrmTexture})
					{
						if (*texture && (*texture)->GetRHITexture() && rhiTextures.insert((*texture)->GetRHITexture().get()).second)
							rhi += RhiTextureBytes((*texture)->GetRHITexture());
					}
				}
				std::ostringstream detail;
				detail << "bands=" << waves->GetBandCount()
					   << " frames=" << waves->GetFrameCount()
					   << " valid=" << (waves->IsValid() ? 1 : 0);
				groups[7].rows.push_back({AssetIdentity(*waves), AssetLabel(*waves), detail.str(), cpu, rhi});
			};
			auto addProbeVolume = [&](const ProbeVolumeAsset::Ptr& asset) {
				if (!asset || !seen[8].insert(AssetIdentity(*asset)).second) return;
				const auto& data = asset->GetData();
				const std::uint64_t cpu =
					static_cast<std::uint64_t>(data.StaticSH.size()) * sizeof(SH9RGB) +
					static_cast<std::uint64_t>(data.OriginalValidity.size()) * sizeof(float) +
					static_cast<std::uint64_t>(data.SkyVisibility.size()) * sizeof(SH9Scalar) +
					static_cast<std::uint64_t>(data.Placement.Bricks.size()) * sizeof(ProbeBrick) +
					static_cast<std::uint64_t>(data.Placement.UniqueProbes.size()) * sizeof(ProbeKey) +
					static_cast<std::uint64_t>(data.Placement.Indirection.size()) * sizeof(ProbeIndirectionCell);
				std::ostringstream detail;
				detail << "probes=" << data.Placement.UniqueProbes.size()
					   << " bricks=" << data.Placement.Bricks.size()
					   << " valid=" << (asset->IsValid() ? 1 : 0)
					   << " status=" << asset->GetStatus();
				groups[8].rows.push_back({AssetIdentity(*asset), AssetLabel(*asset), detail.str(), cpu, {}});
			};

			if (entities)
			{
				entities->ForEach<Texture>([&](const Texture::Ptr& texture) { addTexture(texture); return true; });
				entities->ForEach<Mesh>([&](const Mesh::Ptr& mesh) { addMesh(mesh); return true; });
				entities->ForEach<Material>([&](const Material::Ptr& material) { addMaterial(material); return true; });
				entities->ForEach<AnimationClip>([&](const AnimationClip::Ptr& clip) { addClip(clip); return true; });
				entities->ForEach<ParticleSystem>([&](const ParticleSystem::Ptr& particles) { addParticles(particles); return true; });
				entities->ForEach<Heightmap>([&](const Heightmap::Ptr& heightmap) { addHeightmap(heightmap); return true; });
				entities->ForEach<OceanWaves>([&](const OceanWaves::Ptr& waves) { addOcean(waves); return true; });
				entities->ForEach<ProbeVolumeAsset>([&](const ProbeVolumeAsset::Ptr& asset) { addProbeVolume(asset); return true; });
			}

			// Catch active component references that are not registered in the scene EntityManager.
			std::function<void(const SceneNode::Ptr&)> walk = [&](const SceneNode::Ptr& node) {
				if (!node) return;
				if (auto render = node->GetComponent<MeshRender>())
				{
					addMesh(render->GetMesh());
					for (unsigned int i = 0; i < render->GetMaterialCount(); ++i)
						addMaterial(render->GetMaterial(i));
				}
				if (auto instances = node->GetComponent<InstancedMeshRender>())
				{
					addMesh(instances->GetMesh());
					for (unsigned int i = 0; i < instances->GetMaterialCount(); ++i)
						addMaterial(instances->GetMaterial(i));
				}
				if (auto particles = node->GetComponent<ParticleRenderer>())
				{
					addParticles(particles->GetSystem());
					addMaterial(particles->GetMaterial());
				}
				for (unsigned int i = 0; i < node->GetChildCount(); ++i)
					walk(node->GetChildAt(i));
			};
			if (scene)
				walk(scene->GetRootNode());

			std::size_t total = 0;
			for (auto& group : groups)
			{
				SortRows(group.rows);
				total += group.rows.size();
			}

			FURYI << "[dump memory] active_scene=" << (scene ? "1" : "0") << " assets=" << total;
			for (const auto& group : groups)
			{
				FURYI << "[dump memory] " << group.title << " (" << group.rows.size() << ")";
				if (group.rows.empty())
				{
					FURYI << "[dump memory]   (none)";
					continue;
				}
				for (const auto& row : group.rows)
				{
					FURYI << "[dump memory]   " << row.label
						  << " cpu=" << FormatByteCount(row.cpu)
						  << " rhi=" << FormatByteCount(row.rhi)
						  << " " << row.detail;
				}
			}

			return ConsoleResult::Success("dump memory: " + std::to_string(total) + " assets logged");
		}

		ConsoleResult DumpStreaming()
		{
			const AssetStreamingConfig config = AssetStreamingRuntime::Configuration();
			AssetStreamingManager* streaming = AssetStreamingRuntime::Manager();
			const AssetStreamingConfig activeConfig = streaming ? streaming->Configuration() : config;
			std::vector<std::string> lines;
			{
				std::ostringstream stream;
				stream.imbue(std::locale::classic());
				stream << "[dump streaming] config enabled=" << (activeConfig.enabled ? 1 : 0)
					   << " mode=" << (activeConfig.separate_pools ? "separate" : "shared")
					   << " pool_mib=" << activeConfig.pool_mib
					   << " texture_pool_mib=" << activeConfig.texture_pool_mib
					   << " mesh_pool_mib=" << activeConfig.mesh_pool_mib
					   << " base_texture_size=" << activeConfig.base_texture_size
					   << " queue=" << activeConfig.queue_requests << "/" << activeConfig.queue_mib << "MiB"
					   << " completion=" << activeConfig.completion_requests << "/" << activeConfig.completion_mib << "MiB"
					   << " upload=" << activeConfig.upload_requests << "/" << activeConfig.upload_mib << "MiB"
					   << " promote=" << activeConfig.promote_threshold
					   << " evict=" << activeConfig.evict_threshold
					   << " dwell_s=" << activeConfig.dwell_seconds
					   << " hidden_grace_s=" << activeConfig.hidden_grace_seconds
					   << " paused=" << (streaming && streaming->Paused() ? 1 : 0)
					   << " force_full_detail=" << (streaming && streaming->FullDetailForced() ? 1 : 0);
				lines.push_back(stream.str());
			}

			if (streaming)
			{
				if (activeConfig.separate_pools)
				{
					AppendPoolSummary(lines, "texture_pool", streaming->PoolStats(AssetStreamKind::Texture));
					AppendPoolSummary(lines, "mesh_pool", streaming->PoolStats(AssetStreamKind::Mesh));
					AppendPoolWork(lines, "texture_pool", streaming->PoolStats(AssetStreamKind::Texture));
					AppendPoolWork(lines, "mesh_pool", streaming->PoolStats(AssetStreamKind::Mesh));
				}
				else
				{
					AppendPoolSummary(lines, "shared_pool", streaming->PoolStats(AssetStreamKind::Texture));
					AppendPoolWork(lines, "shared_pool", streaming->PoolStats(AssetStreamKind::Texture));
				}
				const AssetStreamCounters counters = streaming->Counters();
				lines.push_back("[dump streaming] counters requests=" + std::to_string(counters.requests) +
					" completions=" + std::to_string(counters.completions) +
					" promotions=" + std::to_string(counters.promotions) +
					" evictions=" + std::to_string(counters.evictions) +
					" cancellations=" + std::to_string(counters.cancellations) +
					" failures=" + std::to_string(counters.failures) +
					" upload_failures=" + std::to_string(counters.uploadFailures) +
					" stale_results=" + std::to_string(counters.staleResults) +
					" deferred_releases=" + std::to_string(counters.deferredReleases));
			}
			else
			{
				lines.push_back("[dump streaming] (streaming manager unavailable)");
			}

			const AssetLoader::Stats loader = AssetLoader::Get().GetStats();
			lines.push_back("[dump streaming] loader queued=" + std::to_string(loader.queuedRequests) +
				" active=" + std::to_string(loader.activeRequests) +
				" completed=" + std::to_string(loader.completedRequests) +
				" pending=" + std::to_string(loader.pendingRequests) +
				" pending_bytes=" + FormatBytes(loader.pendingBytes) +
				" cached_bytes=" + FormatBytes(loader.cachedBytes) +
				" duplicates=" + std::to_string(loader.duplicateRequests) +
				" cancelled=" + std::to_string(loader.cancelledRequests) +
				" rejected=" + std::to_string(loader.rejectedRequests));

			std::vector<StreamingAssetRow> rows;
			if (streaming && Scene::Active && Scene::Active->GetEntityManager())
			{
				auto entities = Scene::Active->GetEntityManager();
				auto append = [&](AssetStreamKind kind, const char* type, const std::string& label,
					const AssetStreamRegistration& registration) {
					const AssetResidency residency = streaming->Residency(registration.key);
					std::ostringstream detail;
					detail << type << " key=" << registration.key
						   << " desired=" << residency.desiredLevel
						   << " finest=" << residency.residentFinest
						   << " resident_levels=" << ResidentLevelsText(residency.residentLevels)
						   << " state=" << ResidencyStateName(residency.state) << "(" << static_cast<int>(residency.state) << ")"
						   << " base_ready=" << (residency.baseReady ? 1 : 0)
						   << " pending=" << (residency.pending ? 1 : 0)
						   << " failures=" << residency.failures;
					rows.push_back({kind, registration.key, label, detail.str(),
						residency.committedCpuBytes, residency.committedRhiBytes,
						residency.state == AssetResidencyState::Failed, residency.lastError});
				};
				entities->ForEach<Texture>([&](const Texture::Ptr& texture) {
					if (texture && texture->IsStreamed())
						append(AssetStreamKind::Texture, "Texture", AssetLabel(*texture), texture->GetStreamRegistration());
					return true;
				});
				entities->ForEach<Mesh>([&](const Mesh::Ptr& mesh) {
					if (mesh && mesh->IsStreamed())
						append(AssetStreamKind::Mesh, "Mesh", AssetLabel(*mesh), mesh->GetStreamRegistration());
					return true;
				});
			}

			std::sort(rows.begin(), rows.end(), [](const StreamingAssetRow& left, const StreamingAssetRow& right) {
				if (left.kind != right.kind) return left.kind < right.kind;
				if (left.key != right.key) return left.key < right.key;
				return left.label < right.label;
			});

			FURYI << "[dump streaming] streamed_assets=" << rows.size();
			for (const auto& line : lines)
				FURYI << line;
			if (rows.empty())
			{
				FURYI << "[dump streaming]   (none)";
			}
			else
			{
				for (const auto& row : rows)
				{
					const std::string line = "[dump streaming]   " + row.detail +
						" (" + row.label + ")" +
						" cpu=" + FormatByteCount(row.cpu) +
						" rhi=" + FormatByteCount(row.rhi) +
						" error=" + (row.error.empty() ? "-" : row.error);
					if (row.failed || !row.error.empty())
					{
						FURYE << line;
					}
					else
					{
						FURYI << line;
					}
				}
			}

			return ConsoleResult::Success("dump streaming: " + std::to_string(rows.size()) + " streamed assets logged");
		}

		ConsoleResult DumpPak()
		{
			const auto mounts = AssetBackend::MountedPaks();
			std::vector<PakDumpRow> rows;
			rows.reserve(mounts.size());
			std::size_t totalEntries = 0;
			std::uint64_t totalBytes = 0;
			for (const auto& pak : mounts)
			{
				if (!pak) continue;
				PakDumpRow row;
				row.path = pak->Path();
				row.boot = pak->BootEntry();
				const auto keys = pak->ListKeys();
				row.entries = keys.size();
				std::uint64_t bytes = 0;
				bool complete = true;
				for (const auto& key : keys)
				{
					std::uint64_t size = 0;
					if (pak->EntrySize(key, size))
						bytes += size;
					else
						complete = false;
				}
				if (complete)
				{
					row.uncompressed = bytes;
					totalBytes += bytes;
				}
				totalEntries += row.entries;
				rows.push_back(std::move(row));
			}

			std::sort(rows.begin(), rows.end(), [](const PakDumpRow& left, const PakDumpRow& right) {
				if (left.path != right.path) return left.path < right.path;
				if (left.boot != right.boot) return left.boot < right.boot;
				if (left.entries != right.entries) return left.entries < right.entries;
				return left.uncompressed < right.uncompressed;
			});

			FURYI << "[dump pak] mounted_paks=" << rows.size() << " entries=" << totalEntries;
			if (rows.empty())
			{
				FURYI << "[dump pak]   (none)";
			}
			else
			{
				for (const auto& row : rows)
				{
					FURYI << "[dump pak]   path=" << row.path
						  << " boot=" << (row.boot.empty() ? "-" : row.boot)
						  << " entries=" << row.entries
						  << " uncompressed=" << FormatByteCount(row.uncompressed);
				}
			}

			return ConsoleResult::Success("dump pak: " + std::to_string(rows.size()) + " paks, " +
				std::to_string(totalEntries) + " entries, " + FormatBytes(totalBytes) + " uncompressed");
		}

		ConsoleResult DumpCluster()
		{
			auto scene = Scene::Active;
			auto settings = scene ? scene->GetRenderSettings() : nullptr;
			auto pipeline = Pipeline::Active;
			if (!settings || !pipeline) return ConsoleResult::Error("an active scene and pipeline are required");

			const bool clustered = settings->IsClusteredLighting();
			const bool effective = pipeline->IsClusteredLightingEffective();
			const char* diagnostic = pipeline->GetClusteredLightingDiagnostic();
			const bool enabled = settings->IsClusterLodEnabled();

			std::promise<ClusterLodStats> done;
			std::future<ClusterLodStats> wait = done.get_future();
			RenderThread::Get().EnqueueJob([pipeline, enabled, &done]() {
				ClusterLodStats result;
				if (auto deferred = dynamic_cast<DeferredPipeline *>(pipeline.get()))
					deferred->ReadClusterLodStats(result);
				else
					result.unavailableReason = "deferred pipeline is unavailable";
				if (!enabled)
					result.unavailableReason = "cluster rendering is disabled";
				done.set_value(std::move(result));
			});
			const ClusterLodStats stats = wait.get();

			FURYI << "[dump cluster] clustered requested=" << (clustered ? 1 : 0)
				  << " effective=" << (effective ? 1 : 0)
				  << " diagnostic=" << (diagnostic[0] != '\0' ? diagnostic : "-");
			{
				std::ostringstream stream;
				stream.imbue(std::locale::classic());
				stream << "[dump cluster] lod enabled=" << (enabled ? 1 : 0)
					   << " screen_error=" << settings->GetClusterLodScreenError()
					   << " visibility=" << (settings->IsVisibilityBufferEnabled() ? 1 : 0)
					   << " software_pixels=" << settings->GetVisibilitySoftwareThreshold();
				FURYI << stream.str();
			}
			FURYI << "[dump cluster] frame=" << stats.frameIndex
				  << " reason=" << (stats.unavailableReason.empty() ? "-" : stats.unavailableReason);
			FURYI << "[dump cluster] candidates=" << stats.candidateInstances
				  << " accepted=" << stats.instances
				  << " fallback=" << stats.fallbackInstances;
			FURYI << "[dump cluster] selected=" << stats.selected
				  << " visible=" << stats.visible
				  << " commands=" << stats.commands
				  << " batches=" << stats.batches
				  << " triangles=" << stats.drawnTriangles;
			FURYI << "[dump cluster] overflow selection=" << stats.selectionOverflow
				  << " visibility=" << stats.visibilityOverflow;
			FURYI << "[dump cluster] visibility requested=" << (stats.visibilityRequested ? 1 : 0)
				  << " active=" << (stats.visibilityActive ? 1 : 0)
				  << " compat32=" << (stats.visibilityCompatibility32 ? 1 : 0)
				  << " fallbacks=" << stats.visibilityFallbacks
				  << " reason=" << (stats.visibilityFallbackReason.empty() ? "-" : stats.visibilityFallbackReason);
			FURYI << "[dump cluster] routes sw_records=" << stats.softwareRecords
				  << " hw_records=" << stats.hardwareRecords
				  << " sw_triangles=" << stats.softwareTriangles
				  << " hw_triangles=" << stats.hardwareTriangles
				  << " resolve_batches=" << stats.resolveBatches
				  << " resolve_pixels=" << stats.resolvePixels;
			{
				std::ostringstream stream;
				stream.imbue(std::locale::classic());
				stream << "[dump cluster] visibility_cpu raster_ms=" << stats.visibilityRasterCpuMs
					   << " resolve_ms=" << stats.visibilityResolveCpuMs;
				FURYI << stream.str();
			}

			return ConsoleResult::Success("dump cluster: frame " + std::to_string(stats.frameIndex) + " logged");
		}
	}
}
