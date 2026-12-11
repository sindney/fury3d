#include "Fury/ProbeTracer.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <thread>
#include <vector>

#include "Fury/HashUtil.h"

namespace fury
{
	namespace
	{
		constexpr float kPi = 3.14159265358979323846f;
		constexpr std::uint64_t kFnvOffset = 0xcbf29ce484222325ULL;
		constexpr std::uint64_t kFnvPrime = 0x100000001b3ULL;

		void Absorb(std::uint64_t &hash, std::uint64_t value)
		{
			for (int i = 0; i < 8; ++i)
			{
				hash ^= static_cast<unsigned char>(value >> (i * 8));
				hash *= kFnvPrime;
			}
		}

		float UnitFloat(std::uint64_t value)
		{
			value ^= value >> 30;
			value *= 0xbf58476d1ce4e5b9ULL;
			value ^= value >> 27;
			value *= 0x94d049bb133111ebULL;
			value ^= value >> 31;
			return static_cast<float>((value >> 40) & 0xffffffu) / 16777216.0f;
		}

		Vector4 UniformDirection(std::uint32_t index, std::uint32_t count, std::uint64_t seed)
		{
			const float sequence = (index + 0.5f) / count;
			const float u = sequence + UnitFloat(seed);
			const float v = index * 0.6180339887498949f + UnitFloat(seed ^ 0x9e3779b97f4a7c15ULL);
			const float z = 1.0f - 2.0f * (u - std::floor(u));
			const float phi = kPi * 2.0f * (v - std::floor(v));
			const float radius = std::sqrt(std::max(0.0f, 1.0f - z * z));
			return Vector4(std::cos(phi) * radius, std::sin(phi) * radius, z, 0.0f);
		}

		Vector4 CosineDirection(std::uint32_t index, std::uint64_t seed, const Vector4 &normal)
		{
			const float u = index * 0.6180339887498949f + UnitFloat(seed);
			const float v = index * 0.4142135623730951f + UnitFloat(seed ^ 0xd1b54a32d192ed03ULL);
			const float radius = std::sqrt(u - std::floor(u));
			const float phi = kPi * 2.0f * (v - std::floor(v));
			const float z = std::sqrt(std::max(0.0f, 1.0f - radius * radius));
			Vector4 tangent = std::abs(normal.z) < 0.9f ? Vector4::ZAxis : Vector4::YAxis;
			tangent = tangent - normal * (normal * tangent);
			tangent.Normalize();
			const Vector4 bitangent = normal.CrossProduct(tangent).Normalized();
			return (tangent * (std::cos(phi) * radius) + bitangent * (std::sin(phi) * radius) + normal * z).Normalized();
		}

		std::uint64_t ProbeSeed(const ProbeKey &key, const ProbeVolumeBakeSettings &settings)
		{
			std::uint64_t seed = kFnvOffset;
			Absorb(seed, static_cast<std::uint32_t>(key.X));
			Absorb(seed, static_cast<std::uint32_t>(key.Y));
			Absorb(seed, static_cast<std::uint32_t>(key.Z));
			Absorb(seed, settings.Samples);
			Absorb(seed, settings.Bounces);
			return seed;
		}

		Vector4 SafeRadiance(const Vector4 &value)
		{
			auto channel = [](float v) { return std::isfinite(v) ? std::max(0.0f, v) : 0.0f; };
			return Vector4(channel(value.x), channel(value.y), channel(value.z), 0.0f);
		}

		class Tracer
		{
		public:
			Tracer(const ProbeSnapshot &snapshot, const ProbePlacementResult &placement,
				const ProbeVolumeBakeSettings &settings, std::atomic<bool> *cancelled)
				: m_Snapshot(snapshot), m_Settings(settings), m_Cancelled(cancelled)
			{
				m_BVH.Build(snapshot.Triangles);
			}

			bool Valid() const { return m_BVH.GetTriangles().size() == m_Snapshot.Triangles.size(); }

