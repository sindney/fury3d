#ifndef _FURY_MESH_STREAM_PAYLOAD_STORE_H_
#define _FURY_MESH_STREAM_PAYLOAD_STORE_H_

#include "Fury/DdcStore.h"
#include "Fury/MeshStreamPayload.h"

namespace fury
{
	FURY_API bool StoreMeshStreamPayload(DdcStore& ddc, const std::vector<MeshStreamLodData>& lods,
		MeshStreamDescriptor& descriptor, std::string& error);
	FURY_API MeshStreamDescriptor LoadMeshStreamDescriptor(const std::string& contentKey, DdcStore& ddc, std::string& error);
	FURY_API MeshStreamReadResult LoadMeshStreamLod(const MeshStreamDescriptor& descriptor, uint32_t lod,
		DdcStore& ddc, std::string& error);
}

#endif // _FURY_MESH_STREAM_PAYLOAD_STORE_H_
