#include "Fury/Platform/BrandIcon.h"

#include <vector>

#include "Fury/Macros.h"
#include "stb_image.h"

#include "Fury/BrandingData.h"

#if PLATFORM_MACOS
namespace fury
{
	void furySetMacOSDockIcon(const unsigned char* data, unsigned long size);
}
#endif

namespace fury
{
	BrandIconPixels GetBrandIconPixels()
	{
		static std::vector<unsigned char> pixels;
		static int width = 0, height = 0;
		static bool decoded = false;
		if (!decoded)
		{
			decoded = true;
			constexpr int byteCount = static_cast<int>(sizeof(branding::kBrandIconPng));
			unsigned char* rgba = stbi_load_from_memory(branding::kBrandIconPng, byteCount, &width, &height, nullptr, 4);
			if (rgba != nullptr && width > 0 && height > 0)
			{
				const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
				pixels.assign(rgba, rgba + count);
			}
			if (rgba != nullptr)
				stbi_image_free(rgba);
		}
		BrandIconPixels out;
		if (!pixels.empty())
		{
			out.Data = pixels.data();
			out.Width = static_cast<unsigned int>(width);
			out.Height = static_cast<unsigned int>(height);
		}
		return out;
	}

	void ApplyMacOSDockBrandIcon()
	{
#if PLATFORM_MACOS
		static bool applied = false;
		if (applied) return;
		applied = true;
		furySetMacOSDockIcon(branding::kBrandIconPng, static_cast<unsigned long>(sizeof(branding::kBrandIconPng)));
#endif
	}
}