			Vector4 TraceRadiance(const Vector4 &origin, const Vector4 &direction, std::uint32_t depth,
				std::uint64_t seed) const
			{
				if (m_Cancelled != nullptr && m_Cancelled->load(std::memory_order_relaxed))
					return Vector4(0.0f, 0.0f, 0.0f, 0.0f);
				ProbeRay ray;
				ray.Origin = origin;
				ray.Direction = direction;
				ProbeHit hit;
				if (!m_BVH.ClosestHit(ray, hit))
					return Vector4(0.0f, 0.0f, 0.0f, 0.0f);
				const ProbeMaterialRecord &material = hit.Material < m_Snapshot.Materials.size()
					? m_Snapshot.Materials[hit.Material] : m_Snapshot.Materials.empty()
						? m_EmptyMaterial : m_Snapshot.Materials.front();
				Vector4 normal = hit.Normal;
				if ((normal * direction) > 0.0f)
					normal = -normal;
				const Vector4 diffuse = hit.TriangleIndex < m_Snapshot.Triangles.size()
					? SampleProbeDiffuse(material, m_Snapshot.Triangles[hit.TriangleIndex], hit.U, hit.V) : material.Diffuse;
				Vector4 result = material.Emissive;
				if (depth >= m_Settings.Bounces)
					return SafeRadiance(result);

				const Vector4 position = hit.Position + normal * 0.01f;
				for (const ProbeLightRecord &light : m_Snapshot.Lights)
				{
					Vector4 toLight = -light.Direction;
					float attenuation = 1.0f;
					float maxDistance = std::numeric_limits<float>::infinity();
					if (light.Type != LightType::DIRECTIONAL)
					{
						const Vector4 delta = light.Position - position;
						const float distance = delta.Length();
						if (distance <= 1e-5f || (light.EffectiveRadius > 0.0f && distance > light.EffectiveRadius))
							continue;
						toLight = delta / distance;
						attenuation = light.EffectiveRadius > 0.0f
							? std::pow(std::max(0.0f, 1.0f - distance / light.EffectiveRadius), light.Falloff + 1.0f) : 1.0f;
						maxDistance = std::max(ProbeRayEpsilon, distance - 0.02f);
						if (light.Type == LightType::SPOT)
						{
							const float halfInner = light.InnerAngle * 0.5f;
							const float halfOuter = light.OutterAngle * 0.5f;
							const float theta = std::acos(std::max(-1.0f, std::min(1.0f, (-light.Direction) * toLight)));
							const float cone = theta < halfInner ? 1.0f
								: (theta < halfOuter && halfOuter > halfInner ? (halfOuter - theta) / (halfOuter - halfInner) : 0.0f);
							attenuation *= cone;
						}
					}
					const float ndotl = std::max(0.0f, normal * toLight);
					if (ndotl <= 0.0f || attenuation <= 0.0f)
						continue;
					if (light.CastShadows)
					{
						ProbeRay shadow;
						shadow.Origin = position;
						shadow.Direction = toLight;
						shadow.MaxDistance = maxDistance;
						if (m_BVH.AnyHit(shadow))
							continue;
					}
					const float weight = ndotl * attenuation * light.Intensity / kPi;
					result.x += diffuse.x * light.Tint.r * weight;
					result.y += diffuse.y * light.Tint.g * weight;
					result.z += diffuse.z * light.Tint.b * weight;
				}

				if (depth + 1 < m_Settings.Bounces)
				{
					const Vector4 next = CosineDirection(static_cast<std::uint32_t>(seed & 0xffffu), seed, normal);
					const Vector4 incoming = TraceRadiance(position, next, depth + 1, seed * 6364136223846793005ULL + 1);
					result.x += diffuse.x * incoming.x;
					result.y += diffuse.y * incoming.y;
					result.z += diffuse.z * incoming.z;
				}
				return SafeRadiance(result);
			}

			void BakeProbe(const ProbeKey &key, SH9RGB &staticSH, SH9Scalar &skySH,
				float skyWeight, bool skyEnabled) const
			{
				const Vector4 position(key.X * m_MinSpacing, key.Y * m_MinSpacing, key.Z * m_MinSpacing, 0.0f);
				const std::uint64_t seed = ProbeSeed(key, m_Settings);
				for (std::uint32_t sample = 0; sample < m_Settings.Samples; ++sample)
				{
					if (m_Cancelled != nullptr && m_Cancelled->load(std::memory_order_relaxed))
						return;
					const Vector4 direction = UniformDirection(sample, m_Settings.Samples, seed);
					const SH9Basis basis = SH9EvaluateBasis(direction);
					const Vector4 radiance = TraceRadiance(position, direction, 0, seed + sample * 0x9e3779b9ULL);
					SH9Accumulate(staticSH, basis, radiance * (4.0f * kPi / m_Settings.Samples));
					if (skyEnabled)
					{
						ProbeRay skyRay;
						skyRay.Origin = position;
						skyRay.Direction = direction;
						SH9Accumulate(skySH, basis, m_BVH.AnyHit(skyRay) ? 0.0f : skyWeight);
					}
				}
			}

