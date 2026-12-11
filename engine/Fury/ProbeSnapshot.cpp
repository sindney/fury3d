#include "Fury/ProbeSnapshot.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <unordered_map>
#include <utility>

#include "Fury/AnimationPlayer.h"
#include "Fury/AssetBackend.h"
#include "Fury/AssetStreamingRuntime.h"
#include "Fury/BodySetup.h"
#include "Fury/DdcStore.h"
#include "Fury/InstancedMeshRender.h"
#include "Fury/Light.h"
#include "Fury/Material.h"
#include "Fury/Mesh.h"
#include "Fury/MeshRender.h"
#include "Fury/MeshStreamPayloadStore.h"
#include "Fury/OceanComponent.h"
#include "Fury/ParticleRenderer.h"
#include "Fury/Scene.h"
#include "Fury/SceneNode.h"
#include "Fury/Texture.h"
#include "Fury/TexturePayload.h"
#include "Fury/Uniform.h"

namespace fury
{
	namespace
	{
		constexpr std::uint64_t kFnvOffset = 0xcbf29ce484222325ULL;
		constexpr std::uint64_t kFnvPrime = 0x100000001b3ULL;
		// Doubled-area squared below this is a degenerate sliver (cm units).
		constexpr float kDegenerateAreaSq = 1e-12f;

		void AbsorbBytes(std::uint64_t &state, const void *data, std::size_t size)
		{
			const unsigned char *bytes = static_cast<const unsigned char*>(data);
			for (std::size_t i = 0; i < size; ++i)
			{
				state ^= bytes[i];
				state *= kFnvPrime;
			}
		}

		template<typename T>
		void AbsorbValue(std::uint64_t &state, const T &value)
		{
			AbsorbBytes(state, &value, sizeof(T));
		}

		void AbsorbVector(std::uint64_t &state, const Vector4 &value)
		{
			AbsorbValue(state, value.x);
			AbsorbValue(state, value.y);
			AbsorbValue(state, value.z);
		}

		void AbsorbString(std::uint64_t &state, const std::string &value)
		{
			std::uint64_t size = value.size();
			AbsorbValue(state, size);
			AbsorbBytes(state, value.data(), value.size());
		}

		void AbsorbDomain(std::uint64_t &state, const char *domain)
		{
			AbsorbBytes(state, domain, std::char_traits<char>::length(domain));
		}

		std::uint64_t MakeSourceID(std::uint32_t nodeOrdinal, std::uint32_t instanceIndex)
		{
			return ((std::uint64_t)nodeOrdinal << 32) | (std::uint64_t)instanceIndex;
		}

		bool MatrixFinite(const Matrix4 &matrix)
		{
			for (int i = 0; i < 16; ++i)
				if (!std::isfinite(matrix.Raw[i]))
					return false;
			return true;
		}

		struct IndexSpan
		{
			const unsigned int *Indices = nullptr;
			std::uint32_t Count = 0;
			std::uint32_t MaterialSlot = 0;
		};

		struct Lod0Data
		{
			const std::vector<float> *Positions = nullptr;
			const std::vector<float> *UVs = nullptr;
			std::vector<IndexSpan> Spans;
			std::uint64_t PayloadHash = 0;
			std::uint32_t VertexCount = 0;
		};

		struct ResolvedSpan
		{
			const unsigned int *Indices = nullptr;
			std::uint32_t Count = 0;
			std::uint32_t Material = 0;
			bool Excluded = true;
		};

		struct GatherState
		{
			ProbeSnapshot Result;
			DdcStore Ddc{DdcStore::ResolveRoot()};
			std::unordered_map<std::string, MeshStreamLodData> StreamLods;
			std::unordered_map<const Material*, std::uint32_t> MaterialIndices;
			std::unordered_map<const Texture*, std::shared_ptr<ProbeTextureRecord>> Textures;
			std::uint64_t GeometryHash = kFnvOffset;
			std::uint64_t TransformHash = kFnvOffset;
			std::uint64_t MaterialsHash = kFnvOffset;
			std::uint64_t LightsHash = kFnvOffset;
			std::uint32_t NextOrdinal = 0;
			bool Flushed = false;
			bool HasBounds = false;

