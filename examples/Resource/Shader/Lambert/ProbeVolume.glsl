#version 330

#include "../GBufferCommon.glsl"
#include "../SH9.glsl"

#ifdef VERTEX_SHADER

in vec3 vertex_position;
in vec2 vertex_uv;
out vec2 out_uv;
out vec3 vs_pos;
uniform mat4 projection_matrix;
uniform float camera_far = 10000;

void main()
{
	out_uv = vertex_uv;
	vs_pos = (inverse(projection_matrix) * vec4(vertex_position.xy, 1.0, 1.0) * camera_far).xyz;
	gl_Position = vec4(vertex_position.xy, 0.0, 1.0);
}

#endif

#ifdef FRAGMENT_SHADER

in vec2 out_uv;
in vec3 vs_pos;
out vec4 fragment_output;

uniform sampler2D gbuffer_normal;
uniform sampler2D gbuffer_depth;
uniform sampler3D u_probe_sh0;
uniform sampler3D u_probe_sh1;
uniform sampler3D u_probe_sh2;
uniform sampler3D u_probe_sh3;
uniform sampler3D u_probe_sh4;
uniform sampler3D u_probe_sh5;
uniform sampler3D u_probe_sh6;
uniform sampler3D u_probe_sky0;
uniform sampler3D u_probe_sky1;
uniform sampler3D u_probe_sky2;
uniform sampler3D u_probe_indirection;
uniform sampler2D u_ambient_sh;

uniform mat4 invert_view_matrix;
uniform mat4 u_camera_world;
uniform float camera_far = 10000;
uniform vec3 u_bounds_min;
uniform vec3 u_bounds_max;
uniform vec3 u_global_origin;
uniform vec3 u_indirection_dimensions;
uniform vec3 u_atlas_tiles;
uniform float u_min_spacing = 100.0;
uniform float u_level_count = 1.0;
uniform float u_normal_bias = 25.0;
uniform float u_ambient = 0.01;
uniform int u_sky_occlusion = 1;
uniform int u_ambient_sh_enabled = 0;
uniform int u_debug_mode = 0;

struct ProbeBrickSample
{
	vec3 local;
	vec3 coord;
	ivec3 tile;
	float level;
	float stride;
};

float ProbePow3(int level)
{
	float value = 1.0;
	for (int i = 0; i < level; ++i)
		value *= 3.0;
	return value;
}

bool ProbeLocate(vec3 worldPosition, out ProbeBrickSample sampleData)
{
	if (any(lessThan(worldPosition, u_bounds_min)) || any(greaterThan(worldPosition, u_bounds_max)))
		return false;
	vec3 grid = worldPosition / u_min_spacing - u_global_origin;
	vec3 cell = min(floor(grid / 3.0), u_indirection_dimensions - vec3(1.0));
	if (any(lessThan(cell, vec3(0.0))) || any(greaterThanEqual(cell, u_indirection_dimensions)))
		return false;
	vec4 descriptor = texelFetch(u_probe_indirection, ivec3(cell), 0);
	float atlasIndex = descriptor.x;
	if (atlasIndex < 0.0 || atlasIndex >= u_atlas_tiles.x * u_atlas_tiles.y * u_atlas_tiles.z)
		return false;
	int level = int(descriptor.y + 0.5);
	float stride = ProbePow3(level);
	float tilesX = u_atlas_tiles.x;
	float tilesY = u_atlas_tiles.y;
	int tileIndex = int(atlasIndex + 0.5);
	sampleData.tile = ivec3(tileIndex % int(tilesX), (tileIndex / int(tilesX)) % int(tilesY),
		tileIndex / int(tilesX * tilesY));
	vec3 origin = floor(cell / stride) * (3.0 * stride);
	sampleData.local = clamp((grid - origin) / stride, vec3(0.0), vec3(3.0));
	sampleData.coord = (vec3(sampleData.tile * 4) + sampleData.local + 0.5) / (u_atlas_tiles * 4.0);
	sampleData.level = float(level);
	sampleData.stride = stride;
	return true;
}

