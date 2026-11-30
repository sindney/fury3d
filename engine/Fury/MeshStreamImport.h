#ifndef _FURY_MESH_STREAM_IMPORT_H_
#define _FURY_MESH_STREAM_IMPORT_H_

#include <string>
#include <vector>

#include "Fury/MeshStreamPayload.h"

namespace fury
{
	class Mesh;

	FURY_API bool IsMeshStreamEligible(const Mesh& mesh);
	FURY_API bool MakeMeshStreamLods(const Mesh& mesh, std::vector<MeshStreamLodData>& lods, std::string& error,
		bool allowPinned = false);
}

#endif // _FURY_MESH_STREAM_IMPORT_H_
