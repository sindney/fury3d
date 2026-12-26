#version 330

#include "VegetationCommon.glsl"
#include "../GBufferCommon.glsl"

#if defined(CLUSTER_BASE_INSTANCE) && (defined(VERTEX_SHADER) || defined(VISIBILITY_RESOLVE))
#extension GL_ARB_shader_draw_parameters : require
struct ClusterInstance
{
	mat4 world;
	vec4 sphere;
	vec4 camera;
	vec4 scaleThreshold;
	uvec4 offsets;
};
struct ClusterVisibleRecord
{
	uint instanceID;
	uint clusterID;
	uint meshID;
	uint batchID;
};
struct Cluster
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
layout(std430, binding = 0) readonly buffer ClusterInstances { ClusterInstance instances[]; };
layout(std430, binding = 1) readonly buffer ClusterVisibleRecords { ClusterVisibleRecord records[]; };
layout(std430, binding = 2) readonly buffer Clusters { Cluster clusters[]; };
#endif

#ifdef VERTEX_SHADER

in vec3 vertex_position;
in vec2 vertex_uv;
in vec3 vertex_normal;
in vec3 vertex_tangent;

#ifdef SKINNED_MESH
in ivec4 bone_ids;
in vec3 bone_weights;
uniform mat4 bone_matrices[FURY_MAX_SKIN_JOINTS];
#endif

#ifdef WIND
// Kraut wind weights (sway / flutter / phase / variation).
in vec4 vertex_color;
uniform float u_time = 0.0;
uniform vec4 u_wind_params = vec4(1.0, 0.0, 1.0, 1.0);
#endif

#if defined(INSTANCED) && !defined(INSTANCE_SSBO)
// Divisor-VBO instance stream (GL 3.3/4.1 fallback path).
in vec4 instance_row0;
in vec4 instance_row1;
in vec4 instance_row2;
in vec4 instance_row3;
#endif
#if defined(INSTANCED) && defined(INSTANCE_SSBO)
// SSBO instance stream (GL 4.3+ preferred path), indexed by gl_InstanceID.
layout(std430, binding = 2) buffer InstanceBuffer { mat4 instance_matrices[]; };
#endif

#ifdef BILLBOARD
uniform vec3 camera_pos;
uniform vec2 u_billboard_atlas = vec2(8.0, 1.0);
uniform float u_billboard_up_bias = 0.28;
uniform vec3 u_billboard_pivot = vec3(0.0);
#endif

#ifndef VISIBILITY_RESOLVE
out vec3 out_normal;
#ifndef BILLBOARD
out vec3 out_tangent;
#endif
out vec2 out_uv;
out float out_depth;
#ifdef BILLBOARD
out mat3 out_billboard_normal_matrix;
#endif
#ifdef CLUSTER_BASE_INSTANCE
flat out uint out_cluster_id;
flat out uint out_cluster_level;
#endif
#endif

#if defined(CLUSTER_BASE_INSTANCE) && defined(D3D12_ROOT_INSTANCE)
layout(push_constant) uniform VisibleRecordRoot { uint visible_record_id; };
#endif

uniform mat4 projection_matrix;
uniform mat4 invert_view_matrix;
uniform mat4 world_matrix;

