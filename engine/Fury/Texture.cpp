#include <algorithm>
#include <array>
#include <cassert>
#include <cctype>
#include <sstream>

#include "Fury/BufferManager.h"
#include "Fury/Log.h"
#include "Fury/EntityUtil.h"
#include "Fury/EntityManager.h"
#include "Fury/Archive.h"
#include "Fury/AssetBackend.h"
#include "Fury/AssetStreamingRuntime.h"
#include "Fury/FileUtil.h"
#include "Fury/Ktx2Loader.h"
#include "Fury/Scene.h"
#include "Fury/Texture.h"
#include "Fury/TexturePayload.h"
#include "Fury/RenderThread.h"
#include "Fury/RenderUtil.h"
#include "Fury/EnumUtil.h"
#include "Fury/RHI/RHIDevice.h"
#include "Fury/RHI/OpenGL/GLEnumMap.h"

// stb_image.h is a single-header library: every inline definition is parsed in
// the surrounding translation unit, so /external:W0 + /external:I don't reach
// it (template-instantiation context, not header parse). Silence the specific
// level-4 warnings it emits locally; the rest of the engine stays at /W4.
#if PLATFORM_WINDOWS
#pragma warning(push)
#pragma warning(disable: 4100)  // unreferenced formal parameter
#pragma warning(disable: 4312)  // conversion from int to larger pointer
#pragma warning(disable: 4456)  // declaration hides previous local
#pragma warning(disable: 4505)  // unreferenced local function
#endif
#include "stb_image.h"
#if PLATFORM_WINDOWS
#pragma warning(pop)
#endif

namespace fury
{
	std::unordered_map<std::string, std::vector<std::shared_ptr<Texture>>> Texture::m_TexturePool;

	Texture::Ptr Texture::Create(const std::string &name)
	{
		auto ptr = std::make_shared<Texture>(name);
		BufferManager::Instance()->Add(ptr);
		return ptr;
	}

	Texture::Ptr Texture::GetTemporary(int width, int height, int depth, TextureFormat format, TextureType type)
	{
		FURY_RHI_THREAD_GUARD();
		auto key = GetKeyFromParams(width, height, depth, format, type);
		auto it = m_TexturePool.find(key);
		if (it != m_TexturePool.end())
		{
			// BufferManager keeps weak references. A sole pool reference means
			// no packet, frame result, or editor preview can still sample it.
			auto &textures = it->second;
			for (size_t i = textures.size(); i-- > 0;)
			{
				if (textures[i].use_count() == 1)
				{
					auto texture = std::move(textures[i]);
					textures.erase(textures.begin() + i);
					return texture;
				}
			}
		}

		auto texture = Texture::Create(key);
		texture->CreateEmpty(width, height, depth, format, type);
		BufferManager::Instance()->Add(texture);
		return texture;
	}

	void Texture::ReleaseTemporary(const std::shared_ptr<Texture> &ptr)
	{
		FURY_RHI_THREAD_GUARD();
		auto key = Texture::GetKeyFromPtr(ptr);
		m_TexturePool[key].push_back(ptr);
	}

	void Texture::ReleaseTempories()
	{
		for (auto &pair : m_TexturePool)
		{
			for (auto &texture : pair.second)
				BufferManager::Instance()->Release(texture->GetBufferId());
		}
		m_TexturePool.clear();
	}

	std::string Texture::GetKeyFromParams(int width, int height, int depth, TextureFormat format, TextureType type)
	{
		std::stringstream ss;
		ss << width << "*" << height << "*" << depth << "*" << EnumUtil::TextureFormatToString(format) <<
			"*" << EnumUtil::TextureTypeToString(type);
		return ss.str();
	}

	std::string Texture::GetKeyFromPtr(const std::shared_ptr<Texture> &ptr)
	{
		return GetKeyFromParams(ptr->GetWidth(), ptr->GetHeight(), ptr->GetDepth(), ptr->GetFormat(), ptr->GetType());
	}

	Texture::Texture(const std::string &name)
		: Entity(name)
	{
		m_TypeIndex = typeid(Texture);
	}

	Texture::~Texture()
	{
		DeleteBuffer();
	}

