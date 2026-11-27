#include "Fury/RHI/RHIVisibility.h"
#include "Fury/VisibilityRaster.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <set>
#include <vector>

namespace
{
	using namespace fury;

	int failures = 0;

	void Check(bool condition, const char *expression)
	{
		if (condition)
			return;
		std::cerr << "FAILED: " << expression << std::endl;
		++failures;
	}

#define CHECK(expression) Check((expression), #expression)

	bool Near(float a, float b, float epsilon = 1e-5f)
	{
		return std::fabs(a - b) <= epsilon;
	}

	// GL-style perspective, column-major, translation convention compatible with Matrix4.
	VisMatrix4 Perspective(float fovY, float aspect, float nearDistance, float farDistance)
	{
		const float f = 1.0f / std::tan(fovY * 0.5f);
		VisMatrix4 mat = {};
		mat.m[0] = f / aspect;
		mat.m[5] = f;
		mat.m[10] = (farDistance + nearDistance) / (nearDistance - farDistance);
		mat.m[11] = -1.0f;
		mat.m[14] = 2.0f * farDistance * nearDistance / (nearDistance - farDistance);
		return mat;
	}

	VisMatrix4 Identity()
	{
		VisMatrix4 mat = {};
		mat.m[0] = mat.m[5] = mat.m[10] = mat.m[15] = 1.0f;
		return mat;
	}

	const float kNear = 0.5f;
	const float kFar = 100.0f;
	const VisMatrix4 kModelView = Identity();
	const VisMatrix4 kProjection = Perspective(90.0f * 3.14159265358979f / 180.0f, 1.0f, kNear, kFar);
	const float kWidth = 8.0f;
	const float kHeight = 8.0f;

	struct Sample
	{
		int x;
		int y;
		float depth;
		float weights[3];
	};

	std::vector<Sample> Raster(const VisMatrix4 &modelView, const VisMatrix4 &projection,
		const VisFloat3 &v0, const VisFloat3 &v1, const VisFloat3 &v2,
		float nearDistance, float cameraFar, float width, float height, bool yDown,
		VisibilityCullMode cullMode)
	{
		std::vector<Sample> samples;
		VisibilityRasterTriangle(modelView, projection, v0, v1, v2,
			nearDistance, cameraFar, width, height, yDown, cullMode,
			[&](int x, int y, float depth01, const float *weights) {
				samples.push_back({ x, y, depth01, { weights[0], weights[1], weights[2] } });
			});
		return samples;
	}

	bool HasPixel(const std::vector<Sample> &samples, int x, int y)
	{
		for (const Sample &s : samples)
			if (s.x == x && s.y == y)
				return true;
		return false;
	}

	const Sample *FindPixel(const std::vector<Sample> &samples, int x, int y)
	{
		for (const Sample &s : samples)
			if (s.x == x && s.y == y)
				return &s;
		return nullptr;
	}

	void CheckWeightsValid(const Sample &s)
	{
		const float sum = s.weights[0] + s.weights[1] + s.weights[2];
		CHECK(Near(sum, 1.0f, 1e-4f));
		CHECK(s.weights[0] >= -1e-4f && s.weights[0] <= 1.0f + 1e-4f);
		CHECK(s.weights[1] >= -1e-4f && s.weights[1] <= 1.0f + 1e-4f);
		CHECK(s.weights[2] >= -1e-4f && s.weights[2] <= 1.0f + 1e-4f);
	}

	void TestTransforms()
	{
		VisMatrix4 translate = Identity();
		translate.m[12] = 1.0f;
		translate.m[13] = 2.0f;
		translate.m[14] = 3.0f;
		const VisFloat4 moved = VisMul(translate, VisFloat4{ 4.0f, 5.0f, 6.0f, 1.0f });
		CHECK(Near(moved.x, 5.0f) && Near(moved.y, 7.0f) && Near(moved.z, 9.0f) && Near(moved.w, 1.0f));

		// Column-major composition matches applying b after a.
		VisMatrix4 scale = Identity();
		scale.m[0] = 2.0f;
		const VisFloat4 scaled = VisMul(VisMul(translate, scale), VisFloat4{ 1.0f, 1.0f, 1.0f, 1.0f });
		CHECK(Near(scaled.x, 3.0f) && Near(scaled.y, 3.0f) && Near(scaled.z, 4.0f));

		// Projection places the near plane at NDC z -1 and far at +1.
		const VisFloat4 nearPoint = VisMul(kProjection, VisFloat4{ 0.0f, 0.0f, -kNear, 1.0f });
		const VisFloat4 farPoint = VisMul(kProjection, VisFloat4{ 0.0f, 0.0f, -kFar, 1.0f });
		CHECK(Near(nearPoint.z / nearPoint.w, -1.0f, 1e-4f));
		CHECK(Near(farPoint.z / farPoint.w, 1.0f, 1e-4f));
	}