			GatherState()
			{
				AbsorbDomain(GeometryHash, "FURY_PROBE_GEOMETRY_V1");
				AbsorbDomain(TransformHash, "FURY_PROBE_TRANSFORMS_V1");
				AbsorbDomain(MaterialsHash, "FURY_PROBE_MATERIALS_V1");
				AbsorbDomain(LightsHash, "FURY_PROBE_LIGHTS_V1");
			}
		};

		bool Fail(GatherState &state, const std::string &message)
		{
			if (state.Result.Error.empty())
				state.Result.Error = message;
			return false;
		}

		bool ReadColor(const std::shared_ptr<Material> &material, const std::string &name, Vector4 &out)
		{
			auto base = material->GetUniform(name);
			if (!base)
				return false;
			if (auto uniform = std::dynamic_pointer_cast<Uniform3f>(base))
			{
				out = Vector4(uniform->GetDataAt(0), uniform->GetDataAt(1), uniform->GetDataAt(2), 1.0f);
				return true;
			}
			if (auto uniform = std::dynamic_pointer_cast<Uniform4f>(base))
			{
				out = Vector4(uniform->GetDataAt(0), uniform->GetDataAt(1), uniform->GetDataAt(2), 1.0f);
				return true;
			}
			return false;
		}

		bool ReadFloat(const std::shared_ptr<Material> &material, const std::string &name, float &out)
		{
			auto base = material->GetUniform(name);
			if (!base)
				return false;
			auto uniform = std::dynamic_pointer_cast<Uniform1f>(base);
			if (uniform == nullptr)
				return false;
			out = uniform->GetDataAt(0);
			return true;
		}

		std::shared_ptr<ProbeTextureRecord> LoadDiffuseTexture(GatherState &state, const std::shared_ptr<Texture> &texture)
		{
			if (texture == nullptr)
				return nullptr;
			auto found = state.Textures.find(texture.get());
			if (found != state.Textures.end())
				return found->second;
			std::vector<unsigned char> bytes;
			if (texture->IsMemoryBacked())
				bytes = texture->GetEncodedBytes();
			else if (!AssetBackend::ReadAssetBytes(Scene::ResolveAsset(texture->GetFilePath()), bytes))
			{
				Fail(state, "diffuse texture '" + texture->GetFilePath() + "' cannot be read for CPU baking");
				return nullptr;
			}
			TexturePayload payload = DecodeTexturePayload(bytes, texture->IsSRGB(), false);
			if (!payload.Valid() || payload.cooked || payload.levels.empty())
			{
				Fail(state, "diffuse texture '" + texture->GetFilePath() + "' needs an uncompressed source image for CPU baking: "
					+ payload.error);
				return nullptr;
			}
			auto record = std::make_shared<ProbeTextureRecord>();
			record->Width = payload.width;
			record->Height = payload.height;
			record->Channels = payload.channels;
			record->Wrap = texture->GetWrapMode();
			record->Border = texture->GetBorderColor();
			record->SRGB = texture->IsSRGB();
			record->Pixels = std::move(payload.levels.front().bytes);
			record->Hash = kFnvOffset;
			AbsorbDomain(record->Hash, "FURY_PROBE_TEXTURE_V1");
			AbsorbValue(record->Hash, record->Width);
			AbsorbValue(record->Hash, record->Height);
			AbsorbValue(record->Hash, record->Channels);
			AbsorbValue(record->Hash, (std::uint32_t)record->Wrap);
			AbsorbValue(record->Hash, record->Border.r);
			AbsorbValue(record->Hash, record->Border.g);
			AbsorbValue(record->Hash, record->Border.b);
			AbsorbValue(record->Hash, record->SRGB);
			AbsorbBytes(record->Hash, record->Pixels.data(), record->Pixels.size());
			state.Textures[texture.get()] = record;
			return record;
		}