	void Texture::Serialize(Archive& ar)
	{
		// FileUtil::SaveFile / SaveCompressedFile must extract any
		// memory-backed textures to sibling files before serialization
		// runs.
		assert(!ar.IsSaving() || !IsMemoryBacked());

		Entity::SerializeFields(ar);

		std::string filter = EnumUtil::FilterModeToString(m_FilterMode);
		std::string wrap = EnumUtil::WrapModeToString(m_WrapMode);
		bool mipmap = m_Mipmap;
		Color borderColor = m_BorderColor;
		std::string path = m_FilePath;
		bool srgb = IsSRGB();

		ar << Optional("filter", filter);
		ar << Optional("wrap", wrap);
		ar << Optional("borderColor", borderColor);
		ar << Optional("mipmap", mipmap);

		// File-backed and embedded shapes are mutually exclusive:
		// "path" present decides on load, m_FilePath on save.
		ar << Conditional("path", path, !m_FilePath.empty());
		ar << Conditional("srgb", srgb, !m_FilePath.empty());

		const bool embedded = ar.IsLoading() ? path.empty() : m_FilePath.empty();
		std::string format = EnumUtil::TextureFormatToString(m_Format);
		std::string type = EnumUtil::TextureTypeToString(m_Type);
		int width = m_Width;
		int height = m_Height;
		int depth = m_Depth;
		ar << Conditional("format", format, embedded);
		ar << Conditional("type", type, embedded);
		ar << Conditional("width", width, embedded);
		ar << Conditional("height", height, embedded);
		ar << Conditional("depth", depth, embedded);

		if (ar.IsLoading())
		{
			SetFilterMode(EnumUtil::FilterModeFromString(filter));
			SetWrapMode(EnumUtil::WrapModeFromString(wrap));
			SetBorderColor(borderColor);
			if (!path.empty())
			{
				if (Scene::Active && Scene::Manager())
				{
					if (auto canonical = Scene::Manager()->Get<Texture>(path); canonical && canonical.get() != this)
					{
						m_Format = canonical->m_Format;
						m_Width = canonical->m_Width;
						m_Height = canonical->m_Height;
						m_Depth = canonical->m_Depth;
						m_Mipmap = canonical->m_Mipmap;
						m_RHITexture = canonical->m_RHITexture;
						m_Streamed = canonical->m_Streamed;
						m_StreamRegistration = canonical->m_StreamRegistration;
						m_StreamResidentFinest = canonical->m_StreamResidentFinest;
						m_StreamBaseReady = canonical->m_StreamBaseReady;
						m_Dirty = canonical->m_Dirty;
						SetPath(path);
						return;
					}
				}
				if (!AssetStreamingRuntime::RegisterTexture(shared_from_this(), path, srgb, mipmap))
					CreateFromImage(path, srgb, mipmap);
			}
			else
				CreateEmpty(width, height, depth,
					EnumUtil::TextureFormatFromString(format),
					EnumUtil::TextureTypeFromString(type), mipmap);
		}
	}

	void Texture::CreateFromImage(std::string filePath, bool srgb, bool mipMap)
	{
		AssetStreamingRuntime::UnregisterTexture(shared_from_this());
		DeleteBuffer();
		const bool isAbsolute = !filePath.empty()
			&& (filePath.front() == '/' || filePath.front() == '\\'
				|| (filePath.size() >= 2 && filePath[1] == ':'));
		const std::string resolved = isAbsolute ? filePath : Scene::ResolveAsset(filePath);
		SetPath(filePath);
		std::vector<unsigned char> bytes;
		if (!AssetBackend::ReadAssetBytes(resolved, bytes))
		{
			FURYW << "Failed to load image: " << resolved;
			return;
		}
		TexturePayload payload = DecodeTexturePayload(bytes, srgb, mipMap);
		if (!payload.Valid())
		{
			FURYW << "Failed to load image " << resolved << ": " << payload.error;
			return;
		}
		CreateFromPayload(std::move(payload), mipMap);
	}

	void Texture::CreateFromKtx2(const std::string &nameForLog, std::vector<unsigned char> bytes, bool mipMap)
	{
		TexturePayload payload = DecodeTexturePayload(bytes, false, mipMap);
		if (!payload.Valid() || !payload.cooked)
		{
			FURYE << "KTX2 " << nameForLog << ": " << payload.error;
			return;
		}
		CreateFromPayload(std::move(payload), mipMap);
	}