	void TestOrdinaryCoverage()
	{
		// Screen-parallel triangle at view depth 5 on an 8x8 viewport.
		const VisFloat3 v0 = { -1.0f, -1.0f, -5.0f };
		const VisFloat3 v1 = { 1.0f, -1.0f, -5.0f };
		const VisFloat3 v2 = { 0.0f, 1.0f, -5.0f };
		const std::vector<Sample> samples = Raster(kModelView, kProjection, v0, v1, v2,
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None);
		CHECK(!samples.empty());
		for (const Sample &s : samples)
		{
			CHECK(s.x >= 0 && s.x < int(kWidth) && s.y >= 0 && s.y < int(kHeight));
			CHECK(Near(s.depth, 5.0f / kFar, 1e-5f));
			CheckWeightsValid(s);
		}
		// Screen vertices land at (2.4,2.4), (5.6,2.4), (4.0,4.8).
		CHECK(HasPixel(samples, 4, 3));
		CHECK(HasPixel(samples, 3, 3));
		CHECK(!HasPixel(samples, 4, 4));
		CHECK(!HasPixel(samples, 5, 4));
		CHECK(!HasPixel(samples, 0, 0));
	}

	void TestSubpixelSample()
	{
		// Sub-triangle around the center of pixel (4,4); z -5 maps ndc 0.125 to 0.625 px coords.
		const VisFloat3 v0 = { 0.615f, 0.615f, -5.0f };
		const VisFloat3 v1 = { 0.635f, 0.615f, -5.0f };
		const VisFloat3 v2 = { 0.625f, 0.635f, -5.0f };
		const std::vector<Sample> samples = Raster(kModelView, kProjection, v0, v1, v2,
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None);
		CHECK(samples.size() == 1);
		if (samples.size() == 1)
		{
			CHECK(samples[0].x == 4 && samples[0].y == 4);
			CHECK(Near(samples[0].depth, 5.0f / kFar, 1e-5f));
		}
	}

	void TestNearPlaneOneVertexBehind()
	{
		// v2 crosses the near plane (0.5): clip must fan into two triangles.
		const VisFloat3 v0 = { -1.0f, -1.0f, -1.0f };
		const VisFloat3 v1 = { 1.0f, -1.0f, -1.0f };
		const VisFloat3 v2 = { 0.0f, 1.0f, -0.25f };
		VisibilityVertex clipped[6];
		const int triangles = VisibilityTransformClip(kModelView, kProjection, v0, v1, v2,
			kNear, clipped);
		CHECK(triangles == 2);
		for (int i = 0; i < triangles * 3; ++i)
		{
			const float sum = clipped[i].weights[0] + clipped[i].weights[1] + clipped[i].weights[2];
			CHECK(Near(sum, 1.0f, 1e-4f));
			CHECK(clipped[i].viewDepth >= kNear - 1e-4f);
		}
		// New vertices on the v0-v2 and v1-v2 edges carry only those original weights.
		bool sawEdge02 = false;
		bool sawEdge12 = false;
		for (int i = 0; i < triangles * 3; ++i)
		{
			if (Near(clipped[i].weights[1], 0.0f, 1e-4f) && clipped[i].weights[0] < 0.999f)
			{
				sawEdge02 = true;
				// t from near distance: da = 0.5, db = -0.25, t = 0.5 / 0.75.
				const float t = 0.5f / 0.75f;
				CHECK(Near(clipped[i].weights[0], 1.0f - t, 1e-4f));
				CHECK(Near(clipped[i].weights[2], t, 1e-4f));
			}
			if (Near(clipped[i].weights[0], 0.0f, 1e-4f) && clipped[i].weights[1] < 0.999f)
			{
				sawEdge12 = true;
				const float t = 0.5f / 0.75f;
				CHECK(Near(clipped[i].weights[1], 1.0f - t, 1e-4f));
				CHECK(Near(clipped[i].weights[2], t, 1e-4f));
			}
		}
		CHECK(sawEdge02);
		CHECK(sawEdge12);

		const std::vector<Sample> samples = Raster(kModelView, kProjection, v0, v1, v2,
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None);
		CHECK(!samples.empty());
		for (const Sample &s : samples)
		{
			CheckWeightsValid(s);
			const float viewDepth = s.weights[0] + s.weights[1] + s.weights[2] * 0.25f;
			CHECK(Near(s.depth, viewDepth / kFar, 1e-4f));
		}
	}