		// Returns false when the material excludes its submeshes from the
		// bake (non-OPAQUE including MASK, or wind-deformed).
		bool ResolveMaterial(GatherState &state, const std::shared_ptr<Material> &material, std::uint32_t &indexOut)
		{
			if (material->GetAlphaMode() != AlphaMode::OPAQUE || material->GetWindEnabled())
				return false;
			auto found = state.MaterialIndices.find(material.get());
			if (found != state.MaterialIndices.end())
			{
				indexOut = found->second;
				return true;
			}

			ProbeMaterialRecord record;
			record.Name = material->GetName();
			Vector4 color = record.Diffuse;
			float factor = 1.0f;
			ReadColor(material, Material::DIFFUSE_COLOR, color);
			ReadFloat(material, Material::DIFFUSE_FACTOR, factor);
			record.Diffuse = Vector4(color.x * factor, color.y * factor, color.z * factor, 1.0f);
			color = record.Emissive;
			factor = 1.0f;
			ReadColor(material, Material::EMISSIVE_COLOR, color);
			ReadFloat(material, Material::EMISSIVE_FACTOR, factor);
			record.Emissive = Vector4(color.x * factor, color.y * factor, color.z * factor, 1.0f);

			auto diffuseTexture = material->GetTexture(Material::DIFFUSE_TEXTURE);
			record.DiffuseTexture = LoadDiffuseTexture(state, diffuseTexture);
			if (diffuseTexture != nullptr && record.DiffuseTexture == nullptr)
				return false;

			std::uint64_t hash = kFnvOffset;
			AbsorbDomain(hash, "FURY_PROBE_MATERIAL_V2");
			AbsorbString(hash, record.Name);
			AbsorbVector(hash, record.Diffuse);
			AbsorbVector(hash, record.Emissive);
			AbsorbValue(hash, (std::uint32_t)material->GetAlphaMode());
			AbsorbValue(hash, material->GetAlphaCutoff());
			AbsorbValue(hash, material->GetTwoSided());
			AbsorbString(hash, diffuseTexture ? diffuseTexture->GetName() : std::string());
			if (record.DiffuseTexture != nullptr)
				AbsorbValue(hash, record.DiffuseTexture->Hash);
			record.Hash = hash;

			indexOut = (std::uint32_t)state.Result.Materials.size();
			state.Result.Materials.push_back(std::move(record));
			state.MaterialIndices[material.get()] = indexOut;
			AbsorbValue(state.MaterialsHash, state.Result.Materials.back().Hash);
			return true;
		}

		const MeshStreamLodData *LoadStreamLod0(GatherState &state, const std::string &contentKey,
			const std::string &context)
		{
			auto found = state.StreamLods.find(contentKey);
			if (found != state.StreamLods.end())
				return &found->second;
			if (AssetStreamingRuntime::Enabled() && !state.Flushed)
			{
				AssetStreamingRuntime::Flush(true);
				state.Flushed = true;
			}
			std::string error;
			MeshStreamDescriptor descriptor = LoadMeshStreamDescriptor(contentKey, state.Ddc, error);
			if (!error.empty() || descriptor.lods.empty())
			{
				Fail(state, context + ": cannot load mesh stream descriptor '" + contentKey + "': " + error);
				return nullptr;
			}
			MeshStreamReadResult payload = LoadMeshStreamLod(descriptor, 0, state.Ddc, error);
			if (!payload.Valid())
			{
				Fail(state, context + ": cannot read LOD0 stream payload '" + contentKey + "': " + error);
				return nullptr;
			}
			return &state.StreamLods.emplace(contentKey, std::move(payload.data)).first->second;
		}

