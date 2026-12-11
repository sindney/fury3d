#include "Fury/ProbePlacement.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <set>

namespace fury
{
	namespace
	{
		constexpr int kMaxLevels = 10;

		std::uint32_t Pow3(std::uint32_t level)
		{
			std::uint32_t value = 1;
			for (std::uint32_t i = 0; i < level; ++i)
				value *= 3;
			return value;
		}

		bool Finite(const Vector4 &value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		Vector4 Min(const Vector4 &a, const Vector4 &b)
		{
			return Vector4(std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z), 0.0f);
		}

		Vector4 Max(const Vector4 &a, const Vector4 &b)
		{
			return Vector4(std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z), 0.0f);
		}

		bool CheckedMultiply(std::uint64_t a, std::uint64_t b, std::uint64_t &result)
		{
			if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a)
				return false;
			result = a * b;
			return true;
		}

		struct Geometry
		{
			Vector4 Min;
			Vector4 Max;
			float Area = 0.0f;
			int Axis0 = 0;
			int Axis1 = 1;
		};

		float Component(const Vector4 &value, int axis)
		{
			return axis == 0 ? value.x : (axis == 1 ? value.y : value.z);
		}

		Geometry MakeGeometry(const ProbeTriangle &triangle)
		{
			Geometry geometry;
			geometry.Min = Min(triangle.A, Min(triangle.B, triangle.C));
			geometry.Max = Max(triangle.A, Max(triangle.B, triangle.C));
			geometry.Area = 0.5f * (triangle.B - triangle.A).CrossProduct(triangle.C - triangle.A).Length();
			const Vector4 extent = geometry.Max - geometry.Min;
			std::array<std::pair<float, int>, 3> axes = {
				std::make_pair(extent.x, 0), std::make_pair(extent.y, 1), std::make_pair(extent.z, 2)
			};
			std::sort(axes.begin(), axes.end(), [](const auto &a, const auto &b) {
				return a.first != b.first ? a.first > b.first : a.second < b.second;
			});
			geometry.Axis0 = axes[0].second;
			geometry.Axis1 = axes[1].second;
			return geometry;
		}

		float GeometryScore(const Geometry &geometry, const Vector4 &min, const Vector4 &max, float span)
		{
			if (!std::isfinite(geometry.Area) || geometry.Area <= 0.0f)
				return 0.0f;
			const Vector4 clippedMin = Max(min, geometry.Min);
			const Vector4 clippedMax = Min(max, geometry.Max);
			float clippedArea = 0.0f;
			if (clippedMin.x <= clippedMax.x && clippedMin.y <= clippedMax.y && clippedMin.z <= clippedMax.z)
			{
				const Vector4 clipped = clippedMax - clippedMin;
				const Vector4 extent = geometry.Max - geometry.Min;
				const float extent0 = std::max(1e-5f, Component(extent, geometry.Axis0));
				const float extent1 = std::max(1e-5f, Component(extent, geometry.Axis1));
				const float fraction0 = std::min(1.0f, Component(clipped, geometry.Axis0) / extent0);
				const float fraction1 = std::min(1.0f, Component(clipped, geometry.Axis1) / extent1);
				clippedArea = geometry.Area * fraction0 * fraction1;
			}

			const float dx = std::max({ geometry.Min.x - max.x, min.x - geometry.Max.x, 0.0f });
			const float dy = std::max({ geometry.Min.y - max.y, min.y - geometry.Max.y, 0.0f });
			const float dz = std::max({ geometry.Min.z - max.z, min.z - geometry.Max.z, 0.0f });
			const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
			if (distance > 0.5f * span)
				return clippedArea / (span * span);
			return clippedArea / (span * span) + span / (span + distance);
		}

		ProbePlacementResult Failure(const std::string &message)
		{
			ProbePlacementResult result;
			result.Error = message;
			return result;
		}
	}

	ProbePlacementResult BuildProbePlacement(const ProbePlacementSettings &settings,
		const std::vector<ProbeTriangle> &triangles)
	{
		if (!Finite(settings.BoundsMin) || !Finite(settings.BoundsMax)
			|| settings.BoundsMin.x >= settings.BoundsMax.x
			|| settings.BoundsMin.y >= settings.BoundsMax.y
			|| settings.BoundsMin.z >= settings.BoundsMax.z)
			return Failure("probe bounds must be finite and nonempty");
		if (!std::isfinite(settings.MinSpacing) || !std::isfinite(settings.MaxSpacing)
			|| settings.MinSpacing <= 0.0f || settings.MaxSpacing < settings.MinSpacing)
			return Failure("probe spacing must be finite and max spacing must be at least min spacing");
		if (settings.MaxBrickCount == 0 || settings.MaxProbeCount == 0 || settings.MaxAtlasDimension < 4)
			return Failure("probe placement limits are too small; increase the resource budgets");

		std::uint32_t levelCount = 1;
		while (levelCount < kMaxLevels
			&& settings.MinSpacing * Pow3(levelCount) <= settings.MaxSpacing * (1.0f + 1e-6f))
			++levelCount;
		const std::uint32_t maxLevel = levelCount - 1;
		const double minX = std::floor(settings.BoundsMin.x / settings.MinSpacing);
		const double minY = std::floor(settings.BoundsMin.y / settings.MinSpacing);
		const double minZ = std::floor(settings.BoundsMin.z / settings.MinSpacing);
		const double maxX = std::ceil(settings.BoundsMax.x / settings.MinSpacing);
		const double maxY = std::ceil(settings.BoundsMax.y / settings.MinSpacing);
		const double maxZ = std::ceil(settings.BoundsMax.z / settings.MinSpacing);
		if (minX < std::numeric_limits<std::int32_t>::min() || minY < std::numeric_limits<std::int32_t>::min()
			|| minZ < std::numeric_limits<std::int32_t>::min() || maxX > std::numeric_limits<std::int32_t>::max()
			|| maxY > std::numeric_limits<std::int32_t>::max() || maxZ > std::numeric_limits<std::int32_t>::max())
			return Failure("probe grid exceeds integer coordinates; increase minimum spacing or reduce bounds");

		ProbePlacementResult result;
		result.BoundsMin = settings.BoundsMin;
		result.BoundsMax = settings.BoundsMax;
		result.GlobalOrigin = { static_cast<std::int32_t>(minX), static_cast<std::int32_t>(minY),
			static_cast<std::int32_t>(minZ) };
		result.MinSpacing = settings.MinSpacing;
		result.LevelCount = levelCount;
		const ProbeKey gridMax = { static_cast<std::int32_t>(maxX), static_cast<std::int32_t>(maxY),
			static_cast<std::int32_t>(maxZ) };
		const std::int32_t baseStep = static_cast<std::int32_t>(3 * Pow3(maxLevel));
		const std::int32_t baseCount[3] = {
			std::max(1, (gridMax.X - result.GlobalOrigin.X + baseStep - 1) / baseStep),
			std::max(1, (gridMax.Y - result.GlobalOrigin.Y + baseStep - 1) / baseStep),
			std::max(1, (gridMax.Z - result.GlobalOrigin.Z + baseStep - 1) / baseStep)
		};

		std::vector<Geometry> geometry;
		geometry.reserve(triangles.size());
		for (const ProbeTriangle &triangle : triangles)
		{
			if (!Finite(triangle.A) || !Finite(triangle.B) || !Finite(triangle.C))
				return Failure("probe placement received a nonfinite triangle");
			geometry.push_back(MakeGeometry(triangle));
		}

		std::string limitError;
		std::function<void(const ProbeKey &, std::uint32_t)> appendBrick = [&](const ProbeKey &origin, std::uint32_t level) {
			if (!limitError.empty())
				return;
			const std::uint32_t stride = Pow3(level);
			const float span = settings.MinSpacing * 3.0f * stride;
			const Vector4 min(origin.X * settings.MinSpacing, origin.Y * settings.MinSpacing,
				origin.Z * settings.MinSpacing, 0.0f);
			const Vector4 max = min + Vector4(span, span, span);
			if (level > 0)
			{
				float score = 0.0f;
				std::uint32_t overlapped = 0;
				for (const Geometry &triangle : geometry)
				{
					const float triangleScore = GeometryScore(triangle, min, max, span);
					score += triangleScore;
					if (triangleScore > 0.0f)
						++overlapped;
				}
				score += 0.02f * overlapped;
				if (score >= 0.35f)
				{
					const std::uint32_t childStride = Pow3(level - 1) * 3;
					for (std::int32_t z = 0; z < 3; ++z)
						for (std::int32_t y = 0; y < 3; ++y)
							for (std::int32_t x = 0; x < 3; ++x)
								appendBrick({ origin.X + x * static_cast<std::int32_t>(childStride),
									origin.Y + y * static_cast<std::int32_t>(childStride),
									origin.Z + z * static_cast<std::int32_t>(childStride) }, level - 1);
					return;
				}
			}
			if (result.Bricks.size() >= settings.MaxBrickCount)
			{
				limitError = "probe brick limit exceeded; increase minimum spacing or reduce bounds";
				return;
			}
			result.Bricks.push_back({ origin, level, 0 });
		};

		for (std::int32_t z = 0; z < baseCount[2]; ++z)
			for (std::int32_t y = 0; y < baseCount[1]; ++y)
				for (std::int32_t x = 0; x < baseCount[0]; ++x)
					appendBrick({ result.GlobalOrigin.X + x * baseStep, result.GlobalOrigin.Y + y * baseStep,
						result.GlobalOrigin.Z + z * baseStep }, maxLevel);
		if (!limitError.empty())
			return Failure(limitError);

		std::sort(result.Bricks.begin(), result.Bricks.end(), [](const ProbeBrick &a, const ProbeBrick &b) {
			if (a.Level != b.Level)
				return a.Level < b.Level;
			return a.Origin < b.Origin;
		});
		std::set<ProbeKey> probes;
		for (std::size_t i = 0; i < result.Bricks.size(); ++i)
		{
			ProbeBrick &brick = result.Bricks[i];
			brick.AtlasTile = static_cast<std::uint32_t>(i);
			const std::int32_t stride = static_cast<std::int32_t>(Pow3(brick.Level));
			for (std::int32_t z = 0; z < 4; ++z)
				for (std::int32_t y = 0; y < 4; ++y)
					for (std::int32_t x = 0; x < 4; ++x)
						probes.insert({ brick.Origin.X + x * stride, brick.Origin.Y + y * stride,
							brick.Origin.Z + z * stride });
		}
		if (probes.size() > settings.MaxProbeCount)
			return Failure("probe count limit exceeded; increase minimum spacing or reduce bounds");
		result.UniqueProbes.assign(probes.begin(), probes.end());

		const std::uint64_t cellCounts[3] = {
			static_cast<std::uint64_t>(std::max(1, (gridMax.X - result.GlobalOrigin.X + 2) / 3)),
			static_cast<std::uint64_t>(std::max(1, (gridMax.Y - result.GlobalOrigin.Y + 2) / 3)),
			static_cast<std::uint64_t>(std::max(1, (gridMax.Z - result.GlobalOrigin.Z + 2) / 3))
		};
		for (int axis = 0; axis < 3; ++axis)
		{
			if (cellCounts[axis] > static_cast<std::uint64_t>(settings.MaxIndirectionDimension))
				return Failure("probe indirection dimension exceeded; increase minimum spacing or reduce bounds");
			result.IndirectionDimensions[axis] = static_cast<std::int32_t>(cellCounts[axis]);
		}
		std::uint64_t cellCount = 0;
		if (!CheckedMultiply(cellCounts[0], cellCounts[1], cellCount)
			|| !CheckedMultiply(cellCount, cellCounts[2], cellCount)
			|| cellCount > std::numeric_limits<std::size_t>::max())
			return Failure("probe indirection size overflow; increase minimum spacing or reduce bounds");
		std::uint64_t indirectionBytes = 0;
		if (!CheckedMultiply(cellCount, 16, indirectionBytes) || indirectionBytes > settings.MaxIndirectionBytes)
			return Failure("probe indirection byte budget exceeded; increase minimum spacing or reduce bounds");
		result.Indirection.resize(static_cast<std::size_t>(cellCount));

		const std::uint32_t maxTiles = settings.MaxAtlasDimension / 4;
		std::uint32_t tilesX = std::max(1u, static_cast<std::uint32_t>(std::ceil(std::sqrt(result.Bricks.size()))));
		if (tilesX > maxTiles)
			return Failure("probe atlas width exceeded; increase minimum spacing, reduce bounds, or raise the 3D texture limit");
		std::uint32_t tilesY = std::max(1u, static_cast<std::uint32_t>((result.Bricks.size() + tilesX - 1) / tilesX));
		if (tilesY > maxTiles)
			tilesY = maxTiles;
		const std::uint64_t tilesZ = (result.Bricks.size() + static_cast<std::uint64_t>(tilesX) * tilesY - 1)
			/ (static_cast<std::uint64_t>(tilesX) * tilesY);
		if (tilesZ > maxTiles)
			return Failure("probe atlas depth exceeded; increase minimum spacing, reduce bounds, or raise the 3D texture limit");
		result.AtlasTiles = { tilesX, tilesY, static_cast<std::uint32_t>(tilesZ) };
		std::uint64_t voxels = 0;
		if (!CheckedMultiply(tilesX * 4ull, tilesY * 4ull, voxels) || !CheckedMultiply(voxels, tilesZ * 4ull, voxels)
			|| !CheckedMultiply(voxels, 10ull * 8ull, result.AtlasBytes) || result.AtlasBytes > settings.MaxAtlasBytes)
			return Failure("probe atlas byte budget exceeded; increase minimum spacing or reduce bounds");

		for (const ProbeBrick &brick : result.Bricks)
		{
			const std::int32_t origin[3] = {
				(brick.Origin.X - result.GlobalOrigin.X) / 3,
				(brick.Origin.Y - result.GlobalOrigin.Y) / 3,
				(brick.Origin.Z - result.GlobalOrigin.Z) / 3
			};
			const std::int32_t span = static_cast<std::int32_t>(Pow3(brick.Level));
			for (std::int32_t z = origin[2]; z < std::min(origin[2] + span, result.IndirectionDimensions[2]); ++z)
				for (std::int32_t y = origin[1]; y < std::min(origin[1] + span, result.IndirectionDimensions[1]); ++y)
					for (std::int32_t x = origin[0]; x < std::min(origin[0] + span, result.IndirectionDimensions[0]); ++x)
					{
						if (x < 0 || y < 0 || z < 0)
							continue;
						const std::size_t index = (static_cast<std::size_t>(z) * result.IndirectionDimensions[1] + y)
							* result.IndirectionDimensions[0] + x;
						ProbeIndirectionCell &cell = result.Indirection[index];
						if (cell.AtlasTile == ProbeInvalidAtlasTile || brick.Level < cell.Level)
							cell = { brick.AtlasTile, brick.Level };
					}
		}
		for (const ProbeIndirectionCell &cell : result.Indirection)
			if (cell.AtlasTile == ProbeInvalidAtlasTile)
				return Failure("probe placement left an unmapped indirection cell");
		return result;
	}

	Vector4 ProbePosition(const ProbePlacementResult &placement, const ProbeKey &key)
	{
		return Vector4(key.X * placement.MinSpacing, key.Y * placement.MinSpacing,
			key.Z * placement.MinSpacing, 0.0f);
	}

	bool LookupProbeBrick(const ProbePlacementResult &placement, const Vector4 &worldPosition,
		ProbeLookupResult &result)
	{
		if (!Finite(worldPosition) || worldPosition.x < placement.BoundsMin.x || worldPosition.y < placement.BoundsMin.y
			|| worldPosition.z < placement.BoundsMin.z || worldPosition.x > placement.BoundsMax.x
			|| worldPosition.y > placement.BoundsMax.y || worldPosition.z > placement.BoundsMax.z)
			return false;
		const Vector4 grid = worldPosition / placement.MinSpacing;
		const float coordinates[3] = {
			grid.x - placement.GlobalOrigin.X, grid.y - placement.GlobalOrigin.Y, grid.z - placement.GlobalOrigin.Z
		};
		std::int32_t cell[3];
		for (int axis = 0; axis < 3; ++axis)
		{
			cell[axis] = static_cast<std::int32_t>(std::floor(coordinates[axis] / 3.0f));
			cell[axis] = std::max(0, std::min(cell[axis], placement.IndirectionDimensions[axis] - 1));
		}
		const std::size_t index = (static_cast<std::size_t>(cell[2]) * placement.IndirectionDimensions[1] + cell[1])
			* placement.IndirectionDimensions[0] + cell[0];
		const ProbeIndirectionCell &indirection = placement.Indirection[index];
		if (indirection.AtlasTile == ProbeInvalidAtlasTile || indirection.AtlasTile >= placement.Bricks.size())
			return false;
		const ProbeBrick &brick = placement.Bricks[indirection.AtlasTile];
		result.BrickIndex = indirection.AtlasTile;
		result.AtlasTile = indirection.AtlasTile;
		result.Level = indirection.Level;
		result.Local = Vector4((grid.x - brick.Origin.X) / Pow3(brick.Level),
			(grid.y - brick.Origin.Y) / Pow3(brick.Level), (grid.z - brick.Origin.Z) / Pow3(brick.Level), 0.0f);
		return true;
	}
}
