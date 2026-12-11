#ifndef _FURY_PROBE_PLACEMENT_H_
#define _FURY_PROBE_PLACEMENT_H_

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "Fury/ProbeBVH.h"

namespace fury
{
	constexpr std::uint32_t ProbePlacementVersion = 1;
	constexpr std::uint32_t ProbeInvalidAtlasTile = 0xffffffffu;

	struct ProbeKey
	{
		std::int32_t X = 0;
		std::int32_t Y = 0;
		std::int32_t Z = 0;

		bool operator < (const ProbeKey &other) const
		{
			return X != other.X ? X < other.X : (Y != other.Y ? Y < other.Y : Z < other.Z);
		}

		bool operator == (const ProbeKey &other) const
		{
			return X == other.X && Y == other.Y && Z == other.Z;
		}
	};

	struct ProbePlacementSettings
	{
		Vector4 BoundsMin = Vector4(-500.0f, -500.0f, -500.0f);
		Vector4 BoundsMax = Vector4(500.0f, 500.0f, 500.0f);
		float MinSpacing = 100.0f;
		float MaxSpacing = 900.0f;
		std::uint32_t MaxBrickCount = 65536;
		std::uint32_t MaxProbeCount = 4194304;
		std::uint32_t MaxAtlasDimension = 1024;
		std::uint32_t MaxIndirectionDimension = 1024;
		std::uint64_t MaxAtlasBytes = 1073741824ull;
		std::uint64_t MaxIndirectionBytes = 268435456ull;
	};

	struct ProbeBrick
	{
		ProbeKey Origin;
		std::uint32_t Level = 0;
		std::uint32_t AtlasTile = 0;
	};

	struct ProbeIndirectionCell
	{
		std::uint32_t AtlasTile = ProbeInvalidAtlasTile;
		std::uint32_t Level = 0;
	};

	struct ProbePlacementResult
	{
		Vector4 BoundsMin;
		Vector4 BoundsMax;
		ProbeKey GlobalOrigin;
		float MinSpacing = 0.0f;
		std::uint32_t LevelCount = 0;
		std::vector<ProbeBrick> Bricks;
		std::vector<ProbeKey> UniqueProbes;
		std::array<std::int32_t, 3> IndirectionDimensions{};
		std::vector<ProbeIndirectionCell> Indirection;
		std::array<std::uint32_t, 3> AtlasTiles{};
		std::uint64_t AtlasBytes = 0;
		std::string Error;

		explicit operator bool() const { return Error.empty(); }
	};

	struct ProbeLookupResult
	{
		std::uint32_t BrickIndex = 0;
		std::uint32_t AtlasTile = ProbeInvalidAtlasTile;
		std::uint32_t Level = 0;
		Vector4 Local;
	};

	FURY_API ProbePlacementResult BuildProbePlacement(const ProbePlacementSettings &settings,
		const std::vector<ProbeTriangle> &triangles);

	FURY_API Vector4 ProbePosition(const ProbePlacementResult &placement, const ProbeKey &key);

	FURY_API bool LookupProbeBrick(const ProbePlacementResult &placement, const Vector4 &worldPosition,
		ProbeLookupResult &result);
}

#endif // _FURY_PROBE_PLACEMENT_H_
