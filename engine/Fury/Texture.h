#ifndef _FURY_TEXTURE_H_
#define _FURY_TEXTURE_H_

#include <string>
#include <unordered_map>
#include <vector>

#include "Fury/Buffer.h"
#include "Fury/Color.h"
#include "Fury/Entity.h"
#include "Fury/AssetStreamingManager.h"
#include "Fury/EnumUtil.h"
#include "Fury/RHI/RHITypes.h"
#include "Fury/Serializable.h"

namespace fury
{
	struct TexturePayload;

	// note that if you don't create texture from Texture's static creators.
	// then the new texture is not added to BufferManager, add that texture if you need.
	class FURY_API Texture : public Entity, public Buffer, public std::enable_shared_from_this<Texture>
	{
	protected:

		static std::unordered_map<std::string, std::vector<std::shared_ptr<Texture>>> m_TexturePool;

		static std::string GetKeyFromParams(int width, int height, int depth, TextureFormat format, TextureType type);

		static std::string GetKeyFromPtr(const std::shared_ptr<Texture> &ptr);

	public:

		typedef std::shared_ptr<Texture> Ptr;

		static Ptr Create(const std::string &name);

		// create new or reuse texture from pool. textures are named like 512x512xrgba8x2d.
		static Ptr GetTemporary(int width, int height, int depth, TextureFormat format, TextureType type = TextureType::TEXTURE_2D);

		// Return to the pool; reuse waits until all other Texture owners drop it.
		static void ReleaseTemporary(const std::shared_ptr<Texture> &ptr);

		// delete and release all textures from pool.
		static void ReleaseTempories();

	protected:

		TextureFormat m_Format = TextureFormat::UNKNOW;

		TextureType m_Type = TextureType::TEXTURE_2D;

		FilterMode m_FilterMode = FilterMode::LINEAR;

		WrapMode m_WrapMode = WrapMode::REPEAT;

		Color m_BorderColor = Color::Black;

		bool m_Mipmap = false;

		int m_Width = 0;

		int m_Height = 0;

		int m_Depth = 0;

		RHITextureRef m_RHITexture;
		AssetStreamRegistration m_StreamRegistration;
		uint32_t m_StreamResidentFinest = 0;
		bool m_Streamed = false;
		bool m_StreamBaseReady = false;

		std::string m_FilePath;

		// Memory-backed-texture state. When the GltfImporter loads an
		// embedded glTF image, it stores the encoded JPEG/PNG/BMP bytes
		// here and leaves m_FilePath empty. The bytes survive until the
		// scene is saved, at which point FileUtil extracts them to a
		// sibling file and transitions the texture to file-backed.
		std::vector<unsigned char> m_EncodedBytes;

		std::string m_OriginalFilename;

	public:

		Texture(const std::string &name);

		virtual ~Texture();

		void Serialize(Archive& ar) override;

		void CreateFromImage(std::string filePath, bool srgb, bool mipMap);

		// Cooked-texture path: parse a KTX2 (unsupercompressed BCn payload)
		// and upload its mip chain via glCompressedTexSubImage2D. Falls back
		// to the missing-texture behavior (no GL object, error logged) when
		// the context lacks the block format. nameForLog is the scene-side
		// path used in logs; bytes are the (already backend-read) payload.
		void CreateFromKtx2(const std::string &nameForLog, std::vector<unsigned char> bytes, bool mipMap);

		// Decode and upload an encoded image (JPEG/PNG/BMP) from a
		// memory buffer. On success the encoded bytes are retained on
		// the Texture so save-time extraction can write them to disk.
		// m_FilePath is left empty -- IsMemoryBacked() returns true until
		// FileUtil::SaveFile transitions the texture to file-backed.
		void CreateFromMemory(const unsigned char *bytes, size_t len, bool srgb, bool mipMap);

		// Set the serialization shape (file path + sRGB-ness) without
		// triggering a GPU upload. Used by GltfImporter, which runs without
		// a GL context: the actual upload happens later when the scene is
		// loaded at runtime via CreateFromImage. After calling this, the
		// Texture is safe to serialize but NOT to render against until
		// something brings the GL context up.
		void SetFilePathAndSRGB(const std::string &filePath, bool srgb);

		void InitializeStreamMetadata(const AssetStreamRegistration& registration, TextureFormat format,
			int width, int height, const std::string& filePath, bool mipMap);
		void UpdateStreamResidency(const RHITextureRef& texture, uint32_t finest, bool baseReady);
		void UpdateStreamMetadata(TextureFormat format, int width, int height);
		void ConvertStreamToPinned();
		bool ReleaseResidency();
		bool IsStreamed() const { return m_Streamed; }
		bool IsResident() const { return !m_Streamed || (m_StreamBaseReady && m_RHITexture != nullptr); }
		uint32_t GetStreamResidentLevel() const { return m_StreamResidentFinest; }
		const AssetStreamRegistration& GetStreamRegistration() const { return m_StreamRegistration; }

		// Record the original filename for save-time extraction. Used by
		// FileUtil to derive sibling-file names when extracting embedded
		// textures (e.g. "body.jpg" lifted from a glTF image.name).
		void SetOriginalFilename(const std::string &filename);

		bool IsMemoryBacked() const;

		const std::vector<unsigned char> &GetEncodedBytes() const;

		const std::string &GetOriginalFilename() const;

		void CreateEmpty(int width, int height, int depth, TextureFormat format = TextureFormat::RGBA8, TextureType type = TextureType::TEXTURE_2D, bool mipMap = false);

		void SetPixels(const void* pixels);

		// 3D-only counterpart of SetPixels (byte formats).
		void SetPixels3D(const void* pixels);

		// Reads back level 0 (2D or 3D, byte formats); false when no GL buffer.
		bool GetPixels(std::vector<unsigned char> &outPixels) const;

		virtual void UpdateBuffer() override;

		virtual void DeleteBuffer() override;

		bool IsSRGB() const;

		TextureFormat GetFormat() const;

		// True when the texture has decoded content (file/memory loaded),
		// regardless of whether the GL upload has landed yet. The
		// "bind a dummy on failed load" decision must use this, NOT
		// GetID() -- uploads are queued on foreign threads now, so
		// GetID()==0 can also mean "upload pending".
		bool IsContentValid() const { return m_Format != TextureFormat::UNKNOW; }

		TextureType GetType() const;

		unsigned int GetTypeUint() const;

		FilterMode GetFilterMode() const;

		void SetFilterMode(FilterMode mode);

		WrapMode GetWrapMode() const;

		void SetWrapMode(WrapMode mode);

		Color GetBorderColor() const;

		void SetBorderColor(Color color);

		void GenerateMipMap();

		bool GetMipmap() const;

		int GetWidth() const;

		int GetHeight() const;

		int GetDepth() const;

		// The RHI native handle (0 until the upload lands). A 32-bit GL
		// name on OpenGL, a 64-bit pointer to the MTLTexture on Metal.
		uintptr_t GetID() const;

		// The RHI texture backing this Texture (nullptr before upload).
		RHITextureRef GetRHITexture() const;

		std::string GetFilePath() const;

		// Canonical asset identity: the file path.
		std::string GetPath() const override { return m_FilePath; }

		// Sets the file path and syncs m_Name to its basename.
		void SetPath(const std::string &path);


	protected:

		void IncreaseMemory();

		void CreateFromPayload(TexturePayload payload, bool mipMap);
		void DecreaseMemory();
	};
}

#endif // _FURY_TEXTURE_H_