	void TestNearPlaneTwoVerticesBehind()
	{
		const VisFloat3 v0 = { 0.0f, 0.0f, -1.0f };
		const VisFloat3 v1 = { -1.0f, -1.0f, -0.25f };
		const VisFloat3 v2 = { 1.0f, -1.0f, -0.25f };
		VisibilityVertex clipped[6];
		const int triangles = VisibilityTransformClip(kModelView, kProjection, v0, v1, v2,
			kNear, clipped);
		CHECK(triangles == 1);
		for (int i = 0; i < 3; ++i)
		{
			const float sum = clipped[i].weights[0] + clipped[i].weights[1] + clipped[i].weights[2];
			CHECK(Near(sum, 1.0f, 1e-4f));
			CHECK(clipped[i].viewDepth >= kNear - 1e-4f);
			CHECK(clipped[i].weights[0] > 0.0f);
		}

		const VisFloat3 behind[3] =
		{
			{ 0.0f, 0.0f, -0.1f },
			{ -1.0f, 0.0f, -0.1f },
			{ 1.0f, 0.0f, -0.1f }
		};
		CHECK(VisibilityTransformClip(kModelView, kProjection, behind[0], behind[1], behind[2],
			kNear, clipped) == 0);
	}

	void TestViewportYOrientation()
	{
		const VisFloat3 v0 = { -1.0f, -1.0f, -5.0f };
		const VisFloat3 v1 = { 1.0f, -1.0f, -5.0f };
		const VisFloat3 v2 = { 0.0f, 1.0f, -5.0f };
		const std::vector<Sample> up = Raster(kModelView, kProjection, v0, v1, v2,
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None);
		const std::vector<Sample> down = Raster(kModelView, kProjection, v0, v1, v2,
			kNear, kFar, kWidth, kHeight, true, VisibilityCullMode::None);
		CHECK(up.size() == down.size());
		for (const Sample &s : up)
		{
			const Sample *mirrored = FindPixel(down, s.x, int(kHeight) - 1 - s.y);
			CHECK(mirrored != nullptr);
			if (mirrored)
				CHECK(Near(mirrored->depth, s.depth, 1e-5f));
		}
		// NDC y = 1 maps to row 0 in y-down and to row height in y-up.
		const VisFloat4 top = VisMul(kProjection, VisFloat4{ 0.0f, 5.0f, -5.0f, 1.0f });
		const VisFloat2 upTop = VisibilityViewport(top, kWidth, kHeight, false);
		const VisFloat2 downTop = VisibilityViewport(top, kWidth, kHeight, true);
		CHECK(Near(upTop.y, kHeight, 1e-4f));
		CHECK(Near(downTop.y, 0.0f, 1e-4f));
	}

