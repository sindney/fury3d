#version 430 core

#ifdef VISIBILITY_PACKED64
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_atomic_int64 : require
#endif

#include "VisibilityRasterCommon.glsl"

layout(local_size_x = 128) in;

struct VisibilityInstance
{
	mat4 world;
	vec4 sphere;
	vec4 camera;
	vec4 scaleThreshold;
	uvec4 offsets;
};
struct VisibilityCluster
{
	vec3 center;
	float radius;
	vec3 coneAxis;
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
layout(std430, binding = 0) readonly buffer ClusterInstances { VisibilityInstance instances[]; };
layout(std430, binding = 1) readonly buffer Clusters { VisibilityCluster clusters[]; };
layout(std430, binding = 2) readonly buffer ClusterVisibleRecords { VisibleRecord records[]; };
layout(std430, binding = 3) readonly buffer VisibilityRoutes { uint routes[]; };
layout(std430, binding = 4) readonly buffer VisibilityRouteCounts { uint routeCounts[]; };
layout(std430, binding = 5) readonly buffer MergedIndices { uint indices[]; };
layout(std430, binding = 6) readonly buffer SourcePositions { float positions[]; };
#ifdef VISIBILITY_PACKED64
layout(std430, binding = 7) buffer VisibilityPacked { uint64_t visibility[]; };
layout(std430, binding = 8) buffer VisibilityStats { uint stats[]; };
#else
layout(std430, binding = 7) buffer VisibilityDepth { uint depths[]; };
layout(std430, binding = 8) buffer VisibilityIdentity { uint identities[]; };
layout(std430, binding = 9) buffer VisibilityStats { uint stats[]; };
uniform int identity_pass = 0;
#endif
uniform mat4 view_matrix;
uniform mat4 projection_matrix;
uniform uint visible_offset;
uniform uint batch_id;
uniform uint two_sided;
uniform float camera_near = 0.1;
uniform float camera_far = 10000.0;
uniform uint viewport_width;
uniform uint viewport_height;
uniform uint y_down;

vec3 VisibilityPosition(uint index)
{
	return vec3(positions[index * 3u], positions[index * 3u + 1u], positions[index * 3u + 2u]);
}

void VisibilityWrite(uint pixel, uint recordIndex, uint triangle, float depth)
{
#ifdef VISIBILITY_PACKED64
	uint64_t word = (uint64_t(floatBitsToUint(depth)) << 32) | uint64_t((recordIndex << 7) | triangle);
	atomicMin(visibility[pixel], word);
#else
	uint depthBits = floatBitsToUint(depth);
	uint identity = (recordIndex << 7) | triangle;
	if (identity_pass == 0)
		atomicMin(depths[pixel], depthBits);
	else if (depths[pixel] == depthBits)
		atomicMin(identities[pixel], identity);
#endif
}

void main()
{
	uint group = gl_WorkGroupID.x;
	uint lane = gl_LocalInvocationIndex;
	uint visibleCount = routeCounts[batch_id * 4u];
	if (group >= visibleCount)
		return;
	uint recordIndex = visible_offset + group;
	if (routes[recordIndex] != 1u)
		return;
	VisibleRecord record = records[recordIndex];
	VisibilityCluster cluster = clusters[record.clusterID];
	uint triangleCount = cluster.indexCount / 3u;
	if (triangleCount > 128u)
	{
		if (lane == 0)
			atomicAdd(stats[4], 1u);
		return;
	}
#if !defined(VISIBILITY_COMPAT32)
	const bool countUnique = true;
#else
	const bool countUnique = identity_pass == 0;
#endif
	if (lane == 0 && countUnique)
	{
		atomicAdd(stats[0], 1u);
		atomicAdd(stats[1], triangleCount);
	}
	mat4 modelView = view_matrix * instances[record.instanceID].world;
	for (uint triangle = lane; triangle < triangleCount; triangle += 128u)
	{
		uint first = cluster.firstIndex + triangle * 3u;
		VisibilityVertex clipped[6];
		int clippedTriangles = VisibilityTransformClip(
			VisibilityPosition(indices[first]), VisibilityPosition(indices[first + 1u]), VisibilityPosition(indices[first + 2u]),
			modelView, projection_matrix, camera_near, clipped);
		if (clippedTriangles == 0)
			continue;
		if (two_sided == 0u && VisibilitySignedArea(clipped[0].clip, clipped[1].clip, clipped[2].clip) <= 0.0)
			continue;
		for (int clippedTriangle = 0; clippedTriangle < clippedTriangles; ++clippedTriangle)
		{
			VisibilityVertex v[3] = VisibilityVertex[3](
				clipped[clippedTriangle * 3], clipped[clippedTriangle * 3 + 1], clipped[clippedTriangle * 3 + 2]);
			vec2 screen[3];
			float minX = float(viewport_width), minY = float(viewport_height), maxX = 0.0, maxY = 0.0;
			for (int i = 0; i < 3; ++i)
			{
				screen[i] = VisibilityViewport(v[i].clip, float(viewport_width), float(viewport_height), y_down != 0u);
				minX = min(minX, screen[i].x);
				minY = min(minY, screen[i].y);
				maxX = max(maxX, screen[i].x);
				maxY = max(maxY, screen[i].y);
			}
			float area = (screen[1].x - screen[0].x) * (screen[2].y - screen[0].y)
				- (screen[1].y - screen[0].y) * (screen[2].x - screen[0].x);
			float epsilon = 1e-7 * float(viewport_width) * float(viewport_height);
			if (abs(area) <= epsilon)
				continue;
			int x0 = max(0, int(floor(minX)));
			int y0 = max(0, int(floor(minY)));
			int x1 = min(int(viewport_width), int(ceil(maxX)));
			int y1 = min(int(viewport_height), int(ceil(maxY)));
			for (int y = y0; y < y1; ++y)
			{
				for (int x = x0; x < x1; ++x)
				{
					float bary[3];
					if (!VisibilityBarycentric(vec2(float(x) + 0.5, float(y) + 0.5), screen[0], screen[1], screen[2], bary))
						continue;
					float depths[3] = float[3](v[0].viewDepth, v[1].viewDepth, v[2].viewDepth);
					float clipW[3] = float[3](v[0].clip.w, v[1].clip.w, v[2].clip.w);
					float viewDepth = VisibilityPerspectiveValue(depths, bary, clipW);
					if (viewDepth > camera_far)
						continue;
					float depth = clamp(viewDepth / camera_far, 0.0, 1.0);
					uint pixel = uint(y) * viewport_width + uint(x);
					VisibilityWrite(pixel, recordIndex, triangle, depth);
					if (countUnique)
						atomicAdd(stats[2], 1u);
				}
			}
		}
	}
}
