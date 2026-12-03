#include "Fury/ClusterRenderer.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <unordered_map>

#include "Fury/ClusterLodSelection.h"
#include "Fury/ClusterShaderSources.h"
#include "Fury/ClusterVisibilityShaderSources.h"
#include "Fury/FileUtil.h"
#include "Fury/FramePacket.h"
#include "Fury/Log.h"
#include "Fury/Material.h"
#include "Fury/Mesh.h"
#include "Fury/Pass.h"
#include "Fury/Pipeline.h"
#include "Fury/RenderUtil.h"
#include "Fury/Shader.h"
#include "Fury/ShaderCache.h"
#include "Fury/Texture.h"
#include "Fury/Uniform.h"
#include "Fury/VisibilityRaster.h"
#include "Fury/RHI/RHIBackend.h"
#include "Fury/RHI/RHICommandList.h"
#include "Fury/RHI/RHIVisibility.h"

namespace fury
{
	namespace
	{
		constexpr std::uint32_t InvalidCluster = ClusterLodInvalidIndex;
		constexpr std::size_t MaxSubmeshes = 8;

		struct GpuInstance
		{
			float world[16];
			float sphere[4];
			float camera[4];
			float scaleThreshold[4];
			std::uint32_t offsets[4];
		};
		static_assert(sizeof(GpuInstance) == 128);
		static_assert(sizeof(ClusterLodGpuCluster) == 64);
		static_assert(sizeof(ClusterLodGpuGroup) == 64);

		struct GpuBatch
		{
			std::uint32_t a[4];
			std::uint32_t b[4];
		};
		static_assert(sizeof(GpuBatch) == 32);

		struct VisibleRecord
		{
			std::uint32_t instanceID;
			std::uint32_t clusterID;
			std::uint32_t meshID;
			std::uint32_t batchID;
		};
		static_assert(sizeof(VisibleRecord) == 16);

		struct VisibilityParams
		{
			float view[16];
			float projection[16];
			float cameraNear;
			float cameraFar;
			std::uint32_t width;
			std::uint32_t height;
			std::uint32_t yDown;
			std::uint32_t padding[3];
		};
		static_assert(sizeof(VisibilityParams) == 160);

		struct MeshResources
		{
			const Mesh *mesh = nullptr;
			std::uint32_t clusterOffset = 0;
			std::uint32_t groupOffset = 0;
			RHIBufferRef mergedIndices;
		};

		struct PipelineEntry
		{
			Shader::Ptr shader;
			RHIShaderModuleRef module;
			RHIGraphicsPipelineRef pipeline;
			Shader::Ptr resolveShader;
			RHIGraphicsPipelineRef visibilityHardwarePipeline;
			RHIGraphicsPipelineRef resolvePipeline;
			std::vector<RHIIndirectVertexBinding> vertexBuffers;
			std::array<RHIBufferRef, 5> sourceBuffers;
			unsigned int materialVersion = 0;
			std::uint64_t lastSeenFrame = 0;
		};

		struct BatchWork
		{
			GpuBatch gpu;
			std::shared_ptr<Mesh> mesh;
			std::shared_ptr<Material> material;
			std::uint32_t capacity = 0;
			RHIBufferRef mergedIndices;
			std::shared_ptr<PipelineEntry> pipeline;
			RHIIndirectBatchRef indirect;
			bool visibility = false;
		};

		struct FrameBuffers
		{
			RHIBufferRef instances;
			RHIBufferRef clusters;
			RHIBufferRef groups;
			RHIBufferRef selectedCounts;
			RHIBufferRef selectedPairs;
			RHIBufferRef frustum;
			RHIBufferRef batches;
			RHIBufferRef visibleRecords;
			RHIBufferRef arguments;
			RHIBufferRef counts;
			RHIBufferRef stats;
			RHIBufferRef instanceMaterials;
			RHIBufferRef limits;
			RHIBufferRef visibilityStats;
			RHIBufferRef visibilityParams;
			RHIBufferRef visibilityBatches;
			RHIBufferRef routeCounts;
			RHIBufferRef routes;
		};

		RHICommandList *Cmd()
		{
			return GRHIDevice ? GRHIDevice->GetCommandList() : nullptr;
		}

		RHIBufferRef MakeBuffer(const char *name, RHIBufferType type, size_t size,
			const void *data = nullptr, bool indirect = false)
		{
			RHIBufferDesc desc;
			desc.Name = name;
			desc.Type = type;
			desc.Usage = RHIBufferUsage::STATIC;
			desc.UsageFlags = RHI_BUFFER_TRANSFER_SRC | RHI_BUFFER_STORAGE | (indirect ? RHI_BUFFER_INDIRECT : 0u);
			desc.Size = std::max<size_t>(size, 16);
			if (data && size < desc.Size)
			{
				unsigned char padded[16] = {};
				std::memcpy(padded, data, size);
				return GRHIDevice->CreateBuffer(desc, padded);
			}
			return GRHIDevice->CreateBuffer(desc, data);
		}

		float Length(const Vector4 &value)
		{
			return std::sqrt(value.SquareLength());
		}

		void AppendLegacyInstance(const PacketClusterInstance &instance, FramePacket &packet)
		{
			for (unsigned int i = 0; i < instance.mesh->GetSubMeshCount(); ++i)
			{
				PacketUnit unit;
				unit.nodeKey = instance.nodeKey;
				unit.mesh = instance.mesh;
				unit.material = instance.materials[i];
				unit.subMesh = static_cast<int>(i);
				unit.worldMatrix = instance.worldMatrix;
				unit.worldBounds = instance.worldBounds;
				unit.worldPos = instance.worldBounds.GetCenter();
				packet.opaqueUnits.push_back(std::move(unit));
			}
		}

		bool VisibilityMaterialEligible(const std::shared_ptr<Pass> &pass,
			const std::shared_ptr<Material> &material, const std::shared_ptr<Mesh> &mesh)
		{
			return mesh && !mesh->IsSkinnedMesh() && material && material->GetOpaque()
				&& material->GetAlphaMode() == AlphaMode::OPAQUE && !material->GetWindEnabled()
				&& material->GetShaderForPass(pass->GetRenderIndex()) == nullptr;
		}

		bool ConeTransformSafe(const Matrix4 &world)		{
			const Vector4 x(world.Raw[0], world.Raw[1], world.Raw[2], 0.0f);
			const Vector4 y(world.Raw[4], world.Raw[5], world.Raw[6], 0.0f);
			const Vector4 z(world.Raw[8], world.Raw[9], world.Raw[10], 0.0f);
			const float lx = Length(x);
			const float ly = Length(y);
			const float lz = Length(z);
			if (lx <= 0.0f || ly <= 0.0f || lz <= 0.0f)
				return false;
			const float maximum = std::max({ lx, ly, lz });
			const float minimum = std::min({ lx, ly, lz });
			if (maximum - minimum > maximum * 1e-3f)
				return false;
			return std::abs(x * y) + std::abs(x * z) + std::abs(y * z) <= maximum * maximum * 1e-3f;
		}

		std::vector<Vector4> MakeFrustumPlanes(const FramePacket &packet)
		{
			std::vector<Vector4> planes;
			planes.reserve(6);
			for (const auto &plane : packet.camera.frustum.GetPlanes())
			{
				const Vector4 normal = plane.GetNormal();
				planes.emplace_back(normal.x, normal.y, normal.z, plane.GetDistance());
			}
			return planes;
		}

		void SetNamed(RHICommandList *cmd, const char *name, unsigned int binding, const RHIBufferRef &buffer)
		{
			cmd->SetStorageBufferNamed(name, binding, buffer);
		}

		void SetVisibilityBinding(RHICommandList *cmd, const char *name, unsigned int binding, const RHIBufferRef &buffer)
		{
			if (GRHIDevice->GetBackend() == RHIBackend::METAL)
				cmd->SetStorageBuffer(binding, buffer);
			else
				cmd->SetStorageBufferNamed(name, binding, buffer);
		}

		void BindClusterTextures(RHICommandList *cmd, const std::shared_ptr<Pass> &pass,
			const std::shared_ptr<Material> &material)
		{
			for (const auto &texture : material->GetTextures())
				cmd->SetTexture(texture.first, texture.second->GetRHITexture());
			if (material->GetTextures().find(Material::DIFFUSE_TEXTURE) == material->GetTextures().end())
				cmd->SetTexture(Material::DIFFUSE_TEXTURE, GetDummyTexture2D()->GetRHITexture());
			if (material->GetTextures().find(Material::NORMAL_TEXTURE) == material->GetTextures().end())
				cmd->SetTexture(Material::NORMAL_TEXTURE, GetDummyNormalTexture()->GetRHITexture());
			for (unsigned int i = 0; i < pass->GetTextureCount(true); ++i)
			{
				auto texture = pass->GetTextureAt(i, true);
				cmd->SetTexture(texture->GetName(), texture->GetRHITexture());
			}
		}

		std::shared_ptr<Shader> ResolveClusterShader(const std::shared_ptr<Pass> &pass,
			const std::shared_ptr<Material> &material, const std::shared_ptr<Mesh> &mesh)
		{
			if (auto shader = material->GetShaderForPass(pass->GetRenderIndex()))
				return shader;
			unsigned int flags = material->GetTextureFlags();
			if (material->GetAlphaMode() == AlphaMode::MASK)
				flags |= static_cast<unsigned int>(ShaderTexture::ALPHA_TEST);
			if (material->GetTwoSided())
				flags |= static_cast<unsigned int>(ShaderTexture::TWO_SIDED);
			const ShaderType type = mesh->IsSkinnedMesh() ? ShaderType::SKINNED_MESH : ShaderType::STATIC_MESH;
			auto shader = pass->GetShader(type, flags);
			if (!shader)
				shader = pass->GetShader(type, flags & ~static_cast<unsigned int>(ShaderTexture::TWO_SIDED));
			if (!shader)
				shader = pass->GetShader(type, material->GetTextureFlags());
			return shader;
		}
	}

	struct ProjectionFactor
	{
		float value = 0.0f;
		std::uint64_t lastSeenFrame = 0;
	};