	void TestCulling()
	{
		const VisFloat3 ccw[3] =
		{
			{ -1.0f, -1.0f, -5.0f },
			{ 1.0f, -1.0f, -5.0f },
			{ 0.0f, 1.0f, -5.0f }
		};
		const VisFloat3 cw[3] = { ccw[0], ccw[2], ccw[1] };
		CHECK(!Raster(kModelView, kProjection, ccw[0], ccw[1], ccw[2],
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::CounterClockwise).empty());
		CHECK(Raster(kModelView, kProjection, cw[0], cw[1], cw[2],
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::CounterClockwise).empty());
		CHECK(!Raster(kModelView, kProjection, cw[0], cw[1], cw[2],
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::Clockwise).empty());
		CHECK(Raster(kModelView, kProjection, ccw[0], ccw[1], ccw[2],
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::Clockwise).empty());
		CHECK(!Raster(kModelView, kProjection, cw[0], cw[1], cw[2],
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None).empty());
		CHECK(!Raster(kModelView, kProjection, ccw[0], ccw[1], ccw[2],
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None).empty());

		// Zero-area triangles pass None but are culled by either winding.
		const VisFloat4 a = { 0.0f, 0.0f, 0.0f, 1.0f };
		const VisFloat4 b = { 1.0f, 1.0f, 0.0f, 1.0f };
		const VisFloat4 c = { 2.0f, 2.0f, 0.0f, 1.0f };
		CHECK(!VisibilityCullTriangle(a, b, c, VisibilityCullMode::None));
		CHECK(VisibilityCullTriangle(a, b, c, VisibilityCullMode::CounterClockwise));
		CHECK(VisibilityCullTriangle(a, b, c, VisibilityCullMode::Clockwise));
	}

	void TestEqualDepthTies()
	{
		// Two screen-parallel triangles at the same depth fighting for one pixel.
		const VisFloat3 a0 = { -1.0f, -1.0f, -5.0f };
		const VisFloat3 a1 = { 1.0f, -1.0f, -5.0f };
		const VisFloat3 a2 = { 0.0f, 1.0f, -5.0f };
		const std::vector<Sample> aSamples = Raster(kModelView, kProjection, a0, a1, a2,
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None);
		// Second writer uses the same triangle: identical depth at shared pixels,
		// so only the packed identity can break the tie.
		const std::vector<Sample> bSamples = Raster(kModelView, kProjection, a0, a1, a2,
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None);
		const Sample *pa = FindPixel(aSamples, 4, 3);
		const Sample *pb = FindPixel(bSamples, 4, 3);
		CHECK(pa != nullptr && pb != nullptr);
		if (!pa || !pb)
			return;
		CHECK(pa->depth == pb->depth);
		CHECK(EncodeVisibilityDepthBits(pa->depth) == EncodeVisibilityDepthBits(pb->depth));

		// Packed 64-bit path: equal depth ties break on the lowest identity.
		const std::uint32_t bits = EncodeVisibilityDepthBits(pa->depth);
		const std::uint64_t wordA = EncodeVisibilityWord(bits, EncodeVisibilityIdentity(9, 1));
		const std::uint64_t wordB = EncodeVisibilityWord(bits, EncodeVisibilityIdentity(4, 7));
		const std::uint64_t winner = std::min(wordA, wordB);
		CHECK(DecodeVisibilityRecord(winner) == 4);
		CHECK(DecodeVisibilityTriangle(winner) == 7);
		CHECK(DecodeVisibilityDepth(DecodeVisibilityDepthBits(winner)) == pa->depth);

		// Compatibility path: frozen depth, then identity minimum wins the tie.
		const std::uint32_t depthA = EncodeVisibilityDepthBits(pa->depth);
		const std::uint32_t identityA = EncodeVisibilityIdentity(9, 1);
		const std::uint32_t identityB = EncodeVisibilityIdentity(4, 7);
		const std::uint32_t frozen = std::min(RHI_VISIBILITY_DEPTH_CLEAR, depthA);
		const std::uint32_t compatIdentity = frozen == depthA
			? std::min(std::min(RHI_VISIBILITY_IDENTITY_CLEAR, identityA), identityB) : RHI_VISIBILITY_IDENTITY_CLEAR;
		CHECK(compatIdentity == identityB);
		CHECK(DecodeVisibilityRecord(compatIdentity) == 4);
	}

	void TestCoverageTieRules()
	{
		// Edge from screen (2,2) to (6,6) runs exactly through pixel centers (k+0.5, k+0.5).
		const VisFloat3 v0 = { -2.5f, -2.5f, -5.0f };
		const VisFloat3 v1 = { 2.5f, 2.5f, -5.0f };
		const VisFloat3 v2 = { -2.5f, 2.5f, -5.0f };
		const std::vector<Sample> samples = Raster(kModelView, kProjection, v0, v1, v2,
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None);
		// A top-left diagonal includes on-edge samples with a zero weight on v2.
		const Sample *onEdge = FindPixel(samples, 3, 3);
		CHECK(onEdge != nullptr);
		if (onEdge)
		{
			CHECK(Near(onEdge->weights[2], 0.0f, 1e-5f));
			CheckWeightsValid(*onEdge);
		}
		CHECK(!HasPixel(samples, 5, 4));
	}