void ProbeRead(vec3 coord, out vec3 sh[9], out float validity, out float sky[9])
{
	vec4 t0 = textureLod(u_probe_sh0, coord, 0.0);
	vec4 t1 = textureLod(u_probe_sh1, coord, 0.0);
	vec4 t2 = textureLod(u_probe_sh2, coord, 0.0);
	vec4 t3 = textureLod(u_probe_sh3, coord, 0.0);
	vec4 t4 = textureLod(u_probe_sh4, coord, 0.0);
	vec4 t5 = textureLod(u_probe_sh5, coord, 0.0);
	vec4 t6 = textureLod(u_probe_sh6, coord, 0.0);
	sh[0] = t0.rgb;
	sh[1] = vec3(t0.a, t1.rg);
	sh[2] = vec3(t1.ba, t2.r);
	sh[3] = t2.gba;
	sh[4] = t3.rgb;
	sh[5] = vec3(t3.a, t4.rg);
	sh[6] = vec3(t4.ba, t5.r);
	sh[7] = t5.gba;
	sh[8] = t6.rgb;
	validity = t6.a;
	vec4 s0 = textureLod(u_probe_sky0, coord, 0.0);
	vec4 s1 = textureLod(u_probe_sky1, coord, 0.0);
	vec4 s2 = textureLod(u_probe_sky2, coord, 0.0);
	sky[0] = s0.x;
	sky[1] = s0.y;
	sky[2] = s0.z;
	sky[3] = s0.w;
	sky[4] = s1.x;
	sky[5] = s1.y;
	sky[6] = s1.z;
	sky[7] = s1.w;
	sky[8] = s2.x;
}

void ProbeReadVoxel(ivec3 voxel, out vec3 sh[9], out float validity, out float sky[9])
{
	vec4 t0 = texelFetch(u_probe_sh0, voxel, 0);
	vec4 t1 = texelFetch(u_probe_sh1, voxel, 0);
	vec4 t2 = texelFetch(u_probe_sh2, voxel, 0);
	vec4 t3 = texelFetch(u_probe_sh3, voxel, 0);
	vec4 t4 = texelFetch(u_probe_sh4, voxel, 0);
	vec4 t5 = texelFetch(u_probe_sh5, voxel, 0);
	vec4 t6 = texelFetch(u_probe_sh6, voxel, 0);
	sh[0] = t0.rgb;
	sh[1] = vec3(t0.a, t1.rg);
	sh[2] = vec3(t1.ba, t2.r);
	sh[3] = t2.gba;
	sh[4] = t3.rgb;
	sh[5] = vec3(t3.a, t4.rg);
	sh[6] = vec3(t4.ba, t5.r);
	sh[7] = t5.gba;
	sh[8] = t6.rgb;
	validity = t6.a;
	vec4 s0 = texelFetch(u_probe_sky0, voxel, 0);
	vec4 s1 = texelFetch(u_probe_sky1, voxel, 0);
	vec4 s2 = texelFetch(u_probe_sky2, voxel, 0);
	sky[0] = s0.x;
	sky[1] = s0.y;
	sky[2] = s0.z;
	sky[3] = s0.w;
	sky[4] = s1.x;
	sky[5] = s1.y;
	sky[6] = s1.z;
	sky[7] = s1.w;
	sky[8] = s2.x;
}

vec3 ProbeAmbient(vec3 normal)
{
	if (u_ambient_sh_enabled == 0)
		return vec3(u_ambient);
	vec3 sh[9];
	vec4 t0 = texelFetch(u_ambient_sh, ivec2(0, 0), 0);
	vec4 t1 = texelFetch(u_ambient_sh, ivec2(1, 0), 0);
	vec4 t2 = texelFetch(u_ambient_sh, ivec2(2, 0), 0);
	vec4 t3 = texelFetch(u_ambient_sh, ivec2(3, 0), 0);
	vec4 t4 = texelFetch(u_ambient_sh, ivec2(4, 0), 0);
	vec4 t5 = texelFetch(u_ambient_sh, ivec2(5, 0), 0);
	vec4 t6 = texelFetch(u_ambient_sh, ivec2(6, 0), 0);
	sh[0] = t0.rgb;
	sh[1] = vec3(t0.a, t1.rg);
	sh[2] = vec3(t1.ba, t2.r);
	sh[3] = t2.gba;
	sh[4] = t3.rgb;
	sh[5] = vec3(t3.a, t4.rg);
	sh[6] = vec3(t4.ba, t5.r);
	sh[7] = t5.gba;
	sh[8] = t6.rgb;
	return SH9EvaluateDiffuse(sh, normal);
}

vec3 ProbeCompose(vec3 sh[9], float sky[9], vec3 normal)
{
	vec3 ambient = ProbeAmbient(normal);
	float visibility = u_sky_occlusion != 0 ? clamp(SH9EvaluateScalar(sky, normal), 0.0, 1.0) : 1.0;
	return SH9EvaluateDiffuse(sh, normal) + ambient * visibility;
}

