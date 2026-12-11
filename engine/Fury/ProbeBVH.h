#ifndef _FURY_PROBE_BVH_H_
#define _FURY_PROBE_BVH_H_

#include <array>
#include <cstdint>
#include <limits>
#include <vector>

#include "Fury/Vector4.h"

namespace fury
{
	constexpr float ProbeRayEpsilon = 1e-3f;

	struct ProbeTriangle
	{
		Vector4 A;
		Vector4 B;
		Vector4 C;
		std::array<float, 6> UV{};
		std::uint32_t Material = 0;
		std::uint64_t SourceID = 0;
		std::uint32_t Index = 0;
	};

	struct ProbeRay
	{
		Vector4 Origin;
		Vector4 Direction = Vector4::NegYAxis;
		float MinDistance = ProbeRayEpsilon;
		float MaxDistance = std::numeric_limits<float>::infinity();
	};

	struct ProbeHit
	{
		Vector4 Position;
		Vector4 Normal;
		float Distance = 0.0f;
		float U = 0.0f;
		float V = 0.0f;
		std::uint32_t TriangleIndex = 0;
		std::uint32_t Material = 0;
		std::uint64_t SourceID = 0;
		bool FrontFace = false;
	};

	class FURY_API ProbeBVH
	{
	public:
		bool Build(const std::vector<ProbeTriangle> &triangles);

		bool ClosestHit(const ProbeRay &ray, ProbeHit &hit) const;

		bool AnyHit(const ProbeRay &ray) const;

		const std::vector<ProbeTriangle> &GetTriangles() const { return m_Triangles; }

		std::size_t GetNodeCount() const { return m_Nodes.size(); }

		static bool Intersect(const ProbeTriangle &triangle, const ProbeRay &ray, ProbeHit &hit);

	private:
		struct Node
		{
			Vector4 Min;
			Vector4 Max;
			std::uint32_t Start = 0;
			std::uint32_t Count = 0;
			std::int32_t Left = -1;
			std::int32_t Right = -1;
		};

		bool Trace(const ProbeRay &ray, ProbeHit *hit) const;

		std::vector<ProbeTriangle> m_Triangles;
		std::vector<Node> m_Nodes;
	};
}

#endif // _FURY_PROBE_BVH_H_