#ifndef VISIBILITY_RESOLVE
void main()
{
#ifdef SKINNED_MESH
	mat4 bone_matrix = bone_matrices[bone_ids[0]] * bone_weights[0];
	bone_matrix += bone_matrices[bone_ids[1]] * bone_weights[1];
	bone_matrix += bone_matrices[bone_ids[2]] * bone_weights[2];
	bone_matrix += bone_matrices[bone_ids[3]] * (1.0f - bone_weights[0] - bone_weights[1] - bone_weights[2]);
	vec4 worldPos = world_matrix * bone_matrix * vec4(vertex_position, 1.0);
	out_normal = normalize(invert_view_matrix * world_matrix * bone_matrix * vec4(vertex_normal, 0.0)).xyz;
	out_tangent = normalize(invert_view_matrix * world_matrix * bone_matrix * vec4(vertex_tangent, 0.0)).xyz;
	out_uv = vertex_uv;
#if defined(CLUSTER_BASE_INSTANCE)
	#ifdef D3D12_ROOT_INSTANCE
		ClusterVisibleRecord clusterRecord = records[visible_record_id];
	#else
		ClusterVisibleRecord clusterRecord = records[gl_BaseInstance];
	#endif
	out_cluster_id = clusterRecord.clusterID;
	out_cluster_level = clusters[clusterRecord.clusterID].level;
#endif
#else

#if defined(CLUSTER_BASE_INSTANCE)
	#ifdef D3D12_ROOT_INSTANCE
		ClusterVisibleRecord clusterRecord = records[visible_record_id];
	#else
		ClusterVisibleRecord clusterRecord = records[gl_BaseInstance];
	#endif
	out_cluster_id = clusterRecord.clusterID;
	out_cluster_level = clusters[clusterRecord.clusterID].level;
	mat4 worldMat = instances[clusterRecord.instanceID].world;
#elif defined(INSTANCED) && defined(INSTANCE_SSBO)
	mat4 worldMat = instance_matrices[gl_InstanceID];
#elif defined(INSTANCED)
	mat4 worldMat = mat4(instance_row0, instance_row1, instance_row2, instance_row3);
#else
	mat4 worldMat = world_matrix;
#endif

#ifdef BILLBOARD
	vec3 bbPos;
	vec3 bbNormal;
	vec2 bbUV;
	VegetationBillboard(worldMat, camera_pos, vertex_position, vertex_uv, u_billboard_atlas, u_billboard_up_bias, u_billboard_pivot, bbPos, bbNormal, bbUV);
	vec4 worldPos = vec4(bbPos, 1.0);
	out_billboard_normal_matrix = mat3(invert_view_matrix) * transpose(inverse(mat3(worldMat)));
	out_normal = normalize(invert_view_matrix * vec4(bbNormal, 0.0)).xyz;
	out_uv = bbUV;
#else
	vec4 worldPos = worldMat * vec4(vertex_position, 1.0);
#ifdef WIND
	worldPos.xyz += VegetationWindOffset(vertex_color, worldPos.xyz, u_time, u_wind_params);
#endif
	out_normal = normalize(invert_view_matrix * worldMat * vec4(vertex_normal, 0.0)).xyz;
	out_tangent = normalize(invert_view_matrix * worldMat * vec4(vertex_tangent, 0.0)).xyz;
	out_uv = vertex_uv;
#endif
#endif

	vec4 viewPos = invert_view_matrix * worldPos;
	out_depth = -viewPos.z;

	gl_Position = projection_matrix * viewPos;
}
#else
void main()
{
	vec2 position = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
	gl_Position = vec4(position * 2.0 - 1.0, 0.0, 1.0);
}
#endif

#endif

#ifdef FRAGMENT_SHADER

#ifndef VISIBILITY_RESOLVE
in vec3 out_normal;
#ifndef BILLBOARD
in vec3 out_tangent;
#endif
in vec2 out_uv;
in float out_depth;
#ifdef CLUSTER_BASE_INSTANCE
flat in uint out_cluster_id;
flat in uint out_cluster_level;
#endif
#else
#include "../VisibilityResolveCommon.glsl"
#endif
#ifdef CLUSTER_BASE_INSTANCE
uniform int cluster_debug_view = 0;
vec3 ClusterLodColor(uint level)
{
	if (level == 0u) return vec3(0.15, 0.85, 0.25);
	if (level == 1u) return vec3(0.15, 0.45, 0.95);
	if (level == 2u) return vec3(0.95, 0.75, 0.15);
	if (level == 3u) return vec3(0.9, 0.25, 0.2);
	return vec3(0.8, 0.2, 0.85);
}
vec3 ClusterIdColor(uint id)
{
	uint h = id * 1664525u + 1013904223u;
	h ^= h >> 16u;
	return vec3(float(h & 255u), float((h >> 8u) & 255u), float((h >> 16u) & 255u)) / 255.0;
}
#endif

uniform float camera_far = 10000;

uniform vec3 ambient_color;

uniform sampler2D diffuse_texture;
uniform sampler2D normal_texture;
uniform int normal_texture_valid = 0;
#ifdef BILLBOARD
uniform float u_billboard_normal_atlas = 0.0;
in mat3 out_billboard_normal_matrix;
#endif

uniform float ambient_factor = 1;
uniform float diffuse_factor = 1;