	void Texture::CreateFromPayload(TexturePayload payload, bool mipMap)
	{
		m_Format = payload.format;
		m_Width = (int)payload.width;
		m_Height = (int)payload.height;
		m_Depth = 0;
		m_Mipmap = mipMap && payload.levels.size() > 1;
		if (GRHIDevice == nullptr)
		{
			m_Dirty = true;
			return;
		}

		const int storedLevels = m_Mipmap
			? (payload.cooked ? (int)payload.levels.size() : std::min<int>(FURY_MIPMAP_LEVEL, (int)payload.levels.size()))
			: 1;
		DispatchRHI(this, [this, payload = std::move(payload), storedLevels]() mutable
		{
			FURY_RHI_THREAD_GUARD();
			RHITextureDesc desc;
			desc.Name = m_Name;
			desc.Type = m_Type;
			desc.Format = m_Format;
			desc.Width = m_Width;
			desc.Height = m_Height;
			desc.MipLevels = storedLevels;
			desc.Sampler.Filter = m_FilterMode;
			desc.Sampler.Wrap = m_WrapMode;
			desc.Sampler.BorderColor = m_BorderColor;
			m_RHITexture = GRHIDevice->CreateTexture(desc);
			if (m_RHITexture == nullptr)
				return;

			if (payload.cooked)
			{
				std::vector<RHITextureLevelUpload> uploads(storedLevels);
				for (int i = 0; i < storedLevels; ++i)
				{
					uploads[i].Data = payload.levels[i].bytes.data();
					uploads[i].Size = payload.levels[i].bytes.size();
					uploads[i].MipLevel = i;
				}
				if (!GRHIDevice->UpdateTextureLevels(m_RHITexture, uploads.data(), uploads.size()))
					return;
			}
			else
			{
				GRHIDevice->UpdateTexture(m_RHITexture, payload.levels[0].bytes.data(), payload.levels[0].bytes.size());
				if (m_Mipmap)
					GRHIDevice->GenerateMipmaps(m_RHITexture);
			}
			m_Dirty = false;
			IncreaseMemory();
			FURYD << m_Name << " [" << m_Width << " x " << m_Height << " x " << EnumUtil::TextureTypeToString(m_Type) << "]";
		});
	}

