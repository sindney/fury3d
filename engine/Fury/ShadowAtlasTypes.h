#ifndef _FURY_SHADOW_ATLAS_TYPES_H_
#define _FURY_SHADOW_ATLAS_TYPES_H_

#include <cstdint>

#include "Fury/Vector4.h"

namespace fury
{
	struct ShadowTileRect
	{
		int x = 0;
		int y = 0;
		int width = 0;
		int height = 0;

		bool Valid() const { return width > 0 && height > 0; }

		Vector4 ToUV(int atlasSize) const
		{
			if (atlasSize <= 0)
				return Vector4();
			const float scale = 1.0f / static_cast<float>(atlasSize);
			return Vector4(x * scale, y * scale, width * scale, height * scale);
		}
	};

	struct ShadowTileState
	{
		ShadowTileRect rect;
		ShadowTileRect expandedRect;
		int tier = -1;
		std::uint64_t age = 0;
	};
}

#endif // _FURY_SHADOW_ATLAS_TYPES_H_