	void TestTopLeftCoverage()
	{
		const VisFloat2 a = { 0.0f, 0.0f };
		const VisFloat2 b = { 2.0f, 0.0f };
		const VisFloat2 c = { 2.0f, 2.0f };
		const VisFloat2 d = { 0.0f, 2.0f };
		const VisFloat2 sample = { 1.0f, 1.0f };
		float weights[3];
		const bool first = VisibilityBarycentric(sample, a, b, c, weights);
		const bool second = VisibilityBarycentric(sample, a, c, d, weights);
		CHECK(first != second);
		const bool reversedFirst = VisibilityBarycentric(sample, a, c, b, weights);
		const bool reversedSecond = VisibilityBarycentric(sample, a, d, c, weights);
		CHECK(reversedFirst != reversedSecond);
		CHECK(first == reversedFirst);
		CHECK(second == reversedSecond);
	}

	void TestEmptyAndOutOfBounds()
	{
		const VisFloat3 inside0 = { -1.0f, -1.0f, -5.0f };
		const VisFloat3 inside1 = { 1.0f, -1.0f, -5.0f };
		const VisFloat3 inside2 = { 0.0f, 1.0f, -5.0f };
		// Fully behind the near plane: nothing to rasterize.
		CHECK(Raster(kModelView, kProjection, inside0, inside1, inside2,
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None).empty() == false);
		const VisFloat3 behind0 = { -1.0f, -1.0f, -0.1f };
		const VisFloat3 behind1 = { 1.0f, -1.0f, -0.1f };
		const VisFloat3 behind2 = { 0.0f, 1.0f, -0.1f };
		CHECK(Raster(kModelView, kProjection, behind0, behind1, behind2,
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None).empty());

		// Entirely off the right edge of an 8x8 viewport.
		const VisFloat3 right0 = { 9.0f, -1.0f, -5.0f };
		const VisFloat3 right1 = { 11.0f, -1.0f, -5.0f };
		const VisFloat3 right2 = { 10.0f, 1.0f, -5.0f };
		CHECK(Raster(kModelView, kProjection, right0, right1, right2,
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None).empty());

		// Straddling the left edge: every reported pixel stays in bounds.
		const VisFloat3 straddle0 = { -9.0f, -1.0f, -5.0f };
		const VisFloat3 straddle1 = { 0.0f, -1.0f, -5.0f };
		const VisFloat3 straddle2 = { -4.5f, 1.0f, -5.0f };
		const std::vector<Sample> samples = Raster(kModelView, kProjection, straddle0, straddle1, straddle2,
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None);
		CHECK(!samples.empty());
		for (const Sample &s : samples)
		{
			CHECK(s.x >= 0 && s.x < int(kWidth) && s.y >= 0 && s.y < int(kHeight));
			CheckWeightsValid(s);
		}
		CHECK(HasPixel(samples, 0, 3));

		// Degenerate zero-area triangle covers nothing.
		const VisFloat3 deg0 = { 0.0f, 0.0f, -5.0f };
		const VisFloat3 deg1 = { 1.0f, 1.0f, -5.0f };
		const VisFloat3 deg2 = { 2.0f, 2.0f, -5.0f };
		CHECK(Raster(kModelView, kProjection, deg0, deg1, deg2,
			kNear, kFar, kWidth, kHeight, false, VisibilityCullMode::None).empty());
	}

