#ifndef _FURY_CLUSTER_VISIBILITY_SHADER_SOURCES_H_
#define _FURY_CLUSTER_VISIBILITY_SHADER_SOURCES_H_

#include "Fury/DdcStore.h"
#include "Fury/HashUtil.h"

namespace fury
{
	inline std::string MetalVisibilityCacheKey(const std::string &name, const std::string &source)
	{
		return DdcStore::MakeKey("MSLVIS_", "version=1|msl=3.1|" + name, HashUtil::Sha1Hex(source));
	}
	inline const char *MetalVisibilitySoftwareSource = R"MSL(
// fury:msl-version=3.1
#include <metal_stdlib>
using namespace metal;

struct VisibilityInstance
{
	float4x4 world;
	float4 sphere;
	float4 camera;
	float4 scaleThreshold;
	uint4 offsets;
};
struct VisibilityCluster
{
	packed_float3 center;
	float radius;
	packed_float3 coneAxis;
	float coneCutoff;
	float error;
	float parentError;
	uint groupIndex;
	uint parentGroupIndex;
	uint firstIndex;
	uint indexCount;
	uint materialIndex;
	uint level;
};
struct VisibleRecord
{
	uint instanceID;
	uint clusterID;
	uint meshID;
	uint batchID;
};
struct VisibilityParams
{
	float4x4 view;
	float4x4 projection;
	float cameraNear;
	float cameraFar;
	uint width;
	uint height;
	uint yDown;
	uint padding[3];
};
struct VisVertex
{
	float4 view;
	float4 clip;
	float viewDepth;
	float3 weights;
};

int ClipPolygon(thread VisVertex *input, int inputCount, float nearDistance, thread VisVertex *output)
{
	int count = 0;
	for (int i = 0; i < inputCount; ++i)
	{
		const VisVertex a = input[i];
		const VisVertex b = input[(i + 1) % inputCount];
		const float da = a.viewDepth - nearDistance;
		const float db = b.viewDepth - nearDistance;
		const bool insideA = da >= 0.0;
		const bool insideB = db >= 0.0;
		if (insideA)
			output[count++] = a;
		if (insideA != insideB)
		{
			const float t = da / (da - db);
			VisVertex v;
			v.view = mix(a.view, b.view, t);
			v.clip = mix(a.clip, b.clip, t);
			v.viewDepth = -v.view.z;
			v.weights = mix(a.weights, b.weights, t);
			output[count++] = v;
		}
	}
	return count;
}

int TransformClip(float3 p0, float3 p1, float3 p2, float4x4 modelView,
	float4x4 projection, float nearDistance, thread VisVertex *output)
{
	float3 positions[3] = { p0, p1, p2 };
	VisVertex input[3];
	for (int i = 0; i < 3; ++i)
	{
		input[i].view = modelView * float4(positions[i], 1.0);
		input[i].clip = projection * input[i].view;
		input[i].viewDepth = -input[i].view.z;
		input[i].weights = float3(i == 0 ? 1.0 : 0.0, i == 1 ? 1.0 : 0.0, i == 2 ? 1.0 : 0.0);
	}
	VisVertex polygon[4];
	const int count = ClipPolygon(input, 3, nearDistance, polygon);
	if (count < 3)
		return 0;
	output[0] = polygon[0];
	output[1] = polygon[1];
	output[2] = polygon[2];
	if (count == 4)
	{
		output[3] = polygon[0];
		output[4] = polygon[2];
		output[5] = polygon[3];
		return 2;
	}
	return 1;
}

float2 Viewport(float4 clip, float width, float height, bool yDown)
{
	const float2 ndc = clip.xy / clip.w;
	float2 p = (ndc * 0.5 + 0.5) * float2(width, height);
	if (yDown)
		p.y = height - p.y;
	return p;
}

float SignedArea(float4 a, float4 b, float4 c)
{
	const float2 pa = a.xy / a.w;
	const float2 pb = b.xy / b.w;
	const float2 pc = c.xy / c.w;
	return (pb.x - pa.x) * (pc.y - pa.y) - (pb.y - pa.y) * (pc.x - pa.x);
}

bool Barycentric(float2 p, float2 a, float2 b, float2 c, thread float *weights)
{
	const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
	if (area == 0.0)
		return false;
	const float edge0 = (c.x - b.x) * (p.y - b.y) - (c.y - b.y) * (p.x - b.x);
	const float edge1 = (a.x - c.x) * (p.y - c.y) - (a.y - c.y) * (p.x - c.x);
	const float edge2 = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
	const float coverage2 = edge2 / area;
	weights[0] = edge0 / area;
	weights[1] = edge1 / area;
	weights[2] = 1.0 - weights[0] - weights[1];
	const bool included0 = weights[0] > 0.0 || (weights[0] == 0.0
		&& (((c.y - b.y) == 0.0 && (c.x - b.x) * area > 0.0) || (c.y - b.y) * area > 0.0));
	const bool included1 = weights[1] > 0.0 || (weights[1] == 0.0
		&& (((a.y - c.y) == 0.0 && (a.x - c.x) * area > 0.0) || (a.y - c.y) * area > 0.0));
	const bool included2 = coverage2 > 0.0 || (coverage2 == 0.0
		&& (((b.y - a.y) == 0.0 && (b.x - a.x) * area > 0.0) || (b.y - a.y) * area > 0.0));
	return included0 && included1 && included2;
}

float PerspectiveValue(float3 values, thread float *weights, float3 clipW)
{
	float numerator = 0.0;
	float denominator = 0.0;
	for (int i = 0; i < 3; ++i)
	{
		const float inverseW = 1.0 / clipW[i];
		numerator += weights[i] * values[i] * inverseW;
		denominator += weights[i] * inverseW;
	}
	return numerator / denominator;
}

[[max_total_threads_per_threadgroup(128)]]
kernel void computeMain(
	device const VisibilityInstance *instances [[buffer(0)]],
	device const VisibilityCluster *clusters [[buffer(1)]],
	device const VisibleRecord *records [[buffer(2)]],
	device const uint *routes [[buffer(3)]],
	device const uint *routeCounts [[buffer(4)]],
	device const uint *indices [[buffer(5)]],
	device const packed_float3 *positions [[buffer(6)]],
	device atomic_ulong *visibility [[buffer(7)]],
	device atomic_uint *stats [[buffer(8)]],
	device const VisibilityParams *params [[buffer(11)]],
	constant uint &visible_offset [[buffer(12)]],
	constant uint &batch_id [[buffer(13)]],
	constant uint &two_sided [[buffer(14)]],
	uint group [[threadgroup_position_in_grid]],
	uint lane [[thread_index_in_threadgroup]])
{
	if (lane == 0)
		atomic_fetch_add_explicit(&stats[15], 1u, memory_order_relaxed);
	const uint visibleCount = routeCounts[batch_id * 4u];
	if (group >= visibleCount)
		return;
	const uint recordIndex = visible_offset + group;
	if (routes[recordIndex] != 1u)
	{
		if (lane == 0)
			atomic_fetch_add_explicit(&stats[14], 1u, memory_order_relaxed);
		return;
	}
	const VisibleRecord record = records[recordIndex];
	const VisibilityCluster cluster = clusters[record.clusterID];
	const uint triangleCount = cluster.indexCount / 3u;
	if (triangleCount > 128u)
	{
		if (lane == 0)
			atomic_fetch_add_explicit(&stats[4], 1u, memory_order_relaxed);
		return;
	}
	if (lane == 0)
	{
		atomic_fetch_add_explicit(&stats[0], 1u, memory_order_relaxed);
		atomic_fetch_add_explicit(&stats[1], triangleCount, memory_order_relaxed);
	}
	const float4x4 modelView = params->view * instances[record.instanceID].world;
	for (uint triangle = lane; triangle < triangleCount; triangle += 128u)
	{
		const uint first = cluster.firstIndex + triangle * 3u;
		VisVertex clipped[6];
		const int clippedTriangles = TransformClip(
			positions[indices[first]], positions[indices[first + 1u]], positions[indices[first + 2u]],
			modelView, params->projection, params->cameraNear, clipped);
		if (clippedTriangles == 0)
			continue;
		if (recordIndex == 0 && triangle == 0)
		{
			for (int i = 0; i < 3; ++i)
			{
				atomic_store_explicit(&stats[16 + i * 4], as_type<uint>(clipped[i].clip.x), memory_order_relaxed);
				atomic_store_explicit(&stats[17 + i * 4], as_type<uint>(clipped[i].clip.y), memory_order_relaxed);
				atomic_store_explicit(&stats[18 + i * 4], as_type<uint>(clipped[i].clip.z), memory_order_relaxed);
				atomic_store_explicit(&stats[19 + i * 4], as_type<uint>(clipped[i].clip.w), memory_order_relaxed);
			}
		}
		if (two_sided == 0u && SignedArea(clipped[0].clip, clipped[1].clip, clipped[2].clip) <= 0.0)
			continue;
		for (int clippedTriangle = 0; clippedTriangle < clippedTriangles; ++clippedTriangle)
		{
			thread VisVertex *v = clipped + clippedTriangle * 3;
			float2 screen[3];
			float minX = float(params->width), minY = float(params->height), maxX = 0.0, maxY = 0.0;
			for (int i = 0; i < 3; ++i)
			{
				screen[i] = Viewport(v[i].clip, float(params->width), float(params->height), params->yDown != 0u);
				minX = min(minX, screen[i].x);
				minY = min(minY, screen[i].y);
				maxX = max(maxX, screen[i].x);
				maxY = max(maxY, screen[i].y);
			}
			const float area = (screen[1].x - screen[0].x) * (screen[2].y - screen[0].y)
				- (screen[1].y - screen[0].y) * (screen[2].x - screen[0].x);
			const float epsilon = 1e-7 * float(params->width) * float(params->height);
			if (fabs(area) <= epsilon)
				continue;
			const int x0 = max(0, int(floor(minX)));
			const int y0 = max(0, int(floor(minY)));
			const int x1 = min(int(params->width), int(ceil(maxX)));
			const int y1 = min(int(params->height), int(ceil(maxY)));
			for (int y = y0; y < y1; ++y)
			{
				for (int x = x0; x < x1; ++x)
				{
					float bary[3];
					if (!Barycentric(float2(float(x) + 0.5, float(y) + 0.5), screen[0], screen[1], screen[2], bary))
						continue;
					const float3 depths = float3(v[0].viewDepth, v[1].viewDepth, v[2].viewDepth);
					const float3 clipW = float3(v[0].clip.w, v[1].clip.w, v[2].clip.w);
					const float viewDepth = PerspectiveValue(depths, bary, clipW);
					if (viewDepth > params->cameraFar)
						continue;
					const float depth = clamp(viewDepth / params->cameraFar, 0.0, 1.0);
					const ulong word = (ulong(as_type<uint>(depth)) << 32) | ulong((recordIndex << 7) | triangle);
					const uint pixel = uint(y) * params->width + uint(x);
					atomic_min_explicit(&visibility[pixel], word, memory_order_relaxed);
					atomic_fetch_add_explicit(&stats[2], 1u, memory_order_relaxed);
				}
			}
		}
	}
}
)MSL";

	inline const char *MetalVisibilityHardwareVertexSource = R"MSL(
