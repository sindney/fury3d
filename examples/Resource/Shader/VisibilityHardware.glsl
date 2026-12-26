#version 430 core
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_atomic_int64 : require
#extension GL_ARB_shader_draw_parameters : require

struct VisibilityInstance
{
	mat4 world;
	vec4 sphere;
	vec4 camera;
	vec4 scaleThreshold;
	uvec4 offsets;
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
	mat4 view;
	mat4 projection;
	float cameraNear;
	float cameraFar;
	uint width;
	uint height;
	uint yDown;
	uint padding[3];
};
layout(std430, binding = 9) readonly buffer VisibilityCamera { VisibilityParams params; };
layout(std430, binding = 0) readonly buffer ClusterInstances { VisibilityInstance instances[]; };
layout(std430, binding = 1) readonly buffer ClusterVisibleRecords { VisibleRecord records[]; };

#if defined(VERTEX_SHADER)
in vec3 vertex_position;
out float linearDepth;
flat out uint recordID;
#ifdef D3D12_ROOT_INSTANCE
layout(push_constant) uniform VisibleRecordRoot { uint visible_record_id; };
#endif
void main()
{
#ifdef D3D12_ROOT_INSTANCE
	recordID = visible_record_id;
#else
	recordID = gl_BaseInstance;
#endif
	VisibleRecord record = records[recordID];
	vec4 world = instances[record.instanceID].world * vec4(vertex_position, 1.0);
	vec4 view = params.view * world;
	gl_Position = params.projection * view;
	linearDepth = -view.z / params.cameraFar;
}
#elif defined(FRAGMENT_SHADER)
in float linearDepth;
flat in uint recordID;
layout(std430, binding = 7) buffer VisibilityPacked { uint64_t visibility[]; };
layout(std430, binding = 8) buffer VisibilityStats { uint stats[]; };
void main()
{
	if (linearDepth > 1.0)
		return;
	float depth = clamp(linearDepth, 0.0, 1.0);
	uint64_t word = (uint64_t(floatBitsToUint(depth)) << 32) | uint64_t((recordID << 7) | gl_PrimitiveID);
	uint x = uint(gl_FragCoord.x);
	uint y = uint(gl_FragCoord.y);
	atomicMin(visibility[y * params.width + x], word);
	atomicAdd(stats[10], 1u);
}
#endif