			float ClassifyValidity(const ProbeKey &key, float minSpacing) const
			{
				const Vector4 position(key.X * minSpacing, key.Y * minSpacing, key.Z * minSpacing, 0.0f);
				int backfaces = 0;
				for (int axis = 0; axis < 3; ++axis)
					for (int sign = -1; sign <= 1; sign += 2)
					{
						ProbeRay ray;
						ray.Origin = position;
						ray.Direction = Vector4(axis == 0 ? static_cast<float>(sign) : 0.0f,
							axis == 1 ? static_cast<float>(sign) : 0.0f,
							axis == 2 ? static_cast<float>(sign) : 0.0f, 0.0f);
						ray.MaxDistance = std::numeric_limits<float>::infinity();
						ProbeHit hit;
						if (m_BVH.ClosestHit(ray, hit))
						{
							backfaces += !hit.FrontFace ? 1 : 0;
							if (!hit.FrontFace && hit.Distance < ProbeRayEpsilon * 4.0f)
								return 0.0f;
						}
					}
				return backfaces >= 4 ? 0.0f : 1.0f;
			}

			void SetMinSpacing(float value) { m_MinSpacing = value; }

		private:
			const ProbeSnapshot &m_Snapshot;
			const ProbeVolumeBakeSettings &m_Settings;
			std::atomic<bool> *m_Cancelled = nullptr;
			ProbeBVH m_BVH;
			ProbeMaterialRecord m_EmptyMaterial;
			float m_MinSpacing = 100.0f;
		};

		std::string Hash64(std::uint64_t value)
		{
			return HashUtil::Sha1Hex(&value, sizeof(value));
		}

		std::uint32_t Pow3(std::uint32_t level)
		{
			std::uint32_t value = 1;
			for (std::uint32_t i = 0; i < level; ++i)
				value *= 3;
			return value;
		}

		void Dilate(ProbeVolumeData &data)
		{
			const std::size_t count = data.Placement.UniqueProbes.size();
			std::map<ProbeKey, std::uint32_t> indices;
			std::vector<std::uint32_t> levels(count, std::numeric_limits<std::uint32_t>::max());
			for (std::size_t i = 0; i < count; ++i)
				indices[data.Placement.UniqueProbes[i]] = static_cast<std::uint32_t>(i);
			for (const ProbeBrick &brick : data.Placement.Bricks)
			{
				const std::int32_t stride = static_cast<std::int32_t>(Pow3(brick.Level));
				for (std::int32_t z = 0; z < 4; ++z)
					for (std::int32_t y = 0; y < 4; ++y)
						for (std::int32_t x = 0; x < 4; ++x)
						{
							const ProbeKey key{ brick.Origin.X + x * stride, brick.Origin.Y + y * stride, brick.Origin.Z + z * stride };
							const std::uint32_t index = indices[key];
							levels[index] = std::min(levels[index], brick.Level);
						}
			}
			std::vector<float> workingValidity = data.OriginalValidity;
			for (std::uint32_t iteration = 0; iteration < data.Settings.DilationIterations; ++iteration)
			{
				const std::vector<SH9RGB> previousSH = data.StaticSH;
				const std::vector<SH9Scalar> previousSky = data.SkyVisibility;
				const std::vector<float> previousValidity = workingValidity;
				for (std::size_t i = 0; i < count; ++i)
				{
					if (previousValidity[i] >= 0.5f)
						continue;
					const ProbeKey key = data.Placement.UniqueProbes[i];
					const std::int32_t stride = static_cast<std::int32_t>(Pow3(levels[i]));
					unsigned int validNeighbors = 0;
					SH9RGB sh;
					SH9Scalar sky;
					for (int axis = 0; axis < 3; ++axis)
						for (int sign = -1; sign <= 1; sign += 2)
						{
							ProbeKey neighbor = key;
							(axis == 0 ? neighbor.X : (axis == 1 ? neighbor.Y : neighbor.Z)) += sign * stride;
							auto found = indices.find(neighbor);
							if (found == indices.end() || levels[found->second] != levels[i]
								|| previousValidity[found->second] < 0.5f)
								continue;
							const SH9RGB &source = previousSH[found->second];
							for (int coefficient = 0; coefficient < 9; ++coefficient)
								sh.Coefficients[coefficient] = sh.Coefficients[coefficient] + source.Coefficients[coefficient];
							if (data.Settings.SkyOcclusion)
								for (int coefficient = 0; coefficient < 9; ++coefficient)
									sky.Coefficients[coefficient] += previousSky[found->second].Coefficients[coefficient];
							++validNeighbors;
						}
					if (validNeighbors == 0)
						continue;
					for (Vector4 &coefficient : sh.Coefficients)
						coefficient = coefficient / validNeighbors;
					data.StaticSH[i] = sh;
					workingValidity[i] = 1.0f;
					if (data.Settings.SkyOcclusion)
					{
						for (float &coefficient : sky.Coefficients)
							coefficient /= validNeighbors;
						data.SkyVisibility[i] = sky;
					}
				}
			}
		}