bool ProbeQuality(const ProbeBrickSample sampleData, vec3 normal, out vec3 diffuse, out float validWeight)
{
	vec3 base = min(floor(sampleData.local), vec3(2.0));
	vec3 fraction = clamp(sampleData.local - base, vec3(0.0), vec3(1.0));
	vec3 shSum[9];
	float skySum[9];
	for (int i = 0; i < 9; ++i)
	{
		shSum[i] = vec3(0.0);
		skySum[i] = 0.0;
	}
	validWeight = 0.0;
	for (int corner = 0; corner < 8; ++corner)
	{
		ivec3 offset = ivec3(corner & 1, (corner >> 1) & 1, (corner >> 2) & 1);
		vec3 weightAxis = mix(1.0 - fraction, fraction, vec3(offset));
		float weight = weightAxis.x * weightAxis.y * weightAxis.z;
		vec3 sh[9];
		float sky[9];
		float validity;
		ProbeReadVoxel(sampleData.tile * 4 + ivec3(base) + offset, sh, validity, sky);
		weight *= validity >= 0.5 ? 1.0 : 0.0;
		if (weight > 0.0)
		{
			for (int i = 0; i < 9; ++i)
			{
				shSum[i] += sh[i] * weight;
				skySum[i] += sky[i] * weight;
			}
			validWeight += weight;
		}
	}
	if (validWeight <= 1e-5)
		return false;
	for (int i = 0; i < 9; ++i)
	{
		shSum[i] /= validWeight;
		skySum[i] /= validWeight;
	}
	diffuse = ProbeCompose(shSum, skySum, normal);
	return true;
}

void main()
{
	float depth = textureLod(gbuffer_depth, out_uv, 0.0).r;
	if (GBufferIsFarDepth(depth))
		discard;
	vec3 viewRay = vec3(vs_pos.xy * (camera_far / vs_pos.z), camera_far);
	vec3 viewPosition = -viewRay * depth;
	vec3 worldPosition = (u_camera_world * vec4(viewPosition, 1.0)).xyz;
	vec3 viewNormal = GBufferDecodeNormal(textureLod(gbuffer_normal, out_uv, 0.0));
	vec3 worldNormal = (u_camera_world * vec4(viewNormal, 0.0)).xyz;
	float normalLength = length(worldNormal);
	if (!(normalLength > 1e-10))
		discard;
	worldNormal /= normalLength;

	vec3 fallbackDiffuse = vec3(0.0);
	float debugLevel = 0.0;
	float debugValidity = 0.0;
	float debugRetry = 0.0;
	float debugWeight = 0.0;
	float retryScale = 1.0;
	bool found = false;
	ProbeBrickSample initialSample;
	if (ProbeLocate(worldPosition, initialSample))
		debugLevel = initialSample.level;
	for (int attempt = 0; attempt < 4; ++attempt)
	{
		if (!found)
		{
			ProbeBrickSample sampleData;
			vec3 samplePosition = worldPosition + worldNormal * (u_normal_bias * retryScale * float(attempt));
			if (ProbeLocate(samplePosition, sampleData))
			{
				retryScale = sampleData.stride;
				vec3 sh[9];
				float sky[9];
				float validity;
				ProbeRead(sampleData.coord, sh, validity, sky);
				debugValidity = validity;
				debugRetry = float(attempt);
				if (validity >= 0.999)
				{
					fallbackDiffuse = ProbeCompose(sh, sky, worldNormal);
					debugWeight = 1.0;
					found = true;
				}
				else if (attempt == 3)
				{
					float validWeight = 0.0;
					if (ProbeQuality(sampleData, worldNormal, fallbackDiffuse, validWeight))
					{
						found = true;
						debugWeight = validWeight;
					}
				}
			}
		}
	}
	if (!found)
		discard;

	if (u_debug_mode == 1)
		fallbackDiffuse = vec3(debugLevel / max(1.0, u_level_count - 1.0));
	else if (u_debug_mode == 2)
		fallbackDiffuse = vec3(debugValidity);
	else if (u_debug_mode == 3)
		fallbackDiffuse = vec3(debugRetry / 3.0);
	else if (u_debug_mode == 4)
		fallbackDiffuse = vec3(debugWeight);
	fragment_output = vec4(max(vec3(0.0), SH9Sanitize(fallbackDiffuse)), 1.0);
}

#endif
