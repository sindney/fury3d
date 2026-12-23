#include "Fury/ProbeVolumeAsset.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <set>
#include <thread>

#include "Fury/HashUtil.h"

#if PLATFORM_WINDOWS
#include <io.h>
#include <process.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fury
{
	namespace
	{
		constexpr std::size_t kFingerprintCount = static_cast<std::size_t>(ProbeFingerprint::Count);
		constexpr std::size_t kHashBytes = 40;
		constexpr std::uint32_t kSkyFlag = 1;
		constexpr std::uint32_t kMaxBricks = 1000000;
		constexpr std::uint32_t kMaxProbes = 16777216;

		struct Section
		{
			std::uint64_t Offset = 0;
			std::uint64_t Size = 0;
		};

		class Writer
		{
		public:
			std::vector<unsigned char> Bytes;

			std::size_t Size() const { return Bytes.size(); }

			void Put(const void *data, std::size_t size)
			{
				const auto *begin = static_cast<const unsigned char *>(data);
				Bytes.insert(Bytes.end(), begin, begin + size);
			}

			void U32(std::uint32_t value)
			{
				const unsigned char bytes[4] = { static_cast<unsigned char>(value), static_cast<unsigned char>(value >> 8),
					static_cast<unsigned char>(value >> 16), static_cast<unsigned char>(value >> 24) };
				Put(bytes, 4);
			}

			void I32(std::int32_t value) { U32(static_cast<std::uint32_t>(value)); }

			void U64(std::uint64_t value)
			{
				unsigned char bytes[8];
				for (int i = 0; i < 8; ++i)
					bytes[i] = static_cast<unsigned char>(value >> (i * 8));
				Put(bytes, 8);
			}

			void F32(float value)
			{
				static_assert(sizeof(float) == 4, "APV requires 32-bit float");
				std::uint32_t bits;
				std::memcpy(&bits, &value, 4);
				U32(bits);
			}
		};

		class Reader
		{
		public:
			Reader(const std::vector<unsigned char> &bytes) : Data(bytes.data()), m_Size(bytes.size()) {}
			Reader(const unsigned char *data, std::size_t size) : Data(data), m_Size(size) {}

			std::size_t Position() const { return m_Position; }
			std::size_t Remaining() const { return m_Size - m_Position; }

			bool Read(void *data, std::size_t size)
			{
				if (size > Remaining())
					return false;
				std::memcpy(data, Data + m_Position, size);
				m_Position += size;
				return true;
			}

			bool U32(std::uint32_t &value)
			{
				unsigned char bytes[4];
				if (!Read(bytes, 4))
					return false;
				value = static_cast<std::uint32_t>(bytes[0]) | (static_cast<std::uint32_t>(bytes[1]) << 8)
					| (static_cast<std::uint32_t>(bytes[2]) << 16) | (static_cast<std::uint32_t>(bytes[3]) << 24);
				return true;
			}

			bool I32(std::int32_t &value)
			{
				std::uint32_t bits;
				if (!U32(bits))
					return false;
				value = static_cast<std::int32_t>(bits);
				return true;
			}

			bool U64(std::uint64_t &value)
			{
				unsigned char bytes[8];
				if (!Read(bytes, 8))
					return false;
				value = 0;
				for (int i = 0; i < 8; ++i)
					value |= static_cast<std::uint64_t>(bytes[i]) << (i * 8);
				return true;
			}

			bool F32(float &value)
			{
				std::uint32_t bits;
				if (!U32(bits))
					return false;
				std::memcpy(&value, &bits, 4);
				return true;
			}

			const unsigned char *Data;
			std::size_t m_Size = 0;
		private:
			std::size_t m_Position = 0;
		};

		bool CheckedMultiply(std::uint64_t a, std::uint64_t b, std::uint64_t &result)
		{
			if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a)
				return false;
			result = a * b;
			return true;
		}

		std::uint32_t Pow3(std::uint32_t level)
		{
			std::uint32_t value = 1;
			for (std::uint32_t i = 0; i < level; ++i)
				value *= 3;
			return value;
		}

		bool Finite(const Vector4 &value)
		{
			return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
		}

		bool ValidHash(const std::string &hash)
		{
			return hash.size() == kHashBytes && std::all_of(hash.begin(), hash.end(), [](unsigned char c) {
				return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
			});
		}

		std::vector<ProbeKey> ReconstructProbes(const std::vector<ProbeBrick> &bricks)
		{
			std::set<ProbeKey> probes;
			for (const ProbeBrick &brick : bricks)
			{
				const std::int32_t stride = static_cast<std::int32_t>(Pow3(brick.Level));
				for (std::int32_t z = 0; z < 4; ++z)
					for (std::int32_t y = 0; y < 4; ++y)
						for (std::int32_t x = 0; x < 4; ++x)
							probes.insert({ brick.Origin.X + x * stride, brick.Origin.Y + y * stride,
								brick.Origin.Z + z * stride });
			}
			return std::vector<ProbeKey>(probes.begin(), probes.end());
		}

		bool Validate(const ProbeVolumeData &data, std::string &error)
		{
			const ProbePlacementResult &placement = data.Placement;
			const std::uint64_t probes = placement.UniqueProbes.size();
			if (placement.LevelCount == 0 || placement.LevelCount > 10 || placement.Bricks.empty()
				|| placement.Bricks.size() > kMaxBricks || probes == 0 || probes > kMaxProbes)
			{
				error = "invalid probe level, brick, or probe count";
				return false;
			}
			if (!Finite(placement.BoundsMin) || !Finite(placement.BoundsMax) || !std::isfinite(placement.MinSpacing)
				|| placement.MinSpacing <= 0.0f || placement.BoundsMin.x >= placement.BoundsMax.x
				|| placement.BoundsMin.y >= placement.BoundsMax.y || placement.BoundsMin.z >= placement.BoundsMax.z)
			{
				error = "invalid probe bounds or spacing";
				return false;
			}
			if (data.Settings.Samples == 0 || data.Settings.Samples > 1048576 || data.Settings.Bounces > 16
				|| data.Settings.DilationIterations > 64 || !std::isfinite(data.Settings.NormalBias)
				|| data.Settings.NormalBias < 0.0f)
			{
				error = "invalid probe bake settings";
				return false;
			}
			if (data.StaticSH.size() != probes || data.OriginalValidity.size() != probes
				|| data.SkyVisibility.size() != (data.Settings.SkyOcclusion ? probes : 0))
			{
				error = "probe payload counts do not match placement";
				return false;
			}
			if (ReconstructProbes(placement.Bricks) != placement.UniqueProbes)
			{
				error = "probe keys are not the canonical unique brick reconstruction";
				return false;
			}
			for (std::size_t i = 0; i < placement.Bricks.size(); ++i)
			{
				const ProbeBrick &brick = placement.Bricks[i];
				if (brick.Level >= placement.LevelCount || brick.AtlasTile != i
					|| (i > 0 && !(placement.Bricks[i - 1].Level < brick.Level
						|| (placement.Bricks[i - 1].Level == brick.Level && placement.Bricks[i - 1].Origin < brick.Origin))))
				{
					error = "brick table is not in canonical level/origin/atlas order";
					return false;
				}
			}
			std::uint64_t cells = 1;
			for (int axis = 0; axis < 3; ++axis)
			{
				if (placement.IndirectionDimensions[axis] <= 0 || placement.AtlasTiles[axis] == 0
					|| !CheckedMultiply(cells, static_cast<std::uint32_t>(placement.IndirectionDimensions[axis]), cells))
				{
					error = "invalid probe atlas or indirection dimensions";
					return false;
				}
			}
			if (cells != placement.Indirection.size())
			{
				error = "indirection payload does not match dimensions";
				return false;
			}
			std::uint64_t atlasCapacity = placement.AtlasTiles[0];
			if (!CheckedMultiply(atlasCapacity, placement.AtlasTiles[1], atlasCapacity)
				|| !CheckedMultiply(atlasCapacity, placement.AtlasTiles[2], atlasCapacity)
				|| atlasCapacity < placement.Bricks.size())
			{
				error = "probe atlas capacity is smaller than the brick table";
				return false;
			}
			for (const ProbeIndirectionCell &cell : placement.Indirection)
			{
				if (cell.AtlasTile >= placement.Bricks.size() || cell.Level >= placement.LevelCount
					|| placement.Bricks[cell.AtlasTile].Level != cell.Level)
				{
					error = "indirection contains an invalid brick or level";
					return false;
				}
			}
			std::uint32_t invalid = 0;
			for (std::size_t i = 0; i < probes; ++i)
			{
				const float validity = data.OriginalValidity[i];
				if (!std::isfinite(validity) || validity < 0.0f || validity > 1.0f)
				{
					error = "probe validity is not finite and normalized";
					return false;
				}
				invalid += validity < 0.5f ? 1 : 0;
				for (int coefficient = 0; coefficient < 9; ++coefficient)
				{
					if (!Finite(data.StaticSH[i].Coefficients[coefficient])
						|| (data.Settings.SkyOcclusion && !std::isfinite(data.SkyVisibility[i].Coefficients[coefficient])))
					{
						error = "probe SH payload contains a nonfinite coefficient";
						return false;
					}
				}
			}
			if (invalid != data.InvalidProbeCount)
			{
				error = "invalid-probe statistic does not match validity payload";
				return false;
			}
			for (const std::string &fingerprint : data.Fingerprints)
			{
				if (!ValidHash(fingerprint))
				{
					error = "source fingerprints must be lowercase SHA1 hex";
					return false;
				}
			}
			return true;
		}

		void PutSection(Writer &writer, const Section &section)
		{
			writer.U64(section.Offset);
			writer.U64(section.Size);
		}

		bool ReadSection(Reader &reader, Section &section)
		{
			return reader.U64(section.Offset) && reader.U64(section.Size);
		}

		void WriteHeader(Writer &writer, const ProbeVolumeData &data, std::uint64_t headerBytes,
			const std::array<Section, 6> &sections, const std::array<unsigned char, kHashBytes> &hash,
			std::uint64_t payloadBytes, std::size_t *hashPosition = nullptr)
		{
			const ProbePlacementResult &p = data.Placement;
			writer.Put("APV0", 4);
			writer.U32(ProbeVolumeFormatVersion);
			writer.U32(ProbeVolumeBakerVersion);
			writer.U32(ProbePlacementVersion);
			writer.U32(ProbeVolumeSHLayoutVersion);
			writer.U32(ProbeVolumeHashVersion);
			writer.U32(data.Settings.SkyOcclusion ? kSkyFlag : 0);
			writer.U32(p.LevelCount);
			writer.U32(static_cast<std::uint32_t>(p.Bricks.size()));
			writer.U32(static_cast<std::uint32_t>(p.UniqueProbes.size()));
			writer.U32(data.Settings.Samples);
			writer.U32(data.Settings.Bounces);
			writer.U32(data.Settings.DilationIterations);
			writer.F32(data.Settings.NormalBias);
			for (const Vector4 &bounds : { p.BoundsMin, p.BoundsMax })
			{
				writer.F32(bounds.x);
				writer.F32(bounds.y);
				writer.F32(bounds.z);
			}
			writer.I32(p.GlobalOrigin.X);
			writer.I32(p.GlobalOrigin.Y);
			writer.I32(p.GlobalOrigin.Z);
			writer.F32(p.MinSpacing);
			for (std::uint32_t tiles : p.AtlasTiles)
				writer.U32(tiles);
			for (std::int32_t dimension : p.IndirectionDimensions)
				writer.I32(dimension);
			writer.U32(data.InvalidProbeCount);
			writer.U64(payloadBytes);
			writer.U64(headerBytes);
			for (const Section &section : sections)
				PutSection(writer, section);
			if (hashPosition != nullptr)
				*hashPosition = writer.Size();
			writer.Put(hash.data(), hash.size());
		}

	}

	bool EncodeProbeVolume(ProbeVolumeData &data, std::vector<unsigned char> &bytes, std::string &error)
	{
		bytes.clear();
		error.clear();
		if (!Validate(data, error))
			return false;

		Writer payloads[6];
		for (const ProbeBrick &brick : data.Placement.Bricks)
		{
			payloads[0].I32(brick.Origin.X);
			payloads[0].I32(brick.Origin.Y);
			payloads[0].I32(brick.Origin.Z);
			payloads[0].U32(brick.Level);
			payloads[0].U32(brick.AtlasTile);
		}
		for (const ProbeIndirectionCell &cell : data.Placement.Indirection)
		{
			payloads[1].U32(cell.AtlasTile);
			payloads[1].U32(cell.Level);
		}
		for (const SH9RGB &sh : data.StaticSH)
			for (const Vector4 &coefficient : sh.Coefficients)
			{
				payloads[2].F32(coefficient.x);
				payloads[2].F32(coefficient.y);
				payloads[2].F32(coefficient.z);
			}
		for (float validity : data.OriginalValidity)
			payloads[3].F32(validity);
		for (const SH9Scalar &sh : data.SkyVisibility)
			for (float coefficient : sh.Coefficients)
				payloads[4].F32(coefficient);
		for (const std::string &fingerprint : data.Fingerprints)
			payloads[5].Put(fingerprint.data(), fingerprint.size());

		std::array<Section, 6> sections{};
		std::array<unsigned char, kHashBytes> zeros{};
		Writer sizing;
		WriteHeader(sizing, data, 0, sections, zeros, 0);
		const std::uint64_t headerBytes = sizing.Size();
		std::uint64_t offset = headerBytes;
		std::uint64_t payloadBytes = 0;
		for (int i = 0; i < 6; ++i)
		{
			sections[i].Offset = offset;
			sections[i].Size = payloads[i].Size();
			offset += sections[i].Size;
			payloadBytes += sections[i].Size;
		}
		std::size_t hashPosition = 0;
		Writer placeholder;
		WriteHeader(placeholder, data, headerBytes, sections, zeros, payloadBytes, &hashPosition);
		std::vector<unsigned char> content = placeholder.Bytes;
		for (const Writer &payload : payloads)
			content.insert(content.end(), payload.Bytes.begin(), payload.Bytes.end());
		data.ContentHash = HashUtil::Sha1Hex(content.data(), content.size());

		std::array<unsigned char, kHashBytes> hash{};
		std::memcpy(hash.data(), data.ContentHash.data(), kHashBytes);
		Writer header;
		WriteHeader(header, data, headerBytes, sections, hash, payloadBytes);
		bytes = header.Bytes;
		for (const Writer &payload : payloads)
			bytes.insert(bytes.end(), payload.Bytes.begin(), payload.Bytes.end());
		return true;
	}

	bool DecodeProbeVolume(const std::vector<unsigned char> &bytes, ProbeVolumeData &data, std::string &error)
	{
		data = ProbeVolumeData{};
		error.clear();
		Reader reader(bytes);
		char magic[4];
		std::uint32_t format = 0, baker = 0, placementVersion = 0, shLayout = 0, hashVersion = 0, flags = 0;
		std::uint32_t brickCount = 0, probeCount = 0;
		std::uint64_t payloadBytes = 0, headerBytes = 0;
		std::array<Section, 6> sections{};
		if (!reader.Read(magic, 4) || std::memcmp(magic, "APV0", 4) != 0)
		{
			error = "not an APV probe asset";
			return false;
		}
		if (!reader.U32(format) || !reader.U32(baker) || !reader.U32(placementVersion)
			|| !reader.U32(shLayout) || !reader.U32(hashVersion) || !reader.U32(flags)
			|| !reader.U32(data.Placement.LevelCount) || !reader.U32(brickCount) || !reader.U32(probeCount)
			|| !reader.U32(data.Settings.Samples) || !reader.U32(data.Settings.Bounces)
			|| !reader.U32(data.Settings.DilationIterations) || !reader.F32(data.Settings.NormalBias))
		{
			error = "truncated APV header";
			return false;
		}
		if (format != ProbeVolumeFormatVersion || baker != ProbeVolumeBakerVersion
			|| placementVersion != ProbePlacementVersion || shLayout != ProbeVolumeSHLayoutVersion
			|| hashVersion != ProbeVolumeHashVersion || (flags & ~kSkyFlag) != 0)
		{
			error = "unsupported APV version or flags";
			return false;
		}
		data.Settings.SkyOcclusion = (flags & kSkyFlag) != 0;
		for (int bounds = 0; bounds < 2; ++bounds)
		{
			Vector4 &value = bounds == 0 ? data.Placement.BoundsMin : data.Placement.BoundsMax;
			if (!reader.F32(value.x) || !reader.F32(value.y) || !reader.F32(value.z))
			{
				error = "truncated APV bounds";
				return false;
			}
		}
		if (!reader.I32(data.Placement.GlobalOrigin.X) || !reader.I32(data.Placement.GlobalOrigin.Y)
			|| !reader.I32(data.Placement.GlobalOrigin.Z) || !reader.F32(data.Placement.MinSpacing))
		{
			error = "truncated APV grid";
			return false;
		}
		for (std::uint32_t &tiles : data.Placement.AtlasTiles)
			if (!reader.U32(tiles))
			{
				error = "truncated APV atlas dimensions";
				return false;
			}
		for (std::int32_t &dimension : data.Placement.IndirectionDimensions)
			if (!reader.I32(dimension))
			{
				error = "truncated APV indirection dimensions";
				return false;
			}
		if (!reader.U32(data.InvalidProbeCount) || !reader.U64(payloadBytes) || !reader.U64(headerBytes))
		{
			error = "truncated APV sizes";
			return false;
		}
		for (Section &section : sections)
			if (!ReadSection(reader, section))
			{
				error = "truncated APV section table";
				return false;
			}
		const std::size_t hashPosition = reader.Position();
		char contentHash[kHashBytes];
		if (!reader.Read(contentHash, kHashBytes))
		{
			error = "truncated APV content hash";
			return false;
		}
		data.ContentHash.assign(contentHash, kHashBytes);
		if (headerBytes != reader.Position() || headerBytes > bytes.size()
			|| payloadBytes != static_cast<std::uint64_t>(bytes.size()) - headerBytes || !ValidHash(data.ContentHash))
		{
			error = "invalid APV header, payload size, or content hash";
			return false;
		}
		std::vector<unsigned char> hashed = bytes;
		std::fill(hashed.begin() + hashPosition, hashed.begin() + hashPosition + kHashBytes, 0);
		if (HashUtil::Sha1Hex(hashed.data(), hashed.size()) != data.ContentHash)
		{
			error = "APV content hash mismatch";
			return false;
		}
		if (brickCount == 0 || brickCount > kMaxBricks || probeCount == 0 || probeCount > kMaxProbes)
		{
			error = "invalid APV brick or probe count";
			return false;
		}
		std::uint64_t expectedOffset = headerBytes;
		for (const Section &section : sections)
		{
			if (section.Offset != expectedOffset || section.Size > bytes.size() - section.Offset)
			{
				error = "invalid or noncanonical APV section offsets";
				return false;
			}
			expectedOffset += section.Size;
		}
		if (expectedOffset != bytes.size() || sections[0].Size != static_cast<std::uint64_t>(brickCount) * 20
			|| sections[2].Size != static_cast<std::uint64_t>(probeCount) * 27 * 4
			|| sections[3].Size != static_cast<std::uint64_t>(probeCount) * 4
			|| sections[4].Size != static_cast<std::uint64_t>(data.Settings.SkyOcclusion ? probeCount : 0) * 9 * 4
			|| sections[5].Size != kFingerprintCount * kHashBytes)
		{
			error = "APV section sizes do not match header counts";
			return false;
		}

		Reader brickReader(bytes.data() + sections[0].Offset, static_cast<std::size_t>(sections[0].Size));
		data.Placement.Bricks.resize(brickCount);
		for (ProbeBrick &brick : data.Placement.Bricks)
			if (!brickReader.I32(brick.Origin.X) || !brickReader.I32(brick.Origin.Y) || !brickReader.I32(brick.Origin.Z)
				|| !brickReader.U32(brick.Level) || !brickReader.U32(brick.AtlasTile))
			{
				error = "truncated APV brick table";
				return false;
			}
		data.Placement.UniqueProbes = ReconstructProbes(data.Placement.Bricks);
		if (data.Placement.UniqueProbes.size() != probeCount)
		{
			error = "APV probe count does not match brick reconstruction";
			return false;
		}

		auto readSection = [&](int index, auto &&callback) -> bool {
			if (sections[index].Size > std::numeric_limits<std::size_t>::max())
				return false;
			Reader sectionReader(bytes.data() + sections[index].Offset, static_cast<std::size_t>(sections[index].Size));
			return callback(sectionReader) && sectionReader.Remaining() == 0;
		};
		data.Placement.Indirection.resize(sections[1].Size / 8);
		if (!readSection(1, [&](Reader &input) {
			for (ProbeIndirectionCell &cell : data.Placement.Indirection)
				if (!input.U32(cell.AtlasTile) || !input.U32(cell.Level))
					return false;
			return true;
		}))
		{
			error = "invalid APV indirection payload";
			return false;
		}
		data.StaticSH.resize(probeCount);
		if (!readSection(2, [&](Reader &input) {
			for (SH9RGB &sh : data.StaticSH)
				for (Vector4 &coefficient : sh.Coefficients)
				{
					if (!input.F32(coefficient.x) || !input.F32(coefficient.y) || !input.F32(coefficient.z))
						return false;
					coefficient.w = 0.0f;
				}
			return true;
		}))
		{
			error = "invalid APV static SH payload";
			return false;
		}
		data.OriginalValidity.resize(probeCount);
		if (!readSection(3, [&](Reader &input) {
			for (float &validity : data.OriginalValidity)
				if (!input.F32(validity))
					return false;
			return true;
		}))
		{
			error = "invalid APV validity payload";
			return false;
		}
		data.SkyVisibility.resize(data.Settings.SkyOcclusion ? probeCount : 0);
		if (!readSection(4, [&](Reader &input) {
			for (SH9Scalar &sh : data.SkyVisibility)
				for (float &coefficient : sh.Coefficients)
					if (!input.F32(coefficient))
						return false;
			return true;
		}))
		{
			error = "invalid APV sky visibility payload";
			return false;
		}
		if (!readSection(5, [&](Reader &input) {
			for (std::string &fingerprint : data.Fingerprints)
			{
				char value[kHashBytes];
				if (!input.Read(value, kHashBytes))
					return false;
				fingerprint.assign(value, kHashBytes);
			}
			return true;
		}))
		{
			error = "invalid APV fingerprint payload";
			return false;
		}
		if (!Validate(data, error))
			return false;
		return true;
	}

	bool WriteProbeVolumeAtomic(const std::string &path, ProbeVolumeData &data, std::string &error,
		const std::function<bool()> &isCancelled)
	{
		if (isCancelled != nullptr && isCancelled())
		{
			error = "APV write cancelled";
			return false;
		}
		std::vector<unsigned char> bytes;
		if (!EncodeProbeVolume(data, bytes, error))
			return false;
		std::filesystem::path target(path);
		std::error_code filesystemError;
		if (target.has_parent_path())
			std::filesystem::create_directories(target.parent_path(), filesystemError);
		if (filesystemError)
		{
			error = "cannot create APV output directory: " + filesystemError.message();
			return false;
		}
#if PLATFORM_WINDOWS
		const int processID = _getpid();
#else
		const int processID = static_cast<int>(getpid());
#endif
		const std::string temporary = path + ".tmp." + std::to_string(processID) + "."
			+ std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()));
		FILE *file = std::fopen(temporary.c_str(), "wb");
		if (file == nullptr)
		{
			error = "cannot open APV temporary output: " + temporary;
			return false;
		}
		bool ok = bytes.empty() || std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
		if (ok && std::fflush(file) != 0)
			ok = false;
#if PLATFORM_WINDOWS
		if (ok && _commit(_fileno(file)) != 0)
			ok = false;
#else
		if (ok && fsync(fileno(file)) != 0)
			ok = false;
#endif
		if (std::fclose(file) != 0)
			ok = false;
		if (!ok)
		{
			std::remove(temporary.c_str());
			error = "failed to completely write and flush APV temporary output";
			return false;
		}
		if (isCancelled != nullptr && isCancelled())
		{
			std::remove(temporary.c_str());
			error = "APV write cancelled";
			return false;
		}
#if PLATFORM_WINDOWS
		if (MoveFileExW(std::filesystem::path(temporary).wstring().c_str(), target.wstring().c_str(),
			MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0)
		{
			std::remove(temporary.c_str());
			error = "failed to atomically replace APV output";
			return false;
		}
#else
		if (std::rename(temporary.c_str(), path.c_str()) != 0)
		{
			std::remove(temporary.c_str());
			error = "failed to atomically replace APV output";
			return false;
		}
#endif
		return true;
	}
}