		bool SampleBrick(const ProbeVolumeData &data, const ProbeBrick &brick, const ProbeKey &position,
			const std::map<ProbeKey, std::uint32_t> &indices, SH9RGB &sh, SH9Scalar &sky, float &validity)
		{
			const int stride = static_cast<int>(Pow3(brick.Level));
			const float x = static_cast<float>(position.X - brick.Origin.X) / stride;
			const float y = static_cast<float>(position.Y - brick.Origin.Y) / stride;
			const float z = static_cast<float>(position.Z - brick.Origin.Z) / stride;
			if (x < 0.0f || y < 0.0f || z < 0.0f || x > 3.0f || y > 3.0f || z > 3.0f)
				return false;
			const int ix = std::min(2, static_cast<int>(std::floor(x)));
			const int iy = std::min(2, static_cast<int>(std::floor(y)));
			const int iz = std::min(2, static_cast<int>(std::floor(z)));
			const float fx = x - ix;
			const float fy = y - iy;
			const float fz = z - iz;
			sh = SH9RGB{};
			sky = SH9Scalar{};
			validity = 0.0f;
			for (int dz = 0; dz < 2; ++dz)
				for (int dy = 0; dy < 2; ++dy)
					for (int dx = 0; dx < 2; ++dx)
					{
						const ProbeKey key{ brick.Origin.X + (ix + dx) * stride,
							brick.Origin.Y + (iy + dy) * stride, brick.Origin.Z + (iz + dz) * stride };
						auto found = indices.find(key);
						if (found == indices.end())
							return false;
						const float weight = (dx ? fx : 1.0f - fx) * (dy ? fy : 1.0f - fy) * (dz ? fz : 1.0f - fz);
						const std::uint32_t index = found->second;
						for (int coefficient = 0; coefficient < 9; ++coefficient)
						{
							sh.Coefficients[coefficient] = sh.Coefficients[coefficient]
								+ data.StaticSH[index].Coefficients[coefficient] * weight;
							if (data.Settings.SkyOcclusion)
								sky.Coefficients[coefficient] += data.SkyVisibility[index].Coefficients[coefficient] * weight;
						}
						validity += data.OriginalValidity[index] * weight;
					}
			return true;
		}

		void InitializeSeams(ProbeVolumeData &data)
		{
			std::map<ProbeKey, std::uint32_t> indices;
			for (std::size_t i = 0; i < data.Placement.UniqueProbes.size(); ++i)
				indices[data.Placement.UniqueProbes[i]] = static_cast<std::uint32_t>(i);
			for (std::uint32_t fineLevel = data.Placement.LevelCount - 1; fineLevel-- > 0;)
			{
				for (const ProbeBrick &fine : data.Placement.Bricks)
				{
					if (fine.Level != fineLevel)
						continue;
					const int fineStride = static_cast<int>(Pow3(fine.Level));
					for (int z = 0; z < 4; ++z)
						for (int y = 0; y < 4; ++y)
							for (int x = 0; x < 4; ++x)
							{
								if (x != 0 && x != 3 && y != 0 && y != 3 && z != 0 && z != 3)
									continue;
								const ProbeKey key{ fine.Origin.X + x * fineStride,
									fine.Origin.Y + y * fineStride, fine.Origin.Z + z * fineStride };
								for (const ProbeBrick &coarse : data.Placement.Bricks)
								{
									if (coarse.Level <= fine.Level)
										continue;
									SH9RGB sh;
									SH9Scalar sky;
									float validity = 0.0f;
									if (!SampleBrick(data, coarse, key, indices, sh, sky, validity))
										continue;
									const std::uint32_t index = indices[key];
									data.StaticSH[index] = sh;
									if (data.Settings.SkyOcclusion)
										data.SkyVisibility[index] = sky;
									data.OriginalValidity[index] = validity;
									break;
								}
							}
				}
			}
		}
	}

