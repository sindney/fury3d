#ifndef _FURY_VISIBILITY_RASTER_H_
#define _FURY_VISIBILITY_RASTER_H_

#include "RHI/RHIVisibility.h"

#include <cmath>

namespace fury
{
	struct VisFloat2
	{
		float x;
		float y;
	};

	struct VisFloat3
	{
		float x;
		float y;
		float z;
	};

	struct VisFloat4
	{
		float x;
		float y;
		float z;
		float w;
	};

	// Column-major like Matrix4, translation in m[12..14].
	struct VisMatrix4
	{
		float m[16];
	};

	inline VisFloat4 VisMul(const VisMatrix4 &mat, const VisFloat4 &v)
	{
		VisFloat4 out;
		out.x = mat.m[0] * v.x + mat.m[4] * v.y + mat.m[8] * v.z + mat.m[12] * v.w;
		out.y = mat.m[1] * v.x + mat.m[5] * v.y + mat.m[9] * v.z + mat.m[13] * v.w;
		out.z = mat.m[2] * v.x + mat.m[6] * v.y + mat.m[10] * v.z + mat.m[14] * v.w;
		out.w = mat.m[3] * v.x + mat.m[7] * v.y + mat.m[11] * v.z + mat.m[15] * v.w;
		return out;
	}

	inline VisMatrix4 VisMul(const VisMatrix4 &a, const VisMatrix4 &b)
	{
		VisMatrix4 out;
		for (int col = 0; col < 4; ++col)
			for (int row = 0; row < 4; ++row)
				out.m[col * 4 + row] =
					a.m[row] * b.m[col * 4] +
					a.m[4 + row] * b.m[col * 4 + 1] +
					a.m[8 + row] * b.m[col * 4 + 2] +
					a.m[12 + row] * b.m[col * 4 + 3];
		return out;
	}

	enum class VisibilityCullMode
	{
		None,
		Clockwise,
		CounterClockwise
	};

	// Clip-space corner with weights relative to the original triangle.
	struct VisibilityVertex
	{
		VisFloat4 view;
		VisFloat4 clip;
		float viewDepth;
		float weights[3];
	};

	// The engine camera looks down negative view Z.
	inline float VisibilityViewDepth(const VisFloat4 &view)
	{
		return -view.z;
	}

	// Positive linear view depth over camera far, clamped to [0,1].
	inline float VisibilityLinearDepth(float viewDepth, float cameraFar)
	{
		float depth = viewDepth / cameraFar;
		if (depth < 0.0f)
			depth = 0.0f;
		if (depth > 1.0f)
			depth = 1.0f;
		return depth;
	}

	// Clips a triangle-fan polygon against the near plane, keeping on-plane vertices.
	inline int VisibilityClipNearPolygon(const VisibilityVertex *in, int inCount,
		float nearDistance, VisibilityVertex *out)
	{
		int count = 0;
		for (int i = 0; i < inCount; ++i)
		{
			const VisibilityVertex &a = in[i];
			const VisibilityVertex &b = in[(i + 1) % inCount];
			const float da = a.viewDepth - nearDistance;
			const float db = b.viewDepth - nearDistance;
			const bool inA = da >= 0.0f;
			const bool inB = db >= 0.0f;
			if (inA)
				out[count++] = a;
			if (inA != inB)
			{
				const float t = da / (da - db);
				VisibilityVertex v;
				v.view.x = a.view.x + (b.view.x - a.view.x) * t;
				v.view.y = a.view.y + (b.view.y - a.view.y) * t;
				v.view.z = a.view.z + (b.view.z - a.view.z) * t;
				v.view.w = 1.0f;
				v.clip.x = a.clip.x + (b.clip.x - a.clip.x) * t;
				v.clip.y = a.clip.y + (b.clip.y - a.clip.y) * t;
				v.clip.z = a.clip.z + (b.clip.z - a.clip.z) * t;
				v.clip.w = a.clip.w + (b.clip.w - a.clip.w) * t;
				v.viewDepth = VisibilityViewDepth(v.view);
				for (int k = 0; k < 3; ++k)
					v.weights[k] = a.weights[k] + (b.weights[k] - a.weights[k]) * t;
				out[count++] = v;
			}
		}
		return count;
	}

