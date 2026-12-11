#ifndef _FURY_SH9_H_
#define _FURY_SH9_H_

#include <array>

#include "Fury/Vector4.h"

namespace fury
{
	using SH9Basis = std::array<float, 9>;

	struct SH9Scalar
	{
		SH9Basis Coefficients{};
	};

	struct SH9RGB
	{
		std::array<Vector4, 9> Coefficients{};
	};

	FURY_API SH9Basis SH9EvaluateBasis(const Vector4 &direction);

	FURY_API SH9Scalar SH9Project(const Vector4 &direction, float value);

	FURY_API SH9RGB SH9Project(const Vector4 &direction, const Vector4 &radiance);

	FURY_API void SH9Accumulate(SH9Scalar &sh, const SH9Basis &basis, float value);

	FURY_API void SH9Accumulate(SH9RGB &sh, const SH9Basis &basis, const Vector4 &radiance);

	FURY_API float SH9EvaluateScalar(const SH9Scalar &sh, const Vector4 &direction);

	FURY_API Vector4 SH9EvaluateDiffuse(const SH9RGB &sh, const Vector4 &direction);
}

#endif // _FURY_SH9_H_
