#version 330

#include "../GBufferCommon.glsl"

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
	// view-space ray to the far plane (depth reconstruction for aerial
	// perspective, same convention as SunLight.glsl)
	vs_pos = (inverse(projection_matrix) * vec4(vertex_position.xy, 1.0, 1.0) * camera_far).xyz;
	gl_Position = vec4(vertex_position.xy, 0.0, 1.0);
}

#endif

#ifdef FRAGMENT_SHADER

in vec2 out_uv;
in vec3 vs_pos;

out vec4 fragment_output;

// Accumulated HDR radiance from the light pass (rgba16f). Unlike the
// Lambert pipeline — where the light buffer holds albedo-free
// irradiance and this pass multiplies by diffuse — the PBR light
// shaders output full radiance (albedo-aware BRDF), so here we only
// add the ambient floor.
uniform sampler2D hdr_light;

uniform sampler2D hdr_probe;
uniform int u_probe_enabled = 0;

// Albedo (+ metallic in alpha); used for the ambient floor only.
uniform sampler2D gbuffer_diffuse;

// linear depth (1.0 = far plane = sky mask)
uniform sampler2D gbuffer_depth;

// aerial-perspective volume (96x54x32 rgba16f: rgb inscatter, a mean
// transmittance); dummy-bound when no sky is active
uniform sampler3D u_ap_volume;

// half-res volumetric cloud target (premultiplied), composited here for
// opaque pixels; pass_sky handles sky-mask pixels. Dummy-bound when off.
uniform sampler2D u_cloud_tex;
uniform int u_clouds_enabled = 0;

// Constant ambient floor, same role (and value) as the LDR pipeline's
// pass_light clearColor [0.01]: a faint lift so unlit regions aren't
// pure black. Multiplied by albedo so dark surfaces stay dark.
uniform float u_ambient = 0.01;

uniform int u_atmosphere_enabled = 0;
uniform float u_ap_range = 5.0;   // km, squared slice distribution

#ifdef WITH_EDITOR
// Editor LOD-debug tint (see Lambert.glsl / GBuffer.glsl).
uniform vec4 lod_debug_color = vec4(0.0, 0.0, 0.0, 0.0);
#endif

void main()
{
	vec3 lighting = textureLod(hdr_light, out_uv, 0.0).rgb;
	vec3 albedo = GBufferDecodeDiffuse(textureLod(gbuffer_diffuse, out_uv, 0.0));

	vec3 ambient = vec3(u_ambient);
	if (u_probe_enabled != 0)
	{
		vec4 probe = textureLod(hdr_probe, out_uv, 0.0);
		if (probe.a > 0.5)
			ambient = probe.rgb;
	}
	vec3 col = lighting + albedo * ambient;
#ifdef WITH_EDITOR
	if (lod_debug_color.a > 0.0)
		col *= lod_debug_color.rgb;
#endif

	// aerial perspective on opaque pixels: transmittance + inscatter from
	// the camera volume (sky pixels keep the ambient floor only; the sky
	// pass overwrites them)
	if (u_atmosphere_enabled != 0)
	{
		float depth = textureLod(gbuffer_depth, out_uv, 0.0).r;
		if (!GBufferIsFarDepth(depth))
		{
			float distKm = length(vs_pos) * depth * 0.00001;
			float w = sqrt(clamp(distKm / u_ap_range, 0.0, 1.0));
			vec4 ap = textureLod(u_ap_volume, vec3(out_uv, w), 0.0);
			col = col * ap.a + ap.rgb;
		}
	}

	// clouds over terrain: the march is clipped at scene depth, so alpha is
	// per-pixel correct (cloud in front of far terrain shows, behind hides)
	if (u_clouds_enabled != 0)
	{
		vec4 cloud = textureLod(u_cloud_tex, out_uv, 0.0);
		col = cloud.rgb + (1.0 - cloud.a) * col;
	}

	// Output stays linear HDR (rgba16f) — tonemap + sRGB encode happen
	// downstream in the postprocess chain (ACES) or pbr_final_shader.
	fragment_output = vec4(col, 1.0);
}

#endif