	// Emits up to two near-clipped triangles with original-vertex weights.
	inline int VisibilityClipNear(const VisibilityVertex *in, float nearDistance,
		VisibilityVertex *out)
	{
		VisibilityVertex polygon[4];
		const int count = VisibilityClipNearPolygon(in, 3, nearDistance, polygon);
		if (count < 3)
			return 0;
		out[0] = polygon[0];
		out[1] = polygon[1];
		out[2] = polygon[2];
		if (count == 4)
		{
			out[3] = polygon[0];
			out[4] = polygon[2];
			out[5] = polygon[3];
			return 2;
		}
		return 1;
	}

	// Transforms by modelView then projection and emits near-clipped triangles.
	inline int VisibilityTransformClip(const VisMatrix4 &modelView, const VisMatrix4 &projection,
		const VisFloat3 &v0, const VisFloat3 &v1, const VisFloat3 &v2,
		float nearDistance, VisibilityVertex *out)
	{
		const VisFloat3 original[3] = { v0, v1, v2 };
		VisibilityVertex in[3];
		for (int i = 0; i < 3; ++i)
		{
			const VisFloat4 local = { original[i].x, original[i].y, original[i].z, 1.0f };
			in[i].view = VisMul(modelView, local);
			in[i].clip = VisMul(projection, in[i].view);
			in[i].viewDepth = VisibilityViewDepth(in[i].view);
			for (int k = 0; k < 3; ++k)
				in[i].weights[k] = i == k ? 1.0f : 0.0f;
		}
		return VisibilityClipNear(in, nearDistance, out);
	}

	// NDC to viewport pixels sampled at pixel centers; yDown maps NDC up to row 0.
	inline VisFloat2 VisibilityViewport(const VisFloat4 &clip, float width, float height, bool yDown)
	{
		const float invW = 1.0f / clip.w;
		VisFloat2 p;
		p.x = (clip.x * invW * 0.5f + 0.5f) * width;
		p.y = (clip.y * invW * 0.5f + 0.5f) * height;
		if (yDown)
			p.y = height - p.y;
		return p;
	}

	// Signed area of a clip-space triangle in NDC; positive is counter-clockwise.
	inline float VisibilitySignedArea(const VisFloat4 &a, const VisFloat4 &b, const VisFloat4 &c)
	{
		const float ax = a.x / a.w, ay = a.y / a.w;
		const float bx = b.x / b.w, by = b.y / b.w;
		const float cx = c.x / c.w, cy = c.y / c.w;
		return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
	}

	// Cull test in NDC, y-up; zero-area triangles are culled for both windings.
	inline bool VisibilityCullTriangle(const VisFloat4 &a, const VisFloat4 &b, const VisFloat4 &c,
		VisibilityCullMode mode)
	{
		if (mode == VisibilityCullMode::None)
			return false;
		const float area = VisibilitySignedArea(a, b, c);
		if (mode == VisibilityCullMode::CounterClockwise)
			return area <= 0.0f;
		return area >= 0.0f;
	}

	// Top-left fill rule for shared triangle edges.
	inline bool VisibilityBarycentric(const VisFloat2 &p, const VisFloat2 &a,
		const VisFloat2 &b, const VisFloat2 &c, float *out)
	{
		const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
		if (area == 0.0f)
			return false;
		const float edge0 = (c.x - b.x) * (p.y - b.y) - (c.y - b.y) * (p.x - b.x);
		const float edge1 = (a.x - c.x) * (p.y - c.y) - (a.y - c.y) * (p.x - c.x);
		const float edge2 = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
		const float coverage2 = edge2 / area;
		out[0] = edge0 / area;
		out[1] = edge1 / area;
		out[2] = 1.0f - out[0] - out[1];
		auto included = [area](float weight, float dx, float dy)
		{
			return weight > 0.0f || (weight == 0.0f
				&& ((dy == 0.0f && dx * area > 0.0f) || dy * area > 0.0f));
		};
		return included(out[0], c.x - b.x, c.y - b.y)
			&& included(out[1], a.x - c.x, a.y - c.y)
			&& included(coverage2, b.x - a.x, b.y - a.y);
	}