	void Texture::CreateFromMemory(const unsigned char *bytes, size_t len, bool srgb, bool mipMap)
	{
		if (!RenderThread::Get().MayUseGL())
		{
			std::vector<unsigned char> copy(bytes, bytes + len);
			DispatchRHI(this, [this, copy = std::move(copy), srgb, mipMap]() mutable {
				CreateFromMemory(copy.data(), copy.size(), srgb, mipMap);
			});
			return;
		}
		if (bytes == nullptr || len == 0)
		{
			FURYE << "Texture::CreateFromMemory: empty input buffer";
			return;
		}

		// Headless path: store bytes for later save extraction and set the
		// serialization shape, but skip the GPU upload.
		if (GRHIDevice == nullptr)
		{
			DeleteBuffer();
			// Quick image header probe to set width/height. stbi can read
			// these without decoding the full image -- but its public API
			// doesn't expose that; we accept a small wasted decode here so
			// the serialized texture record's width/height are non-zero.
			int width = 0, height = 0, channels = 0;
			if (unsigned char *probe = stbi_load_from_memory(bytes,
				static_cast<int>(len), &width, &height, &channels, 0))
			{
				stbi_image_free(probe);
			}
			m_Width = width;
			m_Height = height;
			m_Depth = 0;
			m_Mipmap = mipMap;
			m_FilePath = "";
			m_Format = srgb ? TextureFormat::SRGB8_ALPHA8 : TextureFormat::RGBA8;
			m_EncodedBytes.assign(bytes, bytes + len);
			m_Dirty = true;
			FURYD << m_Name << " [memory-backed CPU-only, " << len << " bytes]";
			return;
		}

		int width = 0;
		int height = 0;
		int channels = 0;
		unsigned char *pixels = stbi_load_from_memory(
			bytes, static_cast<int>(len), &width, &height, &channels, 0);
		if (!pixels || width == 0 || height == 0)
		{
			FURYE << "Texture::CreateFromMemory: stbi_load_from_memory failed: "
				<< (stbi_failure_reason() ? stbi_failure_reason() : "(unknown)");
			if (pixels) stbi_image_free(pixels);
			return;
		}

		DeleteBuffer();

		switch (channels)
		{
		case 3:
			m_Format = srgb ? TextureFormat::SRGB8 : TextureFormat::RGB8;
			break;
		case 4:
			m_Format = srgb ? TextureFormat::SRGB8_ALPHA8 : TextureFormat::RGBA8;
			break;
		default:
			m_Format = TextureFormat::UNKNOW;
			FURYW << channels << " channel image not supported!";
			stbi_image_free(pixels);
			return;
		}

		m_Width = width;
		m_Height = height;
		m_Depth = 0;
		m_Mipmap = mipMap;
		m_FilePath = "";
		m_Dirty = false;

		RHITextureDesc desc;
		desc.Name = m_Name;
		desc.Type = m_Type;
		desc.Format = m_Format;
		desc.Width = m_Width;
		desc.Height = m_Height;
		desc.MipLevels = m_Mipmap ? FURY_MIPMAP_LEVEL : 1;
		desc.Sampler.Filter = m_FilterMode;
		desc.Sampler.Wrap = m_WrapMode;
		desc.Sampler.BorderColor = m_BorderColor;

		m_RHITexture = GRHIDevice->CreateTexture(desc);
		if (m_RHITexture != nullptr)
		{
			GRHIDevice->UpdateTexture(m_RHITexture, pixels, (size_t)m_Width * m_Height * channels);
			if (m_Mipmap)
				GRHIDevice->GenerateMipmaps(m_RHITexture);
		}
		else
		{
			m_Dirty = true;
		}

		stbi_image_free(pixels);

		// Retain encoded bytes so FileUtil::SaveFile can extract them to
		// disk when the scene is serialized.
		m_EncodedBytes.assign(bytes, bytes + len);

		FURYD << m_Name << " [" << m_Width << " x " << m_Height << " x "
			<< EnumUtil::TextureTypeToString(m_Type) << " from memory, "
			<< len << " bytes]";

		IncreaseMemory();
	}

	void Texture::CreateEmpty(int width, int height, int depth, TextureFormat format, TextureType type, bool mipMap)
	{
		if (!RenderThread::Get().MayUseGL())
		{
			DispatchRHI(this, [this, width, height, depth, format, type, mipMap]() {
				CreateEmpty(width, height, depth, format, type, mipMap);
			});
			return;
		}

		// Headless path: serialization shape only, no GPU upload.
		if (GRHIDevice == nullptr)
		{
			m_Mipmap = mipMap;
			m_Format = format;
			m_Dirty = true;
			m_Width = width;
			m_Height = height;
			m_Depth = depth;
			m_Type = type;
			return;
		}

		DeleteBuffer();

		if (format == TextureFormat::UNKNOW)
			return;

		m_Mipmap = mipMap;
		m_Format = format;
		m_Dirty = false;
		m_Width = width;
		m_Height = height;
		m_Depth = depth;

		m_Type = type;

		RHITextureDesc desc;
		desc.Name = m_Name;
		desc.Type = m_Type;
		desc.Format = m_Format;
		desc.Width = width;
		desc.Height = height;
		desc.Depth = depth;
		desc.MipLevels = m_Mipmap ? FURY_MIPMAP_LEVEL : 1;
		desc.RenderTarget = true;
		desc.Sampler.Filter = m_FilterMode;
		desc.Sampler.Wrap = m_WrapMode;
		desc.Sampler.BorderColor = m_BorderColor;

		m_RHITexture = GRHIDevice->CreateTexture(desc);
		if (m_RHITexture == nullptr)
		{
			m_Dirty = true;
			return;
		}

		if (m_Mipmap)
			GRHIDevice->GenerateMipmaps(m_RHITexture);

		FURYD << m_Name << " [" << m_Width << " x " << m_Height << " x " << EnumUtil::TextureTypeToString(m_Type) << "]";

		IncreaseMemory();
	}

	void Texture::SetPixels(const void* pixels)
	{
		if (m_RHITexture == nullptr)
		{
			FURYW << "Texture buffer not created yet!";
			return;
		}

		const size_t size = static_cast<size_t>(m_Width) * m_Height * std::max(m_Depth, 1)
			* EnumUtil::TextureBitPerPixel(m_Format) / 8;
		GRHIDevice->UpdateTexture(m_RHITexture, pixels, size);

		if (m_Mipmap)
			GRHIDevice->GenerateMipmaps(m_RHITexture);
	}