	void DilateProbeVolume(ProbeVolumeData &data)
	{
		Dilate(data);
	}

	void InitializeProbeSeams(ProbeVolumeData &data)
	{
		InitializeSeams(data);
	}

	Vector4 SampleProbeTexture(const ProbeTextureRecord &texture, float u, float v)
	{
		if (texture.Width == 0 || texture.Height == 0 || texture.Channels < 3
			|| texture.Pixels.size() != (std::size_t)texture.Width * texture.Height * texture.Channels)
			return Vector4(1.0f, 1.0f, 1.0f);
		u = std::isfinite(u) ? u : 0.0f;
		v = std::isfinite(v) ? v : 0.0f;
		auto wrap = [&](int value, int size, bool &outside) {
			outside = value < 0 || value >= size;
			switch (texture.Wrap)
			{
			case WrapMode::REPEAT:
				value %= size;
				return value < 0 ? value + size : value;
			case WrapMode::MIRRORED_REPEAT:
			{
				const int period = size * 2;
				value %= period;
				if (value < 0)
					value += period;
				return value < size ? value : period - 1 - value;
			}
			case WrapMode::CLAMP_TO_EDGE:
				return std::max(0, std::min(size - 1, value));
			case WrapMode::CLAMP_TO_BORDER:
				return value;
			}
			return value;
		};
		auto decode = [&](unsigned char value) {
			const float s = value / 255.0f;
			if (!texture.SRGB)
				return s;
			return s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
		};
		auto fetch = [&](int x, int y, int channel) {
			bool outsideX = false, outsideY = false;
			x = wrap(x, texture.Width, outsideX);
			y = wrap(y, texture.Height, outsideY);
			if (texture.Wrap == WrapMode::CLAMP_TO_BORDER && (outsideX || outsideY))
				return channel == 0 ? texture.Border.r : (channel == 1 ? texture.Border.g : texture.Border.b);
			const std::size_t offset = ((std::size_t)y * texture.Width + x) * texture.Channels + channel;
			return decode(texture.Pixels[offset]);
		};
		const float x = u * texture.Width - 0.5f;
		const float y = v * texture.Height - 0.5f;
		const int x0 = static_cast<int>(std::floor(x));
		const int y0 = static_cast<int>(std::floor(y));
		const float fx = x - x0;
		const float fy = y - y0;
		Vector4 result(0.0f, 0.0f, 0.0f);
		for (int channel = 0; channel < 3; ++channel)
		{
			const float top = fetch(x0, y0, channel) * (1.0f - fx) + fetch(x0 + 1, y0, channel) * fx;
			const float bottom = fetch(x0, y0 + 1, channel) * (1.0f - fx) + fetch(x0 + 1, y0 + 1, channel) * fx;
			const float value = top * (1.0f - fy) + bottom * fy;
			(channel == 0 ? result.x : (channel == 1 ? result.y : result.z)) = value;
		}
		return result;
	}

	Vector4 SampleProbeDiffuse(const ProbeMaterialRecord &material, const ProbeTriangle &triangle, float u, float v)
	{
		if (material.DiffuseTexture == nullptr)
			return material.Diffuse;
		const float a = 1.0f - u - v;
		const float tu = triangle.UV[0] * a + triangle.UV[2] * u + triangle.UV[4] * v;
		const float tv = triangle.UV[1] * a + triangle.UV[3] * u + triangle.UV[5] * v;
		const Vector4 sample = SampleProbeTexture(*material.DiffuseTexture, tu, tv);
		return Vector4(material.Diffuse.x * sample.x, material.Diffuse.y * sample.y,
			material.Diffuse.z * sample.z, 1.0f);
	}