	// Perspective-correct interpolation of view-space per-vertex values.
	inline float VisibilityInterpolate(const float *values, const float *weights, const float *clipW)
	{
		float numerator = 0.0f;
		float denominator = 0.0f;
		for (int i = 0; i < 3; ++i)
		{
			const float invW = 1.0f / clipW[i];
			numerator += weights[i] * values[i] * invW;
			denominator += weights[i] * invW;
		}
		return numerator / denominator;
	}

	// Runs the canonical path and calls fn per covered pixel.
	template <typename Fn>
	int VisibilityRasterTriangle(const VisMatrix4 &modelView, const VisMatrix4 &projection,
		const VisFloat3 &v0, const VisFloat3 &v1, const VisFloat3 &v2,
		float nearDistance, float cameraFar, float width, float height, bool yDown,
		VisibilityCullMode cullMode, Fn &&fn)
	{
		VisibilityVertex clipped[6];
		const int triangles = VisibilityTransformClip(modelView, projection,
			v0, v1, v2, nearDistance, clipped);
		if (triangles == 0 || VisibilityCullTriangle(clipped[0].clip, clipped[1].clip, clipped[2].clip, cullMode))
			return 0;
		int covered = 0;
		for (int tri = 0; tri < triangles; ++tri)
		{
			const VisibilityVertex *v = clipped + tri * 3;
			VisFloat2 screen[3];
			float values[3];
			float clipW[3];
			float minX = width, minY = height, maxX = 0.0f, maxY = 0.0f;
			for (int i = 0; i < 3; ++i)
			{
				screen[i] = VisibilityViewport(v[i].clip, width, height, yDown);
				values[i] = v[i].viewDepth;
				clipW[i] = v[i].clip.w;
				minX = minX < screen[i].x ? minX : screen[i].x;
				maxX = maxX > screen[i].x ? maxX : screen[i].x;
				minY = minY < screen[i].y ? minY : screen[i].y;
				maxY = maxY > screen[i].y ? maxY : screen[i].y;
			}
			const float area = (screen[1].x - screen[0].x) * (screen[2].y - screen[0].y)
				- (screen[1].y - screen[0].y) * (screen[2].x - screen[0].x);
			// Reject viewport-rounding residue from exactly collinear inputs.
			const float epsilon = 1e-7f * width * height;
			if (!(area > epsilon) && !(area < -epsilon))
				continue;
			const int x0 = minX > 0.0f ? int(std::floor(minX)) : 0;
			const int y0 = minY > 0.0f ? int(std::floor(minY)) : 0;
			const int x1 = maxX < width ? int(std::ceil(maxX)) : int(width);
			const int y1 = maxY < height ? int(std::ceil(maxY)) : int(height);
			for (int y = y0; y < y1; ++y)
				for (int x = x0; x < x1; ++x)
				{
					const VisFloat2 sample = { x + 0.5f, y + 0.5f };
					float bary[3];
					if (!VisibilityBarycentric(sample, screen[0], screen[1], screen[2], bary))
						continue;
					const float viewDepth = VisibilityInterpolate(values, bary, clipW);
					if (viewDepth > cameraFar)
						continue;
					const float depth01 = VisibilityLinearDepth(viewDepth, cameraFar);
					float originalWeights[3] = { 0.0f, 0.0f, 0.0f };
					float invDenominator = 0.0f;
					for (int corner = 0; corner < 3; ++corner)
					{
						const float perspective = bary[corner] / v[corner].clip.w;
						invDenominator += perspective;
						for (int original = 0; original < 3; ++original)
							originalWeights[original] += perspective * v[corner].weights[original];
					}
					for (int original = 0; original < 3; ++original)
						originalWeights[original] /= invDenominator;
					fn(x, y, depth01, originalWeights);
					++covered;
				}
		}
		return covered;
	}
}

#endif
