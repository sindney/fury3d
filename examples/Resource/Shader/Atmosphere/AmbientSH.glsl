#version 330

#ifdef VERTEX_SHADER

in vec3 vertex_position;
in vec2 vertex_uv;

void main()
{
	gl_Position = vec4(vertex_position.xy, 0.0, 1.0);
}

#endif

#ifdef FRAGMENT_SHADER

#include "AtmosphereCommon.glsl"
#include "../SH9.glsl"

out vec4 fragment_output;

uniform sampler2D u_skyview_lut;

// 7x1 RGBA16F ambient SH9 of the sky (probe sky occlusion): 27 flat channels
// (coeff * 3 + rgb, the ProbeVolumeRHI packing), channel 27 stays zero.
// Fixed Fibonacci-sphere quadrature of the sky-view LUT, so sun/moon discs
// and clouds (downstream of that LUT) are excluded by construction.
void main()
{
	const int kSamples = 256;
	const float kGoldenAngle = 2.39996322972865332;

	int texel = int(floor(gl_FragCoord.x));

	vec3 up = vec3(0.0, 1.0, 0.0);
	vec3 sunH = u_sun_dir - up * u_sun_dir.y;
	float sunHL = length(sunH);

	vec4 accum = vec4(0.0);
	float weight = 4.0 * ATM_PI / float(kSamples);
	for (int s = 0; s < kSamples; ++s)
	{
		float y = 1.0 - 2.0 * (float(s) + 0.5) / float(kSamples);
		float ring = sqrt(max(0.0, 1.0 - y * y));
		float phi = float(s) * kGoldenAngle;
		vec3 d = vec3(cos(phi) * ring, y, sin(phi) * ring);

		// sun-relative azimuth, same mapping the sky draw samples with
		vec3 rayH = d - up * d.y;
		float rayHL = length(rayH);
		float cosAzim = (sunHL > 1e-4 && rayHL > 1e-4)
			? clamp(dot(sunH / sunHL, rayH / rayHL), -1.0, 1.0) : 1.0;
		vec3 radiance = textureLod(u_skyview_lut, atm_skyview_uv(d.y, cosAzim), 0.0).rgb;

		float basis[9];
		SH9EvaluateBasis(d, basis);
		for (int k = 0; k < 4; ++k)
		{
			int channel = texel * 4 + k;
			if (channel < 27)
			{
				int coeff = channel / 3;
				int comp = channel - coeff * 3;
				float value = comp == 0 ? radiance.r : (comp == 1 ? radiance.g : radiance.b);
				accum[k] += value * basis[coeff] * weight;
			}
		}
	}
	fragment_output = accum;
}

#endif