	void Texture::SetPixels3D(const void* pixels)
	{
		if (m_RHITexture == nullptr || m_Type != TextureType::TEXTURE_3D)
		{
			FURYW << "SetPixels3D needs a created TEXTURE_3D!";
			return;
		}

		SetPixels(pixels);
	}

	bool Texture::GetPixels(std::vector<unsigned char> &outPixels) const
	{
		if (m_RHITexture == nullptr || (m_Type != TextureType::TEXTURE_3D && m_Type != TextureType::TEXTURE_2D))
			return false;

		RHIPixelData data;
		if (!GRHIDevice->Readback(m_RHITexture, data))
			return false;

		outPixels = std::move(data.Pixels);
		return true;
	}

	void Texture::UpdateBuffer()
	{
		// CreateFromImage decodes on this (calling) thread and dispatches
		// only its upload; CreateEmpty dispatches itself. No self-re-dispatch:
		// path resolution must stay on the caller.
		if (m_RHITexture != nullptr || !m_Dirty)
			return;

		m_Dirty = false;

		if (m_FilePath.size() > 0)
			CreateFromImage(m_FilePath, IsSRGB(), m_Mipmap);
		else
			CreateEmpty(m_Width, m_Height, m_Depth, m_Format, m_Type, m_Mipmap);
	}

	void Texture::DeleteBuffer()
	{
		m_Dirty = true;

		if (m_RHITexture != nullptr)
		{
			DecreaseMemory();
			// GPU handles die on the render thread (direct-exec there, queued
			// from foreign threads). Captured by value: this object may
			// already be gone when a queued delete runs.
			RHITextureRef texture = m_RHITexture;
			RenderThread::Get().EnqueueJob([texture]() mutable { texture.reset(); });
			m_RHITexture = nullptr;
			m_Width = m_Height = 0;
			m_Format = TextureFormat::UNKNOW;
			m_FilePath = "";
			m_EncodedBytes.clear();
		}
	}

	void Texture::SetPath(const std::string &path)
	{
		m_FilePath = path;
		m_Name = PathBasename(path);
	}

	void Texture::SetFilePathAndSRGB(const std::string &filePath, bool srgb)
	{
		SetPath(filePath);
		m_Format = srgb ? TextureFormat::SRGB8_ALPHA8 : TextureFormat::RGBA8;
	}

	void Texture::InitializeStreamMetadata(const AssetStreamRegistration& registration, TextureFormat format,
		int width, int height, const std::string& filePath, bool mipMap)
	{
		m_Streamed = true;
		m_StreamRegistration = registration;
		m_StreamResidentFinest = 0;
		m_StreamBaseReady = false;
		m_Format = format;
		m_Width = width;
		m_Height = height;
		m_Depth = 0;
		m_Mipmap = mipMap;
		m_Dirty = true;
		SetPath(filePath);
	}

	void Texture::UpdateStreamResidency(const RHITextureRef& texture, uint32_t finest, bool baseReady)
	{
		m_RHITexture = texture;
		m_StreamResidentFinest = finest;
		m_StreamBaseReady = baseReady;
		m_Dirty = !baseReady;
	}

	void Texture::UpdateStreamMetadata(TextureFormat format, int width, int height)
	{
		if (m_Width == 0 && m_Height == 0)
		{
			m_Format = format;
			m_Width = width;
			m_Height = height;
		}
	}

	void Texture::ConvertStreamToPinned()
	{
		m_Streamed = false;
		m_StreamRegistration = {};
		m_StreamResidentFinest = 0;
		m_StreamBaseReady = true;
	}

	bool Texture::ReleaseResidency()
	{
		if (!m_Streamed || !AssetStreamingRuntime::Manager())
			return false;
		return AssetStreamingRuntime::Manager()->ReleaseResidency(m_StreamRegistration, m_StreamResidentFinest);
	}

	void Texture::SetOriginalFilename(const std::string &filename)
	{
		m_OriginalFilename = filename;
	}

	bool Texture::IsMemoryBacked() const
	{
		return m_FilePath.empty() && !m_EncodedBytes.empty();
	}

