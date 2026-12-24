#include "Fury/StaticMeshMerger.h"

#include "Fury/ClusterLodImport.h"
#include "Fury/DdcStore.h"
#include "Fury/EntityManager.h"
#include "Fury/Log.h"
#include "Fury/Material.h"
#include "Fury/Mesh.h"
#include "Fury/MeshRender.h"
#include "Fury/MeshUtil.h"
#include "Fury/OcTree.h"
#include "Fury/Scene.h"
#include "Fury/SceneNode.h"
#include "Fury/Texture.h"
#include "Fury/Uniform.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace fury
{
	namespace
	{
		struct MergeSubMesh
		{
			std::shared_ptr<Material> Material;
			std::vector<unsigned int> Indices;
		};

		struct MergeGroup
		{
			std::vector<float> Positions;
			std::vector<float> Normals;
			std::vector<float> Tangents;
			std::vector<float> UVs;
			std::vector<float> Colors;
			std::vector<MergeSubMesh> Submeshes;
			size_t VertexCount = 0;
			bool HasColors = false;
			bool NormalsMissing = false;
			bool TangentsMissing = false;
		};

		struct MaterialState
		{
			const StaticMeshMerger::Options *Options = nullptr;
			std::unordered_map<std::string, std::shared_ptr<Material>> Materials;
			std::unordered_map<const Material *, std::string> SourceNames;
			std::unordered_map<const Texture *, std::string> Sources;
			std::unordered_map<std::string, std::string> Copies;
			std::unordered_set<std::string> UsedNames;
			std::string Error;
		};

		std::string UniqueName(const std::string &base, std::unordered_set<std::string> &used)
		{
			if (used.insert(base).second) return base;
			const auto dot = base.find_last_of('.');
			const std::string stem = dot == std::string::npos ? base : base.substr(0, dot);
			const std::string ext = dot == std::string::npos ? std::string{} : base.substr(dot);
			for (int suffix = 2;; ++suffix)
			{
				const std::string candidate = stem + "_" + std::to_string(suffix) + ext;
				if (used.insert(candidate).second) return candidate;
			}
		}

		std::string TextureSource(const std::shared_ptr<Texture> &texture,
			const std::shared_ptr<Scene> &part_scene)
		{
			if (!texture->GetEncodedBytes().empty())
				return "embedded:" + texture->GetOriginalFilename() + "/" + texture->GetName();
			const std::string path = texture->GetFilePath();
			if (path.empty() || path.compare(0, 7, "Engine/") == 0) return path;
			std::error_code ec;
			const std::filesystem::path stored(path);
			if (stored.is_absolute() && std::filesystem::exists(stored, ec))
				return stored.lexically_normal().string();
			const std::filesystem::path in_scene = std::filesystem::path(part_scene->GetWorkingDir()) / stored;
			if (std::filesystem::exists(in_scene, ec))
				return std::filesystem::absolute(in_scene, ec).lexically_normal().string();
			if (std::filesystem::exists(stored, ec))
				return std::filesystem::absolute(stored, ec).lexically_normal().string();
			return {};
		}

		template<typename T, unsigned int N>
		bool AppendUniformValues(const std::shared_ptr<UniformBase> &uniform, std::string &key)
		{
			auto typed = std::dynamic_pointer_cast<Uniform<T, N>>(uniform);
			if (!typed) return false;
			key += typeid(T).name() + std::to_string(N) + ":";
			for (unsigned int i = 0; i < N; ++i)
				key += std::to_string(typed->GetDataAt(i)) + ",";
			return true;
		}

		void AppendUniformSignature(const std::shared_ptr<UniformBase> &uniform, std::string &key)
		{
			if (AppendUniformValues<float, 1>(uniform, key)) return;
			if (AppendUniformValues<float, 2>(uniform, key)) return;
			if (AppendUniformValues<float, 3>(uniform, key)) return;
			if (AppendUniformValues<float, 4>(uniform, key)) return;
			if (AppendUniformValues<float, 16>(uniform, key)) return;
			if (AppendUniformValues<int, 1>(uniform, key)) return;
			if (AppendUniformValues<int, 2>(uniform, key)) return;
			if (AppendUniformValues<int, 3>(uniform, key)) return;
			if (AppendUniformValues<int, 4>(uniform, key)) return;
			if (AppendUniformValues<unsigned int, 1>(uniform, key)) return;
			if (AppendUniformValues<unsigned int, 2>(uniform, key)) return;
			if (AppendUniformValues<unsigned int, 3>(uniform, key)) return;
			if (AppendUniformValues<unsigned int, 4>(uniform, key)) return;
			key += "unknown";
		}

		std::shared_ptr<Material> ResolveMaterial(MaterialState &state,
			const std::shared_ptr<Material> &source, const std::shared_ptr<Scene> &part_scene,
			const std::shared_ptr<EntityManager> &entities)
		{
			std::vector<std::pair<std::string, std::shared_ptr<Texture>>> textures;
			if (source)
			{
				for (const auto &slot : source->GetTextures())
					if (slot.second) textures.emplace_back(slot.first, slot.second);
			}
			std::sort(textures.begin(), textures.end(),
				[](const auto &a, const auto &b) { return a.first < b.first; });

			std::string source_name;
			if (source)
			{
				auto inserted = state.SourceNames.emplace(source.get(), source->GetName());
				source_name = inserted.first->second;
			}
			std::string key = source_name;
			if (source)
			{
				key += "|flags=" + std::to_string(static_cast<int>(source->GetAlphaMode()))
					+ "," + std::to_string(source->GetAlphaCutoff())
					+ "," + std::to_string(source->GetTwoSided())
					+ "," + std::to_string(source->GetWindEnabled())
					+ "," + std::to_string(source->GetPreZ());
				std::vector<std::pair<std::string, std::shared_ptr<UniformBase>>> uniforms;
				for (const auto &uniform : source->GetUniforms())
					if (uniform.first != Material::MATERIAL_ID) uniforms.push_back(uniform);
				std::sort(uniforms.begin(), uniforms.end(),
					[](const auto &a, const auto &b) { return a.first < b.first; });
				for (const auto &uniform : uniforms)
				{
					key += "|" + uniform.first + "=";
					AppendUniformSignature(uniform.second, key);
				}
			}
			for (const auto &slot : textures)
			{
				auto known = state.Sources.find(slot.second.get());
				if (known == state.Sources.end())
				{
					std::string resolved = TextureSource(slot.second, part_scene);
					if (resolved.empty())
					{
						state.Error = "texture '" + slot.second->GetFilePath()
							+ "' of material '" + key + "' not found";
						return nullptr;
					}
					known = state.Sources.emplace(slot.second.get(), std::move(resolved)).first;
				}
				key += "|" + slot.first + "=" + known->second;
			}

			auto found = state.Materials.find(key);
			if (found != state.Materials.end()) return found->second;

			auto material = source ? source : Material::Create("default");
			if (!source) material->SetTexture(Material::DIFFUSE_TEXTURE, nullptr);
			for (const auto &slot : textures)
			{
				const std::string &src = state.Sources[slot.second.get()];
				const bool embedded = src.compare(0, 9, "embedded:") == 0;
				const bool shared = src.compare(0, 7, "Engine/") == 0;
				if (state.Options->CopyTextures && !embedded && !shared)
				{
					auto copy = state.Copies.find(src);
					if (copy == state.Copies.end())
					{
						const std::string filename = UniqueName(
							state.Options->OutputStem + "_" + std::filesystem::path(src).filename().string(),
							state.UsedNames);
						const std::filesystem::path dest = state.Options->OutputDirectory.empty()
							? std::filesystem::path(filename)
							: std::filesystem::path(state.Options->OutputDirectory) / filename;
						std::error_code ec;
						std::filesystem::copy_file(src, dest, std::filesystem::copy_options::overwrite_existing, ec);
						if (ec)
						{
							state.Error = "failed to copy texture '" + src + "' to '"
								+ dest.string() + "': " + ec.message();
							return nullptr;
						}
						copy = state.Copies.emplace(src, filename).first;
					}
					slot.second->SetFilePathAndSRGB(copy->second, slot.second->IsSRGB());
				}
				entities->Add(slot.second);
			}
			material->SetPath(UniqueName(state.Options->Name + "_" + material->GetName(), state.UsedNames));
			entities->Add(material);
			return state.Materials.emplace(key, material).first->second;
		}

		bool IsMirrored(const Matrix4 &matrix)
		{
			const float *m = matrix.Raw;
			const float det = m[0] * (m[5] * m[10] - m[9] * m[6])
				- m[4] * (m[1] * m[10] - m[9] * m[2])
				+ m[8] * (m[1] * m[6] - m[5] * m[2]);
			return det < 0.0f;
		}

		unsigned int AppendVertices(const std::shared_ptr<Mesh> &mesh, const Matrix4 &matrix,
			bool mirrored, MergeGroup &group)
		{
			const size_t count = mesh->Positions.Data.size() / 3;
			const unsigned int base = static_cast<unsigned int>(group.VertexCount);
			const Matrix4 normal_matrix = matrix.Inverse().Transpose();
			const bool has_normals = mesh->Normals.Data.size() == count * 3;
			const bool has_tangents = mesh->Tangents.Data.size() == count * 3;
			const bool has_uvs = mesh->UVs.Data.size() == count * 2;
			const bool has_colors = mesh->Colors.Data.size() == count * 4;
			group.NormalsMissing = group.NormalsMissing || !has_normals;
			// Mirroring needs a tangent handedness channel the mesh format lacks.
			group.TangentsMissing = group.TangentsMissing || !has_tangents || mirrored;
			group.HasColors = group.HasColors || has_colors;

			for (size_t i = 0; i < count; ++i)
			{
				const size_t v = i * 3;
				const Vector4 position = matrix.Multiply(Vector4(
					mesh->Positions.Data[v], mesh->Positions.Data[v + 1], mesh->Positions.Data[v + 2], 1.0f));
				group.Positions.insert(group.Positions.end(), { position.x, position.y, position.z });

				if (has_normals)
				{
					const Vector4 normal = normal_matrix.Multiply(Vector4(
						mesh->Normals.Data[v], mesh->Normals.Data[v + 1], mesh->Normals.Data[v + 2], 0.0f)).Normalized();
					group.Normals.insert(group.Normals.end(), { normal.x, normal.y, normal.z });
				}
				else
				{
					group.Normals.insert(group.Normals.end(), { 0.0f, 0.0f, 0.0f });
				}

				if (has_tangents)
				{
					const Vector4 tangent = matrix.Multiply(Vector4(
						mesh->Tangents.Data[v], mesh->Tangents.Data[v + 1], mesh->Tangents.Data[v + 2], 0.0f)).Normalized();
					group.Tangents.insert(group.Tangents.end(), { tangent.x, tangent.y, tangent.z });
				}
				else
				{
					group.Tangents.insert(group.Tangents.end(), { 0.0f, 0.0f, 0.0f });
				}

				if (has_uvs)
				{
					group.UVs.insert(group.UVs.end(), { mesh->UVs.Data[i * 2], mesh->UVs.Data[i * 2 + 1] });
				}
				else
				{
					group.UVs.insert(group.UVs.end(), { 0.0f, 0.0f });
				}

				if (has_colors)
				{
					group.Colors.insert(group.Colors.end(), {
						mesh->Colors.Data[i * 4], mesh->Colors.Data[i * 4 + 1],
						mesh->Colors.Data[i * 4 + 2], mesh->Colors.Data[i * 4 + 3] });
				}
				else
				{
					group.Colors.insert(group.Colors.end(), { 1.0f, 1.0f, 1.0f, 1.0f });
				}
			}
			group.VertexCount += count;
			return base;
		}

		void AppendIndices(const std::vector<unsigned int> &indices, unsigned int base,
			bool mirrored, MergeSubMesh &submesh)
		{
			for (size_t i = 0; i + 2 < indices.size(); i += 3)
			{
				submesh.Indices.push_back(base + indices[i]);
				submesh.Indices.push_back(base + indices[i + (mirrored ? 2 : 1)]);
				submesh.Indices.push_back(base + indices[i + (mirrored ? 1 : 2)]);
			}
		}
	}

	bool StaticMeshMerger::Merge(const std::vector<Part> &parts, const Options &options, Result &result)
	{
		result = Result{};
		if (parts.empty())
		{
			result.Error = "no parts";
			return false;
		}

		auto tree = OcTree::Create();
		const std::string working_dir = options.OutputDirectory.empty()
			? std::string{} : options.OutputDirectory + "/";
		result.Scene = Scene::Create(options.Name, working_dir, tree);
		auto entities = result.Scene->GetEntityManager();
		auto root = result.Scene->GetRootNode();

		MaterialState materials;
		materials.Options = &options;
		std::vector<std::pair<std::string, MergeGroup>> groups;
		std::unordered_map<std::string, size_t> group_index;

		for (const Part &part : parts)
		{
			if (!part.Source)
			{
				result.Error = "part has no source scene";
				return false;
			}
			const std::string group_name = part.Group.empty() ? options.Name : part.Group;
			auto group_it = group_index.find(group_name);
			if (group_it == group_index.end())
			{
				group_it = group_index.emplace(group_name, groups.size()).first;
				groups.emplace_back(group_name, MergeGroup{});
			}
			MergeGroup &group = groups[group_it->second].second;

			auto placement = SceneNode::Create("merge_placement");
			placement->SetLocalPosition(part.Position);
			placement->SetLocalRoattion(part.Rotation);
			placement->SetLocalScale(part.Scale);
			placement->Recompose(true);
			const Matrix4 placement_matrix = placement->GetWorldMatrix();
			part.Source->GetRootNode()->Recompose(true);

			std::function<bool(const std::shared_ptr<SceneNode> &)> walk =
				[&](const std::shared_ptr<SceneNode> &node) -> bool
			{
				auto render = node->GetComponent<MeshRender>();
				auto mesh = render ? render->GetMesh() : nullptr;
				if (mesh && !mesh->Positions.Data.empty())
				{
					if (mesh->IsSkinnedMesh())
					{
						result.Error = "node '" + node->GetName() + "' is skinned; merge takes static meshes only";
						return false;
					}
					const Matrix4 matrix = placement_matrix * node->GetWorldMatrix();
					const bool mirrored = IsMirrored(matrix);
					const unsigned int base = AppendVertices(mesh, matrix, mirrored, group);
					const unsigned int sub_count = mesh->GetSubMeshCount();
					for (unsigned int s = 0; s < std::max(sub_count, 1u); ++s)
					{
						const std::vector<unsigned int> *indices = &mesh->Indices.Data;
						if (sub_count > 0) indices = &mesh->GetSubMeshAt(s)->Indices.Data;
						if (indices->empty()) continue;
						auto material = ResolveMaterial(materials, render->GetMaterial(s), part.Source, entities);
						if (!material)
						{
							result.Error = materials.Error;
							return false;
						}
						MergeSubMesh *submesh = nullptr;
						for (auto &candidate : group.Submeshes)
						{
							if (candidate.Material == material)
							{
								submesh = &candidate;
								break;
							}
						}
						if (!submesh)
						{
							group.Submeshes.push_back({ material, {} });
							submesh = &group.Submeshes.back();
						}
						AppendIndices(*indices, base, mirrored, *submesh);
					}
				}
				for (unsigned int i = 0; i < node->GetChildCount(); ++i)
					if (!walk(node->GetChildAt(i))) return false;
				return true;
			};
			if (!walk(part.Source->GetRootNode())) return false;
		}

		DdcStore cluster_ddc(DdcStore::ResolveRoot());
		for (auto &entry : groups)
		{
			MergeGroup &group = entry.second;
			if (group.Submeshes.empty()) continue;

			auto mesh = Mesh::Create(entry.first);
			mesh->Positions.Data = std::move(group.Positions);
			mesh->Normals.Data = std::move(group.Normals);
			mesh->Tangents.Data = std::move(group.Tangents);
			mesh->UVs.Data = std::move(group.UVs);
			if (group.HasColors) mesh->Colors.Data = std::move(group.Colors);
			for (auto &submesh : group.Submeshes)
			{
				auto sub_mesh = SubMesh::Create();
				sub_mesh->Indices.Data = std::move(submesh.Indices);
				mesh->Indices.Data.insert(mesh->Indices.Data.end(),
					sub_mesh->Indices.Data.begin(), sub_mesh->Indices.Data.end());
				mesh->AddSubMesh(sub_mesh);
				result.TriangleCount += sub_mesh->Indices.Data.size() / 3;
			}
			if (group.NormalsMissing) MeshUtil::CalculateNormal(mesh);
			if (group.TangentsMissing) mesh->Tangents.Data.clear();
			mesh->CalculateAABB();
			mesh->SetCastShadows(true);
			if (options.BuildClusterLod)
			{
				bool cache_hit = false;
				std::string cluster_error;
				if (!PrepareClusterLodForImport(mesh, cluster_ddc, cache_hit, cluster_error))
				{
					result.Error = "cluster LOD generation failed: " + cluster_error;
					return false;
				}
			}
			entities->Add(mesh);
			result.VertexCount += group.VertexCount;

			auto node = SceneNode::Create(entry.first);
			auto render = MeshRender::Create(group.Submeshes[0].Material, mesh);
			for (size_t s = 1; s < group.Submeshes.size(); ++s)
				render->SetMaterial(group.Submeshes[s].Material, static_cast<unsigned int>(s));
			node->AddComponent(render);
			root->AddChild(node);
			++result.GroupCount;
		}

		root->Recompose(true);
		result.MaterialCount = materials.Materials.size();
		return true;
	}
}