		bool ReadLod0(GatherState &state, const std::shared_ptr<Mesh> &mesh,
			const std::string &context, Lod0Data &out)
		{
			const std::vector<float> *positions = nullptr;
			if (!mesh->Positions.Data.empty())
			{
				positions = &mesh->Positions.Data;
				out.UVs = mesh->UVs.Data.empty() ? nullptr : &mesh->UVs.Data;
				for (unsigned int i = 0; i < mesh->GetSubMeshCount(); ++i)
				{
					auto submesh = mesh->GetSubMeshAt(i);
					if (!submesh)
						continue;
					if (!submesh->Indices.Data.empty())
					{
						out.Spans.push_back({ submesh->Indices.Data.data(),
							(std::uint32_t)submesh->Indices.Data.size(), i });
						continue;
					}
					std::uint32_t count = submesh->GetIndexCount();
					if (count == 0)
						continue;
					std::uint32_t first = submesh->GetFirstIndex();
					if ((std::uint64_t)first + count > mesh->Indices.Data.size())
						return Fail(state, context + ": submesh index range exceeds the global index buffer");
					out.Spans.push_back({ mesh->Indices.Data.data() + first, count, i });
				}
				if (out.Spans.empty() && !mesh->Indices.Data.empty())
					out.Spans.push_back({ mesh->Indices.Data.data(), (std::uint32_t)mesh->Indices.Data.size(), 0 });
			}
			else if (!mesh->GetStreamContentKey().empty())
			{
				const MeshStreamLodData *lod = LoadStreamLod0(state, mesh->GetStreamContentKey(), context);
				if (!lod)
					return false;
				positions = &lod->positions;
				out.UVs = lod->uvs.empty() ? nullptr : &lod->uvs;
				for (const MeshStreamSubmesh &submesh : lod->submeshes)
				{
					if ((std::uint64_t)submesh.firstIndex + submesh.indexCount > lod->indices.size())
						return Fail(state, context + ": stream submesh range exceeds the LOD0 index buffer");
					out.Spans.push_back({ lod->indices.data() + submesh.firstIndex,
						submesh.indexCount, submesh.materialIndex });
				}
			}
			else
			{
				bool hasIndices = !mesh->Indices.Data.empty();
				for (unsigned int i = 0; !hasIndices && i < mesh->GetSubMeshCount(); ++i)
				{
					auto submesh = mesh->GetSubMeshAt(i);
					hasIndices = submesh && submesh->GetIndexCount() > 0;
				}
				if (hasIndices)
					return Fail(state, context + ": no CPU geometry and no stream content key; cannot obtain LOD0");
				return true;
			}

			if (positions->size() % 3 != 0)
				return Fail(state, context + ": LOD0 position buffer is not a float triplet stream");
			out.Positions = positions;
			out.VertexCount = (std::uint32_t)(positions->size() / 3);
			if (out.UVs != nullptr && out.UVs->size() != (std::size_t)out.VertexCount * 2)
				return Fail(state, context + ": LOD0 UV buffer does not match its vertex count");
			for (float value : *positions)
				if (!std::isfinite(value))
					return Fail(state, context + ": non-finite LOD0 vertex positions");
			if (out.UVs != nullptr)
				for (float value : *out.UVs)
					if (!std::isfinite(value))
						return Fail(state, context + ": non-finite LOD0 texture coordinates");

			AbsorbDomain(out.PayloadHash, "FURY_PROBE_PAYLOAD_V2");
			std::uint64_t positionBytes = positions->size() * sizeof(float);
			AbsorbValue(out.PayloadHash, positionBytes);
			AbsorbBytes(out.PayloadHash, positions->data(), (std::size_t)positionBytes);
			if (out.UVs != nullptr)
			{
				std::uint64_t uvBytes = out.UVs->size() * sizeof(float);
				AbsorbValue(out.PayloadHash, uvBytes);
				AbsorbBytes(out.PayloadHash, out.UVs->data(), (std::size_t)uvBytes);
			}
			for (const IndexSpan &span : out.Spans)
			{
				if (span.Count % 3 != 0)
					return Fail(state, context + ": LOD0 index span is not a triangle list");
				for (std::uint32_t i = 0; i < span.Count; ++i)
					if (span.Indices[i] >= out.VertexCount)
						return Fail(state, context + ": LOD0 index out of vertex range");
				AbsorbValue(out.PayloadHash, span.Count);
				AbsorbBytes(out.PayloadHash, span.Indices, span.Count * sizeof(unsigned int));
				AbsorbValue(out.PayloadHash, span.MaterialSlot);
			}
			std::uint64_t spanCount = out.Spans.size();
			AbsorbValue(out.PayloadHash, spanCount);
			return true;
		}