	const std::vector<unsigned char> &Texture::GetEncodedBytes() const
	{
		return m_EncodedBytes;
	}

	const std::string &Texture::GetOriginalFilename() const
	{
		return m_OriginalFilename;
	}

	bool Texture::IsSRGB() const
	{
		return m_Format == TextureFormat::SRGB || m_Format == TextureFormat::SRGB8 ||
			m_Format == TextureFormat::SRGB8_ALPHA8 || m_Format == TextureFormat::SRGB_ALPHA;
	}

	TextureFormat Texture::GetFormat() const
	{
		return m_Format;
	}

	TextureType Texture::GetType() const
	{
		return m_Type;
	}

	unsigned int Texture::GetTypeUint() const
	{
		return GLEnumMap::TextureTypeToGL(m_Type);
	}

	FilterMode Texture::GetFilterMode() const
	{
		return m_FilterMode;
	}

	void Texture::SetFilterMode(FilterMode mode)
	{
		if (m_FilterMode != mode)
		{
			m_FilterMode = mode;
			if (m_RHITexture != nullptr)
			{
				RHISamplerDesc sampler;
				sampler.Filter = m_FilterMode;
				sampler.Wrap = m_WrapMode;
				sampler.BorderColor = m_BorderColor;
				GRHIDevice->UpdateSampler(m_RHITexture, sampler);
			}
		}
	}

	WrapMode Texture::GetWrapMode() const
	{
		return m_WrapMode;
	}

	void Texture::SetWrapMode(WrapMode mode)
	{
		if (m_WrapMode != mode)
		{
			m_WrapMode = mode;
			if (m_RHITexture != nullptr)
			{
				RHISamplerDesc sampler;
				sampler.Filter = m_FilterMode;
				sampler.Wrap = m_WrapMode;
				sampler.BorderColor = m_BorderColor;
				GRHIDevice->UpdateSampler(m_RHITexture, sampler);
			}
		}
	}

	Color Texture::GetBorderColor() const
	{
		return m_BorderColor;
	}

	void Texture::SetBorderColor(Color color)
	{
		if (m_BorderColor != color)
		{
			m_BorderColor = color;
			if (m_RHITexture != nullptr)
			{
				RHISamplerDesc sampler;
				sampler.Filter = m_FilterMode;
				sampler.Wrap = m_WrapMode;
				sampler.BorderColor = m_BorderColor;
				GRHIDevice->UpdateSampler(m_RHITexture, sampler);
			}
		}
	}

	void Texture::GenerateMipMap()
	{
		if (m_RHITexture == nullptr)
			return;

		m_Mipmap = true;
		GRHIDevice->GenerateMipmaps(m_RHITexture);
	}

	bool Texture::GetMipmap() const
	{
		return m_Mipmap;
	}

	int Texture::GetWidth() const
	{
		return m_Width;
	}

	int Texture::GetHeight() const
	{
		return m_Height;
	}

	int Texture::GetDepth() const
	{
		return m_Depth;
	}

	uintptr_t Texture::GetID() const
	{
		return GRHIDevice != nullptr ? GRHIDevice->GetUiTextureId(GetRHITexture()) : 0;
	}

	RHITextureRef Texture::GetRHITexture() const
	{
		if (m_Streamed)
		{
			RHITextureRef resolved = AssetStreamingRuntime::ResolveStreamTexture(m_StreamRegistration.key, m_RHITexture);
			if (resolved)
				return resolved;
			auto dummy = GetDummyTexture2D();
			return dummy ? dummy->GetRHITexture() : nullptr;
		}
		return m_RHITexture;
	}

	std::string Texture::GetFilePath() const
	{
		return m_FilePath;
	}


	void Texture::IncreaseMemory()
	{
		unsigned int bitPerPixel = EnumUtil::TextureBitPerPixel(m_Format);
		BufferManager::Instance()->IncreaseMemory(m_Width * m_Height * (m_Depth + 1) * bitPerPixel / 8);
	}

	void Texture::DecreaseMemory()
	{
		unsigned int bitPerPixel = EnumUtil::TextureBitPerPixel(m_Format);
		BufferManager::Instance()->DecreaseMemory(m_Width * m_Height * (m_Depth + 1) * bitPerPixel / 8);
	}
}
