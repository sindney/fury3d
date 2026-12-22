#ifndef FURY_SH9_GLSL
#define FURY_SH9_GLSL

void SH9EvaluateBasis(vec3 direction, out float coefficients[9])
{
	float lengthSquared = dot(direction, direction);
	if (!(lengthSquared > 1e-20 && lengthSquared <= 3.402823466e+38))
	{
		for (int i = 0; i < 9; ++i)
			coefficients[i] = 0.0;
		return;
	}
	vec3 d = direction * inversesqrt(lengthSquared);
	coefficients[0] = 0.28209479177387814;
	coefficients[1] = -0.4886025119029199 * d.y;
	coefficients[2] = 0.4886025119029199 * d.z;
	coefficients[3] = -0.4886025119029199 * d.x;
	coefficients[4] = 1.0925484305920792 * d.x * d.y;
	coefficients[5] = -1.0925484305920792 * d.y * d.z;
	coefficients[6] = 0.31539156525252005 * (3.0 * d.z * d.z - 1.0);
	coefficients[7] = -1.0925484305920792 * d.x * d.z;
	coefficients[8] = 0.5462742152960396 * (d.x * d.x - d.y * d.y);
}

float SH9CosineConvolution(int index)
{
	return index == 0 ? 1.0 : (index < 4 ? 0.6666666666666667 : 0.25);
}

float SH9Sanitize(float value)
{
	return (value >= -3.402823466e+38 && value <= 3.402823466e+38) ? value : 0.0;
}

vec3 SH9Sanitize(vec3 value)
{
	return vec3(SH9Sanitize(value.x), SH9Sanitize(value.y), SH9Sanitize(value.z));
}

float SH9EvaluateScalar(float coefficients[9], vec3 direction)
{
	float basis[9];
	SH9EvaluateBasis(direction, basis);
	float result = 0.0;
	for (int i = 0; i < 9; ++i)
		result += coefficients[i] * basis[i];
	return SH9Sanitize(result);
}

vec3 SH9EvaluateDiffuse(vec3 coefficients[9], vec3 direction)
{
	float basis[9];
	SH9EvaluateBasis(direction, basis);
	vec3 result = vec3(0.0);
	for (int i = 0; i < 9; ++i)
		result += coefficients[i] * (basis[i] * SH9CosineConvolution(i));
	return max(vec3(0.0), SH9Sanitize(result));
}

#endif