		void ExtendBounds(GatherState &state, const Vector4 &point)
		{
			if (!state.HasBounds)
			{
				state.Result.BoundsMin = point;
				state.Result.BoundsMax = point;
				state.HasBounds = true;
				return;
			}
			state.Result.BoundsMin = Vector4(std::min(state.Result.BoundsMin.x, point.x),
				std::min(state.Result.BoundsMin.y, point.y), std::min(state.Result.BoundsMin.z, point.z), 1.0f);
			state.Result.BoundsMax = Vector4(std::max(state.Result.BoundsMax.x, point.x),
				std::max(state.Result.BoundsMax.y, point.y), std::max(state.Result.BoundsMax.z, point.z), 1.0f);
		}

		bool GatherGeometry(GatherState &state, const SceneNode &node, std::uint32_t ordinal, bool instanced,
			const std::shared_ptr<Mesh> &mesh,
			const std::function<std::shared_ptr<Material>(std::uint32_t)> &materialForSlot,
			const std::vector<Matrix4> &worlds)
		{
			const std::string context = "node '" + node.GetName() + "' mesh '" + mesh->GetName() + "'";
			Lod0Data lod0;
			if (!ReadLod0(state, mesh, context, lod0))
				return false;
			if (lod0.VertexCount == 0)
				return true;

			std::vector<ResolvedSpan> spans;
			spans.reserve(lod0.Spans.size());
			for (const IndexSpan &span : lod0.Spans)
			{
				ResolvedSpan resolved;
				resolved.Indices = span.Indices;
				resolved.Count = span.Count;
				auto material = materialForSlot(span.MaterialSlot);
				if (material)
				{
					resolved.Excluded = !ResolveMaterial(state, material, resolved.Material);
					if (!state.Result.Error.empty())
						return false;
					if (!resolved.Excluded && state.Result.Materials[resolved.Material].DiffuseTexture != nullptr && lod0.UVs == nullptr)
						return Fail(state, context + ": textured diffuse material requires LOD0 texture coordinates");
				}
				spans.push_back(resolved);
			}

			ProbeSourceRecord source;
			source.SourceID = MakeSourceID(ordinal, 0);
			source.NodeName = node.GetName();
			source.MeshName = mesh->GetName();
			source.GeometryHash = lod0.PayloadHash;
			source.FirstTriangle = (std::uint32_t)state.Result.Triangles.size();
			source.InstanceCount = (std::uint32_t)worlds.size();

			std::vector<Vector4> worldPositions(lod0.VertexCount);
			for (std::size_t instance = 0; instance < worlds.size(); ++instance)
			{
				const Matrix4 &world = worlds[instance];
				if (!MatrixFinite(world))
					return Fail(state, context + ": non-finite world matrix");
				AbsorbValue(state.TransformHash, source.SourceID);
				AbsorbValue(state.TransformHash, (std::uint64_t)instance);
				AbsorbBytes(state.TransformHash, world.Raw, sizeof(world.Raw));

				for (std::uint32_t v = 0; v < lod0.VertexCount; ++v)
				{
					const float *p = lod0.Positions->data() + (std::size_t)v * 3;
					Vector4 w = world.Multiply(Vector4(p[0], p[1], p[2], 1.0f));
					worldPositions[v] = Vector4(w.x, w.y, w.z, 1.0f);
				}

				const std::uint64_t sourceID = MakeSourceID(ordinal,
					instanced ? (std::uint32_t)instance + 1 : 0);
				for (const ResolvedSpan &span : spans)
				{
					if (span.Excluded)
						continue;
					for (std::uint32_t t = 0; t < span.Count; t += 3)
					{
						const Vector4 &a = worldPositions[span.Indices[t]];
						const Vector4 &b = worldPositions[span.Indices[t + 1]];
						const Vector4 &c = worldPositions[span.Indices[t + 2]];
						if ((b - a).CrossProduct(c - a).SquareLength() < kDegenerateAreaSq)
							continue;
						ProbeTriangle triangle;
						triangle.A = a;
						triangle.B = b;
						triangle.C = c;
						if (lod0.UVs != nullptr)
							for (std::uint32_t corner = 0; corner < 3; ++corner)
							{
								const std::uint32_t vertex = span.Indices[t + corner];
								triangle.UV[corner * 2] = (*lod0.UVs)[vertex * 2];
								triangle.UV[corner * 2 + 1] = (*lod0.UVs)[vertex * 2 + 1];
							}
						triangle.Material = span.Material;
						triangle.SourceID = sourceID;
						triangle.Index = (std::uint32_t)state.Result.Triangles.size();
						state.Result.Triangles.push_back(triangle);
						++source.TriangleCount;
						ExtendBounds(state, a);
						ExtendBounds(state, b);
						ExtendBounds(state, c);
					}
				}
			}

			AbsorbValue(state.GeometryHash, source.SourceID);
			AbsorbValue(state.GeometryHash, source.GeometryHash);
			AbsorbValue(state.GeometryHash, source.TriangleCount);
			AbsorbValue(state.GeometryHash, source.InstanceCount);
			state.Result.Sources.push_back(std::move(source));
			return true;
		}