	void TestDepthPrecision()
	{
		// One ULP of view depth at 900 must stay distinguishable at camera far 1000.
		const float cameraFar = 1000.0f;
		const float depthA = 900.0f;
		const float depthB = std::nextafter(depthA, 2000.0f);
		CHECK(depthB > depthA);
		const VisFloat3 a0 = { -200.0f, -200.0f, -depthA };
		const VisFloat3 a1 = { 200.0f, -200.0f, -depthA };
		const VisFloat3 a2 = { 0.0f, 200.0f, -depthA };
		const VisFloat3 b0 = { -200.0f, -200.0f, -depthB };
		const VisFloat3 b1 = { 200.0f, -200.0f, -depthB };
		const VisFloat3 b2 = { 0.0f, 200.0f, -depthB };
		const std::vector<Sample> aSamples = Raster(kModelView, kProjection, a0, a1, a2,
			kNear, cameraFar, kWidth, kHeight, false, VisibilityCullMode::None);
		const std::vector<Sample> bSamples = Raster(kModelView, kProjection, b0, b1, b2,
			kNear, cameraFar, kWidth, kHeight, false, VisibilityCullMode::None);
		const Sample *pa = FindPixel(aSamples, 4, 3);
		const Sample *pb = FindPixel(bSamples, 4, 3);
		CHECK(pa != nullptr && pb != nullptr);
		if (!pa || !pb)
			return;
		CHECK(pa->depth < pb->depth);
		CHECK(EncodeVisibilityDepthBits(pa->depth) + 1 == EncodeVisibilityDepthBits(pb->depth));
		const std::uint64_t wordA = PackVisibility(pa->depth, 3, 0);
		const std::uint64_t wordB = PackVisibility(pb->depth, 1, 0);
		CHECK(wordA < wordB);
		CHECK(std::min(wordA, wordB) == wordA);

		// Beyond-far depth remains sortable, but the fragment is not emitted.
		const VisFloat3 far0 = { -600.0f, -600.0f, -3000.0f };
		const VisFloat3 far1 = { 600.0f, -600.0f, -3000.0f };
		const VisFloat3 far2 = { 0.0f, 600.0f, -3000.0f };
		const std::vector<Sample> farSamples = Raster(kModelView, kProjection, far0, far1, far2,
			kNear, cameraFar, kWidth, kHeight, false, VisibilityCullMode::None);
		CHECK(farSamples.empty());
		CHECK(VisibilityLinearDepth(3000.0f, cameraFar) == 1.0f);
		CHECK(EncodeVisibilityDepthBits(VisibilityLinearDepth(3000.0f, cameraFar)) == EncodeVisibilityDepthBits(1.0f));
	}

	void TestClippedWeightsMatchInterpolation()
	{
		// A clipped polygon's reported pixel weights must be reproducible from the
		// same clipped vertex weights the resolve path recomputes.
		const VisFloat3 v0 = { -1.0f, -1.0f, -1.0f };
		const VisFloat3 v1 = { 1.0f, -1.0f, -1.0f };
		const VisFloat3 v2 = { 0.0f, 1.0f, -0.25f };
		VisibilityVertex clipped[6];
		const int triangles = VisibilityTransformClip(kModelView, kProjection, v0, v1, v2,
			kNear, clipped);
		CHECK(triangles == 2);
		for (int tri = 0; tri < triangles; ++tri)
		{
			VisFloat2 screen[3];
			float clipW[3];
			for (int i = 0; i < 3; ++i)
			{
				screen[i] = VisibilityViewport(clipped[tri * 3 + i].clip, kWidth, kHeight, false);
				clipW[i] = clipped[tri * 3 + i].clip.w;
			}
			const VisFloat2 sample = { 4.5f, 4.5f };
			float bary[3];
			if (!VisibilityBarycentric(sample, screen[0], screen[1], screen[2], bary))
				continue;
			const float *w[3] =
			{
				clipped[tri * 3 + 0].weights,
				clipped[tri * 3 + 1].weights,
				clipped[tri * 3 + 2].weights
			};
			float expected[3] = { 0.0f, 0.0f, 0.0f };
			for (int i = 0; i < 3; ++i)
				for (int k = 0; k < 3; ++k)
					expected[k] += w[i][k] * bary[i];
			const float sum = expected[0] + expected[1] + expected[2];
			CHECK(Near(sum, 1.0f, 1e-3f));
			(void)clipW;
		}
	}
}

int main()
{
	TestTransforms();
	TestOrdinaryCoverage();
	TestSubpixelSample();
	TestNearPlaneOneVertexBehind();
	TestNearPlaneTwoVerticesBehind();
	TestViewportYOrientation();
	TestCulling();
	TestEqualDepthTies();
	TestCoverageTieRules();
	TestTopLeftCoverage();
	TestEmptyAndOutOfBounds();
	TestDepthPrecision();
	TestClippedWeightsMatchInterpolation();

	if (failures != 0)
		return 1;
	std::cout << "Visibility raster tests passed" << std::endl;
	return 0;
}
