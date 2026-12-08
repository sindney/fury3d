#include "Fury/ProbeBVH.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace fury
{
	namespace
	{
		constexpr std::uint32_t kLeafSize = 8;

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

		float Component(const Vector4 &value, int axis)
		{
			return axis == 0 ? value.x : (axis == 1 ? value.y : value.z);
		}

		Vector4 Centroid(const ProbeTriangle &triangle)
		{
			return (triangle.A + triangle.B + triangle.C) / 3.0f;
		}

		bool IntersectBounds(const Vector4 &min, const Vector4 &max, const Vector4 &origin,
			const Vector4 &direction, float minDistance, float maxDistance)
		{
			for (int axis = 0; axis < 3; ++axis)
			{
				const float o = Component(origin, axis);
				const float d = Component(direction, axis);
				const float lower = Component(min, axis);
				const float upper = Component(max, axis);
				if (std::abs(d) < 1e-20f)
				{
					if (o < lower || o > upper)
						return false;
					continue;
				}
				float near = (lower - o) / d;
				float far = (upper - o) / d;
				if (near > far)
					std::swap(near, far);
				minDistance = std::max(minDistance, near);
				maxDistance = std::min(maxDistance, far);
				if (minDistance > maxDistance)
					return false;
			}
			return true;
		}
	}

	bool ProbeBVH::Build(const std::vector<ProbeTriangle> &triangles)
	{
		m_Triangles.clear();
		m_Nodes.clear();
		m_Triangles.reserve(triangles.size());
		for (const ProbeTriangle &triangle : triangles)
		{
			if (!Finite(triangle.A) || !Finite(triangle.B) || !Finite(triangle.C))
				return false;
			ProbeTriangle copy = triangle;
			copy.Index = static_cast<std::uint32_t>(m_Triangles.size());
			m_Triangles.push_back(copy);
		}
		if (m_Triangles.empty())
			return true;

		std::vector<std::uint32_t> indices(m_Triangles.size());
		for (std::uint32_t i = 0; i < indices.size(); ++i)
			indices[i] = i;
		std::vector<ProbeTriangle> ordered(m_Triangles.size());
		std::function<std::uint32_t(std::uint32_t, std::uint32_t)> buildNode = [&](std::uint32_t start, std::uint32_t count) {
			const std::uint32_t nodeIndex = static_cast<std::uint32_t>(m_Nodes.size());
			m_Nodes.push_back(Node{});
			Vector4 min = m_Triangles[indices[start]].A;
			Vector4 max = min;
			Vector4 centroidMin = Centroid(m_Triangles[indices[start]]);
			Vector4 centroidMax = centroidMin;
			for (std::uint32_t i = start; i < start + count; ++i)
			{
				const ProbeTriangle &triangle = m_Triangles[indices[i]];
				min = Min(min, Min(triangle.A, Min(triangle.B, triangle.C)));
				max = Max(max, Max(triangle.A, Max(triangle.B, triangle.C)));
				const Vector4 centroid = Centroid(triangle);
				centroidMin = Min(centroidMin, centroid);
				centroidMax = Max(centroidMax, centroid);
			}
			m_Nodes[nodeIndex].Min = min;
			m_Nodes[nodeIndex].Max = max;
			if (count <= kLeafSize)
			{
				m_Nodes[nodeIndex].Start = start;
				m_Nodes[nodeIndex].Count = count;
				return nodeIndex;
			}

			const Vector4 extent = centroidMax - centroidMin;
			const int axis = extent.x >= extent.y && extent.x >= extent.z ? 0 : (extent.y >= extent.z ? 1 : 2);
			std::stable_sort(indices.begin() + start, indices.begin() + start + count,
				[&](std::uint32_t a, std::uint32_t b) {
					const float ac = Component(Centroid(m_Triangles[a]), axis);
					const float bc = Component(Centroid(m_Triangles[b]), axis);
					return ac != bc ? ac < bc : a < b;
				});
			const std::uint32_t leftCount = count / 2;
			const std::uint32_t left = buildNode(start, leftCount);
			const std::uint32_t right = buildNode(start + leftCount, count - leftCount);
			m_Nodes[nodeIndex].Left = static_cast<std::int32_t>(left);
			m_Nodes[nodeIndex].Right = static_cast<std::int32_t>(right);
			return nodeIndex;
		};
		buildNode(0, static_cast<std::uint32_t>(indices.size()));
		for (std::uint32_t i = 0; i < indices.size(); ++i)
			ordered[i] = m_Triangles[indices[i]];
		m_Triangles.swap(ordered);
		return true;
	}

	bool ProbeBVH::Intersect(const ProbeTriangle &triangle, const ProbeRay &ray, ProbeHit &hit)
	{
		const Vector4 direction = ray.Direction.Normalized();
		if (direction.SquareLength() <= 1e-20f)
			return false;
		const Vector4 edge1 = triangle.B - triangle.A;
		const Vector4 edge2 = triangle.C - triangle.A;
		const Vector4 p = direction.CrossProduct(edge2);
		const float determinant = edge1 * p;
		if (!std::isfinite(determinant) || std::abs(determinant) < 1e-8f)
			return false;
		const float inverseDeterminant = 1.0f / determinant;
		const Vector4 t = ray.Origin - triangle.A;
		const float u = (t * p) * inverseDeterminant;
		if (u < -1e-6f || u > 1.0f + 1e-6f)
			return false;
		const Vector4 q = t.CrossProduct(edge1);
		const float v = (direction * q) * inverseDeterminant;
		if (v < -1e-6f || u + v > 1.0f + 1e-6f)
			return false;
		const float distance = (edge2 * q) * inverseDeterminant;
		if (!std::isfinite(distance) || distance < ray.MinDistance || distance > ray.MaxDistance)
			return false;

		hit.Position = ray.Origin + direction * distance;
		hit.Normal = edge1.CrossProduct(edge2).Normalized();
		hit.Distance = distance;
		hit.U = u;
		hit.V = v;
		hit.TriangleIndex = triangle.Index;
		hit.Material = triangle.Material;
		hit.SourceID = triangle.SourceID;
		hit.FrontFace = (hit.Normal * direction) < 0.0f;
		return true;
	}

	bool ProbeBVH::Trace(const ProbeRay &ray, ProbeHit *hit) const
	{
		if (m_Nodes.empty() || ray.Direction.SquareLength() <= 1e-20f
			|| !Finite(ray.Origin) || !Finite(ray.Direction)
			|| !std::isfinite(ray.MinDistance) || ray.MinDistance < 0.0f
			|| std::isnan(ray.MaxDistance) || ray.MaxDistance < ray.MinDistance)
			return false;
		const Vector4 direction = ray.Direction.Normalized();
		ProbeRay normalized = ray;
		normalized.Direction = direction;
		bool found = false;
		ProbeHit best;
		float maxDistance = ray.MaxDistance;
		std::function<bool(std::uint32_t)> visit = [&](std::uint32_t nodeIndex) -> bool {
			const Node &node = m_Nodes[nodeIndex];
			if (!IntersectBounds(node.Min, node.Max, ray.Origin, direction, ray.MinDistance, maxDistance))
				return false;
			if (node.Left < 0)
			{
				for (std::uint32_t i = node.Start; i < node.Start + node.Count; ++i)
				{
					const ProbeTriangle &triangle = m_Triangles[i];
					ProbeHit candidate;
					if (!Intersect(triangle, normalized, candidate))
						continue;
					if (hit == nullptr)
						return true;
					if (!found || candidate.Distance < best.Distance
						|| (candidate.Distance == best.Distance && candidate.TriangleIndex < best.TriangleIndex))
					{
						found = true;
						best = candidate;
						maxDistance = std::min(maxDistance, candidate.Distance);
					}
				}
				return false;
			}
			if (visit(static_cast<std::uint32_t>(node.Left)) && hit == nullptr)
				return true;
			if (visit(static_cast<std::uint32_t>(node.Right)) && hit == nullptr)
				return true;
			return false;
		};
		if (visit(0) && hit == nullptr)
			return true;
		if (found && hit != nullptr)
			*hit = best;
		return found;
	}

	bool ProbeBVH::ClosestHit(const ProbeRay &ray, ProbeHit &hit) const
	{
		return Trace(ray, &hit);
	}

	bool ProbeBVH::AnyHit(const ProbeRay &ray) const
	{
		return Trace(ray, nullptr);
	}
}
