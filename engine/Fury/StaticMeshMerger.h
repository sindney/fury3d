#ifndef _FURY_STATIC_MESH_MERGER_H_
#define _FURY_STATIC_MESH_MERGER_H_

#include <memory>
#include <string>
#include <vector>

#include "Fury/Macros.h"
#include "Fury/Quaternion.h"
#include "Fury/Vector4.h"

namespace fury
{
	class Scene;

	// Bakes static meshes from source scenes into one mesh per group. The
	// caller owns source loading and saving of the returned scene.
	class FURY_API StaticMeshMerger final
	{
	public:

		struct Part
		{
			std::shared_ptr<Scene> Source;
			std::string Group;
			Vector4 Position = Vector4(0.0f, 0.0f, 0.0f, 1.0f);
			Quaternion Rotation;
			Vector4 Scale = Vector4(1.0f, 1.0f, 1.0f, 1.0f);
		};

		struct Options
		{
			std::string Name = "Merged";
			std::string OutputDirectory;
			std::string OutputStem;
			bool CopyTextures = false;
			bool BuildClusterLod = true;
		};

		struct Result
		{
			std::shared_ptr<Scene> Scene;
			size_t GroupCount = 0;
			size_t VertexCount = 0;
			size_t TriangleCount = 0;
			size_t MaterialCount = 0;
			std::string Error;
		};

		static bool Merge(const std::vector<Part> &parts, const Options &options, Result &result);
	};
}

#endif // _FURY_STATIC_MESH_MERGER_H_
