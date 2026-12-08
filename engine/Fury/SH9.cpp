#include "Fury/SH9.h"

#include <algorithm>
#include <cmath>

namespace fury
{
	namespace
	{
		bool Finite(float value)
		{
			return std::isfinite(value);
		}

		float Safe(float value)
		{
			return Finite(value) ? value : 0.0f;
		}
	}

	SH9Basis SH9EvaluateBasis(const Vector4 &direction)
	{
		SH9Basis y{};
		const float lengthSquared = direction.x * direction.x + direction.y * direction.y + direction.z * direction.z;
		if (!Finite(lengthSquared) || lengthSquared <= 1e-20f)
			return y;

		const float inverseLength = 1.0f / std::sqrt(lengthSquared);
		const float x = direction.x * inverseLength;
		const float yAxis = direction.y * inverseLength;
		const float z = direction.z * inverseLength;
		y[0] = 0.28209479177387814f;
		y[1] = -0.4886025119029199f * yAxis;
		y[2] = 0.4886025119029199f * z;
		y[3] = -0.4886025119029199f * x;
		y[4] = 1.0925484305920792f * x * yAxis;
		y[5] = -1.0925484305920792f * yAxis * z;
		y[6] = 0.31539156525252005f * (3.0f * z * z - 1.0f);
		y[7] = -1.0925484305920792f * x * z;
		y[8] = 0.5462742152960396f * (x * x - yAxis * yAxis);
		return y;
	}

	SH9Scalar SH9Project(const Vector4 &direction, float value)
	{
		SH9Scalar sh;
		SH9Accumulate(sh, SH9EvaluateBasis(direction), value);
		return sh;
	}

	SH9RGB SH9Project(const Vector4 &direction, const Vector4 &radiance)
	{
		SH9RGB sh;
		SH9Accumulate(sh, SH9EvaluateBasis(direction), radiance);
		return sh;
	}

	void SH9Accumulate(SH9Scalar &sh, const SH9Basis &basis, float value)
	{
		for (int i = 0; i < 9; ++i)
		{
			const float term = basis[i] * value;
			if (Finite(term))
				sh.Coefficients[i] = Safe(sh.Coefficients[i] + term);
		}
	}

	void SH9Accumulate(SH9RGB &sh, const SH9Basis &basis, const Vector4 &radiance)
	{
		for (int i = 0; i < 9; ++i)
		{
			Vector4 &coefficient = sh.Coefficients[i];
			const float x = coefficient.x + basis[i] * radiance.x;
			const float y = coefficient.y + basis[i] * radiance.y;
			const float z = coefficient.z + basis[i] * radiance.z;
			coefficient = Vector4(Safe(x), Safe(y), Safe(z), 0.0f);
		}
	}

	float SH9EvaluateScalar(const SH9Scalar &sh, const Vector4 &direction)
	{
		const SH9Basis basis = SH9EvaluateBasis(direction);
		float result = 0.0f;
		for (int i = 0; i < 9; ++i)
			result += sh.Coefficients[i] * basis[i];
		return Safe(result);
	}

	Vector4 SH9EvaluateDiffuse(const SH9RGB &sh, const Vector4 &direction)
	{
		const SH9Basis basis = SH9EvaluateBasis(direction);
		Vector4 result(0.0f, 0.0f, 0.0f, 0.0f);
		for (int i = 0; i < 9; ++i)
		{
			const float convolution = i == 0 ? 1.0f : (i < 4 ? 2.0f / 3.0f : 0.25f);
			const float weight = basis[i] * convolution;
			result.x += sh.Coefficients[i].x * weight;
			result.y += sh.Coefficients[i].y * weight;
			result.z += sh.Coefficients[i].z * weight;
		}
		return Vector4(std::max(0.0f, Safe(result.x)), std::max(0.0f, Safe(result.y)),
			std::max(0.0f, Safe(result.z)), 0.0f);
	}
}
