#include "VisibilityRasterCommon.glsl"

uniform mat4 projection_matrix;
uniform mat4 invert_view_matrix;
uniform float camera_near = 0.1;
uniform vec2 visibility_viewport = vec2(0.0);
uniform uint visibility_batch;
uniform uint visibility_y_down;
uniform uint visibility_normals_valid;
uniform uint visibility_tangents_valid;
uniform uint visibility_uvs_valid;
#ifdef VISIBILITY_COMPAT32
layout(std430, binding = 3) readonly buffer VisibilityDepth { uint depths[]; };
layout(std430, binding = 4) readonly buffer VisibilityIdentity { uint identities[]; };
#else
layout(std430, binding = 3) readonly buffer VisibilityPacked { uvec2 visibility[]; };
#endif
layout(std430, binding = 5) readonly buffer MergedIndices { uint mergedIndices[]; };
layout(std430, binding = 6) readonly buffer SourcePositions { float sourcePositions[]; };
layout(std430, binding = 7) readonly buffer SourceNormals { float sourceNormals[]; };
layout(std430, binding = 8) readonly buffer SourceTangents { float sourceTangents[]; };
layout(std430, binding = 9) readonly buffer SourceUVs { float sourceUVs[]; };
layout(std430, binding = 10) buffer VisibilityStats { uint visibilityStats[]; };

vec3 out_normal;
vec3 out_tangent;
vec2 out_uv;
float out_depth;
uint out_cluster_id;
uint out_cluster_level;
float visibility_resolved_depth;
bool visibility_front_facing;

vec3 VisibilityRead3(uint index, int channel)
{
	if (channel == 0)
		return vec3(sourcePositions[index * 3u], sourcePositions[index * 3u + 1u], sourcePositions[index * 3u + 2u]);
	if (channel == 1)
		return vec3(sourceNormals[index * 3u], sourceNormals[index * 3u + 1u], sourceNormals[index * 3u + 2u]);
	return vec3(sourceTangents[index * 3u], sourceTangents[index * 3u + 1u], sourceTangents[index * 3u + 2u]);
}

bool VisibilityResolveSurface()
{
	uint pixel = uint(gl_FragCoord.y) * uint(visibility_viewport.x) + uint(gl_FragCoord.x);
#ifdef VISIBILITY_COMPAT32
	uint depthBits = depths[pixel];
	uint identity = identities[pixel];
	if (depthBits == 0xffffffffu && identity == 0xffffffffu)
		return false;
#else
	uvec2 packed = visibility[pixel];
	uint identity = packed.x;
	uint depthBits = packed.y;
	if (identity == 0xffffffffu && depthBits == 0xffffffffu)
		return false;
#endif
	uint recordIndex = (identity >> 7) & 0x01ffffffu;
	uint triangle = identity & 0x7fu;
	ClusterVisibleRecord clusterRecord = records[recordIndex];
	if (clusterRecord.batchID != visibility_batch)
		return false;
	Cluster cluster = clusters[clusterRecord.clusterID];
	if (triangle * 3u >= cluster.indexCount)
	{
		atomicAdd(visibilityStats[28], 1u);
		return false;
	}
	uint sourceIndices[3];
	vec3 positions[3];
	vec3 normals[3];
	vec3 tangents[3];
	vec2 uvs[3];
	float originalDepths[3];
	mat4 modelView = invert_view_matrix * instances[clusterRecord.instanceID].world;
	for (int i = 0; i < 3; ++i)
	{
		sourceIndices[i] = mergedIndices[cluster.firstIndex + triangle * 3u + uint(i)];
		positions[i] = VisibilityRead3(sourceIndices[i], 0);
		normals[i] = visibility_normals_valid != 0u ? normalize((modelView * vec4(VisibilityRead3(sourceIndices[i], 1), 0.0)).xyz) : vec3(0.0);
		tangents[i] = visibility_tangents_valid != 0u ? normalize((modelView * vec4(VisibilityRead3(sourceIndices[i], 2), 0.0)).xyz) : vec3(0.0);
		uvs[i] = visibility_uvs_valid != 0u
			? vec2(sourceUVs[sourceIndices[i] * 2u], sourceUVs[sourceIndices[i] * 2u + 1u]) : vec2(0.0);
		originalDepths[i] = -(modelView * vec4(positions[i], 1.0)).z;
	}
	VisibilityVertex clipped[6];
	int clippedCount = VisibilityTransformClip(positions[0], positions[1], positions[2],
		modelView, projection_matrix, camera_near, clipped);
	for (int clippedTriangle = 0; clippedTriangle < clippedCount; ++clippedTriangle)
	{
		VisibilityVertex vertices[3] = VisibilityVertex[3](
			clipped[clippedTriangle * 3], clipped[clippedTriangle * 3 + 1], clipped[clippedTriangle * 3 + 2]);
		vec2 screen[3];
		for (int i = 0; i < 3; ++i)
			screen[i] = VisibilityViewport(vertices[i].clip, visibility_viewport.x, visibility_viewport.y, visibility_y_down != 0u);
		float bary[3];
		if (!VisibilityBarycentric(gl_FragCoord.xy, screen[0], screen[1], screen[2], bary))
			continue;
		float weights[3];
		VisibilityOriginalWeights(vertices, bary, weights);
		out_normal = normals[0] * weights[0] + normals[1] * weights[1] + normals[2] * weights[2];
		out_tangent = tangents[0] * weights[0] + tangents[1] * weights[1] + tangents[2] * weights[2];
		out_uv = uvs[0] * weights[0] + uvs[1] * weights[1] + uvs[2] * weights[2];
		out_depth = originalDepths[0] * weights[0] + originalDepths[1] * weights[1] + originalDepths[2] * weights[2];
		out_cluster_id = clusterRecord.clusterID;
		out_cluster_level = cluster.level;
		visibility_resolved_depth = uintBitsToFloat(depthBits);
		visibility_front_facing = VisibilitySignedArea(vertices[0].clip, vertices[1].clip, vertices[2].clip) > 0.0;
		atomicAdd(visibilityStats[13], 1u);
		return true;
	}
	atomicAdd(visibilityStats[29], 1u);
	return false;
}