// transparency + alpha_test cutoff gate discard: `transparency` is the per-material see-through fraction (1.0 = fully see-through ALPHA_TEST on translucent mask), `u_alpha_cutoff` is the threshold.
uniform float transparency = 0.0;
#ifdef ALPHA_TEST
uniform float u_alpha_cutoff = 0.5;
#endif

#ifdef PBR
// Metallic-roughness material slots (Material::METALLIC_FACTOR /
// ROUGHNESS_FACTOR), bound by name via Shader::BindMaterial.
// roughness_factor < 0 = slot absent (legacy FBX / Lambert material)
// → derive perceptual roughness from the legacy `shininess` slot.
// The mapping r = (2/(n+2))^0.25 was tuned against the old
// Blinn-Phong light-side exponent; with the GGX light shaders it
// lands on a visually close roughness (no longer an exact inverse).
uniform float metallic_factor = 0.0;
uniform float roughness_factor = -1.0;
uniform float shininess = 32.0;
#endif

#ifdef WITH_DBG_OVERLAY
// LOD-debug tint. Reset to vec4(0) each frame the toggle is off
// (DeferredPipeline::DrawUnit) so prior state doesn't leak.
uniform vec4 lod_debug_color = vec4(0.0, 0.0, 0.0, 0.0);
#endif

// normal.xyz, (PBR: roughness)
layout (location = 0) out vec4 rt0;
// diffuse rgb, (PBR: metallic)
layout (location = 1) out vec4 rt1;

void main()
{
#ifdef VISIBILITY_RESOLVE
	if (!VisibilityResolveSurface())
		discard;
#endif
	// Sample in uniform control flow for WGSL (before discard/varying branches).
	vec4 texel = texture(diffuse_texture, out_uv);
	vec3 mapNormal = texture(normal_texture, out_uv).xyz * 2.0 - 1.0;
#ifdef ALPHA_TEST
	if (texel.a * (1.0 - transparency) < u_alpha_cutoff)
		discard;
#endif

	// Two-sided foliage: keep the card's geometric normal for BOTH faces
	// (culling is disabled per-draw for these materials in
	// DeferredPipeline::DrawUnit). Flipping to face the camera reads flat
	// at low sun -- every visible leaf lights uniformly and the canopy
	// loses all depth. The unflipped normal gives dark undersides from
	// below and sun-lit undersides (thin-leaf translucency) when backlit.
	vec3 nrm = normalize(out_normal);
#ifdef BILLBOARD
	if (u_billboard_normal_atlas > 0.5)
	{
		vec3 objectNormal = mapNormal;
		if (dot(objectNormal, objectNormal) > 1e-6)
			nrm = normalize(out_billboard_normal_matrix * objectNormal);
	}
#else
	vec3 tangent = out_tangent - nrm * dot(nrm, out_tangent);
	if (normal_texture_valid != 0 && dot(tangent, tangent) > 1e-6)
	{
		tangent = normalize(tangent);
		vec3 bitangent = cross(nrm, tangent);
		nrm = normalize(mat3(tangent, bitangent, nrm) * mapNormal);
	}

#endif

	vec3 finalDiffuse = texel.rgb * diffuse_factor + ambient_color * ambient_factor;
#ifdef WITH_DBG_OVERLAY
	if (lod_debug_color.a > 0.0)
		finalDiffuse *= lod_debug_color.rgb;
#endif
#ifdef CLUSTER_BASE_INSTANCE
	if (cluster_debug_view == 1)
		finalDiffuse = ClusterLodColor(out_cluster_level);
	else if (cluster_debug_view == 2)
		finalDiffuse = ClusterIdColor(out_cluster_id);
#endif

#ifdef PBR
	float rough = roughness_factor >= 0.0
		? roughness_factor
		: clamp(pow(2.0 / (shininess + 2.0), 0.25), 0.0, 1.0);
	rt0 = GBufferPackNormal(nrm, rough);
	rt1 = GBufferPackDiffuse(finalDiffuse, metallic_factor);
#else
	rt0 = GBufferPackNormal(nrm, 1.0);
	rt1 = GBufferPackDiffuse(finalDiffuse, 1.0);
#endif

#ifdef VISIBILITY_RESOLVE
	gl_FragDepth = visibility_resolved_depth;
#else
	gl_FragDepth = GBufferLinearDepth(out_depth, camera_far);
#endif
}

#endif