		bool MeshExcludedFromBake(const Mesh &mesh)
		{
			return mesh.IsSkinnedMesh() || mesh.GetJointCount() > 0 ||
				!mesh.Weights.Data.empty() || !mesh.IDs.Data.empty();
		}

		// Animated, dynamic-physics, editor-only, water and particle
		// subtrees contribute nothing to the static bake.
		bool SubtreeExcluded(const SceneNode &node)
		{
			if (node.IsEditorOnly())
				return true;
			if (node.GetComponent<Animator>() || node.GetComponent<OceanComponent>() ||
				node.GetComponent<ParticleRenderer>())
				return true;
			auto body = node.GetComponent<BodySetup>();
			return body && body->GetMotionType() == BodySetup::MotionType::Dynamic;
		}

		void GatherLight(GatherState &state, const SceneNode &node, std::uint32_t ordinal)
		{
			auto light = node.GetComponent<Light>();
			if (!light)
				return;

			ProbeLightRecord record;
			record.Type = light->GetType();
			record.Tint = light->GetColor();
			record.Intensity = light->GetIntensity();
			record.InnerAngle = light->GetInnerAngle();
			record.OutterAngle = light->GetOutterAngle();
			record.Falloff = light->GetFalloff();
			record.Radius = light->GetRadius();
			record.EffectiveRadius = light->GetEffectiveRadius();
			record.CastShadows = light->GetCastShadows();
			record.SourceID = MakeSourceID(ordinal, 0);

			const Matrix4 world = node.GetWorldMatrix();
			Vector4 position = world.Multiply(Vector4(0.0f, 0.0f, 0.0f, 1.0f));
			record.Position = Vector4(position.x, position.y, position.z, 1.0f);
			Vector4 direction = world.Multiply(Vector4(0.0f, -1.0f, 0.0f, 0.0f));
			direction = Vector4(direction.x, direction.y, direction.z, 0.0f);
			record.Direction = direction.SquareLength() > 0.0f ? direction.Normalized() : Vector4::NegYAxis;

			std::uint64_t hash = kFnvOffset;
			AbsorbDomain(hash, "FURY_PROBE_LIGHT_V1");
			AbsorbValue(hash, (std::uint32_t)record.Type);
			AbsorbValue(hash, record.Tint.r);
			AbsorbValue(hash, record.Tint.g);
			AbsorbValue(hash, record.Tint.b);
			AbsorbValue(hash, record.Tint.a);
			AbsorbValue(hash, record.Intensity);
			AbsorbVector(hash, record.Position);
			AbsorbVector(hash, record.Direction);
			AbsorbValue(hash, record.InnerAngle);
			AbsorbValue(hash, record.OutterAngle);
			AbsorbValue(hash, record.Falloff);
			AbsorbValue(hash, record.Radius);
			AbsorbValue(hash, record.EffectiveRadius);
			AbsorbValue(hash, record.CastShadows);
			record.Hash = hash;

			AbsorbValue(state.LightsHash, record.Hash);
			state.Result.Lights.push_back(record);
		}

