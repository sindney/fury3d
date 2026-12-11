#include "Fury/ProbeBVH.h"
#include "Fury/ProbePlacement.h"
#include "Fury/ProbeSnapshot.h"
#include "Fury/ProbeTracer.h"
#include "Fury/ProbeVolumeAsset.h"
#include "Fury/SH9.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>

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

#define CHECK(expression) Check(static_cast<bool>(expression), #expression)

	bool Near(float a, float b, float epsilon = 1e-5f)
	{
		return std::abs(a - b) <= epsilon;
	}

	void CheckBasis(const Vector4 &direction, const SH9Basis &expected)
	{
		const SH9Basis actual = SH9EvaluateBasis(direction);
		for (int i = 0; i < 9; ++i)
			CHECK(Near(actual[i], expected[i]));
	}

	void TestBasisOrderAndAxes()
	{
		CheckBasis(Vector4::XAxis, { 0.282094792f, 0.0f, 0.0f, -0.488602512f, 0.0f, 0.0f,
			-0.315391565f, 0.0f, 0.546274215f });
		CheckBasis(Vector4::YAxis, { 0.282094792f, -0.488602512f, 0.0f, 0.0f, 0.0f, 0.0f,
			-0.315391565f, 0.0f, -0.546274215f });
		CheckBasis(Vector4::ZAxis, { 0.282094792f, 0.0f, 0.488602512f, 0.0f, 0.0f, 0.0f,
			0.630783131f, 0.0f, 0.0f });
		const float diagonal = 0.5773502691896258f;
		CheckBasis(Vector4(diagonal, diagonal, diagonal), { 0.282094792f, -0.282094792f, 0.282094792f,
			-0.282094792f, 0.364182810f, -0.364182810f, 0.0f, -0.364182810f, 0.0f });

		const SH9RGB projected = SH9Project(Vector4::XAxis, Vector4(2.0f, 3.0f, 4.0f, 0.0f));
		const SH9Basis basis = SH9EvaluateBasis(Vector4::XAxis);
		for (int i = 0; i < 9; ++i)
		{
			CHECK(Near(projected.Coefficients[i].x, 2.0f * basis[i]));
			CHECK(Near(projected.Coefficients[i].y, 3.0f * basis[i]));
			CHECK(Near(projected.Coefficients[i].z, 4.0f * basis[i]));
		}
	}

	void TestConstantEnvironment()
	{
		constexpr int sampleCount = 16384;
		constexpr float pi = 3.14159265358979323846f;
		const Vector4 radiance(0.25f, 0.5f, 2.0f, 0.0f);
		SH9RGB diffuse;
		SH9Scalar visibility;
		for (int i = 0; i < sampleCount; ++i)
		{
			const float z = 1.0f - 2.0f * (i + 0.5f) / sampleCount;
			const float phi = i * 2.39996322972865332f;
			const float radius = std::sqrt(std::max(0.0f, 1.0f - z * z));
			const Vector4 direction(std::cos(phi) * radius, std::sin(phi) * radius, z, 0.0f);
			const SH9Basis basis = SH9EvaluateBasis(direction);
			SH9Accumulate(diffuse, basis, radiance * (4.0f * pi / sampleCount));
			SH9Accumulate(visibility, basis, 4.0f * pi / sampleCount);
		}
		const float diagonal = 0.5773502691896258f;
		for (const Vector4 &direction : { Vector4::XAxis, Vector4::NegYAxis, Vector4::ZAxis,
			Vector4(diagonal, diagonal, diagonal) })
		{
			const Vector4 evaluated = SH9EvaluateDiffuse(diffuse, direction);
			CHECK(Near(evaluated.x, radiance.x, 1e-3f));
			CHECK(Near(evaluated.y, radiance.y, 1e-3f));
			CHECK(Near(evaluated.z, radiance.z, 1e-3f));
			CHECK(Near(SH9EvaluateScalar(visibility, direction), 1.0f, 1e-3f));
		}
	}

	void TestDirectionalDiffuse()
	{
		SH9RGB sh;
		sh.Coefficients[3] = Vector4(1.0f, 2.0f, 3.0f, 0.0f);
		const Vector4 positive = SH9EvaluateDiffuse(sh, Vector4::XAxis);
		CHECK(Near(positive.x, 0.0f));
		CHECK(Near(positive.y, 0.0f));
		CHECK(Near(positive.z, 0.0f));
		const Vector4 negative = SH9EvaluateDiffuse(sh, Vector4::NegXAxis);
		CHECK(Near(negative.x, 0.325735008f));
		CHECK(Near(negative.y, 0.651470016f));
		CHECK(Near(negative.z, 0.977205024f));

		sh = SH9RGB{};
		sh.Coefficients[0] = Vector4(3.544907702f, 3.544907702f, 3.544907702f, 0.0f);
		const Vector4 constant = SH9EvaluateDiffuse(sh, Vector4::YAxis);
		CHECK(Near(constant.x, 1.0f));
		CHECK(Near(constant.y, 1.0f));
		CHECK(Near(constant.z, 1.0f));
	}

	void TestBVHKnownRays()
	{
		ProbeTriangle triangle;
		triangle.A = Vector4(-1.0f, 0.0f, 0.0f);
		triangle.B = Vector4(1.0f, 0.0f, 0.0f);
		triangle.C = Vector4(0.0f, 1.0f, 0.0f);
		ProbeRay ray;
		ray.Origin = Vector4(0.0f, 0.25f, 1.0f);
		ray.Direction = Vector4(0.0f, 0.0f, -1.0f);
		ProbeHit hit;
		CHECK(ProbeBVH::Intersect(triangle, ray, hit));
		CHECK(Near(hit.Distance, 1.0f));
		CHECK(Near(hit.Normal.z, 1.0f));
		CHECK(hit.FrontFace);
		ray.Origin.z = -1.0f;
		ray.Direction = Vector4::ZAxis;
		CHECK(ProbeBVH::Intersect(triangle, ray, hit));
		CHECK(!hit.FrontFace);
		ray.Origin = Vector4(0.0f, 0.25f, 0.0f);
		ray.Direction = Vector4::ZAxis;
		CHECK(!ProbeBVH::Intersect(triangle, ray, hit));
		ray.Direction = Vector4(0.0f, 0.0f, 0.0f);
		CHECK(!ProbeBVH::Intersect(triangle, ray, hit));

		auto transform = [](const Vector4 &p) {
			return Vector4(-2.0f * p.x + 5.0f, 0.5f * p.y - 3.0f, 3.0f * p.z + 7.0f);
		};
		triangle.A = transform(triangle.A);
		triangle.B = transform(triangle.B);
		triangle.C = transform(triangle.C);
		ray.Origin = Vector4(5.0f, -2.83333333f, 9.0f);
		ray.Direction = Vector4::NegZAxis;
		CHECK(ProbeBVH::Intersect(triangle, ray, hit));
		CHECK(Near(hit.Distance, 2.0f));
		CHECK(Near(hit.Normal.z, -1.0f));
	}

	void TestBVHAgainstBruteForce()
	{
		std::uint32_t randomState = 0x91e10da5u;
		auto next = [&]() {
			randomState ^= randomState << 13;
			randomState ^= randomState >> 17;
			randomState ^= randomState << 5;
			return randomState;
		};
		auto randomFloat = [&]() {
			return static_cast<float>(next() & 0xffffffu) / 16777216.0f;
		};
		auto range = [&](float min, float max) {
			return min + (max - min) * randomFloat();
		};

		std::vector<ProbeTriangle> triangles(96);
		for (std::size_t i = 0; i < triangles.size(); ++i)
		{
			ProbeTriangle &triangle = triangles[i];
			const Vector4 center(range(-20.0f, 20.0f), range(-20.0f, 20.0f), range(-20.0f, 20.0f));
			const float size = range(0.2f, 2.0f);
			triangle.A = center;
			if (i % 3 == 0)
			{
				triangle.B = center + Vector4(0.0f, size, 0.0f);
				triangle.C = center + Vector4(0.0f, 0.0f, size);
			}
			else if (i % 3 == 1)
			{
				triangle.B = center + Vector4(size, 0.0f, 0.0f);
				triangle.C = center + Vector4(0.0f, 0.0f, size);
			}
			else
			{
				triangle.B = center + Vector4(size, 0.0f, 0.0f);
				triangle.C = center + Vector4(0.0f, size, 0.0f);
			}
			triangle.Material = static_cast<std::uint32_t>(i % 7);
			triangle.SourceID = i + 100;
		}

		ProbeBVH bvh;
		CHECK(bvh.Build(triangles));
		CHECK(bvh.GetNodeCount() > triangles.size() / 8);
		ProbeBVH second;
		CHECK(second.Build(triangles));
		CHECK(second.GetNodeCount() == bvh.GetNodeCount());
		for (std::size_t i = 0; i < triangles.size(); ++i)
			CHECK(second.GetTriangles()[i].Index == bvh.GetTriangles()[i].Index);

		for (int rayIndex = 0; rayIndex < 4096; ++rayIndex)
		{
			ProbeRay ray;
			ray.Origin = Vector4(range(-25.0f, 25.0f), range(-25.0f, 25.0f), range(-25.0f, 25.0f));
			ray.Direction = Vector4(range(-1.0f, 1.0f), range(-1.0f, 1.0f), range(-1.0f, 1.0f));
			ray.MaxDistance = 100.0f;
			bool bruteFound = false;
			bool anyFound = false;
			ProbeHit bruteHit;
			for (std::size_t i = 0; i < triangles.size(); ++i)
			{
				ProbeTriangle triangle = triangles[i];
				triangle.Index = static_cast<std::uint32_t>(i);
				ProbeHit candidate;
				if (!ProbeBVH::Intersect(triangle, ray, candidate))
					continue;
				anyFound = true;
				if (!bruteFound || candidate.Distance < bruteHit.Distance
					|| (candidate.Distance == bruteHit.Distance && candidate.TriangleIndex < bruteHit.TriangleIndex))
				{
					bruteFound = true;
					bruteHit = candidate;
				}
			}
			ProbeHit actual;
			CHECK(bvh.ClosestHit(ray, actual) == bruteFound);
			CHECK(bvh.AnyHit(ray) == anyFound);
			if (bruteFound)
			{
				CHECK(actual.TriangleIndex == bruteHit.TriangleIndex);
				CHECK(Near(actual.Distance, bruteHit.Distance, 1e-4f));
				CHECK(actual.Material == bruteHit.Material);
				CHECK(actual.SourceID == bruteHit.SourceID);
				CHECK(Near(actual.Normal * bruteHit.Normal, 1.0f, 1e-4f));
			}
		}

		std::vector<ProbeTriangle> invalid(1);
		invalid[0].A = Vector4(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f);
		CHECK(!bvh.Build(invalid));
		ProbeRay emptyRay;
		ProbeHit emptyHit;
		CHECK(!bvh.ClosestHit(emptyRay, emptyHit));
		CHECK(!bvh.AnyHit(emptyRay));
	}

	std::vector<ProbeTriangle> MakePlacementGeometry()
	{
		std::vector<ProbeTriangle> triangles;
		for (int i = 0; i < 12; ++i)
			for (int j = 0; j < 12; ++j)
			{
				const float x = 20.0f + i * 12.0f;
				const float y = 20.0f + j * 12.0f;
				ProbeTriangle triangle;
				triangle.A = Vector4(x, y, 40.0f);
				triangle.B = Vector4(x + 10.0f, y, 40.0f);
				triangle.C = Vector4(x, y + 10.0f, 40.0f);
				triangles.push_back(triangle);
				std::swap(triangle.B, triangle.C);
				triangle.B = Vector4(x + 10.0f, y + 10.0f, 40.0f);
				triangles.push_back(triangle);
			}
		return triangles;
	}

	ProbePlacementSettings MakePlacementSettings()
	{
		ProbePlacementSettings settings;
		settings.BoundsMin = Vector4(0.0f, 0.0f, 0.0f);
		settings.BoundsMax = Vector4(2700.0f, 900.0f, 900.0f);
		settings.MinSpacing = 100.0f;
		settings.MaxSpacing = 900.0f;
		return settings;
	}

	void TestAdaptivePlacement()
	{
		const ProbePlacementSettings settings = MakePlacementSettings();
		const std::vector<ProbeTriangle> triangles = MakePlacementGeometry();
		const ProbePlacementResult placement = BuildProbePlacement(settings, triangles);
		CHECK(placement);
		if (!placement)
		{
			std::cerr << placement.Error << std::endl;
			return;
		}
		CHECK(placement.LevelCount == 3);
		CHECK(!placement.Bricks.empty());
		CHECK(placement.UniqueProbes.size() < placement.Bricks.size() * 64);
		bool foundFine = false;
		bool foundCoarse = false;
		for (const ProbeBrick &brick : placement.Bricks)
		{
			foundFine = foundFine || brick.Level == 0;
			foundCoarse = foundCoarse || brick.Level == 1;
			CHECK(brick.AtlasTile < placement.Bricks.size());
			std::int32_t alignment = 3;
			for (std::uint32_t level = 0; level < brick.Level; ++level)
				alignment *= 3;
			CHECK((brick.Origin.X - placement.GlobalOrigin.X) % alignment == 0);
			CHECK((brick.Origin.Y - placement.GlobalOrigin.Y) % alignment == 0);
			CHECK((brick.Origin.Z - placement.GlobalOrigin.Z) % alignment == 0);
		}
		CHECK(foundFine && foundCoarse);
		ProbeLookupResult lookup;
		CHECK(LookupProbeBrick(placement, Vector4(70.0f, 70.0f, 40.0f), lookup));
		CHECK(lookup.Level == 0);
		CHECK(LookupProbeBrick(placement, Vector4(2400.0f, 800.0f, 800.0f), lookup));
		CHECK(lookup.Level > 0);
		CHECK(!LookupProbeBrick(placement, Vector4(-1.0f, 0.0f, 0.0f), lookup));

		const ProbePlacementResult preview = BuildProbePlacement(settings, triangles);
		CHECK(preview.Bricks.size() == placement.Bricks.size());
		CHECK(preview.UniqueProbes == placement.UniqueProbes);
		for (std::size_t i = 0; i < placement.Bricks.size(); ++i)
		{
			CHECK(preview.Bricks[i].Origin == placement.Bricks[i].Origin);
			CHECK(preview.Bricks[i].Level == placement.Bricks[i].Level);
			CHECK(preview.Bricks[i].AtlasTile == placement.Bricks[i].AtlasTile);
		}
	}

	void TestPlacementBoundsAndLimits()
	{
		ProbePlacementSettings settings = MakePlacementSettings();
		settings.MinSpacing = 100.0f;
		settings.MaxSpacing = 100.0f;
		const ProbePlacementResult minimum = BuildProbePlacement(settings, {});
		CHECK(minimum);
		for (const ProbeBrick &brick : minimum.Bricks)
			CHECK(brick.Level == 0);
		CHECK(minimum.UniqueProbes.size() < minimum.Bricks.size() * 64);

		settings = MakePlacementSettings();
		settings.BoundsMin = Vector4(-900.0f, -450.0f, -1800.0f);
		settings.BoundsMax = Vector4(900.0f, 450.0f, 1800.0f);
		const ProbePlacementResult transformed = BuildProbePlacement(settings, MakePlacementGeometry());
		CHECK(transformed);
		ProbeLookupResult lookup;
		for (int z = 0; z <= 6; ++z)
			for (int y = 0; y <= 2; ++y)
				for (int x = 0; x <= 6; ++x)
				{
					const Vector4 point = transformed.BoundsMin + Vector4(x * 300.0f, y * 450.0f, z * 600.0f);
					CHECK(LookupProbeBrick(transformed, point, lookup));
					CHECK(lookup.Local.x >= -1e-4f && lookup.Local.x <= 3.0001f);
					CHECK(lookup.Local.y >= -1e-4f && lookup.Local.y <= 3.0001f);
					CHECK(lookup.Local.z >= -1e-4f && lookup.Local.z <= 3.0001f);
				}

		settings = MakePlacementSettings();
		settings.MaxBrickCount = 1;
		const ProbePlacementResult limited = BuildProbePlacement(settings, MakePlacementGeometry());
		CHECK(!limited);
		CHECK(limited.Error.find("increase minimum spacing") != std::string::npos);
		settings = MakePlacementSettings();
		settings.MaxIndirectionDimension = 1;
		CHECK(!BuildProbePlacement(settings, {}));
		settings.MinSpacing = 0.0f;
		CHECK(!BuildProbePlacement(settings, {}));
	}

	void TestIndirectionAgainstDirectTraversal()
	{
		const ProbePlacementResult placement = BuildProbePlacement(MakePlacementSettings(), MakePlacementGeometry());
		CHECK(placement);
		if (!placement)
			return;
		CHECK(placement.AtlasTiles[0] * placement.AtlasTiles[1] * placement.AtlasTiles[2] >= placement.Bricks.size());
		for (int z = 0; z < 9; ++z)
			for (int y = 0; y < 9; y += 2)
				for (int x = 0; x < 27; x += 2)
				{
					const Vector4 point(x * 100.0f + 1.0f, y * 100.0f + 1.0f, z * 100.0f + 1.0f);
					ProbeLookupResult lookup;
					CHECK(LookupProbeBrick(placement, point, lookup));
					const ProbeBrick &brick = placement.Bricks[lookup.BrickIndex];
					std::int32_t stride = 1;
					for (std::uint32_t level = 0; level < brick.Level; ++level)
						stride *= 3;
					const Vector4 grid = point / placement.MinSpacing;
					CHECK(grid.x >= brick.Origin.X && grid.x <= brick.Origin.X + 3 * stride);
					CHECK(grid.y >= brick.Origin.Y && grid.y <= brick.Origin.Y + 3 * stride);
					CHECK(grid.z >= brick.Origin.Z && grid.z <= brick.Origin.Z + 3 * stride);
					CHECK(lookup.Local.x >= 0.0f && lookup.Local.x <= 3.0f);
					CHECK(lookup.Local.y >= 0.0f && lookup.Local.y <= 3.0f);
					CHECK(lookup.Local.z >= 0.0f && lookup.Local.z <= 3.0f);
				}
	}

	void TestFiniteOutput()
	{
		SH9RGB rgb;
		rgb.Coefficients[0] = Vector4(-1.0f, std::numeric_limits<float>::quiet_NaN(),
			std::numeric_limits<float>::infinity(), 0.0f);
		const Vector4 value = SH9EvaluateDiffuse(rgb, Vector4::YAxis);
		CHECK(std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z));
		CHECK(value.x == 0.0f && value.y == 0.0f && value.z == 0.0f);
		CHECK(SH9EvaluateDiffuse(SH9RGB{}, Vector4(0.0f, 0.0f, 0.0f)) == Vector4(0.0f, 0.0f, 0.0f));

		SH9Scalar scalar;
		scalar.Coefficients[0] = std::numeric_limits<float>::quiet_NaN();
		CHECK(SH9EvaluateScalar(scalar, Vector4::YAxis) == 0.0f);
	}
	ProbeVolumeData MakeProbeAsset()
	{
		ProbeVolumeData data;
		ProbePlacementSettings settings;
		settings.BoundsMin = Vector4(0.0f, 0.0f, 0.0f);
		settings.BoundsMax = Vector4(300.0f, 300.0f, 300.0f);
		settings.MinSpacing = 100.0f;
		settings.MaxSpacing = 100.0f;
		data.Placement = BuildProbePlacement(settings, {});
		data.Settings.Samples = 32;
		data.Settings.Bounces = 2;
		data.Settings.DilationIterations = 1;
		data.Settings.NormalBias = 20.0f;
		data.Settings.SkyOcclusion = true;
		const std::size_t count = data.Placement.UniqueProbes.size();
		data.StaticSH.resize(count);
		data.OriginalValidity.assign(count, 1.0f);
		data.SkyVisibility.resize(count);
		for (std::size_t i = 0; i < count; ++i)
		{
			for (int coefficient = 0; coefficient < 9; ++coefficient)
			{
				data.StaticSH[i].Coefficients[coefficient] = Vector4(i * 0.01f, coefficient * 0.25f, -coefficient * 0.5f, 0.0f);
				data.SkyVisibility[i].Coefficients[coefficient] = i * 0.001f + coefficient * 0.01f;
			}
		}
		data.OriginalValidity[0] = 0.0f;
		data.InvalidProbeCount = 1;
		for (std::size_t i = 0; i < data.Fingerprints.size(); ++i)
			data.Fingerprints[i] = std::string(39, '0') + static_cast<char>('1' + i);
		return data;
	}

	std::vector<unsigned char> ReadBytes(const std::filesystem::path &path)
	{
		std::ifstream input(path, std::ios::binary);
		return std::vector<unsigned char>(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
	}

	void TestProbeVolumeCodec()
	{
		ProbeVolumeData data = MakeProbeAsset();
		CHECK(data.Placement);
		std::vector<unsigned char> bytes;
		std::string error;
		CHECK(EncodeProbeVolume(data, bytes, error));
		CHECK(!bytes.empty());
		CHECK(data.ContentHash.size() == 40);
		ProbeVolumeData decoded;
		CHECK(DecodeProbeVolume(bytes, decoded, error));
		CHECK(decoded.ContentHash == data.ContentHash);
		CHECK(decoded.Placement.UniqueProbes == data.Placement.UniqueProbes);
		CHECK(decoded.Placement.Bricks.size() == data.Placement.Bricks.size());
		CHECK(decoded.Placement.Indirection.size() == data.Placement.Indirection.size());
		CHECK(decoded.StaticSH.size() == data.StaticSH.size());
		CHECK(decoded.StaticSH[3].Coefficients[8].y == data.StaticSH[3].Coefficients[8].y);
		CHECK(decoded.SkyVisibility[4].Coefficients[7] == data.SkyVisibility[4].Coefficients[7]);
		CHECK(decoded.Fingerprints == data.Fingerprints);
		CHECK(decoded.InvalidProbeCount == 1);

		std::vector<unsigned char> second;
		CHECK(EncodeProbeVolume(data, second, error));
		CHECK(second == bytes);
		for (std::size_t size = 0; size < bytes.size(); size += 37)
		{
			std::vector<unsigned char> truncated(bytes.begin(), bytes.begin() + size);
			CHECK(!DecodeProbeVolume(truncated, decoded, error));
		}
		std::vector<unsigned char> corrupt = bytes;
		corrupt[4] = 99;
		CHECK(!DecodeProbeVolume(corrupt, decoded, error));
		corrupt = bytes;
		corrupt.back() ^= 0x5a;
		CHECK(!DecodeProbeVolume(corrupt, decoded, error));

		ProbeVolumeData invalid = MakeProbeAsset();
		invalid.Placement.Indirection[0].AtlasTile = 999;
		CHECK(!EncodeProbeVolume(invalid, corrupt, error));
		invalid = MakeProbeAsset();
		invalid.StaticSH[0].Coefficients[0].x = std::numeric_limits<float>::quiet_NaN();
		CHECK(!EncodeProbeVolume(invalid, corrupt, error));
	}

	void TestProbeVolumeAtomicWrite()
	{
		const auto unique = std::chrono::high_resolution_clock::now().time_since_epoch().count();
		const std::filesystem::path directory = std::filesystem::temp_directory_path()
			/ ("fury_apv_tests_" + std::to_string(unique));
		std::filesystem::create_directories(directory);
		const std::filesystem::path target = directory / "volume.apv";
		ProbeVolumeData data = MakeProbeAsset();
		std::string error;
		CHECK(WriteProbeVolumeAtomic(target.string(), data, error));
		data.StaticSH[0].Coefficients[0].x = 7.0f;
		CHECK(WriteProbeVolumeAtomic(target.string(), data, error));
		const std::vector<unsigned char> previous = ReadBytes(target);
		CHECK(!previous.empty());

		ProbeVolumeData invalid = data;
		invalid.OriginalValidity[0] = 2.0f;
		CHECK(!WriteProbeVolumeAtomic(target.string(), invalid, error));
		CHECK(ReadBytes(target) == previous);
		int cancellationChecks = 0;
		auto cancel = [&]() { return ++cancellationChecks > 1; };
		CHECK(!WriteProbeVolumeAtomic(target.string(), data, error, cancel));
		CHECK(cancellationChecks >= 2);
		CHECK(ReadBytes(target) == previous);
		CHECK(std::filesystem::file_size(target) == previous.size());
		CHECK(!WriteProbeVolumeAtomic((target / "child.apv").string(), data, error));
		CHECK(ReadBytes(target) == previous);
		std::filesystem::remove_all(directory);
	}
	ProbeVolumeBakeSettings MakeTraceSettings()
	{
		ProbeVolumeBakeSettings settings;
		settings.Samples = 256;
		settings.Bounces = 1;
		settings.DilationIterations = 0;
		settings.SkyOcclusion = true;
		return settings;
	}

	void AddQuad(ProbeSnapshot &snapshot, const Vector4 &a, const Vector4 &b, const Vector4 &c,
		const Vector4 &d, std::uint32_t material = 0)
	{
		ProbeTriangle first;
		first.A = a;
		first.B = b;
		first.C = c;
		first.Material = material;
		snapshot.Triangles.push_back(first);
		ProbeTriangle second = first;
		second.B = c;
		second.C = d;
		snapshot.Triangles.push_back(second);
	}

	ProbeSnapshot MakePlaneSnapshot()
	{
		ProbeSnapshot snapshot;
		snapshot.Materials.resize(1);
		AddQuad(snapshot, Vector4(-1000.0f, -1000.0f, -100.0f), Vector4(1000.0f, -1000.0f, -100.0f),
			Vector4(1000.0f, 1000.0f, -100.0f), Vector4(-1000.0f, 1000.0f, -100.0f));
		return snapshot;
	}

	ProbeSnapshot MakeClosedBoxSnapshot()
	{
		ProbeSnapshot snapshot;
		snapshot.Materials.resize(1);
		AddQuad(snapshot, Vector4(-400, -400, 400), Vector4(400, -400, 400), Vector4(400, 400, 400), Vector4(-400, 400, 400));
		AddQuad(snapshot, Vector4(400, -400, -400), Vector4(-400, -400, -400), Vector4(-400, 400, -400), Vector4(400, 400, -400));
		AddQuad(snapshot, Vector4(400, -400, 400), Vector4(400, -400, -400), Vector4(400, 400, -400), Vector4(400, 400, 400));
		AddQuad(snapshot, Vector4(-400, -400, -400), Vector4(-400, -400, 400), Vector4(-400, 400, 400), Vector4(-400, 400, -400));
		AddQuad(snapshot, Vector4(-400, 400, 400), Vector4(400, 400, 400), Vector4(400, 400, -400), Vector4(-400, 400, -400));
		AddQuad(snapshot, Vector4(-400, -400, -400), Vector4(400, -400, -400), Vector4(400, -400, 400), Vector4(-400, -400, 400));
		return snapshot;
	}

	void TestProbeTraceDeterminismAndSky()
	{
		const ProbePlacementResult placement = MakeProbeAsset().Placement;
		const ProbeVolumeBakeSettings settings = MakeTraceSettings();
		ProbeSnapshot empty;
		ProbeVolumeData single;
		ProbeVolumeData multiple;
		std::string error;
		std::atomic<std::uint32_t> progress{ 0 };
		CHECK(TraceProbeVolume(empty, placement, settings, 1, single, &progress, nullptr, error));
		CHECK(progress == placement.UniqueProbes.size());
		CHECK(TraceProbeVolume(empty, placement, settings, 4, multiple, nullptr, nullptr, error));
		CHECK(single.ContentHash == multiple.ContentHash);
		for (std::size_t i = 0; i < placement.UniqueProbes.size(); ++i)
		{
			CHECK(Near(SH9EvaluateScalar(single.SkyVisibility[i], Vector4::XAxis), 1.0f, 5e-2f));
			CHECK(Near(SH9EvaluateScalar(multiple.SkyVisibility[i], Vector4::ZAxis), 1.0f, 5e-2f));
			for (int coefficient = 0; coefficient < 9; ++coefficient)
			{
				CHECK(single.StaticSH[i].Coefficients[coefficient] == Vector4(0.0f, 0.0f, 0.0f));
				CHECK(single.StaticSH[i].Coefficients[coefficient] == multiple.StaticSH[i].Coefficients[coefficient]);
			}
		}
		std::atomic<bool> cancelled{ true };
		ProbeVolumeData discarded;
		CHECK(!TraceProbeVolume(empty, placement, settings, 2, discarded, nullptr, &cancelled, error));
		CHECK(discarded.StaticSH.empty());

		ProbeVolumeData enclosed;
		CHECK(TraceProbeVolume(MakeClosedBoxSnapshot(), placement, settings, 4, enclosed, nullptr, nullptr, error));
		for (std::size_t i = 0; i < placement.UniqueProbes.size(); ++i)
		{
			CHECK(enclosed.OriginalValidity[i] == 0.0f);
			CHECK(Near(SH9EvaluateScalar(enclosed.SkyVisibility[i], Vector4::YAxis), 0.0f));
		}
	}

	void TestProbeTraceLighting()
	{
		const ProbePlacementResult placement = MakeProbeAsset().Placement;
		const ProbeVolumeBakeSettings settings = MakeTraceSettings();
		std::string error;
		ProbeSnapshot emissive = MakePlaneSnapshot();
		emissive.Materials[0].Emissive = Vector4(1.0f, 0.5f, 0.25f, 0.0f);
		ProbeVolumeData emissiveResult;
		CHECK(TraceProbeVolume(emissive, placement, settings, 4, emissiveResult, nullptr, nullptr, error));
		bool hasEmission = false;
		for (const SH9RGB &sh : emissiveResult.StaticSH)
			for (const Vector4 &coefficient : sh.Coefficients)
				hasEmission = hasEmission || coefficient.x > 0.0f;
		CHECK(hasEmission);

		ProbeSnapshot direct = MakePlaneSnapshot();
		direct.Materials[0].Diffuse = Vector4(1.0f, 0.1f, 0.05f, 0.0f);
		ProbeLightRecord light;
		light.Type = LightType::DIRECTIONAL;
		light.Direction = Vector4::NegZAxis;
		light.Intensity = 2.0f;
		direct.Lights.push_back(light);
		ProbeVolumeData directResult;
		CHECK(TraceProbeVolume(direct, placement, settings, 4, directResult, nullptr, nullptr, error));
		bool hasDirect = false;
		for (const SH9RGB &sh : directResult.StaticSH)
			for (const Vector4 &coefficient : sh.Coefficients)
				hasDirect = hasDirect || coefficient.x > 0.0f;
		CHECK(hasDirect);

		ProbeSnapshot outsideCone = direct;
		outsideCone.Lights[0].Type = LightType::SPOT;
		outsideCone.Lights[0].Position = Vector4(0.0f, 0.0f, 100.0f);
		outsideCone.Lights[0].Direction = Vector4::ZAxis;
		outsideCone.Lights[0].EffectiveRadius = 1000.0f;
		ProbeVolumeData coneResult;
		CHECK(TraceProbeVolume(outsideCone, placement, settings, 4, coneResult, nullptr, nullptr, error));
		for (const SH9RGB &sh : coneResult.StaticSH)
			for (const Vector4 &coefficient : sh.Coefficients)
				CHECK(coefficient == Vector4(0.0f, 0.0f, 0.0f));

		ProbeSnapshot point = direct;
		point.Lights[0].Type = LightType::POINT;
		point.Lights[0].Position = Vector4(0.0f, 0.0f, 100.0f);
		point.Lights[0].EffectiveRadius = 200.0f;
		point.Lights[0].Falloff = 1.0f;
		ProbeVolumeData falloffResult;
		CHECK(TraceProbeVolume(point, placement, settings, 4, falloffResult, nullptr, nullptr, error));
		for (const SH9RGB &sh : falloffResult.StaticSH)
			for (const Vector4 &coefficient : sh.Coefficients)
				CHECK(coefficient == Vector4(0.0f, 0.0f, 0.0f));
	}
	std::size_t ProbeIndex(const ProbePlacementResult &placement, const ProbeKey &key)
	{
		for (std::size_t i = 0; i < placement.UniqueProbes.size(); ++i)
			if (placement.UniqueProbes[i] == key)
				return i;
		return placement.UniqueProbes.size();
	}

	void TestProbeTraceShadowAndBounce()
	{
		const ProbePlacementResult placement = MakeProbeAsset().Placement;
		const ProbeVolumeBakeSettings settings = MakeTraceSettings();
		const std::size_t center = ProbeIndex(placement, { 0, 0, 0 });
		CHECK(center < placement.UniqueProbes.size());
		ProbeSnapshot shadow;
		shadow.Materials.resize(2);
		shadow.Materials[0].Diffuse = Vector4(1.0f, 0.2f, 0.1f, 0.0f);
		shadow.Materials[1].Diffuse = Vector4(0.0f, 0.0f, 0.0f, 0.0f);
		AddQuad(shadow, Vector4(-100.0f, -1000.0f, -1000.0f), Vector4(-100.0f, 1000.0f, -1000.0f),
			Vector4(-100.0f, 1000.0f, 1000.0f), Vector4(-100.0f, -1000.0f, 1000.0f), 0);
		AddQuad(shadow, Vector4(100.0f, -1000.0f, -1000.0f), Vector4(100.0f, 1000.0f, -1000.0f),
			Vector4(100.0f, 1000.0f, 1000.0f), Vector4(100.0f, -1000.0f, 1000.0f), 1);
		ProbeLightRecord light;
		light.Type = LightType::DIRECTIONAL;
		light.Direction = Vector4::NegXAxis;
		light.Intensity = 2.0f;
		light.CastShadows = false;
		shadow.Lights.push_back(light);
		std::string error;
		ProbeVolumeData unshadowed;
		CHECK(TraceProbeVolume(shadow, placement, settings, 4, unshadowed, nullptr, nullptr, error));
		shadow.Lights[0].CastShadows = true;
		ProbeVolumeData shadowed;
		CHECK(TraceProbeVolume(shadow, placement, settings, 4, shadowed, nullptr, nullptr, error));
		CHECK(unshadowed.StaticSH[center].Coefficients[0].x > 0.01f);
		CHECK(shadowed.StaticSH[center].Coefficients[0].x < unshadowed.StaticSH[center].Coefficients[0].x * 0.05f);

		ProbeSnapshot bounce;
		bounce.Materials.resize(2);
		bounce.Materials[0].Diffuse = Vector4(1.0f, 0.05f, 0.02f, 0.0f);
		bounce.Materials[1].Diffuse = Vector4(1.0f, 1.0f, 1.0f, 0.0f);
		AddQuad(bounce, Vector4(-100.0f, -1000.0f, -1000.0f), Vector4(-100.0f, 1000.0f, -1000.0f),
			Vector4(-100.0f, 1000.0f, 1000.0f), Vector4(-100.0f, -1000.0f, 1000.0f), 0);
		AddQuad(bounce, Vector4(100.0f, -1000.0f, 1000.0f), Vector4(100.0f, 1000.0f, 1000.0f),
			Vector4(100.0f, 1000.0f, -1000.0f), Vector4(100.0f, -1000.0f, -1000.0f), 1);
		bounce.Lights.push_back(light);
		bounce.Lights[0].CastShadows = false;
		ProbeVolumeData oneBounce;
		ProbeVolumeData twoBounces;
		ProbeVolumeBakeSettings quality = settings;
		quality.Bounces = 1;
		CHECK(TraceProbeVolume(bounce, placement, quality, 4, oneBounce, nullptr, nullptr, error));
		quality.Bounces = 2;
		CHECK(TraceProbeVolume(bounce, placement, quality, 4, twoBounces, nullptr, nullptr, error));
		const float first = SH9EvaluateDiffuse(oneBounce.StaticSH[center], Vector4::XAxis).x;
		const float second = SH9EvaluateDiffuse(twoBounces.StaticSH[center], Vector4::XAxis).x;
		CHECK(second > first + 1e-4f);
	}

	void TestProbeTextureSampling()
	{
		auto texture = std::make_shared<ProbeTextureRecord>();
		texture->Width = 2;
		texture->Height = 2;
		texture->Channels = 3;
		texture->Pixels = {
			255, 0, 0, 0, 255, 0,
			0, 0, 255, 255, 255, 255
		};
		CHECK(SampleProbeTexture(*texture, 0.25f, 0.25f) == Vector4(1.0f, 0.0f, 0.0f));
		CHECK(SampleProbeTexture(*texture, 0.75f, 0.75f) == Vector4(1.0f, 1.0f, 1.0f));
		CHECK(SampleProbeTexture(*texture, 0.5f, 0.5f) == Vector4(0.5f, 0.5f, 0.5f));
		CHECK(SampleProbeTexture(*texture, -0.25f, -0.25f) == Vector4(1.0f, 1.0f, 1.0f));
		texture->Wrap = WrapMode::CLAMP_TO_EDGE;
		CHECK(SampleProbeTexture(*texture, -0.25f, -0.25f) == Vector4(1.0f, 0.0f, 0.0f));

		ProbeMaterialRecord material;
		material.Diffuse = Vector4(0.5f, 0.5f, 0.5f, 1.0f);
		material.DiffuseTexture = texture;
		ProbeTriangle triangle;
		triangle.UV = { 0.25f, 0.25f, 0.75f, 0.25f, 0.25f, 0.75f };
		CHECK(SampleProbeDiffuse(material, triangle, 0.0f, 0.0f) == Vector4(0.5f, 0.0f, 0.0f, 1.0f));
		CHECK(SampleProbeDiffuse(material, triangle, 1.0f, 0.0f) == Vector4(0.0f, 0.5f, 0.0f, 1.0f));
		CHECK(SampleProbeDiffuse(material, triangle, 0.0f, 1.0f) == Vector4(0.0f, 0.0f, 0.5f, 1.0f));

		texture->Width = 1;
		texture->Height = 1;
		texture->Pixels = { 128, 128, 128 };
		texture->SRGB = true;
		const Vector4 linear = SampleProbeTexture(*texture, 0.5f, 0.5f);
		CHECK(Near(linear.x, 0.2158605f, 1e-5f));
		CHECK(Near(linear.y, linear.x, 1e-7f));
		CHECK(Near(linear.z, linear.x, 1e-7f));
	}

	void TestDilationAndSeams()
	{
		ProbeVolumeData data = MakeProbeAsset();
		data.Settings.DilationIterations = 2;
		for (std::size_t i = 0; i < data.StaticSH.size(); ++i)
		{
			data.StaticSH[i] = SH9RGB{};
			data.OriginalValidity[i] = 0.0f;
		}
		data.OriginalValidity[0] = 1.0f;
		data.StaticSH[0].Coefficients[0] = Vector4(2.0f, 0.0f, 0.0f, 0.0f);
		DilateProbeVolume(data);
		const std::size_t second = ProbeIndex(data.Placement, { 2, 0, 0 });
		const std::size_t third = ProbeIndex(data.Placement, { 3, 0, 0 });
		CHECK(data.StaticSH[second].Coefficients[0].x > 0.0f);
		CHECK(data.StaticSH[third].Coefficients[0].x == 0.0f);
		CHECK(data.OriginalValidity[second] == 0.0f);
		CHECK(data.OriginalValidity[0] == 1.0f);
		CHECK(data.StaticSH[0].Coefficients[0].x == 2.0f);

		ProbeVolumeData seams = MakeProbeAsset();
		seams.Placement = BuildProbePlacement(MakePlacementSettings(), MakePlacementGeometry());
		seams.StaticSH.resize(seams.Placement.UniqueProbes.size());
		seams.OriginalValidity.assign(seams.Placement.UniqueProbes.size(), 1.0f);
		seams.SkyVisibility.clear();
		seams.Settings.SkyOcclusion = false;
		for (std::size_t i = 0; i < seams.StaticSH.size(); ++i)
		{
			const ProbeKey &key = seams.Placement.UniqueProbes[i];
			seams.StaticSH[i].Coefficients[0] = Vector4(static_cast<float>(key.X), 0.0f, 0.0f, 0.0f);
		}
		const ProbeBrick *fine = nullptr;
		for (const ProbeBrick &brick : seams.Placement.Bricks)
			if (brick.Level == 0)
			{
				fine = &brick;
				break;
			}
		CHECK(fine != nullptr);
		const ProbeKey boundary = fine->Origin;
		const std::size_t boundaryIndex = ProbeIndex(seams.Placement, boundary);
		seams.StaticSH[boundaryIndex].Coefficients[0].x = 0.0f;
		InitializeProbeSeams(seams);
		CHECK(Near(seams.StaticSH[boundaryIndex].Coefficients[0].x, static_cast<float>(boundary.X)));
	}
}

int main()
{
	TestBasisOrderAndAxes();
	TestConstantEnvironment();
	TestDirectionalDiffuse();
	TestFiniteOutput();
	TestBVHKnownRays();
	TestBVHAgainstBruteForce();
	TestAdaptivePlacement();
	TestPlacementBoundsAndLimits();
	TestIndirectionAgainstDirectTraversal();
	TestProbeVolumeCodec();
	TestProbeVolumeAtomicWrite();
	TestProbeTraceDeterminismAndSky();
	TestProbeTraceLighting();
	TestProbeTraceShadowAndBounce();
	TestProbeTextureSampling();
	TestDilationAndSeams();
	return failures == 0 ? 0 : 1;
}
