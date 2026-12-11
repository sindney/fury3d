#version 330

#include "../SH9.glsl"

#ifdef VERTEX_SHADER

layout(location = 0) in vec3 vertex_position;

void main()
{
	gl_Position = vec4(vertex_position.xy, 0.0, 1.0);
}

#elif defined(FRAGMENT_SHADER)

layout(location = 0) out vec4 fragment_output;

void main()
{
	int pixel = int(gl_FragCoord.x);
	if (pixel < 12)
	{
		vec3 directions[4] = vec3[4](
			vec3(1.0, 0.0, 0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, 0.0, 1.0),
			normalize(vec3(1.0, 1.0, 1.0)));
		float basis[9];
		SH9EvaluateBasis(directions[pixel / 3], basis);
		int group = pixel % 3;
		vec4 values;
		if (group == 0)
			values = vec4(basis[0], basis[1], basis[2], basis[3]);
		else if (group == 1)
			values = vec4(basis[4], basis[5], basis[6], basis[7]);
		else
			values = vec4(basis[8], 0.0, 0.0, 0.0);
		fragment_output = values * 0.5 + 0.5;
		return;
	}

	if (pixel == 12)
	{
		vec3 coefficients[9];
		for (int i = 0; i < 9; ++i)
			coefficients[i] = vec3(0.0);
		coefficients[3] = vec3(1.0, 2.0, 3.0);
		vec3 negative = SH9EvaluateDiffuse(coefficients, vec3(-1.0, 0.0, 0.0));
		float positive = SH9EvaluateDiffuse(coefficients, vec3(1.0, 0.0, 0.0)).x;
		fragment_output = vec4(negative, positive);
		return;
	}

	if (pixel == 13)
	{
		vec3 radiance[9];
		float visibility[9];
		for (int i = 0; i < 9; ++i)
		{
			radiance[i] = vec3(0.0);
			visibility[i] = 0.0;
		}
		radiance[0] = vec3(3.544907701811032);
		visibility[0] = 3.544907701811032;
		vec3 diffuse = SH9EvaluateDiffuse(radiance, vec3(0.0, 1.0, 0.0));
		float scalar = SH9EvaluateScalar(visibility, vec3(0.0, 1.0, 0.0));
		fragment_output = vec4(diffuse, scalar);
		return;
	}

	vec3 zeroRadiance[9];
	float zeroVisibility[9];
	for (int i = 0; i < 9; ++i)
	{
		zeroRadiance[i] = vec3(0.0);
		zeroVisibility[i] = 0.0;
	}
	fragment_output = vec4(SH9EvaluateDiffuse(zeroRadiance, vec3(0.0)),
		SH9EvaluateScalar(zeroVisibility, vec3(0.0)));
}

#endif