// fury:msl-version=3.1
#include <metal_stdlib>
using namespace metal;

struct VisibilityInstance
{
	float4x4 world;
	float4 sphere;
	float4 camera;
	float4 scaleThreshold;
	uint4 offsets;
};
struct VisibilityCluster
{
	packed_float3 center;
	float radius;
	packed_float3 coneAxis;
	float coneCutoff;
	float error;
	float parentError;
	uint groupIndex;
	uint parentGroupIndex;
	uint firstIndex;
	uint indexCount;
	uint materialIndex;
	uint level;
};
struct VisibleRecord
{
	uint instanceID;
	uint clusterID;
	uint meshID;
	uint batchID;
};
struct VisibilityParams
{
	float4x4 view;
	float4x4 projection;
	float cameraNear;
	float cameraFar;
	uint width;
	uint height;
	uint yDown;
	uint padding[3];
};
struct VisibilityInput
{
	float3 vertex_position [[attribute(0)]];
};
struct VisibilityOutput
{
	float4 position [[position]];
	float linearDepth;
	uint recordID [[flat]];
};

vertex VisibilityOutput vertexMain(VisibilityInput in [[stage_in]],
	uint recordID [[base_instance]],
	device const VisibilityInstance *instances [[buffer(0)]],
	device const VisibleRecord *records [[buffer(1)]],
	device const VisibilityParams *params [[buffer(9)]])
{
	const VisibleRecord record = records[recordID];
	const float4 world = instances[record.instanceID].world * float4(in.vertex_position, 1.0);
	const float4 view = params->view * world;
	VisibilityOutput out;
	out.position = params->projection * view;
	out.linearDepth = -view.z / params->cameraFar;
	out.recordID = recordID;
	return out;
}
)MSL";

	inline const char *MetalVisibilityHardwareFragmentSource = R"MSL(
fragment void fragmentMain(VisibilityOutput in [[stage_in]],
	uint primitiveID [[primitive_id]],
	device atomic_ulong *visibility [[buffer(7)]],
	device atomic_uint *stats [[buffer(8)]],
	device const VisibilityParams *params [[buffer(9)]])
{
	if (in.linearDepth > 1.0)
		return;
	const float depth = clamp(in.linearDepth, 0.0, 1.0);
	const ulong word = (ulong(as_type<uint>(depth)) << 32) | ulong((in.recordID << 7) | primitiveID);
	const uint x = uint(in.position.x);
	const uint y = uint(in.position.y);
	atomic_min_explicit(&visibility[y * params->width + x], word, memory_order_relaxed);
	atomic_fetch_add_explicit(&stats[10], 1u, memory_order_relaxed);
}
)MSL";
}

#endif