	struct ClusterRenderer::Impl
	{
		struct VisibilityTarget
		{
			RHIBufferRef packed;
			RHIBufferRef depth;
			RHIBufferRef identity;
			int width = 0;
			int height = 0;
			bool compatibility32 = false;
		};
		std::array<VisibilityTarget, 3> visibilityTargets;
		VisibilityTarget *visibility = nullptr;
		RHIShaderModuleRef selectModule;
		RHIShaderModuleRef cullModule;
		RHIShaderModuleRef softwareModule;
		RHIShaderModuleRef hardwareModule;
		std::map<std::pair<std::string, std::string>, std::shared_ptr<PipelineEntry>> pipelines;
		std::unordered_map<std::string, ProjectionFactor> projectionFactors;
		std::vector<BatchWork> batches;
		FrameBuffers buffers;
		RHIBufferRef constantVertex;
		std::uint64_t preparedFrameIndex = 0;
		std::uint32_t candidateInstances = 0;
		std::uint32_t fallbackInstances = 0;
		bool visibilityActive = false;
		bool visibilityRequested = false;
		bool visibilityCompatibility32 = false;
		bool visibilityProbeAttempted = false;
		std::uint32_t visibilityFallbacks = 0;
		float visibilityRasterCpuMs = 0.0f;
		float visibilityResolveCpuMs = 0.0f;
		std::string visibilityFallbackReason;

		bool EnsureModules()
		{
			if (selectModule && cullModule)
				return true;
			auto blob = [](const std::string &text,
				const std::vector<std::pair<std::string, std::string>> &defines = {})
			{
				RHIShaderBlob blob;
				blob.Data.assign(text.begin(), text.end());
				blob.Defines = defines;
				blob.IsSource = true;
				return blob;
			};
#if WITH_DBG_OVERLAY
			constexpr bool debugOverlay = true;
#else
			constexpr bool debugOverlay = false;
#endif
			ShaderCompileInput selectInput = BuildComputeShaderCompileInput(
				"ClusterSelect", ClusterSelectShaderSource, {}, false, debugOverlay);
			ShaderCompileInput cullInput = BuildComputeShaderCompileInput(
				"ClusterCull", ClusterCullShaderSource, {}, false, debugOverlay);
			selectModule = GRHIDevice->CreateComputeModule("ClusterSelect", blob(selectInput.computeSource, selectInput.defines));
			cullModule = GRHIDevice->CreateComputeModule("ClusterCull", blob(cullInput.computeSource, cullInput.defines));
			return selectModule && selectModule->IsValid() && cullModule && cullModule->IsValid();
		}

		bool HardwareVisibilitySupported() const
		{
			if (!visibilityActive || !GRHIDevice || std::getenv("FURY_VISIBILITY_SOFTWARE_ONLY"))
				return false;
			const auto &caps = GRHIDevice->GetCapabilities();
			return caps.SupportsVisibilityPacked64 && caps.SupportsFragmentPrimitiveID
				&& caps.SupportsIndirectCount && caps.SupportsIndirectFirstInstance
				&& caps.SupportsMultiDrawIndirect && caps.SupportsShaderDrawID && caps.MaxDrawIndirectCount > 0;
		}

		bool EnsureVisibilityModules()
		{
			if (!visibilityActive)
				return true;
			auto blob = [](const std::string &text) {
				RHIShaderBlob blob;
				blob.Data.assign(text.begin(), text.end());
				blob.IsSource = true;
				return blob;
			};
			const bool metal = GRHIDevice->GetBackend() == RHIBackend::METAL;
			if (!softwareModule)
			{
				if (metal)
				{
					std::string source;
					std::string resourceError;
					if (!LoadOrStoreTextShaderResource(MetalVisibilityCacheKey("software", MetalVisibilitySoftwareSource), ".metal",
						MetalVisibilitySoftwareSource, source, resourceError))
						return false;
					softwareModule = GRHIDevice->CreateComputeModule("ClusterVisibilitySoftware", blob(source));
				}
				else
				{
					auto shader = Shader::Create(visibilityCompatibility32 ? "VisibilitySoftware32" : "VisibilitySoftware64", ShaderType::OTHER);
					shader->AddDefine(visibilityCompatibility32 ? "VISIBILITY_COMPAT32" : "VISIBILITY_PACKED64");
					if (!shader->LoadAndCompileCompute(FileUtil::GetAbsPath("Resource/Shader/VisibilitySoftware.glsl")))
						return false;
					softwareModule = shader->GetRHIModule();
				}
			}
			if (HardwareVisibilitySupported() && !hardwareModule)
			{
				if (metal)
				{
					std::string vertexSource;
					std::string fragmentSource;
					std::string resourceError;
					if (!LoadOrStoreTextShaderResource(MetalVisibilityCacheKey("hardware-vertex", MetalVisibilityHardwareVertexSource), ".metal",
						MetalVisibilityHardwareVertexSource, vertexSource, resourceError)
						|| !LoadOrStoreTextShaderResource(MetalVisibilityCacheKey("hardware-fragment", MetalVisibilityHardwareFragmentSource), ".metal",
						MetalVisibilityHardwareFragmentSource, fragmentSource, resourceError))
						return false;
					hardwareModule = GRHIDevice->CreateShaderModule("ClusterVisibilityHardware",
						blob(vertexSource), blob(fragmentSource), RHIShaderBlob{});
				}
				else
				{
					auto shader = Shader::Create("VisibilityHardware64", ShaderType::STATIC_MESH);
					shader->AddDefine("CLUSTER_BASE_INSTANCE");
					if (!shader->LoadAndCompile(FileUtil::GetAbsPath("Resource/Shader/VisibilityHardware.glsl")))
						return false;
					hardwareModule = shader->GetRHIModule();
				}
			}
			return softwareModule && softwareModule->IsValid()
				&& (!HardwareVisibilitySupported() || (hardwareModule && hardwareModule->IsValid()));
		}