	bool TraceProbeVolume(const ProbeSnapshot &snapshot, const ProbePlacementResult &placement,
		const ProbeVolumeBakeSettings &settings, unsigned int jobs, ProbeVolumeData &result,
		std::atomic<std::uint32_t> *completedProbes, std::atomic<bool> *cancelled, std::string &error)
	{
		error.clear();
		result = ProbeVolumeData{};
		if (!placement)
		{
			error = placement.Error.empty() ? "invalid probe placement" : placement.Error;
			return false;
		}
		if (settings.Samples == 0 || settings.Bounces > 16 || settings.DilationIterations > 64)
		{
			error = "invalid probe trace settings";
			return false;
		}
		Tracer tracer(snapshot, placement, settings, cancelled);
		tracer.SetMinSpacing(placement.MinSpacing);
		if (!tracer.Valid())
		{
			error = "cannot build probe triangle BVH";
			return false;
		}
		result.Placement = placement;
		result.Settings = settings;
		const std::size_t count = placement.UniqueProbes.size();
		result.StaticSH.resize(count);
		result.OriginalValidity.assign(count, 0.0f);
		result.SkyVisibility.resize(settings.SkyOcclusion ? count : 0);
		result.Fingerprints[static_cast<std::size_t>(ProbeFingerprint::Geometry)] = Hash64(snapshot.Fingerprints.Geometry);
		result.Fingerprints[static_cast<std::size_t>(ProbeFingerprint::Transforms)] = Hash64(snapshot.Fingerprints.Transforms);
		result.Fingerprints[static_cast<std::size_t>(ProbeFingerprint::Materials)] = Hash64(snapshot.Fingerprints.Materials);
		result.Fingerprints[static_cast<std::size_t>(ProbeFingerprint::Lights)] = Hash64(snapshot.Fingerprints.Lights);
		result.Fingerprints[static_cast<std::size_t>(ProbeFingerprint::Placement)] = Hash64(snapshot.Fingerprints.Placement);
		result.Fingerprints[static_cast<std::size_t>(ProbeFingerprint::Quality)] = Hash64(snapshot.Fingerprints.Quality);
		if (completedProbes != nullptr)
			completedProbes->store(0, std::memory_order_relaxed);

		std::atomic<std::uint32_t> next{ 0 };
		auto work = [&]() {
			for (;;)
			{
				if (cancelled != nullptr && cancelled->load(std::memory_order_relaxed))
					return;
				const std::uint32_t index = next.fetch_add(1, std::memory_order_relaxed);
				if (index >= count)
					return;
				const ProbeKey key = placement.UniqueProbes[index];
				SH9Scalar unusedSky;
				tracer.BakeProbe(key, result.StaticSH[index], settings.SkyOcclusion ? result.SkyVisibility[index] : unusedSky,
					4.0f * kPi / settings.Samples, settings.SkyOcclusion);
				if (cancelled != nullptr && cancelled->load(std::memory_order_relaxed))
					return;
				result.OriginalValidity[index] = tracer.ClassifyValidity(key, placement.MinSpacing);
				if (completedProbes != nullptr)
					completedProbes->fetch_add(1, std::memory_order_relaxed);
			}
		};
		const unsigned int workerCount = std::max(1u, std::min<unsigned int>(jobs == 0 ? 1 : jobs,
			static_cast<unsigned int>(count)));
		std::vector<std::thread> workers;
		workers.reserve(workerCount);
		for (unsigned int i = 0; i < workerCount; ++i)
			workers.emplace_back(work);
		for (std::thread &worker : workers)
			worker.join();
		if (cancelled != nullptr && cancelled->load(std::memory_order_relaxed))
		{
			result = ProbeVolumeData{};
			error = "probe bake cancelled";
			return false;
		}
		Dilate(result);
		InitializeSeams(result);
		result.InvalidProbeCount = static_cast<std::uint32_t>(std::count_if(result.OriginalValidity.begin(),
			result.OriginalValidity.end(), [](float validity) { return validity < 0.5f; }));
		std::vector<unsigned char> encoded;
		if (!EncodeProbeVolume(result, encoded, error))
			return false;
		return true;
	}
}