		bool GatherNode(GatherState &state, const SceneNode &node, bool parentExcluded)
		{
			const std::uint32_t ordinal = state.NextOrdinal++;
			const bool excluded = parentExcluded || SubtreeExcluded(node);
			if (!excluded)
			{
				GatherLight(state, node, ordinal);

				auto render = node.GetComponent<MeshRender>();
				if (render && render->GetRenderable())
				{
					auto mesh = render->GetMesh();
					if (mesh && !MeshExcludedFromBake(*mesh))
					{
						std::vector<Matrix4> worlds{ node.GetWorldMatrix() };
						auto materialForSlot = [&render](std::uint32_t slot) { return render->GetMaterial(slot); };
						if (!GatherGeometry(state, node, ordinal, false, mesh, materialForSlot, worlds))
							return false;
					}
				}

				auto instanced = node.GetComponent<InstancedMeshRender>();
				if (instanced && instanced->GetRenderable())
				{
					auto mesh = instanced->GetMesh();
					if (mesh && !MeshExcludedFromBake(*mesh))
					{
						const Matrix4 nodeWorld = node.GetWorldMatrix();
						const auto &instances = instanced->GetInstances();
						std::vector<Matrix4> worlds;
						worlds.reserve(instances.size());
						for (const auto &instance : instances)
							worlds.push_back(nodeWorld * InstancedMeshRender::ComposeLocalMatrix(instance));
						auto materialForSlot = [&instanced](std::uint32_t slot) { return instanced->GetMaterial(slot); };
						if (!GatherGeometry(state, node, ordinal, true, mesh, materialForSlot, worlds))
							return false;
					}
				}
			}

			for (unsigned int i = 0; i < node.GetChildCount(); ++i)
			{
				auto child = node.GetChildAt(i);
				if (child && !GatherNode(state, *child, excluded))
					return false;
			}
			return true;
		}
	}

	ProbeSnapshot GatherProbeSnapshot(const Scene &scene, const ProbeSnapshotSettings &settings)
	{
		GatherState state;
		auto root = scene.GetRootNode();
		if (!root)
		{
			state.Result.Error = "scene has no root node";
			return std::move(state.Result);
		}
		if (!GatherNode(state, *root, false))
			return std::move(state.Result);

		ProbeSnapshot &result = state.Result;
		result.Fingerprints.Geometry = state.GeometryHash;
		result.Fingerprints.Transforms = state.TransformHash;
		result.Fingerprints.Materials = state.MaterialsHash;
		result.Fingerprints.Lights = state.LightsHash;
		result.Fingerprints.Placement = settings.PlacementHash;
		result.Fingerprints.Quality = settings.QualityHash;

		std::uint64_t content = kFnvOffset;
		AbsorbDomain(content, "FURY_PROBE_SNAPSHOT_V2");
		AbsorbValue(content, ProbeSnapshotVersion);
		AbsorbValue(content, result.Fingerprints.Geometry);
		AbsorbValue(content, result.Fingerprints.Transforms);
		AbsorbValue(content, result.Fingerprints.Materials);
		AbsorbValue(content, result.Fingerprints.Lights);
		AbsorbValue(content, result.Fingerprints.Placement);
		AbsorbValue(content, result.Fingerprints.Quality);
		result.Fingerprints.Content = content;
		return std::move(state.Result);
	}
}
