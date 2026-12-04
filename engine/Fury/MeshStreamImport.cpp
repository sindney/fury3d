#include "MeshStreamImport.h"

#include <algorithm>

#include "Fury/Mesh.h"

namespace fury
{
	bool IsMeshStreamEligible(const Mesh& mesh)
	{
		if (mesh.GetLodCount() <= 1 || mesh.IsStreamPinned() || mesh.IsSkinnedMesh() || !mesh.IDs.Data.empty() || !mesh.Weights.Data.empty())
			return false;
		for (unsigned int i = 0; i < mesh.GetLodCount(); ++i)
			if (mesh.IsLodBillboard(i) || (mesh.GetLodMesh(i) && mesh.GetLodMesh(i)->IsSkinnedMesh()))
				return false;
		return true;
	}

	bool MakeMeshStreamLods(const Mesh& mesh, std::vector<MeshStreamLodData>& lods, std::string& error, bool allowPinned)
	{
		lods.clear();
		error.clear();
		if (!allowPinned && !IsMeshStreamEligible(mesh))
		{
			error = "mesh is not eligible for whole-LOD streaming";
			return false;
		}
		for (unsigned int index = 0; index < mesh.GetLodCount(); ++index)
		{
			const Mesh& source = *mesh.GetLodMesh(index);
			MeshStreamLodData lod;
			lod.positions = source.Positions.Data;
			lod.normals = source.Normals.Data;
			lod.tangents = source.Tangents.Data;
			lod.uvs = source.UVs.Data;
			lod.colors = source.Colors.Data;
			lod.indices = source.Indices.Data;
			lod.threshold = mesh.GetLodThreshold(index);
			lod.billboard = mesh.IsLodBillboard(index);
			Vector4 min = source.GetAABB().GetMin();
			Vector4 max = source.GetAABB().GetMax();
			lod.bounds = { min.x, min.y, min.z, max.x, max.y, max.z };
			auto cursor = lod.indices.begin();
			for (unsigned int submeshIndex = 0; submeshIndex < source.GetSubMeshCount(); ++submeshIndex)
			{
				const auto& indices = source.GetSubMeshAt(submeshIndex)->Indices.Data;
				MeshStreamSubmesh submesh;
				submesh.materialIndex = submeshIndex;
				if (source.Indices.Data.empty())
				{
					submesh.firstIndex = (uint32_t)lod.indices.size();
					submesh.indexCount = (uint32_t)indices.size();
					lod.indices.insert(lod.indices.end(), indices.begin(), indices.end());
					lod.submeshes.push_back(submesh);
					continue;
				}
				auto found = std::search(cursor, lod.indices.end(), indices.begin(), indices.end());
				if (indices.empty())
					found = cursor;
				if (found == lod.indices.end())
				{
					error = "mesh submesh indices are not present in the global index buffer";
					lods.clear();
					return false;
				}
				submesh.firstIndex = (uint32_t)(found - lod.indices.begin());
				submesh.indexCount = (uint32_t)indices.size();
				lod.submeshes.push_back(submesh);
				cursor = found + indices.size();
			}
			lods.push_back(std::move(lod));
		}
		return true;
	}
}