		std::shared_ptr<PipelineEntry> GetPipeline(const std::shared_ptr<Pass> &pass,
			const std::shared_ptr<Material> &material, const std::shared_ptr<Mesh> &mesh, bool visibility)
		{
			auto base = ResolveClusterShader(pass, material, mesh);
			if (!base)
			{
				FURYW << "Cluster GBuffer shader missing for material '" << material->GetName() << "'";
				return nullptr;
			}
			mesh->UpdateBuffer();
			const std::array<RHIBufferRef, 5> sourceBuffers = {
				mesh->Positions.GetRHIBuffer(), mesh->Normals.GetRHIBuffer(), mesh->Tangents.GetRHIBuffer(),
				mesh->UVs.GetRHIBuffer(), mesh->Colors.GetRHIBuffer()
			};
			const auto key = std::make_pair(base->GetUUID(), mesh->GetUUID());
			auto found = pipelines.find(key);
			if (found != pipelines.end() && found->second->materialVersion == material->GetRenderVersion()
				&& found->second->sourceBuffers == sourceBuffers && (!visibility || found->second->resolvePipeline))
			{
				found->second->lastSeenFrame = preparedFrameIndex;
				return found->second;
			}
			auto entry = std::make_shared<PipelineEntry>();
			entry->sourceBuffers = sourceBuffers;
			entry->lastSeenFrame = preparedFrameIndex;
			entry->shader = Shader::Create(base->GetName() + "_cluster", base->GetType(), base->GetTextureFlags());
			for (const auto &define : base->GetDefines())
				entry->shader->AddDefine(define);
			entry->shader->AddDefine("CLUSTER_BASE_INSTANCE");
			if (!entry->shader->LoadAndCompile(base->GetFilePath()))
			{
				FURYE << "Cluster GBuffer shader compilation failed for material '" << material->GetName() << "'";
				return nullptr;
			}
			entry->module = entry->shader->GetRHIModule();
			if (!entry->module)
				return nullptr;

			RHIGraphicsPipelineDesc desc;
			desc.Name = base->GetName() + "_cluster";
			desc.DepthTest = true;
			desc.DepthWrite = true;
			desc.Cull = material->GetTwoSided() ? CullMode::NONE : CullMode::BACK;
			unsigned int stream = 0;
			auto add = [&](const std::string &name, const RHIBufferRef &buffer, int components, bool empty)
			{
				const int location = entry->module->ResolveAttribLocation(name);
				if (location < 0)
					return;
				RHIVertexAttribute attr;
				attr.Name = name;
				attr.Format = components == 2 ? RHIVertexFormat::FLOAT2 :
					components == 4 ? RHIVertexFormat::FLOAT4 : RHIVertexFormat::FLOAT3;
				attr.Offset = 0;
				attr.Stride = components * sizeof(float);
				attr.Stream = stream;
				attr.Location = location;
				attr.ConstantFill = empty;
				desc.VertexAttributes.push_back(attr);
				if (empty)
				{
					if (!constantVertex)
					{
						const float fill[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
						constantVertex = MakeBuffer("ClusterConstantVertex", RHIBufferType::VERTEX, sizeof(fill), fill);
					}
					entry->vertexBuffers.push_back({ stream, constantVertex });
				}
				else
				{
					entry->vertexBuffers.push_back({ stream, buffer });
				}
				++stream;
			};
			add(mesh->Positions.Name, mesh->Positions.GetRHIBuffer(), 3, mesh->Positions.Data.empty());
			add(mesh->Normals.Name, mesh->Normals.GetRHIBuffer(), 3, mesh->Normals.Data.empty());
			add(mesh->Tangents.Name, mesh->Tangents.GetRHIBuffer(), 3, mesh->Tangents.Data.empty());
			add(mesh->UVs.Name, mesh->UVs.GetRHIBuffer(), 2, mesh->UVs.Data.empty());
			add(mesh->Colors.Name, mesh->Colors.GetRHIBuffer(), 4, mesh->Colors.Data.empty());
			entry->pipeline = GRHIDevice->CreateGraphicsPipeline(desc, entry->module);
			if (!entry->pipeline)
				return nullptr;
			if (visibility)
			{
				if (HardwareVisibilitySupported())
				{
					RHIGraphicsPipelineDesc hardwareDesc;
					hardwareDesc.Name = base->GetName() + "_visibility";
					hardwareDesc.DepthTest = false;
					hardwareDesc.DepthWrite = false;
					hardwareDesc.ColorWrite = false;
					hardwareDesc.Cull = desc.Cull;
					RHIVertexAttribute position;
					position.Name = "vertex_position";
					position.Format = RHIVertexFormat::FLOAT3;
					position.Stride = 3 * sizeof(float);
					position.Location = GRHIDevice->GetBackend() == RHIBackend::METAL ? 0 : hardwareModule->ResolveAttribLocation(position.Name);
					hardwareDesc.VertexAttributes.push_back(position);
					entry->visibilityHardwarePipeline = GRHIDevice->CreateGraphicsPipeline(hardwareDesc, hardwareModule);
					if (!entry->visibilityHardwarePipeline)
						return nullptr;
				}
				entry->resolveShader = Shader::Create(base->GetName() + "_visibility_resolve", base->GetType(), base->GetTextureFlags());
				for (const auto &define : base->GetDefines())
					entry->resolveShader->AddDefine(define);
				entry->resolveShader->AddDefine("CLUSTER_BASE_INSTANCE");
				entry->resolveShader->AddDefine("VISIBILITY_RESOLVE");
				if (visibilityCompatibility32)
					entry->resolveShader->AddDefine("VISIBILITY_COMPAT32");
				if (!entry->resolveShader->LoadAndCompile(base->GetFilePath()))
					return nullptr;
				RHIGraphicsPipelineDesc resolveDesc;
				resolveDesc.Name = base->GetName() + "_visibility_resolve";
				resolveDesc.DepthTest = true;
				resolveDesc.DepthWrite = true;
				resolveDesc.DepthFunc = CompareMode::LESS;
				resolveDesc.Cull = CullMode::NONE;
				entry->resolvePipeline = GRHIDevice->CreateGraphicsPipeline(resolveDesc, entry->resolveShader->GetRHIModule());
				if (!entry->resolvePipeline)
					return nullptr;
			}
			entry->materialVersion = material->GetRenderVersion();
			pipelines[key] = entry;
			return entry;
		}

		void PrepareBatches(FramePacket &packet, const std::shared_ptr<Pass> &pass)
		{
			batches.clear();
			buffers = FrameBuffers();
			candidateInstances = static_cast<std::uint32_t>(packet.clusterInstances.size());
			fallbackInstances = 0;
			std::vector<PacketClusterInstance> accepted;
			std::vector<GpuInstance> gpuInstances;
			std::vector<ClusterLodGpuCluster> gpuClusters;
			std::vector<ClusterLodGpuGroup> gpuGroups;
			std::vector<std::uint32_t> instanceMaterials;
			std::map<const Mesh *, MeshResources> meshes;
			std::size_t capacityBudget = 262144;
			if (const char *value = std::getenv("FURY_CLUSTER_LOD_BUDGET"))
				capacityBudget = std::max<size_t>(std::strtoull(value, nullptr, 10), 1);
			if (visibilityActive)
				capacityBudget = std::min<size_t>(capacityBudget, RHI_VISIBILITY_MAX_VISIBLE_RECORDS);
			std::size_t used = 0;
			for (const auto &instance : packet.clusterInstances)
			{
				const auto &asset = instance.mesh->GetClusterLodAsset();
				const std::size_t leafCount = std::count_if(asset->clusters.begin(), asset->clusters.end(),
					[](const ClusterLodCluster &cluster) { return cluster.level == 0; });
				if (used + leafCount > capacityBudget || instance.mesh->GetSubMeshCount() > MaxSubmeshes)
				{
					AppendLegacyInstance(instance, packet);
					++fallbackInstances;
					continue;
				}
				const std::uint32_t selectedOffset = static_cast<std::uint32_t>(used);
				used += leafCount;
				const Mesh *key = instance.mesh.get();
				if (meshes.find(key) == meshes.end())
				{
					MeshResources resources;
					resources.mesh = key;
					resources.clusterOffset = gpuClusters.size();
					resources.groupOffset = gpuGroups.size();
					meshes.emplace(key, resources);
				}
				MeshResources &resources = meshes[key];
				if (resources.mergedIndices == nullptr)
				{
					resources.clusterOffset = gpuClusters.size();
					resources.groupOffset = gpuGroups.size();
					for (ClusterLodGpuCluster cluster : asset->gpu_clusters)
					{
						if (cluster.group_index != InvalidCluster) cluster.group_index += resources.groupOffset;
						if (cluster.parent_group_index != InvalidCluster) cluster.parent_group_index += resources.groupOffset;
						gpuClusters.push_back(cluster);
					}
					for (ClusterLodGpuGroup group : asset->gpu_groups)
					{
						if (group.parent_group_index != InvalidCluster)
							group.parent_group_index += resources.groupOffset;
						gpuGroups.push_back(group);
					}
					resources.mergedIndices = MakeBuffer("ClusterMergedIndices", RHIBufferType::INDEX,
						asset->merged_indices->size() * sizeof(std::uint32_t), asset->merged_indices->data());
				}

				GpuInstance gpu;
				std::memcpy(gpu.world, instance.worldMatrix.Raw, sizeof(gpu.world));
				const Vector4 center = instance.worldBounds.GetCenter();
				const float radius = instance.worldBounds.GetInfinite() ? 1e9f : Length(instance.worldBounds.GetExtents());
				gpu.sphere[0] = center.x;
				gpu.sphere[1] = center.y;
				gpu.sphere[2] = center.z;
				gpu.sphere[3] = radius;
				gpu.camera[0] = packet.camera.worldPos.x;
				gpu.camera[1] = packet.camera.worldPos.y;
				gpu.camera[2] = packet.camera.worldPos.z;
				const float desired = packet.viewportH * 0.5f * packet.camera.projectionMatrix.Raw[5];
				auto previous = projectionFactors.find(instance.nodeUuid);
				const float effective = ClusterLodUpdateProjectionFactor(desired,
					previous == projectionFactors.end() ? 0.0f : previous->second.value);
				projectionFactors[instance.nodeUuid] = { effective, preparedFrameIndex };
				gpu.camera[3] = effective;
				gpu.scaleThreshold[0] = ClusterLodConservativeScale(instance.worldMatrix.Raw);
				gpu.scaleThreshold[1] = packet.clusterLodError;
				gpu.scaleThreshold[2] = ConeTransformSafe(instance.worldMatrix) ? 1.0f : 0.0f;
				gpu.scaleThreshold[3] = 0.0f;
				gpu.offsets[0] = resources.clusterOffset;
				gpu.offsets[1] = asset->clusters.size();
				gpu.offsets[2] = selectedOffset;
				gpu.offsets[3] = leafCount;
				gpuInstances.push_back(gpu);
				accepted.push_back(instance);
			}
			packet.clusterInstances = std::move(accepted);
			if (packet.clusterInstances.empty())
				return;

			std::size_t visibleOffset = 0;
			std::size_t argumentOffset = 0;
			std::size_t countOffset = 0;
			const std::uint32_t maxDrawCount = std::max(1u, GRHIDevice->GetCapabilities().MaxDrawIndirectCount);
			instanceMaterials.assign(packet.clusterInstances.size() * MaxSubmeshes, InvalidCluster);
			for (const auto &[key, resources] : meshes)
			{
				const auto &asset = key->GetClusterLodAsset();
				for (unsigned int materialIndex = 0; materialIndex < key->GetSubMeshCount(); ++materialIndex)
				{
					std::map<const Material *, std::pair<std::shared_ptr<Material>, std::size_t>> capacities;
					for (const auto &instance : packet.clusterInstances)
					{
						if (instance.mesh.get() != key)
							continue;
						const auto &material = instance.materials[materialIndex];
						auto &entry = capacities[material.get()];
						entry.first = material;
						entry.second += std::count_if(asset->clusters.begin(), asset->clusters.end(),
							[&](const ClusterLodCluster &cluster)
							{
								return cluster.level == 0 && cluster.material_index == materialIndex;
							});
					}
					for (const auto &[materialKey, entry] : capacities)
					{
						const auto &material = entry.first;
						const std::size_t capacity = entry.second;
						if (capacity == 0)
							continue;
						BatchWork batch;
						batch.mesh = key->GetLodMesh(0);
						batch.material = material;
						batch.visibility = visibilityActive && VisibilityMaterialEligible(pass, batch.material, batch.mesh);
						batch.capacity = capacity;
						batch.mergedIndices = resources.mergedIndices;
						batch.gpu.a[0] = resources.clusterOffset;
						batch.gpu.a[1] = materialIndex;
						batch.gpu.a[2] = visibleOffset;
						batch.gpu.a[3] = argumentOffset;
						batch.gpu.b[0] = countOffset;
						batch.gpu.b[1] = gpuInstances.size();
						batch.gpu.b[2] = capacity;
						batch.gpu.b[3] = batches.size();
						for (std::size_t instanceIndex = 0; instanceIndex < packet.clusterInstances.size(); ++instanceIndex)
						{
							const auto &instance = packet.clusterInstances[instanceIndex];
							if (instance.mesh.get() == key && instance.materials[materialIndex].get() == materialKey)
								instanceMaterials[instanceIndex * MaxSubmeshes + materialIndex] = batch.gpu.b[3];
						}
						batches.push_back(std::move(batch));
						visibleOffset += capacity;
						argumentOffset += capacity;
						countOffset += (capacity + maxDrawCount - 1)
							/ maxDrawCount;
					}
				}
			}

			std::vector<GpuBatch> gpuBatches;
			std::vector<std::uint32_t> batchVisibility;
			for (const BatchWork &batch : batches)
			{
				gpuBatches.push_back(batch.gpu);
				batchVisibility.push_back(batch.visibility ? 1u : 0u);
			}
			buffers.instances = MakeBuffer("ClusterInstances", RHIBufferType::STORAGE,
				gpuInstances.size() * sizeof(GpuInstance), gpuInstances.data());
			buffers.clusters = MakeBuffer("ClusterRecords", RHIBufferType::STORAGE,
				gpuClusters.size() * sizeof(ClusterLodGpuCluster), gpuClusters.data());
			buffers.groups = MakeBuffer("ClusterGroups", RHIBufferType::STORAGE,
				gpuGroups.size() * sizeof(ClusterLodGpuGroup), gpuGroups.data());
			buffers.selectedCounts = MakeBuffer("ClusterSelectedCounts", RHIBufferType::STORAGE,
				gpuInstances.size() * sizeof(std::uint32_t));
			buffers.selectedPairs = MakeBuffer("ClusterSelectedPairs", RHIBufferType::STORAGE,
				used * sizeof(std::uint32_t) * 2);
			const auto planes = MakeFrustumPlanes(packet);
			buffers.frustum = MakeBuffer("ClusterFrustum", RHIBufferType::STORAGE,
				planes.size() * sizeof(Vector4), planes.data());
			buffers.batches = MakeBuffer("ClusterBatchRecords", RHIBufferType::STORAGE,
				gpuBatches.size() * sizeof(GpuBatch), gpuBatches.data());
			buffers.visibleRecords = MakeBuffer("ClusterVisibleRecords", RHIBufferType::STORAGE,
				visibleOffset * sizeof(VisibleRecord));
			buffers.arguments = MakeBuffer("ClusterIndirectArguments", RHIBufferType::STORAGE,
				argumentOffset * sizeof(RHIIndirectDrawArgs), nullptr, true);
			buffers.counts = MakeBuffer("ClusterIndirectCounts", RHIBufferType::STORAGE,
				countOffset * sizeof(std::uint32_t), nullptr, true);
			buffers.stats = MakeBuffer("ClusterStats", RHIBufferType::STORAGE, 16 * sizeof(std::uint32_t));
			buffers.limits = MakeBuffer("ClusterLimits", RHIBufferType::STORAGE,
				sizeof(maxDrawCount), &maxDrawCount);
			buffers.instanceMaterials = MakeBuffer("ClusterInstanceMaterials", RHIBufferType::STORAGE,
				instanceMaterials.size() * sizeof(std::uint32_t), instanceMaterials.data());
			buffers.visibilityBatches = MakeBuffer("VisibilityBatches", RHIBufferType::STORAGE,
				batchVisibility.size() * sizeof(std::uint32_t), batchVisibility.data());
			buffers.routeCounts = MakeBuffer("VisibilityRouteCounts", RHIBufferType::STORAGE,
				batches.size() * 4 * sizeof(std::uint32_t));
			buffers.routes = MakeBuffer("VisibilityRoutes", RHIBufferType::STORAGE,
				visibleOffset * sizeof(std::uint32_t));
			if (visibilityActive && visibility)
			{
				buffers.visibilityStats = MakeBuffer("VisibilityStats", RHIBufferType::STORAGE, 32 * sizeof(std::uint32_t));
				VisibilityParams params = {};
				std::memcpy(params.view, packet.camera.invertWorldMatrix.Raw, sizeof(params.view));
				std::memcpy(params.projection, packet.camera.projectionMatrix.Raw, sizeof(params.projection));
				params.cameraNear = packet.camera.nearClip;
				params.cameraFar = packet.camera.farClip;
				params.width = visibility->width;
				params.height = visibility->height;
				params.yDown = 0u;
				buffers.visibilityParams = MakeBuffer("VisibilityParams", RHIBufferType::STORAGE, sizeof(params), &params);
			}
			const bool validBuffers = buffers.instances && buffers.clusters && buffers.groups
				&& buffers.selectedCounts && buffers.selectedPairs && buffers.frustum && buffers.batches
				&& buffers.visibleRecords && buffers.arguments && buffers.counts && buffers.stats && buffers.limits
				&& buffers.instanceMaterials && buffers.visibilityBatches && buffers.routeCounts && buffers.routes
				&& (!visibilityActive || (buffers.visibilityStats && buffers.visibilityParams));
			if (!validBuffers)
			{
				visibilityFallbackReason = visibilityActive ? "visibility frame buffer allocation failed" : "";
				Fallback(packet);
				return;
			}
		}

		void Fallback(FramePacket &packet)
		{
			fallbackInstances += static_cast<std::uint32_t>(packet.clusterInstances.size());
			for (const auto &instance : packet.clusterInstances)
				AppendLegacyInstance(instance, packet);
			packet.clusterInstances.clear();
			batches.clear();
			buffers = FrameBuffers();
		}

		bool EnsureVisibilityTarget(FramePacket &packet, const std::shared_ptr<Pass> &pass)
		{
			visibility = nullptr;
			if (!visibilityActive)
				return true;
			const int width = pass->GetViewPortWidth();
			const int height = pass->GetViewPortHeight();
			if (width <= 0 || height <= 0)
			{
				visibilityActive = false;
				visibilityFallbackReason = "visibility target is empty";
				return false;
			}
			const std::uint64_t pixels = std::uint64_t(width) * std::uint64_t(height);
			if (pixels > GRHIDevice->GetCapabilities().MaxVisibilityPixels)
			{
				visibilityActive = false;
				visibilityFallbackReason = "visibility target exceeds the storage range";
				return false;
			}
			std::uint64_t bytes = 0;
			const bool validBytes = visibilityCompatibility32
				? ComputeVisibilityCompatBufferBytes(width, height, bytes)
				: ComputeVisibilityBufferBytes(width, height, bytes);
			if (!validBytes || bytes > std::numeric_limits<size_t>::max())
			{
				visibilityActive = false;
				visibilityFallbackReason = "visibility target byte size overflow";
				return false;
			}
			VisibilityTarget &target = visibilityTargets[packet.frameIndex % visibilityTargets.size()];
			if (target.width != width || target.height != height || target.compatibility32 != visibilityCompatibility32)
				target = VisibilityTarget();
			target.compatibility32 = visibilityCompatibility32;
			if (visibilityCompatibility32)
			{
				if (!target.depth) target.depth = MakeBuffer("VisibilityDepth", RHIBufferType::STORAGE, bytes);
				if (!target.identity) target.identity = MakeBuffer("VisibilityIdentity", RHIBufferType::STORAGE, bytes);
			}
			else if (!target.packed)
				target.packed = MakeBuffer("VisibilityPacked", RHIBufferType::STORAGE, bytes);
			if (visibilityCompatibility32 ? (!target.depth || !target.identity) : !target.packed)
			{
				visibilityActive = false;
				visibilityFallbackReason = "visibility storage allocation failed";
				return false;
			}
			target.width = width;
			target.height = height;
			visibility = &target;
			return true;
		}

		void Prepare(FramePacket &packet, const std::shared_ptr<Pass> &pass)
		{
			preparedFrameIndex = packet.frameIndex;
			visibilityRequested = packet.visibilityRequested;
			visibilityActive = false;
			visibilityCompatibility32 = false;
			visibilityFallbacks = 0;
			visibilityRasterCpuMs = 0.0f;
			visibilityResolveCpuMs = 0.0f;
			visibilityFallbackReason.clear();
			if (!packet.visibilityRequested)
				visibilityProbeAttempted = false;
			else if (!packet.clusterLodEnabled)
				visibilityFallbackReason = "GPU cluster rendering is disabled";
			else if (GRHIDevice)
			{
				const auto &caps = GRHIDevice->GetCapabilities();
				visibilityActive = (caps.SupportsVisibilityPacked64 || caps.SupportsVisibilityCompatibility32)
					&& caps.MaxVisibilityPixels > 0;
				visibilityCompatibility32 = visibilityActive && !caps.SupportsVisibilityPacked64;
				if (!visibilityActive)
				{
					if (RHI::VisibilityProbeFailed())
						visibilityFallbackReason = "visibility execution probe failed";
					else if (GRHIDevice->GetBackend() != RHIBackend::METAL && GRHIDevice->GetBackend() != RHIBackend::VULKAN)
						visibilityFallbackReason = "backend does not support visibility rendering";
					else if (caps.MaxVisibilityPixels == 0)
						visibilityFallbackReason = "visibility storage range is unavailable";
					else
					{
						visibilityFallbackReason = "visibility capability probe pending";
						if (!visibilityProbeAttempted)
						{
							RHI::RequestVisibilityProbe();
							visibilityProbeAttempted = true;
						}
					}
				}
			}
			else
				visibilityFallbackReason = "no RHI device";
			if (packet.clusterLodEnabled && !packet.clusterInstances.empty() && Cmd() && !Cmd()->HasDepthAttachment())
			{
				visibilityFallbackReason = "visibility target has no depth attachment";
				Fallback(packet);
				return;
			}
			EnsureVisibilityTarget(packet, pass);
			if (!packet.clusterInstances.empty())
				PrepareBatches(packet, pass);
			for (auto it = projectionFactors.begin(); it != projectionFactors.end();)
				it = it->second.lastSeenFrame == preparedFrameIndex ? std::next(it) : projectionFactors.erase(it);
			auto prunePipelines = [&]()
			{
				for (auto it = pipelines.begin(); it != pipelines.end();)
					it = it->second->lastSeenFrame == preparedFrameIndex ? std::next(it) : pipelines.erase(it);
			};
			if (packet.clusterInstances.empty())
			{
				prunePipelines();
				return;
			}
			if (!EnsureModules())
			{
				FURYE << "Cluster compute shader creation failed; using legacy rendering";
				Fallback(packet);
				return;
			}
			if (visibilityActive && !EnsureVisibilityModules())
			{
				visibilityFallbackReason = "visibility shader preflight failed";
				Fallback(packet);
				return;
			}
			const auto &caps = GRHIDevice->GetCapabilities();
			const bool indirectValid = caps.SupportsIndirectCount && caps.SupportsIndirectFirstInstance
				&& caps.SupportsMultiDrawIndirect && caps.SupportsShaderDrawID && caps.MaxDrawIndirectCount > 0;
			for (BatchWork &batch : batches)
			{
				if (!indirectValid && (!visibilityActive || !batch.visibility))
				{
					if (visibilityFallbackReason.empty())
						visibilityFallbackReason = "unsupported material requires unavailable indirect rendering";
					Fallback(packet);
					return;
				}
				if (batch.visibility)
				{
					batch.mesh->UpdateBuffer();
					const auto &asset = batch.mesh->GetClusterLodAsset();
					const bool validBudget = batch.gpu.a[2] + batch.capacity <= RHI_VISIBILITY_MAX_VISIBLE_RECORDS
						&& asset && std::all_of(asset->gpu_clusters.begin(), asset->gpu_clusters.end(),
							[](const ClusterLodGpuCluster &cluster) { return cluster.index_count <= RHI_VISIBILITY_MAX_CLUSTER_TRIANGLES * 3; });
					if (!validBudget || !batch.mergedIndices || !batch.mesh->Positions.GetRHIBuffer())
					{
						visibilityFallbackReason = "visibility mesh or record budget preflight failed";
						Fallback(packet);
						return;
					}
				}
				if (visibilityActive && !batch.visibility)
					++visibilityFallbacks;
				batch.pipeline = GetPipeline(pass, batch.material, batch.mesh, batch.visibility);
				if (!batch.pipeline)
				{
					Fallback(packet);
					return;
				}
			}
			prunePipelines();
		}

		void DispatchVisibilitySoftware(FramePacket &packet, const BatchWork &batch, int identityPass)
		{
			if (!batch.visibility || !visibility || batch.capacity == 0)
				return;
			auto *cmd = Cmd();
			if (std::getenv("FURY_VISIBILITY_DEBUG") && packet.frameIndex == 30)
			{
				const auto &debugBuffer = visibilityCompatibility32 ? visibility->depth : visibility->packed;
				FURYI << "Visibility software dispatch batch=" << batch.gpu.b[3] << " capacity=" << batch.capacity
					<< " module=" << softwareModule->GetNativeHandle() << " visibility=" << debugBuffer->GetNativeHandle();
			}
			cmd->BindShaderModule(softwareModule);
			SetVisibilityBinding(cmd, "ClusterInstances", 0, buffers.instances);
			SetVisibilityBinding(cmd, "Clusters", 1, buffers.clusters);
			SetVisibilityBinding(cmd, "ClusterVisibleRecords", 2, buffers.visibleRecords);
			SetVisibilityBinding(cmd, "VisibilityRoutes", 3, buffers.routes);
			SetVisibilityBinding(cmd, "VisibilityRouteCounts", 4, buffers.routeCounts);
			SetVisibilityBinding(cmd, "MergedIndices", 5, batch.mergedIndices);
			SetVisibilityBinding(cmd, "SourcePositions", 6, batch.mesh->Positions.GetRHIBuffer());
			if (visibilityCompatibility32)
			{
				SetVisibilityBinding(cmd, "VisibilityDepth", 7, visibility->depth);
				SetVisibilityBinding(cmd, "VisibilityIdentity", 8, visibility->identity);
				SetVisibilityBinding(cmd, "VisibilityStats", 9, buffers.visibilityStats);
				cmd->SetUniformInt("identity_pass", identityPass);
			}
			else
			{
				SetVisibilityBinding(cmd, "VisibilityPacked", 7, visibility->packed);
				SetVisibilityBinding(cmd, "VisibilityStats", 8, buffers.visibilityStats);
			}
			cmd->SetUniformMatrix("view_matrix", packet.camera.invertWorldMatrix);
			cmd->SetUniformMatrix("projection_matrix", packet.camera.projectionMatrix);
			if (GRHIDevice->GetBackend() == RHIBackend::METAL)
				SetVisibilityBinding(cmd, "VisibilityCamera", 11, buffers.visibilityParams);
			cmd->SetUniformInt("visible_offset", static_cast<int>(batch.gpu.a[2]));
			cmd->SetUniformInt("batch_id", static_cast<int>(batch.gpu.b[3]));
			cmd->SetUniformInt("two_sided", batch.material->GetTwoSided() ? 1 : 0);
			cmd->SetUniformFloat("camera_near", packet.camera.nearClip);
			cmd->SetUniformFloat("camera_far", packet.camera.farClip);
			cmd->SetUniformInt("viewport_width", visibility->width);
			cmd->SetUniformInt("viewport_height", visibility->height);
			cmd->SetUniformInt("y_down", 0);
			cmd->Dispatch(batch.capacity, 1, 1);
		}

		void ResolveVisibilityBatch(FramePacket &packet, const std::shared_ptr<Pass> &pass, const BatchWork &batch)
		{
			if (!batch.visibility || !visibility)
				return;
			auto *cmd = Cmd();
			const auto &entry = batch.pipeline;
			cmd->SetPipeline(entry->resolvePipeline);
			entry->resolveShader->BindCameraData(packet.camera);
			for (const auto &uniform : batch.material->GetUniforms())
				uniform.second->BindAt(cmd->ResolveUniform(uniform.first));
			BindClusterTextures(cmd, pass, batch.material);
			SetNamed(cmd, "ClusterInstances", 0, buffers.instances);
			SetNamed(cmd, "ClusterVisibleRecords", 1, buffers.visibleRecords);
			SetNamed(cmd, "Clusters", 2, buffers.clusters);
			if (visibilityCompatibility32)
			{
				SetNamed(cmd, "VisibilityDepth", 3, visibility->depth);
				SetNamed(cmd, "VisibilityIdentity", 4, visibility->identity);
			}
			else
				SetNamed(cmd, "VisibilityPacked", 3, visibility->packed);
			SetNamed(cmd, "MergedIndices", 5, batch.mergedIndices);
			const auto &positions = batch.mesh->Positions.GetRHIBuffer();
			SetNamed(cmd, "SourcePositions", 6, positions);
			SetNamed(cmd, "SourceNormals", 7, batch.mesh->Normals.GetRHIBuffer() ? batch.mesh->Normals.GetRHIBuffer() : positions);
			SetNamed(cmd, "SourceTangents", 8, batch.mesh->Tangents.GetRHIBuffer() ? batch.mesh->Tangents.GetRHIBuffer() : positions);
			SetNamed(cmd, "SourceUVs", 9, batch.mesh->UVs.GetRHIBuffer() ? batch.mesh->UVs.GetRHIBuffer() : positions);
			SetNamed(cmd, "VisibilityStats", 10, buffers.visibilityStats);
			cmd->SetUniformFloat("visibility_viewport", static_cast<float>(visibility->width), static_cast<float>(visibility->height));
			cmd->SetUniformInt("visibility_batch", static_cast<int>(batch.gpu.b[3]));
			cmd->SetUniformInt("visibility_y_down", 0);
			cmd->SetUniformInt("visibility_normals_valid", batch.mesh->Normals.GetRHIBuffer() ? 1 : 0);
			cmd->SetUniformInt("visibility_tangents_valid", batch.mesh->Tangents.GetRHIBuffer() ? 1 : 0);
			cmd->SetUniformInt("visibility_uvs_valid", batch.mesh->UVs.GetRHIBuffer() ? 1 : 0);
			cmd->SetUniformFloat("u_alpha_cutoff", -1.0f);
			cmd->SetUniformInt("normal_texture_valid",
				batch.material->GetTextures().find(Material::NORMAL_TEXTURE) != batch.material->GetTextures().end() ? 1 : 0);
			const int debugView = packet.switches.test((size_t)PipelineSwitch::CLUSTER_LOD_VIEW) ? 1
				: (packet.switches.test((size_t)PipelineSwitch::CLUSTER_ID_VIEW) ? 2 : 0);
			cmd->SetUniformInt("cluster_debug_view", debugView);
			cmd->Draw(3);
		}

		void Execute(FramePacket &packet, const std::shared_ptr<Pass> &pass)
		{
			if (packet.clusterInstances.empty() || batches.empty())
				return;
			auto *cmd = Cmd();
			if (!cmd)
				return;
			const auto rasterStart = std::chrono::steady_clock::now();
			if (visibilityActive && visibility)
			{
				if (visibilityCompatibility32)
				{
					cmd->ClearStorageBuffer(visibility->depth, RHI_VISIBILITY_DEPTH_CLEAR);
					cmd->ClearStorageBuffer(visibility->identity, RHI_VISIBILITY_IDENTITY_CLEAR);
				}
				else
					cmd->ClearStorageBuffer(visibility->packed, 0xffffffffu);
				cmd->ClearStorageBuffer(buffers.visibilityStats);
			}
			cmd->ClearStorageBuffer(buffers.selectedCounts);
			cmd->ClearStorageBuffer(buffers.counts);
			cmd->ClearStorageBuffer(buffers.routeCounts);
			cmd->ClearStorageBuffer(buffers.stats);
			cmd->BindShaderModule(selectModule);
			SetNamed(cmd, "ClusterInstances", 0, buffers.instances);
			SetNamed(cmd, "Clusters", 1, buffers.clusters);
			SetNamed(cmd, "Groups", 2, buffers.groups);
			SetNamed(cmd, "SelectedCounts", 3, buffers.selectedCounts);
			SetNamed(cmd, "SelectedPairs", 4, buffers.selectedPairs);
			SetNamed(cmd, "FrustumPlanes", 5, buffers.frustum);
			SetNamed(cmd, "ClusterStats", 10, buffers.stats);
			cmd->Dispatch(packet.clusterInstances.size(), 1, 1);
			cmd->Barrier();
			cmd->BindShaderModule(cullModule);
			SetNamed(cmd, "ClusterInstances", 0, buffers.instances);
			SetNamed(cmd, "Clusters", 1, buffers.clusters);
			SetNamed(cmd, "SelectedCounts", 3, buffers.selectedCounts);
			SetNamed(cmd, "SelectedPairs", 4, buffers.selectedPairs);
			SetNamed(cmd, "FrustumPlanes", 5, buffers.frustum);
			SetNamed(cmd, "ClusterBatches", 6, buffers.batches);
			SetNamed(cmd, "ClusterVisibleRecords", 7, buffers.visibleRecords);
			SetNamed(cmd, "IndirectArguments", 8, buffers.arguments);
			SetNamed(cmd, "IndirectCounts", 9, buffers.counts);
			SetNamed(cmd, "ClusterStats", 10, buffers.stats);
			SetNamed(cmd, "InstanceMaterials", 11, buffers.instanceMaterials);
			SetNamed(cmd, "ClusterLimits", 12, buffers.limits);
			SetNamed(cmd, "VisibilityBatches", 13, buffers.visibilityBatches);
			SetNamed(cmd, "VisibilityRouteCounts", 14, buffers.routeCounts);
			SetNamed(cmd, "VisibilityRoutes", 15, buffers.routes);
			const bool hardwareVisibility = HardwareVisibilitySupported();
			cmd->SetUniformFloat("visibility_threshold", packet.visibilitySoftwareThreshold);
			cmd->SetUniformInt("visibility_software_only", visibilityActive && !hardwareVisibility ? 1 : 0);
			cmd->Dispatch(batches.size(), 1, 1);
			cmd->Barrier();

			if (visibilityActive && visibility)
			{
				const int passCount = visibilityCompatibility32 ? 2 : 1;
				for (int identityPass = 0; identityPass < passCount; ++identityPass)
				{
					for (const BatchWork &batch : batches)
						DispatchVisibilitySoftware(packet, batch, identityPass);
					if (identityPass + 1 < passCount)
						cmd->Barrier(RHIHazard::STORAGE_WRITE_TO_STORAGE_WRITE);
				}
				cmd->Barrier(RHIHazard::STORAGE_WRITE_TO_STORAGE_READ);
			}

			for (BatchWork &batch : batches)
			{
				if (batch.visibility && !HardwareVisibilitySupported())
					continue;
				RHIIndirectBatchDesc desc;
				desc.Arguments = buffers.arguments;
				desc.Counts = buffers.counts;
				desc.Capacity = batch.capacity;
				desc.ArgumentOffset = batch.gpu.a[3] * sizeof(RHIIndirectDrawArgs);
				desc.CountOffset = batch.gpu.b[0] * sizeof(std::uint32_t);
				desc.IndexBuffer = batch.mergedIndices;
				if (batch.visibility)
				{
					desc.Pipeline = batch.pipeline->visibilityHardwarePipeline;
					desc.VertexBuffers.push_back({ 0, batch.mesh->Positions.GetRHIBuffer() });
					const bool metal = GRHIDevice->GetBackend() == RHIBackend::METAL;
					desc.StorageBuffers.push_back({ metal ? "" : "ClusterInstances", 0, buffers.instances });
					desc.StorageBuffers.push_back({ metal ? "" : "ClusterVisibleRecords", 1, buffers.visibleRecords });
					desc.StorageBuffers.push_back({ metal ? "" : "VisibilityPacked", 7, visibility->packed });
					desc.StorageBuffers.push_back({ metal ? "" : "VisibilityStats", 8, buffers.visibilityStats });
					desc.StorageBuffers.push_back({ metal ? "" : "VisibilityCamera", 9, buffers.visibilityParams });
				}
				else
				{
					desc.Pipeline = batch.pipeline->pipeline;
					desc.VertexBuffers = batch.pipeline->vertexBuffers;
					desc.StorageBuffers.push_back({ "ClusterInstances", 0, buffers.instances });
					desc.StorageBuffers.push_back({ "ClusterVisibleRecords", 1, buffers.visibleRecords });
					desc.StorageBuffers.push_back({ "Clusters", 2, buffers.clusters });
					for (const auto &texture : batch.material->GetTextures())
						desc.Textures.push_back({ texture.first, texture.second->GetRHITexture() });
					if (batch.material->GetTextures().find(Material::DIFFUSE_TEXTURE) == batch.material->GetTextures().end())
						desc.Textures.push_back({ Material::DIFFUSE_TEXTURE, GetDummyTexture2D()->GetRHITexture() });
					if (batch.material->GetTextures().find(Material::NORMAL_TEXTURE) == batch.material->GetTextures().end())
						desc.Textures.push_back({ Material::NORMAL_TEXTURE, GetDummyNormalTexture()->GetRHITexture() });
					for (unsigned int i = 0; i < pass->GetTextureCount(true); ++i)
					{
						auto texture = pass->GetTextureAt(i, true);
						desc.Textures.push_back({ texture->GetName(), texture->GetRHITexture() });
					}
				}
				batch.indirect = GRHIDevice->CreateIndirectBatch(desc);
				if (!batch.indirect || !cmd->PrepareIndirectBatch(batch.indirect))
				{
					FURYE << "Cluster indirect batch preparation failed for material '" << batch.material->GetName()
						<< "'; using legacy rendering";
					Fallback(packet);
					return;
				}
			}
			for (BatchWork &batch : batches)
			{
				if (batch.visibility)
				{
					if (!HardwareVisibilitySupported())
						continue;
					cmd->SetPipeline(batch.pipeline->visibilityHardwarePipeline);
					if (!cmd->DrawIndexedIndirect(batch.indirect))
						FURYE << "Cluster hardware visibility execution failed for material '" << batch.material->GetName() << "'";
					continue;
				}
				cmd->SetPipeline(batch.pipeline->pipeline);
				batch.pipeline->shader->BindCameraData(packet.camera);
				for (const auto &uniform : batch.material->GetUniforms())
					uniform.second->BindAt(cmd->ResolveUniform(uniform.first));
				cmd->SetUniformFloat("u_alpha_cutoff", batch.material->GetAlphaMode() == AlphaMode::MASK
					? batch.material->GetAlphaCutoff() : -1.0f);
				cmd->SetUniformInt("normal_texture_valid",
					batch.material->GetTextures().find(Material::NORMAL_TEXTURE) != batch.material->GetTextures().end() ? 1 : 0);
				const int debugView = packet.switches.test((size_t)PipelineSwitch::CLUSTER_LOD_VIEW) ? 1
					: (packet.switches.test((size_t)PipelineSwitch::CLUSTER_ID_VIEW) ? 2 : 0);
				cmd->SetUniformInt("cluster_debug_view", debugView);
				if (!cmd->DrawIndexedIndirect(batch.indirect))
					FURYE << "Cluster indirect execution failed for material '" << batch.material->GetName() << "'";
			}
			if (visibilityActive && visibility)
			{
				visibilityRasterCpuMs = std::chrono::duration<float, std::milli>(
					std::chrono::steady_clock::now() - rasterStart).count();
				const auto resolveStart = std::chrono::steady_clock::now();
				cmd->Barrier(RHIHazard::STORAGE_WRITE_TO_STORAGE_READ);
				for (const BatchWork &batch : batches)
					ResolveVisibilityBatch(packet, pass, batch);
				visibilityResolveCpuMs = std::chrono::duration<float, std::milli>(
					std::chrono::steady_clock::now() - resolveStart).count();
			}
		}

		bool ReadStats(ClusterLodStats &out) const
		{
			out = {};
			out.frameIndex = preparedFrameIndex;
			out.candidateInstances = candidateInstances;
			out.fallbackInstances = fallbackInstances;
			out.visibilityRequested = visibilityRequested;
			out.visibilityActive = visibilityActive;
			out.visibilityCompatibility32 = visibilityCompatibility32;
			out.visibilityFallbacks = visibilityFallbacks;
			out.visibilityRasterCpuMs = visibilityRasterCpuMs;
			out.visibilityResolveCpuMs = visibilityResolveCpuMs;
			out.visibilityFallbackReason = visibilityFallbackReason;
			if (!GRHIDevice)
			{
				out.unavailableReason = "no RHI device";
				return false;
			}
			if (!buffers.stats)
			{
				out.unavailableReason = "no accepted cluster instances";
				return false;
			}
			RHIBufferReadbackRequest request;
			request.Buffer = buffers.stats;
			request.Size = 16 * sizeof(std::uint32_t);
			request.FrameIndex = preparedFrameIndex;
			RHIBufferReadbackResult result;
			if (!GRHIDevice->ReadbackBuffer(request, result) || result.Bytes.size() != request.Size)
			{
				out.unavailableReason = "statistics readback failed";
				return false;
			}
			std::uint32_t values[16];
			std::memcpy(values, result.Bytes.data(), sizeof(values));
			out.instances = static_cast<std::uint32_t>(buffers.instances->GetDesc().Size / sizeof(GpuInstance));
			out.visibleInstances = values[0];
			out.selected = values[1];
			out.visible = values[2];
			out.commands = values[3];
			out.selectionOverflow = values[4];
			out.visibilityOverflow = values[5];
			out.drawnTriangles = values[6];
			out.batches = static_cast<std::uint32_t>(batches.size());
			out.resolveBatches = static_cast<std::uint32_t>(std::count_if(batches.begin(), batches.end(),
				[](const BatchWork &batch) { return batch.visibility; }));
			if (buffers.visibilityStats && buffers.routeCounts)
			{
				RHIBufferReadbackRequest visibilityRequest;
				visibilityRequest.Buffer = buffers.visibilityStats;
				visibilityRequest.Size = 32 * sizeof(std::uint32_t);
				visibilityRequest.FrameIndex = preparedFrameIndex;
				RHIBufferReadbackResult visibilityResult;
				RHIBufferReadbackRequest routeRequest;
				routeRequest.Buffer = buffers.routeCounts;
				routeRequest.Size = batches.size() * 4 * sizeof(std::uint32_t);
				routeRequest.FrameIndex = preparedFrameIndex;
				RHIBufferReadbackResult routeResult;
				if (!GRHIDevice->ReadbackBuffer(visibilityRequest, visibilityResult)
					|| !GRHIDevice->ReadbackBuffer(routeRequest, routeResult)
					|| visibilityResult.Bytes.size() != visibilityRequest.Size || routeResult.Bytes.size() != routeRequest.Size)
				{
					out.unavailableReason = "visibility statistics readback failed";
					return false;
				}
				std::uint32_t visibilityValues[32] = {};
				std::memcpy(visibilityValues, visibilityResult.Bytes.data(), sizeof(visibilityValues));
				if (std::getenv("FURY_VISIBILITY_DEBUG"))
				{
					FURYI << "Visibility resolve rejection invalidTriangles=" << visibilityValues[28]
						<< " noCoverage=" << visibilityValues[29];
					for (int corner = 0; corner < 3; ++corner)
					{
						float clip[4] = {};
						std::memcpy(clip, visibilityValues + 16 + corner * 4, sizeof(clip));
						FURYI << "Visibility native clipped corner=" << corner << " clip="
							<< clip[0] << "," << clip[1] << "," << clip[2] << "," << clip[3];
					}
				}
				for (size_t i = 0; i < batches.size(); ++i)
				{
					std::uint32_t route[4] = {};
					std::memcpy(route, routeResult.Bytes.data() + i * 4 * sizeof(std::uint32_t), sizeof(route));
					out.hardwareRecords += route[1];
					out.softwareRecords += route[2];
					out.visibilityCapacityOverflow += route[3];
				}
				out.softwareTriangles = visibilityValues[1];
				out.hardwareTriangles = values[6] > visibilityValues[1] ? values[6] - visibilityValues[1] : 0;
				out.visibilityCapacityOverflow += visibilityValues[4];
				out.resolvePixels = visibilityValues[13];
				out.rasterCoverage = visibilityValues[2];
				out.hardwareCoverage = visibilityValues[10];
				out.softwareSkips = visibilityValues[14];
				out.softwareWorkgroups = visibilityValues[15];
			}
			return true;
		}

		void LogDiagnostics(std::uint64_t frameIndex, const FramePacket &packet) const
		{
			if (!GRHIDevice)
				return;
			if (!buffers.stats)
			{
				ClusterLodStats report;
				ReadStats(report);
				if (report.visibilityRequested)
					FURYI << "Visibility fallback frame=" << frameIndex << " requested=" << report.visibilityRequested
						<< " active=" << report.visibilityActive << " compatibility32=" << report.visibilityCompatibility32
						<< " fallbacks=" << report.visibilityFallbacks << " reason=" << report.visibilityFallbackReason;
				return;
			}
			auto readWords = [frameIndex](const RHIBufferRef &buffer, size_t offset, size_t count,
				std::vector<std::uint32_t> &out)
			{
				RHIBufferReadbackRequest request;
				request.Buffer = buffer;
				request.Offset = offset * sizeof(std::uint32_t);
				request.Size = count * sizeof(std::uint32_t);
				request.FrameIndex = frameIndex;
				RHIBufferReadbackResult result;
				if (!buffer)
					return false;
				if (!GRHIDevice->ReadbackBuffer(request, result) || result.Bytes.size() != request.Size)
				{
					FURYW << "Cluster diagnostics readback failed for " << buffer->GetDesc().Name
						<< " offset=" << request.Offset << " size=" << request.Size
						<< " allocation=" << buffer->GetDesc().Size;
					return false;
				}
				out.resize(count);
				std::memcpy(out.data(), result.Bytes.data(), request.Size);
				return true;
			};
			std::vector<std::uint32_t> stats;
			if (!readWords(buffers.stats, 0, 16, stats))
			{
				FURYW << "Cluster diagnostics readback failed for frame " << frameIndex;
				return;
			}
			FURYI << "Cluster diagnostics frame=" << frameIndex
				<< " instances=" << buffers.instances->GetDesc().Size / sizeof(GpuInstance)
				<< " candidateInstances=" << candidateInstances << " fallbackInstances=" << fallbackInstances
				<< " batches=" << batches.size()
				<< " visibleInstances=" << stats[0] << " selected=" << stats[1]
				<< " visible=" << stats[2] << " commands=" << stats[3] << " drawnTriangles=" << stats[6]
				<< " selectionOverflow=" << stats[4] << " visibilityOverflow=" << stats[5];

			const size_t instanceCount = buffers.instances->GetDesc().Size / sizeof(GpuInstance);
			std::vector<std::uint32_t> selectedCounts;
			std::vector<std::uint32_t> instances;
			std::vector<std::uint32_t> selectedPairs;
			std::vector<std::uint32_t> clusters;
			readWords(buffers.selectedCounts, 0, instanceCount, selectedCounts);
			readWords(buffers.instances, 0, instanceCount * 32, instances);
			readWords(buffers.selectedPairs, 0, buffers.selectedPairs->GetDesc().Size / sizeof(std::uint32_t), selectedPairs);
			readWords(buffers.clusters, 0, buffers.clusters->GetDesc().Size / sizeof(std::uint32_t), clusters);
			auto asFloat = [](std::uint32_t value)
			{
				float out;
				std::memcpy(&out, &value, sizeof(out));
				return out;
			};
			std::map<std::uint32_t, std::pair<size_t, size_t>> levelTotals;
			size_t selectionMismatches = 0;
			size_t selectedRoots = 0;
			for (size_t i = 0; i < instanceCount && i < selectedCounts.size() && i * 32 + 31 < instances.size(); ++i)
			{
				const size_t selectedOffset = instances[i * 32 + 30];
				FURYI << "Cluster instance " << i << " selected=" << selectedCounts[i]
					<< " clusterOffset=" << instances[i * 32 + 28]
					<< " clusterCount=" << instances[i * 32 + 29]
					<< " selectedOffset=" << selectedOffset << " leafCapacity=" << instances[i * 32 + 31]
					<< " threshold=" << asFloat(instances[i * 32 + 25])
					<< " projectionScale=" << asFloat(instances[i * 32 + 23]);
				for (size_t j = 0; j < selectedCounts[i]; ++j)
				{
					const size_t pair = (selectedOffset + j) * 2;
					if (pair + 1 >= selectedPairs.size())
						continue;
					const size_t cluster = selectedPairs[pair + 1] * 16;
					if (cluster + 15 < clusters.size())
					{
						auto &total = levelTotals[clusters[cluster + 15]];
						++total.first;
						total.second += clusters[cluster + 13] / 3;
						if (clusters[cluster + 11] == InvalidCluster)
							++selectedRoots;
					}
				}
				if (selectedCounts[i] > 0 && i < packet.clusterInstances.size())
				{
					std::vector<std::uint32_t> gpuSelected;
					for (size_t j = 0; j < selectedCounts[i]; ++j)
					{
						const size_t pair = (selectedOffset + j) * 2;
						if (pair + 1 < selectedPairs.size())
							gpuSelected.push_back(selectedPairs[pair + 1] - instances[i * 32 + 28]);
					}
					std::sort(gpuSelected.begin(), gpuSelected.end());
					const auto &instance = packet.clusterInstances[i];
					ClusterLodSelectionParams params;
					params.camera_position[0] = packet.camera.worldPos.x;
					params.camera_position[1] = packet.camera.worldPos.y;
					params.camera_position[2] = packet.camera.worldPos.z;
					params.world_scale = asFloat(instances[i * 32 + 24]);
					params.projection_scale = asFloat(instances[i * 32 + 23]);
					params.error_threshold = asFloat(instances[i * 32 + 25]);
					params.world_matrix = instance.worldMatrix.Raw;
					auto cpuSelected = SelectClusterLodCut(*instance.mesh->GetClusterLodAsset(), params);
					std::sort(cpuSelected.begin(), cpuSelected.end());
					if (cpuSelected != gpuSelected)
					{
						++selectionMismatches;
						FURYW << "Cluster selection mismatch instance=" << i
							<< " cpu=" << cpuSelected.size() << " gpu=" << gpuSelected.size();
					}
				}
				for (size_t j = 0; j < std::min<size_t>(selectedCounts[i], 4); ++j)
				{
					const size_t pair = (selectedOffset + j) * 2;
					if (pair + 1 < selectedPairs.size())
					{
						const size_t cluster = selectedPairs[pair + 1] * 16;
						FURYI << "  pair " << j << " instance=" << selectedPairs[pair]
							<< " cluster=" << selectedPairs[pair + 1]
							<< " level=" << (cluster + 15 < clusters.size() ? clusters[cluster + 15] : InvalidCluster);
					}
				}
			}
			FURYI << "Cluster selection comparison mismatches=" << selectionMismatches;
			FURYI << "Cluster selected roots=" << selectedRoots;
			for (const auto &[level, total] : levelTotals)
				FURYI << "Cluster selected level " << level << " clusters=" << total.first
					<< " triangles=" << total.second;

			std::vector<std::uint32_t> counts;
			std::vector<std::uint32_t> arguments;
			std::vector<std::uint32_t> records;
			readWords(buffers.counts, 0, buffers.counts->GetDesc().Size / sizeof(std::uint32_t), counts);
			readWords(buffers.arguments, 0, buffers.arguments->GetDesc().Size / sizeof(std::uint32_t), arguments);
			readWords(buffers.visibleRecords, 0, buffers.visibleRecords->GetDesc().Size / sizeof(std::uint32_t), records);
			const size_t maxDrawCount = GRHIDevice->GetCapabilities().MaxDrawIndirectCount;
			for (size_t i = 0; i < batches.size(); ++i)
			{
				const BatchWork &batch = batches[i];
				const size_t countOffset = batch.gpu.b[0];
				const size_t visibleOffset = batch.gpu.a[2];
				const size_t argumentOffset = batch.gpu.a[3];
				const size_t chunks = (batch.capacity + maxDrawCount - 1) / maxDrawCount;
				size_t drawCount = 0;
				for (size_t chunk = 0; chunk < chunks && countOffset + chunk < counts.size(); ++chunk)
					drawCount += counts[countOffset + chunk];
				FURYI << "Cluster batch " << i << " material='" << batch.material->GetName()
					<< "' capacity=" << batch.capacity << " commands=" << drawCount
					<< " visibleOffset=" << visibleOffset << " argumentOffset=" << argumentOffset;
				for (size_t command = 0; command < std::min<size_t>(drawCount, 3); ++command)
				{
					const size_t arg = (argumentOffset + command) * 5;
					const size_t record = (visibleOffset + command) * 4;
					if (arg + 4 < arguments.size() && record + 3 < records.size())
						FURYI << "  command " << command << " indexCount=" << arguments[arg]
							<< " instances=" << arguments[arg + 1] << " firstIndex=" << arguments[arg + 2]
							<< " vertexOffset=" << static_cast<std::int32_t>(arguments[arg + 3])
							<< " firstInstance=" << arguments[arg + 4]
							<< " record=" << records[record] << "," << records[record + 1]
							<< "," << records[record + 2] << "," << records[record + 3];
				}
				if (batch.indirect && batch.indirect->GetExecutionRangeBuffer())
				{
					std::vector<std::uint32_t> ranges;
					if (readWords(batch.indirect->GetExecutionRangeBuffer(), 0, chunks * 2, ranges))
						for (size_t chunk = 0; chunk < chunks; ++chunk)
							FURYI << "  range " << chunk << " location=" << ranges[chunk * 2]
								<< " length=" << ranges[chunk * 2 + 1];
				}
			}
			if (std::getenv("FURY_VISIBILITY_DEBUG") && frameIndex == 30 && !batches.empty())
			{
				std::vector<std::uint32_t> routes;
				readWords(buffers.routes, 0, buffers.routes->GetDesc().Size / sizeof(std::uint32_t), routes);
				std::vector<std::uint32_t> packedWords;
				if (visibility && !visibilityCompatibility32
					&& readWords(visibility->packed, 0, size_t(visibility->width) * visibility->height * 2, packedWords))
				{
					int logged = 0;
					for (size_t pixel = 0; pixel * 2 + 1 < packedWords.size() && logged < 8; ++pixel)
					{
						const std::uint32_t identity = packedWords[pixel * 2];
						const std::uint32_t depthBits = packedWords[pixel * 2 + 1];
						if (identity == 0xffffffffu && depthBits == 0xffffffffu)
							continue;
						const std::uint32_t recordIndex = (identity >> 7) & 0x01ffffffu;
						const std::uint32_t triangle = identity & 0x7fu;
						FURYI << "Visibility winning pixel=" << pixel % visibility->width << "," << pixel / visibility->width
							<< " depth=" << asFloat(depthBits) << " record=" << recordIndex << " triangle=" << triangle;
						if (recordIndex * 4 + 3 < records.size())
						{
							const std::uint32_t clusterID = records[recordIndex * 4 + 1];
							const size_t clusterBase = clusterID * 16;
							FURYI << "  winning record instance=" << records[recordIndex * 4]
								<< " cluster=" << clusterID << " batch=" << records[recordIndex * 4 + 3]
								<< " route=" << (recordIndex < routes.size() ? routes[recordIndex] : 0)
								<< " firstIndex=" << (clusterBase + 13 < clusters.size() ? clusters[clusterBase + 12] : 0)
								<< " indexCount=" << (clusterBase + 13 < clusters.size() ? clusters[clusterBase + 13] : 0);
						}
						++logged;
					}
				}
				size_t recordIndex = 0;
				while (recordIndex < routes.size() && routes[recordIndex] == 0)
					++recordIndex;
				if (recordIndex < routes.size() && recordIndex * 4 + 3 < records.size())
				{
					const std::uint32_t instanceID = records[recordIndex * 4];
					const std::uint32_t clusterID = records[recordIndex * 4 + 1];
					const std::uint32_t batchID = records[recordIndex * 4 + 3];
					const size_t clusterBase = clusterID * 16;
					if (batchID < batches.size() && clusterBase + 15 < clusters.size() && instanceID * 32 + 31 < instances.size())
					{
						const std::uint32_t first = clusters[clusterBase + 12];
						std::vector<std::uint32_t> indices;
						readWords(batches[batchID].mergedIndices, first, 3, indices);
						VisMatrix4 world = {};
						std::memcpy(world.m, instances.data() + instanceID * 32, sizeof(world.m));
						VisMatrix4 view = {}, projection = {};
						std::memcpy(view.m, packet.camera.invertWorldMatrix.Raw, sizeof(view.m));
						std::memcpy(projection.m, packet.camera.projectionMatrix.Raw, sizeof(projection.m));
						const VisMatrix4 modelView = VisMul(view, world);
						VisFloat3 positions[3] = {};
						for (int i = 0; i < 3 && i < static_cast<int>(indices.size()); ++i)
						{
							std::vector<std::uint32_t> positionWords;
							readWords(batches[batchID].mesh->Positions.GetRHIBuffer(), indices[i] * 3, 3, positionWords);
							if (positionWords.size() == 3)
								positions[i] = { asFloat(positionWords[0]), asFloat(positionWords[1]), asFloat(positionWords[2]) };
							const VisFloat4 viewPos = VisMul(modelView, VisFloat4{ positions[i].x, positions[i].y, positions[i].z, 1.0f });
							const VisFloat4 clip = VisMul(projection, viewPos);
							FURYI << "Visibility CPU input record=" << recordIndex << " corner=" << i
								<< " index=" << indices[i] << " position=" << positions[i].x << "," << positions[i].y << "," << positions[i].z
								<< " view=" << viewPos.x << "," << viewPos.y << "," << viewPos.z
								<< " ndc=" << clip.x / clip.w << "," << clip.y / clip.w << "," << clip.z / clip.w << " w=" << clip.w;
						}
						VisibilityVertex clipped[6];
						const int clippedCount = VisibilityTransformClip(modelView, projection,
							positions[0], positions[1], positions[2], packet.camera.nearClip, clipped);
						FURYI << "Visibility CPU clipped record=" << recordIndex << " triangles=" << clippedCount;
						for (int i = 0; i < clippedCount * 3; ++i)
							FURYI << "Visibility CPU clipped corner=" << i << " ndc="
								<< clipped[i].clip.x / clipped[i].clip.w << "," << clipped[i].clip.y / clipped[i].clip.w
								<< "," << clipped[i].clip.z / clipped[i].clip.w << " w=" << clipped[i].clip.w;
					}
				}
			}
			if (std::getenv("FURY_VISIBILITY_CPU_REFERENCE") && frameIndex == 30 && visibility && !visibilityCompatibility32)
			{
				std::vector<std::uint32_t> visibleRouteCounts;
				readWords(buffers.routeCounts, 0, batches.size() * 4, visibleRouteCounts);
				auto validRecord = [&](size_t recordIndex)
				{
					for (size_t batchIndex = 0; batchIndex < batches.size(); ++batchIndex)
					{
						const BatchWork &batch = batches[batchIndex];
						const size_t begin = batch.gpu.a[2];
						const size_t count = batchIndex * 4 < visibleRouteCounts.size()
							? std::min<size_t>(visibleRouteCounts[batchIndex * 4], batch.capacity) : 0;
						if (batch.visibility && recordIndex >= begin && recordIndex < begin + count)
							return true;
					}
					return false;
				};
				std::vector<std::uint64_t> cpu(size_t(visibility->width) * visibility->height, RHI_VISIBILITY_EMPTY);
				size_t rasterized = 0;
				for (size_t recordIndex = 0; recordIndex < records.size() / 4; ++recordIndex)
				{
					if (!validRecord(recordIndex) || recordIndex * 4 + 3 >= records.size())
						continue;
					const std::uint32_t instanceID = records[recordIndex * 4];
					const std::uint32_t clusterID = records[recordIndex * 4 + 1];
					const std::uint32_t batchID = records[recordIndex * 4 + 3];
					if (instanceID >= packet.clusterInstances.size() || batchID >= batches.size() || clusterID * 16 + 15 >= clusters.size())
						continue;
					const BatchWork &batch = batches[batchID];
					const auto &positionData = batch.mesh->Positions.Data;
					VisMatrix4 world = {}, view = {}, projection = {};
					std::memcpy(world.m, packet.clusterInstances[instanceID].worldMatrix.Raw, sizeof(world.m));
					std::memcpy(view.m, packet.camera.invertWorldMatrix.Raw, sizeof(view.m));
					std::memcpy(projection.m, packet.camera.projectionMatrix.Raw, sizeof(projection.m));
					const VisMatrix4 modelView = VisMul(view, world);
					const size_t clusterBase = clusterID * 16;
					const std::uint32_t first = clusters[clusterBase + 12];
					const std::uint32_t count = clusters[clusterBase + 13];
					const auto &merged = *batch.mesh->GetClusterLodAsset()->merged_indices;
					for (std::uint32_t triangle = 0; triangle < count / 3; ++triangle)
					{
						VisFloat3 positions[3] = {};
						bool valid = true;
						for (int corner = 0; corner < 3; ++corner)
						{
							const size_t mergedIndex = first + triangle * 3 + corner;
							if (mergedIndex >= merged.size())
							{
								valid = false;
								break;
							}
							const size_t vertex = merged[mergedIndex] * 3;
							if (vertex + 2 >= positionData.size())
							{
								valid = false;
								break;
							}
							positions[corner] = { positionData[vertex], positionData[vertex + 1], positionData[vertex + 2] };
						}
						if (!valid)
							continue;
						rasterized += VisibilityRasterTriangle(modelView, projection, positions[0], positions[1], positions[2],
							packet.camera.nearClip, packet.camera.farClip, visibility->width, visibility->height, false,
							batch.material->GetTwoSided() ? VisibilityCullMode::None : VisibilityCullMode::CounterClockwise,
							[&](int x, int y, float depth, const float *) {
								const size_t pixel = size_t(y) * visibility->width + x;
								cpu[pixel] = std::min(cpu[pixel], PackVisibility(depth, recordIndex, triangle));
							});
					}
				}
				RHIBufferReadbackRequest request;
				request.Buffer = visibility->packed;
				request.Size = cpu.size() * sizeof(std::uint64_t);
				request.FrameIndex = frameIndex;
				RHIBufferReadbackResult result;
				if (GRHIDevice->ReadbackBuffer(request, result) && result.Bytes.size() == request.Size)
				{
					size_t identityMismatches = 0;
					for (size_t pixel = 0; pixel < cpu.size(); ++pixel)
					{
						std::uint64_t gpu = 0;
						std::memcpy(&gpu, result.Bytes.data() + pixel * sizeof(gpu), sizeof(gpu));
						const std::uint32_t cpuIdentity = static_cast<std::uint32_t>(cpu[pixel]);
						const std::uint32_t gpuIdentity = static_cast<std::uint32_t>(gpu);
						if (cpuIdentity == gpuIdentity)
							continue;
						if (identityMismatches < 12)
							FURYI << "Visibility reference mismatch pixel=" << pixel % visibility->width << "," << pixel / visibility->width
								<< " cpu=" << DecodeVisibilityRecord(cpu[pixel]) << "/" << DecodeVisibilityTriangle(cpu[pixel])
								<< " gpu=" << DecodeVisibilityRecord(gpu) << "/" << DecodeVisibilityTriangle(gpu);
						++identityMismatches;
					}
					FURYI << "Visibility CPU reference rasterized=" << rasterized << " identityMismatches=" << identityMismatches;
				}
			}
			if (const char *dumpPath = std::getenv("FURY_VISIBILITY_DUMP_WORDS"))
			{
				if (visibility && !visibilityCompatibility32 && frameIndex == 30)
				{
					RHIBufferReadbackRequest request;
					request.Buffer = visibility->packed;
					request.Size = size_t(visibility->width) * visibility->height * sizeof(std::uint64_t);
					request.FrameIndex = frameIndex;
					RHIBufferReadbackResult result;
					if (GRHIDevice->ReadbackBuffer(request, result) && result.Bytes.size() == request.Size)
					{
						std::ofstream output(dumpPath, std::ios::binary);
						const std::uint32_t dimensions[2] = { static_cast<std::uint32_t>(visibility->width), static_cast<std::uint32_t>(visibility->height) };
						output.write(reinterpret_cast<const char *>(dimensions), sizeof(dimensions));
						output.write(reinterpret_cast<const char *>(result.Bytes.data()), result.Bytes.size());
					}
				}
			}
			ClusterLodStats visibilityReport;
			if (ReadStats(visibilityReport))
				FURYI << "Visibility diagnostics frame=" << frameIndex
					<< " requested=" << visibilityReport.visibilityRequested
					<< " active=" << visibilityReport.visibilityActive
					<< " compatibility32=" << visibilityReport.visibilityCompatibility32
					<< " softwareRecords=" << visibilityReport.softwareRecords
					<< " hardwareRecords=" << visibilityReport.hardwareRecords
					<< " softwareTriangles=" << visibilityReport.softwareTriangles
					<< " hardwareTriangles=" << visibilityReport.hardwareTriangles
					<< " resolveBatches=" << visibilityReport.resolveBatches
					<< " resolvePixels=" << visibilityReport.resolvePixels
					<< " rasterCoverage=" << visibilityReport.rasterCoverage
					<< " hardwareCoverage=" << visibilityReport.hardwareCoverage
					<< " softwareWorkgroups=" << visibilityReport.softwareWorkgroups
					<< " softwareSkips=" << visibilityReport.softwareSkips
					<< " capacityOverflow=" << visibilityReport.visibilityCapacityOverflow
					<< " fallbacks=" << visibilityReport.visibilityFallbacks
					<< " rasterCpuMs=" << visibilityReport.visibilityRasterCpuMs
					<< " resolveCpuMs=" << visibilityReport.visibilityResolveCpuMs
					<< " reason=" << visibilityReport.visibilityFallbackReason;
		}
	};

	ClusterRenderer::ClusterRenderer() : m_Impl(std::make_unique<Impl>()) {}
	ClusterRenderer::~ClusterRenderer() = default;

	void ClusterRenderer::Prepare(FramePacket &packet, const std::shared_ptr<Pass> &pass)
	{
		m_Impl->Prepare(packet, pass);
	}

	void ClusterRenderer::Execute(FramePacket &packet, const std::shared_ptr<Pass> &pass)
	{
		m_Impl->Execute(packet, pass);
	}

	bool ClusterRenderer::ReadStats(ClusterLodStats &out) const
	{
		return m_Impl->ReadStats(out);
	}

	void ClusterRenderer::LogDiagnostics(std::uint64_t frameIndex, const FramePacket &packet) const
	{
		m_Impl->LogDiagnostics(frameIndex, packet);
	}
}
